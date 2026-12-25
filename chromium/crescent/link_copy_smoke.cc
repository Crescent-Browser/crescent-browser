// Copyright 2026 Crescent Authors. MIT License.
// Synthetic URL-copy policy regression using Chromium's actual URL parser.
#include "crescent/link_copy.h"
#include "base/at_exit.h"
#include "base/check.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "components/shared_highlighting/core/common/fragment_directives_utils.h"
#include <iostream>
int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  auto clean = [](const char* value) { return crescent::CleanCopyURL(GURL(value)).spec(); };
  CHECK_EQ(clean("https://example.test/p?utm_source=a&id=7&fbclid=x#section"), "https://example.test/p?id=7#section");
  CHECK_EQ(clean("https://example.test/p?UTM_Medium=x&%75tm_campaign=y&gclid=z"), "https://example.test/p");
  CHECK_EQ(clean("https://example.test/p?a=1%262&b=a+b&a=3&bare&empty=&utm_term=x#x%20y"), "https://example.test/p?a=1%262&b=a+b&a=3&bare&empty=#x%20y");
  CHECK_EQ(clean("https://example.test/p?gclid=1&gclid=2&ref=keep&source=keep"), "https://example.test/p?ref=keep&source=keep");
  CHECK_EQ(clean("https://example.test/p?&&id=1&&utm_content=x&"), "https://example.test/p?&&id=1&&");
  CHECK_EQ(clean("https://example.test/p?utm_source=one#utm_campaign=keep"), "https://example.test/p#utm_campaign=keep");
  CHECK_EQ(clean("https://user:secret@example.test/p?utm_source=x"), "https://example.test/p");
  for (const char* url : {"https://example.test/p?id=1#f", "https://example.test/p?", "chrome://settings/?utm_source=x", "file:///tmp/qa?utm_source=x", "https://example.test/p?utm_source=x&X-Amz-Signature=synthetic", "https://example.test/p?%73ig=synthetic&utm_source=x"})
    CHECK_EQ(clean(url), GURL(url).spec());
  CHECK_EQ(clean("https://example.test/p?utm_source=x&"), "https://example.test/p?");
  CHECK_EQ(clean("https://example.test/p?&utm_source=x"), "https://example.test/p?");
  CHECK_EQ(clean("view-source:https://user:secret@example.test/p?utm_source=x&id=1#part"), "view-source:https://example.test/p?id=1#part");
  CHECK_EQ(clean("view-source:view-source:https://user:secret@example.test/p"), "view-source:view-source:https://example.test/p");
  CHECK(crescent::CleanCopyURL(GURL("not a URL")).is_empty());
  std::cout << "CLEAN_COPY_URL_PASS\n";
  CHECK_EQ(crescent::MarkdownCopyLink(GURL("https://example.test/a(b)?utm_source=x&id=7#part"), "Docs"),
           "[Docs](<https://example.test/a(b)?id=7#part>)");
  CHECK(crescent::MarkdownCopyLink(GURL("javascript:alert(1)"), "Unsafe").empty());
  CHECK(crescent::MarkdownCopyLink(GURL("data:text/html,unsafe"), "Unsafe").empty());
  CHECK(crescent::MarkdownCopyLink(GURL("not a URL"), "Invalid").empty());
  struct Case { std::string input, title, label, target; };
  const std::vector<Case> cases = {
    {"https://example.test/a(b)?utm_source=x&id=7#part", "Docs", "Docs", "https://example.test/a(b)?id=7#part"},
    {"https://example.test/p?x=&copy;&id=7&utm_source=a", "x &copy; <img src=x> ![alt](bad)", "x &copy; <img src=x> ![alt](bad)", "https://example.test/p?x=&copy;&id=7"},
    {"https://example.test/", "  [Specs] *bold* `code` \\ line\r\n 😀  ", "[Specs] *bold* `code` \\ line 😀", "https://example.test/"},
    {"https://example.test/p?utm_source=x&id=2", " \t\r\n ", "https://example.test/p?id=2", "https://example.test/p?id=2"},
    {R"(https://example.test/p?x=\*a&y=&amp;#left<right>)", "Brackets ] and slash \\", "Brackets ] and slash \\", R"(https://example.test/p?x=\*a&y=&amp;#left<right>)"},
    {"https://example.test/p?utm_source=qa&sig=synthetic", "Signed", "Signed", "https://example.test/p?utm_source=qa&sig=synthetic"},
    {"view-source:https://user:secret@example.test/p?utm_source=x&id=1", "Source", "Source", "view-source:https://example.test/p?id=1"},
    {"https://example.test/p?x=a%26b&x=2+3#f", std::string("A\0B\tC", 5), "A B C", "https://example.test/p?x=a%26b&x=2+3#f"},
  };
  for (const auto& test : cases) {
    const std::string markdown = crescent::MarkdownCopyLink(GURL(test.input), test.title);
    CHECK(!markdown.empty());
    if (argc > 1) {
      base::DictValue record;
      record.Set("markdown", markdown);
      record.Set("label", test.label);
      record.Set("target", GURL(test.target).spec());
      std::cout << *base::WriteJson(record) << '\n';
    }
  }
  std::cout << "MARKDOWN_COPY_POLICY_PASS\n";
  // Copy URL's address: what the bar shows, else the last committed one; no link for a blank page or an address that is itself the content.
  {
    const GURL https("https://example.test/a"), pending("https://example.test/b"), empty;
    CHECK_EQ(crescent::ShownAddress(pending, https), pending);
    CHECK_EQ(crescent::ShownAddress(empty, https), https);
    CHECK_EQ(crescent::ShownAddress(GURL("not a URL"), https), https);
    for (const char* url : {"https://example.test/", "http://127.0.0.1:8080/x", "file:///tmp/qa", "chrome://settings/", "chrome-extension://abc/page.html",
                            "view-source:https://example.test/", "blob:https://example.test/1234", "https://user:secret@example.test/"})
      CHECK(crescent::HasCopyableAddress(GURL(url)));
    for (const char* url : {"", "about:blank", "data:text/html,x", "javascript:alert(1)", "not a URL", "chrome-error://chromewebdata/"})
      CHECK(!crescent::HasCopyableAddress(GURL(url)));
    CHECK_EQ(crescent::CleanCopyURL(GURL("https://user:secret@example.test/p?utm_source=x")).spec(), "https://example.test/p");
  }
  std::cout << "COPY_ADDRESS_PASS\n";
  for (const char* url : {"https://example.test/doc", "http://127.0.0.1:8080/quote"}) {
    CHECK(crescent::CanOfferQuote(GURL(url), u"Selected public text", true, false));
    CHECK(crescent::CanOfferQuote(GURL(url), u"Selected public text", false, true));
    CHECK(!crescent::CanOfferQuote(GURL(url), u"Selected public text", true, true));
    CHECK(!crescent::CanOfferQuote(GURL(url), u"", false, false));
    CHECK(!crescent::CanOfferQuote(GURL(url), std::u16string(8193, u'x'), false, false));
  }
  for (const char* url : {"https://mail.google.com/mail", "https://app.slack.com/client",
       "https://notion.so/page", "https://www.notion.site/page", "https://www.youtube.com/watch",
       "https://qa.atlassian.net/wiki"}) {
    CHECK(!crescent::CanOfferQuote(GURL(url), u"Selected", true, false));
    CHECK(crescent::CanOfferQuote(GURL(url), u"Selected", false, false));
  }
  CHECK(crescent::CanOfferQuote(GURL("https://notion.so.example.test/"), u"Selected", true, false));
  for (const char* url : {"chrome://settings", "file:///tmp/qa", "data:text/plain,qa", "invalid"})
    CHECK(!crescent::CanOfferQuote(GURL(url), u"Selected", false, false));
  CHECK(crescent::QuoteClipboardText(u"A quote\nwith Unicode 🌙", u"https://example.test/#:~:text=quote") ==
           u"“A quote\nwith Unicode 🌙”\n\nhttps://example.test/#:~:text=quote");
  CHECK(crescent::QuoteClipboardText(u"", u"https://example.test/").empty());
  // "Copy link to highlight" (Chromium's LinkToTextMenuObserver): the page's address is cleaned before the selector is appended, as the patch does. Chromium's own
  // composition keeps the sign-in next to the new fragment, so the cleaning has to come first; the query, the port and the selector stay.
  {
    const GURL page("https://user:secret@a.test:8443/p?q=1#old");
    CHECK(shared_highlighting::AppendSelectors(page, {"word"}).spec().find("secret") != std::string::npos);  // what Chromium does without the patch
    const GURL ours = shared_highlighting::AppendSelectors(crescent::WithoutUserInfo(page), {"word"});
    CHECK_EQ(ours.spec(), "https://a.test:8443/p?q=1#old:~:text=word");
    const GURL signed_only = GURL("https://:secret@a.test/p");
    CHECK(shared_highlighting::AppendSelectors(crescent::WithoutUserInfo(signed_only), {"a", "b"}).spec().find("secret") == std::string::npos);
    CHECK_EQ(shared_highlighting::AppendSelectors(crescent::WithoutUserInfo(GURL("https://a.test/p")), {"word"}).spec(), "https://a.test/p#:~:text=word");
    std::cout << "LINK_TO_HIGHLIGHT_PASS\n";
  }
  std::cout << "SHARED_QUOTES_ELIGIBILITY_AND_LOCAL_CLIPBOARD_PASS\n";
}
