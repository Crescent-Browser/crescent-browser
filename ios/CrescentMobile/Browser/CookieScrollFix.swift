import WebKit

/// Undoes a scroll lock that a cookie banner leaves behind once Block Cookie Banners has hidden the banner (docs/content-blocking.md, decision 7). Hiding a banner is all a rule
/// list can do: the page is still waiting for an answer, and many sites freeze the page (`overflow: hidden` on the page, or `position: fixed` with a negative `top`) until it comes.
///
/// A small script of our own (MIT) in its own content world, in the main frame only. It acts only when all of these hold: the page is locked that way (a fixed `body`, or an
/// `overflow: hidden` page that is taller than the screen), an element whose id or class names a consent banner (the platforms' own roots and names, at word edges) has
/// `display: none` (one a list hid), the person has not touched the page yet (a menu or a modal they open later locks it on purpose), and the phone says it is on (Block Cookie Banners is on and blocking is not off for the site: it asks, so the switches apply without reloading the script). Then it gives the page
/// `overflow: auto` and `position: static` and puts the scroll position back. It looks at the page when it has loaded and again as it changes, for ten seconds.
enum CookieScrollFix {
    @MainActor static let world = WKContentWorld.world(name: "com.crescentbrowser.ios.scroll-fix")
    static let handlerName = "crescentScrollFix"

    static let source = """
    (function () {
      if (window.top !== window) return;
      // the roots and names of consent banners (not their preference panels, nor any word that merely contains "cmp" or "truste"), at word edges
      var banner = /(^|[^a-z0-9])(onetrust-(banner|consent)-sdk|cybotcookiebotdialog|cookiebot|didomi-(host|popup)|usercentrics-root|sp_message_container|qc-cmp2-container|truste-consent|cmpbox|iubenda-cs|osano-cm|termly-consent|klaro|axeptio|cookiefirst|borlabs-cookie|complianz|moove_gdpr_cookie|cookie-?(banner|notice|consent|law|bar|wall|popup|overlay)|gdpr-?(banner|cookie|consent|popup)|consent-?(banner|manager|modal|popup|wall|overlay))/i;
      var interacted = false;
      function style(el) { return window.getComputedStyle(el); }
      function lockedBy(el) {
        var s = style(el);
        if (el === document.body && s.position === 'fixed') return true;
        return (s.overflow === 'hidden' || s.overflowY === 'hidden') && document.documentElement.scrollHeight > window.innerHeight * 1.2;
      }
      function hiddenBanner() {
        var nodes = document.querySelectorAll('[id],[class]');
        for (var i = 0; i < nodes.length; i++) {
          var n = nodes[i];
          var names = ((n.id || '') + ' ' + (typeof n.className === 'string' ? n.className : '')).toLowerCase();
          if (banner.test(names) && style(n).display === 'none') return true;
        }
        return false;
      }
      function unlock() {
        [document.documentElement, document.body].forEach(function (el) {
          if (!el) return;
          var top = parseInt(style(el).top, 10);
          var wasFixed = style(el).position === 'fixed';
          if (!lockedBy(el)) return;
          el.style.setProperty('overflow', 'auto', 'important');
          if (wasFixed) el.style.setProperty('position', 'static', 'important');
          if (wasFixed && top < 0) window.scrollTo(0, -top);
        });
      }
      function check() {
        if (interacted) return;
        var html = document.documentElement, body = document.body;
        if (!html || !body) return;
        if ((lockedBy(html) || lockedBy(body)) && hiddenBanner()) unlock();
      }
      window.webkit.messageHandlers.crescentScrollFix.postMessage(null).then(function (on) {
        if (!on) return;
        check();
        var pending = false;
        var observer = new MutationObserver(function () {
          if (pending) return;
          pending = true;
          setTimeout(function () { pending = false; check(); }, 250);
        });
        observer.observe(document.documentElement, { attributes: true, childList: true, subtree: true, attributeFilter: ['class', 'style'] });
        // a page is only unfrozen before the person has touched it: a menu or a modal they open later locks the page on purpose
        function stop() { interacted = true; observer.disconnect(); }
        ['touchstart', 'pointerdown', 'mousedown', 'keydown', 'wheel'].forEach(function (name) { document.addEventListener(name, stop, { capture: true, passive: true, once: true }); });
        setTimeout(function () { observer.disconnect(); }, 10000);
      }, function () {});
    })();
    """

    /// The script's question, answered from the phone's current settings: is the fix on for the page this controller's tab shows?
    final class Answer: NSObject, WKScriptMessageHandlerWithReply {
        private let isOn: @MainActor () -> Bool
        init(isOn: @escaping @MainActor () -> Bool) { self.isOn = isOn }

        func userContentController(_ userContentController: WKUserContentController, didReceive message: WKScriptMessage,
                                   replyHandler: @escaping @MainActor @Sendable (Any?, String?) -> Void) {
            MainActor.assumeIsolated { replyHandler(isOn(), nil) }
        }
    }

    /// Adds the script and its question's answerer to a controller, once (they stay: whether the fix is on is asked each time a page loads).
    @MainActor
    static func install(on controller: WKUserContentController, isOn: @escaping @MainActor () -> Bool) {
        controller.addScriptMessageHandler(Answer(isOn: isOn), contentWorld: world, name: handlerName)
        controller.addUserScript(WKUserScript(source: source, injectionTime: .atDocumentEnd, forMainFrameOnly: true, in: world))
    }
}
