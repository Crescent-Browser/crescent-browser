// Copyright 2026 Crescent Authors. MIT License.
import Foundation
import WebKit

enum VisitedIconCapture {
    static func canonicalPage(_ url: URL) -> String? {
        let decision = AddressIntent.classify(url.absoluteString)
        guard decision.exactSearch, !decision.hasUserinfo, let canonical = decision.navigationURL,
              let scheme = canonical.scheme, scheme == "http" || scheme == "https",
              var parts = URLComponents(url: canonical, resolvingAgainstBaseURL: false) else { return nil }
        parts.fragment = nil
        return parts.string
    }

    @MainActor
    static func load(from webView: WKWebView, page: URL) async -> Data? {
        guard let host = page.host(), canonicalPage(page) != nil else { return nil }
        let hostIntent = AddressIntent.classify(host)
        let allowedToFetch = hostIntent.kind == .url && hostIntent.lookup
        let result = try? await webView.callAsyncJavaScript(script,
            arguments: ["page": page.absoluteString, "allowRequest": allowedToFetch],
            in: nil, contentWorld: .world(name: "CrescentVisitedIcon"))
        guard let encoded = result as? String, encoded.utf8.count <= 87_384,
              let bytes = Data(base64Encoded: encoded), bytes.count <= 64 * 1024 else { return nil }
        return bytes
    }

    private static let script = """
        const limit = 65536;
        const current = new URL(location.href);
        const expected = new URL(page);
        current.hash = "";
        expected.hash = "";
        if (current.href !== expected.href) return null;
        const links = Array.from(document.querySelectorAll("link[rel~='icon' i][href]")).slice(0, 32);
        for (const link of links) {
            let icon;
            try { icon = new URL(link.getAttribute("href"), document.baseURI); } catch (_) { continue; }
            if (icon.protocol === "data:") {
                const match = /^data:image\\/png;base64,([A-Za-z0-9+/=]+)$/i.exec(icon.href);
                if (match && match[1].length <= 87384) return match[1];
                continue;
            }
            if (!allowRequest || icon.origin !== current.origin || icon.username || icon.password ||
                !["http:", "https:"].includes(icon.protocol)) continue;
            const controller = new AbortController();
            const timeout = setTimeout(() => controller.abort(), 1200);
            try {
                const reply = await fetch(icon.href, {
                    credentials: "omit", mode: "same-origin", redirect: "error", referrerPolicy: "no-referrer",
                    signal: controller.signal, cache: "no-store"
                });
                if (!reply.ok || !reply.body ||
                    !/^image\\/(png|x-icon|vnd.microsoft.icon)(?:\\s*;|$)/i.test(reply.headers.get("content-type") || "") ||
                    Number(reply.headers.get("content-length")) > limit) return null;
                const reader = reply.body.getReader();
                let bytes = 0;
                let raw = "";
                for (;;) {
                    const {done, value} = await reader.read();
                    if (done) break;
                    bytes += value.length;
                    if (bytes > limit) { controller.abort(); return null; }
                    for (let i = 0; i < value.length; i += 8192) {
                        raw += String.fromCharCode(...value.subarray(i, i + 8192));
                    }
                }
                return btoa(raw);
            } catch (_) {
                return null;
            } finally {
                clearTimeout(timeout);
            }
        }
        return null;
        """
}
