import Foundation
import WebKit

/// The readable part of a page, for Reader Mode: its title, its site and the text blocks of the article (headings, paragraphs, list items,
/// quotes, code), in order. Read from the page by a script in the app's own content world (the page cannot see or change it); nothing
/// leaves the phone.
struct ReaderArticle: Equatable, Sendable {
    struct Block: Equatable, Sendable, Identifiable {
        enum Kind: String, Sendable { case heading = "h", paragraph = "p", item = "li", quote = "q", code = "pre" }
        var id: Int
        var kind: Kind
        var text: String
    }

    var title: String
    var site: String
    var blocks: [Block]

    /// Enough article text to be worth reading this way: a few paragraphs, not a page of links and buttons.
    var isReadable: Bool {
        let prose = blocks.filter { $0.kind == .paragraph || $0.kind == .quote }
        return prose.count >= 2 && prose.reduce(0) { $0 + $1.text.count } >= 200
    }

    /// Reads the script's answer. Anything malformed is no article.
    static func parse(_ json: String, site: String) -> ReaderArticle? {
        guard let data = json.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let raw = object["blocks"] as? [[String: Any]] else { return nil }
        var blocks: [Block] = []
        for entry in raw {
            guard let k = entry["k"] as? String, let kind = Block.Kind(rawValue: k), let text = entry["t"] as? String else { continue }
            let trimmed = kind == .code ? text : text.trimmingCharacters(in: .whitespacesAndNewlines)
            if trimmed.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { continue }
            blocks.append(Block(id: blocks.count, kind: kind, text: trimmed))
        }
        let title = ((object["title"] as? String) ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        // The title is usually also the first heading.
        if let first = blocks.first, first.kind == .heading, first.text == title { blocks.removeFirst() }
        return ReaderArticle(title: title, site: site, blocks: blocks)
    }

    /// Reads the article of the page a web view shows, or nil when it has too little article text.
    @MainActor
    static func extract(from webView: WKWebView) async -> ReaderArticle? {
        guard let result = try? await webView.evaluateJavaScript(script, in: nil, contentWorld: .defaultClient) as? String else { return nil }
        let article = parse(result, site: URLResolver.displayHost(webView.url))
        return article?.isReadable == true ? article : nil
    }

    static let script = #"""
    (() => {
      const blockSelector = 'h1,h2,h3,h4,p,li,blockquote,pre';
      // Not part of the article, wherever they sit between a block and the article's root.
      const skip = 'nav,footer,aside,button,[aria-hidden=true],[role=navigation],[role=banner],[role=contentinfo],[role=complementary]';
      const textOf = (el) => (el.innerText || el.textContent || '');
      const prose = (el) => { let n = 0; for (const p of el.querySelectorAll('p')) n += textOf(p).length; return n; };
      // The root: the article, main or body candidate with the most paragraph text (the first <article> is often a teaser card).
      const candidates = [...document.querySelectorAll('article,main,[role=main]')];
      if (document.body) candidates.push(document.body);
      if (!candidates.length) return JSON.stringify({ title: document.title || '', blocks: [] });
      let root = candidates[0], best = -1;
      for (const c of candidates) { const n = prose(c); if (n > best * 1.2) { root = c; best = n; } }
      const skipped = (el) => { for (let a = el.parentElement; a && a !== root; a = a.parentElement) if (a.matches(skip)) return true; return el.matches(skip); };
      const linkDensity = (el) => { const all = textOf(el).length || 1; let links = 0; for (const a of el.querySelectorAll('a')) links += textOf(a).length; return links / all; };
      const blocks = [];
      let last = '';
      for (const el of root.querySelectorAll(blockSelector)) {
        if (skipped(el)) continue;
        const tag = el.tagName.toLowerCase();
        // A block holding other blocks (a quote of paragraphs, a list item with a nested list) is read through them, once.
        if (tag !== 'pre' && el.querySelector(blockSelector)) continue;
        if (tag !== 'pre' && el.closest('pre')) continue;
        const raw = textOf(el);
        const text = tag === 'pre' ? raw.replace(/^\s*\n|\s+$/g, '') : raw.replace(/\s+/g, ' ').trim();
        if (!text) continue;
        if ((tag === 'p' || tag === 'li') && linkDensity(el) > 0.6) continue;     // menus and link lists, not prose
        if (text === last) continue;                                               // a block repeated right after itself
        last = text;
        const kind = tag[0] === 'h' ? 'h' : tag === 'li' ? 'li' : tag === 'pre' ? 'pre' : (tag === 'blockquote' || el.closest('blockquote')) ? 'q' : 'p';
        blocks.push({ k: kind, t: text.slice(0, 8000) });
        if (blocks.length >= 600) break;
      }
      const h1 = root.querySelector('h1');
      const title = ((h1 && textOf(h1)) || document.title || '').replace(/\s+/g, ' ').trim();
      return JSON.stringify({ title, blocks });
    })()
    """#
}
