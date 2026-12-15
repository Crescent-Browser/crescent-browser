// Copyright 2026 Crescent Authors. MIT License.
// The page the browser shows after a social sign-in returns to the one-time
// loopback listener (cloud_social_auth_mac.mm). Entirely inline and
// network-free: one <style>, one history script, and an inline SVG. The page's
// Content-Security-Policy names the SHA-256 of that style and script, computed
// at run time from the same text, so the two cannot drift apart. Checked by
// cloud_account_smoke.
#ifndef CRESCENT_CLOUD_SOCIAL_AUTH_PAGE_H_
#define CRESCENT_CLOUD_SOCIAL_AUTH_PAGE_H_

#include <string>
#include <string_view>

#include "base/base64.h"
#include "crypto/hash.h"

namespace crescent::cloud {

// Replaces the callback address so the one-time code never stays in the
// browser's location bar or its current history entry.
inline constexpr std::string_view kSocialAuthPageScript =
    R"(history.replaceState(null, "", "/oauth/done");)";

// Dark, like Welcome. Every rule's resting state is the finished picture; the
// keyframes only describe where an animation starts, so with
// prefers-reduced-motion the page is simply there (after a short fade).
inline constexpr std::string_view kSocialAuthPageStyle =
    R"(:root{color-scheme:dark})"
    R"(html,body{height:100%;margin:0})"
    R"(body{display:grid;place-items:center;overflow:hidden;background:#17131e;color:#f7f0f8;)"
    R"(font:16px/1.5 -apple-system,BlinkMacSystemFont,"Helvetica Neue",system-ui,sans-serif;)"
    R"(-webkit-font-smoothing:antialiased})"
    R"(body::before{content:"";position:fixed;inset:0;)"
    R"(background:radial-gradient(60% 46% at 50% 36%,rgba(215,164,249,.2),rgba(142,211,231,.06) 55%,transparent 72%);)"
    R"(animation:glow 1.6s ease-out both})"
    R"(main{position:relative;box-sizing:border-box;max-width:480px;padding:32px 28px;text-align:center})"
    R"(.mark{position:relative;width:140px;height:140px;margin:0 auto 30px;animation:rise .9s cubic-bezier(.2,.8,.2,1) both})"
    R"(.mark>svg{display:block;width:100%;height:100%;overflow:visible;)"
    R"(filter:drop-shadow(0 10px 30px rgba(170,130,255,.38));animation:draw 1s cubic-bezier(.3,.6,.2,1) both})"
    R"(.badge{position:absolute;left:80px;top:30px;width:46px;height:46px;border-radius:50%;)"
    R"(background:linear-gradient(135deg,#d7a4f9,#8ed3e7);box-shadow:0 0 0 5px #17131e,0 6px 20px rgba(0,0,0,.45);)"
    R"(animation:pop .5s cubic-bezier(.3,1.6,.5,1) .65s both})"
    R"(.warn .badge{background:linear-gradient(135deg,#efc5a1,#d7a4f9)})"
    R"(.badge svg{display:block;width:100%;height:100%;fill:none;stroke:#17131e;stroke-width:2.6;)"
    R"(stroke-linecap:round;stroke-linejoin:round})"
    R"(.badge path{stroke-dasharray:30;stroke-dashoffset:0;animation:stroke .45s ease-out 1s both})"
    R"(h1{margin:0 0 10px;font-size:26px;line-height:1.2;font-weight:650;letter-spacing:-.01em;)"
    R"(animation:fade .7s ease-out .5s both})"
    R"(p{margin:0;color:#cbbfd0;text-wrap:balance;animation:fade .7s ease-out .7s both})"
    R"(@keyframes glow{from{opacity:0}}@keyframes fade{from{opacity:0;transform:translateY(6px)}})"
    R"(@keyframes rise{from{opacity:0;transform:translateY(10px) scale(.94)}})"
    R"(@keyframes draw{from{clip-path:inset(0 100% 0 0)}to{clip-path:inset(-120px)}})"
    R"(@keyframes pop{from{opacity:0;transform:scale(.3)}})"
    R"(@keyframes stroke{from{stroke-dashoffset:30}})"
    R"(@media (prefers-reduced-motion:reduce){body::before,.mark,.mark>svg,.badge,.badge path{animation:none})"
    R"(h1,p{animation:fade .4s ease-out both}@keyframes fade{from{opacity:0}}})";

// The faceted crescent at its resting pose: the Prism mesh of
// design/prism-engine.js, flattened to 68 SVG triangles.
inline constexpr std::string_view kSocialAuthPageMark =
    R"(<svg viewBox="20 14 156 171" role="img" aria-label="Crescent Browser">)"
        R"(<path fill="#ba7dc1" d="M36.8 55.8L30.2 79.2L30.4 61.5z"/><path fill="#214b65" d="M91.1 176.7L115 180.2L82.4 180.6z"/><path fill="#7e5ed5" d="M49.7 123.3L86.8 124.6L78.3 110.2z"/><path fill="#815fbe" d="M49.7 123.3L78.3 110.2L73.2 94.3z"/><path fill="#ed95c2" d="M50.3 35.8L36.8 55.8L30.4 61.5z"/><path fill="#8c65b6" d="M41.8 82.5L73.2 94.3L71.8 77.7z"/><path fill="#6b56d6" d="M73.7 156.8L98.3 136.7L86.8 124.6z"/><path fill="#c584cb" d="M30.2 79.2L21.9 84.4L30.4 61.5z"/><path fill="#6e4a72" d="M41.8 82.5L71.8 77.7L74.4 61.3z"/><path fill="#6c97ff" d="M73.7 156.8L112.2 145.7L98.3 136.7z"/><path fill="#805fd9" d="M49.7 123.3L60.5 141.1L86.8 124.6z"/><path fill="#7b5ab6" d="M42.5 103.8L49.7 123.3L73.2 94.3z"/><path fill="#8661ae" d="M41.8 82.5L42.5 103.8L73.2 94.3z"/><path fill="#755eeb" d="M60.5 141.1L73.7 156.8L86.8 124.6z"/><path fill="#215b68" d="M115 180.2L138.8 175.6L132 177.9z"/><path fill="#7d85dd" d="M20.9 109.5L30.7 131.8L49.7 123.3z"/><path fill="#a4aef6" d="M30.7 131.8L42.9 152.6L49.7 123.3z"/><path fill="#66e3ff" d="M112.9 171.9L127.8 151.2L112.2 145.7z"/><path fill="#8890f0" d="M20.9 109.5L49.7 123.3L42.5 103.8z"/><path fill="#6b94ff" d="M73.7 156.8L95 164.2L112.2 145.7z"/><path fill="#ffb2c3" d="M69.9 21.4L50.3 35.8L66.7 25.9z"/><path fill="#543857" d="M48.3 62.5L41.8 82.5L74.4 61.3z"/><path fill="#643f51" d="M60.1 44.7L74.4 61.3L80.8 46.2z"/><path fill="#aeb9ff" d="M42.9 152.6L60.5 141.1L49.7 123.3z"/><path fill="#214a64" d="M115 180.2L105.3 184.7L82.4 180.6z"/><path fill="#ad83ef" d="M20.9 109.5L42.5 103.8L41.8 82.5z"/><path fill="#a37be3" d="M21.9 84.4L20.9 109.5L41.8 82.5z"/><path fill="#60d6ff" d="M95 164.2L112.9 171.9L112.2 145.7z"/><path fill="#b7bcff" d="M42.9 152.6L73.7 156.8L60.5 141.1z"/><path fill="#e791bd" d="M50.3 35.8L30.4 61.5L44.2 41.1z"/><path fill="#59f5ff" d="M112.9 171.9L144.2 152.6L127.8 151.2z"/><path fill="#5e3b4d" d="M60.1 44.7L48.3 62.5L74.4 61.3z"/><path fill="#8d61aa" d="M30.4 61.5L21.9 84.4L41.8 82.5z"/><path fill="#b8bcff" d="M42.9 152.6L57.3 171.8L73.7 156.8z"/><path fill="#643f45" d="M60.1 44.7L80.8 46.2L90.9 33.1z"/><path fill="#80b4fa" d="M82.4 180.6L95 164.2L73.7 156.8z"/><path fill="#7caff4" d="M57.3 171.8L82.4 180.6L73.7 156.8z"/><path fill="#1d525e" d="M115 180.2L132 177.9L105.3 184.7z"/><path fill="#f79dab" d="M50.3 35.8L44.2 41.1L66.7 25.9z"/><path fill="#9a69b8" d="M30.4 61.5L41.8 82.5L48.3 62.5z"/><path fill="#2f6267" d="M138.8 175.6L159.8 162.6L132 177.9z"/><path fill="#b7f5ff" d="M82.4 180.6L112.9 171.9L95 164.2z"/><path fill="#ffcac1" d="M93.9 14.8L69.9 21.4L66.7 25.9z"/><path fill="#7afcff" d="M157 158.3L160.5 149.5L144.2 152.6z"/><path fill="#62ffff" d="M112.9 171.9L136.1 167L144.2 152.6z"/><path fill="#a86daa" d="M30.4 61.5L48.3 62.5L60.1 44.7z"/><path fill="#6e464c" d="M76.6 29.9L60.1 44.7L90.9 33.1z"/><path fill="#93e6ff" d="M82.4 180.6L105.3 184.7L112.9 171.9z"/><path fill="#74f0fc" d="M136.1 167L157 158.3L144.2 152.6z"/><path fill="#5e4542" d="M95.9 20.6L90.9 33.1L104.2 23.2z"/><path fill="#9b649c" d="M44.2 41.1L30.4 61.5L60.1 44.7z"/><path fill="#6a4e4a" d="M95.9 20.6L76.6 29.9L90.9 33.1z"/><path fill="#3a625e" d="M159.8 162.6L175.6 142.1L155.8 162.9z"/><path fill="#c480a4" d="M66.7 25.9L44.2 41.1L60.1 44.7z"/><path fill="#2b595e" d="M159.8 162.6L155.8 162.9L132 177.9z"/><path fill="#c581a5" d="M66.7 25.9L60.1 44.7L76.6 29.9z"/><path fill="#a1ffff" d="M157 158.3L175.6 142.1L160.5 149.5z"/><path fill="#ceffff" d="M132 177.9L136.1 167L112.9 171.9z"/><path fill="#c3f6fc" d="M105.3 184.7L132 177.9L112.9 171.9z"/><path fill="#ffcbc2" d="M93.9 14.8L66.7 25.9L91.2 18.1z"/><path fill="#dcffff" d="M132 177.9L157 158.3L136.1 167z"/><path fill="#eec7aa" d="M93.9 14.8L91.2 18.1L120 17.2z"/><path fill="#6c5a4d" d="M95.9 20.6L104.2 23.2L120 17.2z"/><path fill="#a27789" d="M66.7 25.9L76.6 29.9L95.9 20.6z"/><path fill="#d2ffff" d="M155.8 162.9L175.6 142.1L157 158.3z"/><path fill="#c2ffff" d="M132 177.9L155.8 162.9L157 158.3z"/><path fill="#6d505c" d="M91.2 18.1L66.7 25.9L95.9 20.6z"/><path fill="#786166" d="M120 17.2L91.2 18.1L95.9 20.6z"/>)"
    R"(</svg>)";

enum class SocialAuthPageKind { kSignedIn, kCancelled, kUnverified, kFailed };

inline SocialAuthPageKind SocialAuthPageKindFor(std::string_view error) {
  if (error.empty()) return SocialAuthPageKind::kSignedIn;
  if (error == "cancelled") return SocialAuthPageKind::kCancelled;
  if (error == "unverified") return SocialAuthPageKind::kUnverified;
  return SocialAuthPageKind::kFailed;
}

inline std::string SocialAuthPageSourceHash(std::string_view text) {
  return "'sha256-" + base::Base64Encode(crypto::hash::Sha256(text)) + "'";
}

// The CSP of the page above: nothing may load, only that one style and that one
// script may run, and the page may not be framed.
inline std::string SocialAuthPageContentSecurityPolicy() {
  return "default-src 'none'; frame-ancestors 'none'; style-src " +
         SocialAuthPageSourceHash(kSocialAuthPageStyle) + "; script-src " +
         SocialAuthPageSourceHash(kSocialAuthPageScript);
}

// Plain wording only: the page can say what the provider returned, not what
// Crescent Browser has done with it yet.
inline std::string SocialAuthPageBody(SocialAuthPageKind kind) {
  std::string_view badge, title, text;
  bool warn = true;
  switch (kind) {
    case SocialAuthPageKind::kSignedIn:
      warn = false;
      badge = R"(<path d="M13 24.5l7 7 13-14"/>)";
      title = "You\xE2\x80\x99re signed in";
      text = "You can close this window now and return to Crescent Browser.";
      break;
    case SocialAuthPageKind::kCancelled:
      badge = R"(<path d="M14 23h18"/>)";
      title = "Sign-in was cancelled";
      text = "Nothing was changed. You can close this window and return to "
             "Crescent Browser to choose a sign-in again.";
      break;
    case SocialAuthPageKind::kUnverified:
      badge = R"(<path d="M23 13v12M23 32.5v.1"/>)";
      title = "That email isn\xE2\x80\x99t verified yet";
      text = "Open the verification link in your email, then close this window "
             "and choose the same sign-in again in Crescent Browser.";
      break;
    case SocialAuthPageKind::kFailed:
      badge = R"(<path d="M23 13v12M23 32.5v.1"/>)";
      title = "Sign-in didn\xE2\x80\x99t finish";
      text = "You were not signed in. You can close this window and try again "
             "in Crescent Browser.";
      break;
  }
  std::string body = R"(<!doctype html><html lang="en"><meta charset="utf-8">)"
                     R"(<meta name="viewport" content="width=device-width,initial-scale=1">)"
                     R"(<meta name="color-scheme" content="dark"><title>Crescent Browser</title><style>)";
  body += kSocialAuthPageStyle;
  body += "</style><script>";
  body += kSocialAuthPageScript;
  body += "</script><body><main";
  if (warn) body += R"( class="warn")";
  body += R"(><div class="mark">)";
  body += kSocialAuthPageMark;
  body += R"(<span class="badge" aria-hidden="true"><svg viewBox="0 0 46 46">)";
  body += badge;
  body += "</svg></span></div><h1>";
  body += title;
  body += "</h1><p>";
  body += text;
  body += "</p></main></html>";
  return body;
}

}  // namespace crescent::cloud

#endif  // CRESCENT_CLOUD_SOCIAL_AUTH_PAGE_H_
