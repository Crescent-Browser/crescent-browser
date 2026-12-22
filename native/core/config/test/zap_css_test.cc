// Copyright 2026 Crescent Authors. MIT License.
// Zap's core (native/core/config/zap_css.h): the selector grammar against hostile text, adding a rule, taking one out, and files a person edited by hand.
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/boost_files.h"
#include "native/core/config/zap_css.h"

namespace {

using namespace crescent::config;

int failures = 0;
int checks = 0;

void Check(bool ok, const std::string& what) {
  ++checks;
  if (ok) return;
  ++failures;
  std::fprintf(stderr, "FAILED: %s\n", what.c_str());
}

void Canonical(const std::string& in, const std::string& out) {
  const std::optional<std::string> got = CanonicalZapSelector(in);
  Check(got.has_value() && *got == out, "canonical " + in + " -> " + out + " (got " + (got ? *got : std::string("refused")) + ")");
  if (got) Check(CanonicalZapSelector(*got) == got, "canonical is stable: " + *got);
}

void Refused(const std::string& in, const std::string& why) {
  const std::optional<std::string> got = CanonicalZapSelector(in);
  Check(!got.has_value(), "refused (" + why + "): " + in + (got ? " -> " + *got : std::string()));
}

void Grammar() {
  Canonical("p#main", "p#main");
  Canonical("p.a.b-c._d", "p.a.b-c._d");
  Canonical("div.card", "div.card");
  Canonical("p[data-testid=\"meet-sidebar\"]", "p[data-testid=\"meet-sidebar\"]");
  Canonical("aside[data-test=\"x\"]", "aside[data-test=\"x\"]");
  Canonical("button[aria-label=\"Close the banner\"]", "button[aria-label=\"Close the banner\"]");
  Canonical("div[role=\"dialog\"][aria-label=\"Sign up\"]", "div[role=\"dialog\"][aria-label=\"Sign up\"]");
  Canonical("p#app>div.a  >  span", "p#app > div.a > span");
  Canonical("div.a > p:nth-of-type(3)", "div.a > p:nth-of-type(3)");
  Canonical("p:nth-of-type(1) > a", "p:nth-of-type(1) > a");
  Canonical("svg", "svg");
  Canonical("my-element.x", "my-element.x");
  // Escapes a class name needs (Tailwind and friends), written back as CSS.escape writes them.
  Canonical("p.sm\\:block", "p.sm\\:block");
  Canonical("p.w-1\\/2", "p.w-1\\/2");
  Canonical("p.w-\\[10px\\]", "p.w-\\[10px\\]");
  Canonical("p#\\31 23", "p#\\31 23");
  Canonical("p.\\-x", "p.-x");
  Canonical("p.\\-", "p.\\-");
  Canonical("p.a\\ b", "p.a\\ b");
  Canonical("p.caf\xc3\xa9", "p.caf\xc3\xa9");
  Canonical("p.\\e9 ", "p.\xc3\xa9");
  Canonical("p[aria-label=\"a \\\" quote and \\\\ slash\"]", "p[aria-label=\"a \\\" quote and \\\\ slash\"]");
  Canonical("p[aria-label=\"caf\\e9 \"]", "p[aria-label=\"caf\xc3\xa9\"]");
  Canonical("a>b>c>d>e>f>g>h", "a > b > c > d > e > f > g > h");
  Canonical("#app > div.x", "#app > div.x");

  // The last part names a type of element.
  Refused("#ad", "no type: an id");
  Refused(".card", "no type: a class");
  Refused("[data-testid=\"x\"]", "no type: an attribute");
  Refused(":nth-of-type(2)", "no type: only a pseudo-class");
  Refused("div > .x", "no type in the last part");
  Refused("div > :nth-of-type(2)", "only a pseudo-class in the last part");

  // What the picker reports is taken only as the core would write it.
  Check(ReportedZapSelector("div#ad > p.x:nth-of-type(2)") == "div#ad > p.x:nth-of-type(2)", "a report that is canonical");
  Check(!ReportedZapSelector("div#ad>p") && !ReportedZapSelector("p.\\61 ") && !ReportedZapSelector("#ad"), "one that would be written otherwise, or not at all, is not taken");

  // What a hostile page would want to write.
  Refused("a { color: red } b", "a rule body");
  Refused("a}", "a closing brace");
  Refused("a{", "a brace");
  Refused("a;b", "a semicolon");
  Refused("@import url(x)", "an at-rule");
  Refused("a@b", "an at sign");
  Refused("a/*x*/b", "a comment");
  Refused("a */ b", "a comment end");
  Refused("p[aria-label=\"/*\"]", "a comment mark in a value");
  Refused("p[aria-label=\"a*/\"]", "a comment end in a value");
  Refused("p[aria-label=\"\\2f *\"]", "a comment mark in a value, partly escaped");
  Refused("a\nb", "a newline");
  Refused("a\rb", "a return");
  Refused("a\fb", "a form feed");
  Refused(std::string("a\0b", 3), "a NUL");
  Refused("p.a\\7b ", "a brace hidden in a hex escape");
  Refused("p.a\\7d ", "a closing brace hidden in a hex escape");
  Refused("p.a\\3b ", "a semicolon hidden in a hex escape");
  Refused("p.a\\40 ", "an at sign hidden in a hex escape");
  Refused("p.a\\a ", "a newline hidden in a hex escape");
  Refused("p.a\\0 ", "a NUL escape");
  Refused("p.a\\d800 ", "a surrogate");
  Refused("p.a\\110000 ", "past the last character");
  Refused("p.a\\2028 ", "a line separator");
  Refused("p.a\\202e ", "a mark that reorders text");
  Refused("p[aria-label=\"\\7d \"]", "a brace hidden in a value");
  Refused("p[aria-label=\"\xe2\x80\xae\"]", "a mark that reorders text, written as itself");
  Refused("p.a\\/\\2a ", "a comment mark made of escapes");
  Refused("p.a\\", "an escape at the end");
  Refused("p.a\\\n", "an escape of a newline");
  Refused("*", "everything");
  Refused("html", "the whole page");
  Refused("body", "the whole page");
  Refused("BODY.dark", "the whole page, any case");
  Refused("html > body", "the whole page through a chain");
  Refused("head", "the head");
  Refused("a b", "a descendant");
  Refused("a ~ b", "a sibling");
  Refused("a + b", "an adjacent sibling");
  Refused("a, b", "a list");
  Refused("a::before", "a pseudo-element");
  Refused("a:hover", "a pseudo-class");
  Refused("a:has(b)", "has()");
  Refused("a:not(b)", "not()");
  Refused("a:nth-child(2)", "a pseudo-class outside the list");
  Refused("a:nth-of-type(2n+1)", "a formula");
  Refused("a:nth-of-type(0)", "zero");
  Refused("a:nth-of-type(1234567)", "too many digits");
  Refused("a:nth-of-type(1).x", "something after the pseudo-class");
  Refused("a[href=\"x\"]", "an attribute outside the list");
  Refused("a[data-testid^=\"x\"]", "a prefix match");
  Refused("a[data-testid=x]", "an unquoted value");
  Refused("a[data-testid='x']", "a single-quoted value");
  Refused("a[data-testid=\"x\" i]", "a flag");
  Refused("a[data-testid=\"x\"", "an open attribute");
  Refused("a[data-testid=\"x]", "an open string");
  Refused("a|b", "a namespace");
  Refused("p#", "an empty id");
  Refused("p.", "an empty class");
  Refused("p#1a", "an id that starts with a digit");
  Refused("-", "a lone dash");
  Refused("> a", "a chain with no start");
  Refused("a >", "a chain with no end");
  Refused(" a", "a leading space");
  Refused("a ", "a trailing space");
  Refused("", "nothing");
  Refused("a>b>c>d>e>f>g>h>i", "nine parts");
  Refused("p.\xff", "not UTF-8");
  Refused("p.\xc0\xaf", "an overlong form");
  Refused("p." + std::string(512, 'a'), "too long");
  Check(CanonicalZapSelector("p." + std::string(510, 'a')).has_value(), "512 bytes are accepted");
  // Escaping can make it longer than the limit on the way out.
  Refused("p." + std::string(300, ':'), "a class of colons is not an identifier as written");
  std::string colons = "p.a";
  for (int i = 0; i < 200; ++i) colons += "\\:";
  Check(CanonicalZapSelector(colons).has_value(), "200 escaped colons fit");
}

const std::string kRule = "/* zapped 2026-12-22 */\ndiv#ad { display: none !important; }\n";

void Add() {
  PreparedWrite made = AddZap(std::nullopt, "div#ad", "2026-12-22");
  Check(made.status == WriteStatus::kOk && made.text == kRule, "a new zap.css: " + made.text);
  Check(AddZap(made.text, "div#ad", "2026-12-23").status == WriteStatus::kUnchanged, "the same selector twice");
  Check(AddZap(std::nullopt, "a{}", "2026-12-22").status == WriteStatus::kEditRefused, "a selector outside the grammar is not written");

  const std::string hand = "/* mine */\n.banner { color: red }\n@media print { .x { display: none } }\n";
  made = AddZap(hand, "div#ad", "2026-12-22");
  Check(made.status == WriteStatus::kOk && made.text == hand + kRule, "a hand-edited file keeps every byte");
  made = AddZap(std::string(".a { x: y }"), "div#ad", "2026-12-22");
  Check(made.status == WriteStatus::kOk && made.text == ".a { x: y }\n" + kRule, "a file with no line end gets one");
  made = AddZap(std::string(".a { x: y }\r\n"), "div#ad", "2026-12-22");
  Check(made.status == WriteStatus::kOk && made.text == ".a { x: y }\r\n/* zapped 2026-12-22 */\r\ndiv#ad { display: none !important; }\r\n", "CRLF is kept");
  const std::string quoted = ".a::after { content: \"}\"; }\n.b { background: url(x}y) }\n@import \"x.css\";\n.c { x: (a b) }\n";
  made = AddZap(quoted, "div#ad", "2026-12-22");
  Check(made.status == WriteStatus::kOk && made.text == quoted + kRule, "a brace in a string, a url() or parentheses is not a brace: " + made.message);
  Check(AddZap(std::string("\xef\xbb\xbf.a { }\n"), "div#ad", "2026-12-22").status == WriteStatus::kOk, "a byte order mark");

  const std::vector<std::string> broken = {"/* open", ".a { color: red", ".a { } }", ".a { content: \"x }", ".a { content: \"x\n\" }", "div", ".a { } div", "@import \"x\"",
                                            "}", ".a ) { }", ".c { x: (a } b) }", ".a { x: url(y }", ".a { \\", "@media print { .a { }", ".a { } /* x"};
  for (const std::string& css : broken) Check(AddZap(css, "div#ad", "2026-12-22").status == WriteStatus::kEditRefused, "nothing is added after " + css);

  std::string full;
  for (size_t i = 0; i < kMaxZapRules; ++i) full += ZapRuleLine("p#a" + std::to_string(i)) + "\n";
  Check(ListZaps(full).size() == kMaxZapRules, "500 rules are listed");
  Check(AddZap(full, "div#ad", "2026-12-22").status == WriteStatus::kEditRefused, "no 501st rule");
  const std::string big = "/*" + std::string(kMaxBoostCssBytes, 'x') + "*/\n";
  Check(AddZap(big, "div#ad", "2026-12-22").status == WriteStatus::kRefusedTooLarge, "no file past 256 KiB");
}

std::vector<std::string> Selectors(const std::string& css) {
  std::vector<std::string> out;
  for (const ZapRule& rule : ListZaps(css)) out.push_back(rule.selector);
  return out;
}

void List() {
  Check(ListZaps("").empty(), "no file, no Zaps");
  const std::vector<ZapRule> one = ListZaps(kRule);
  Check(one.size() == 1 && one[0].selector == "div#ad" && one[0].date == "2026-12-22" && one[0].begin == 0 && one[0].end == kRule.size(), "one rule with its marker");
  const std::string css = std::string("/* mine */\n") + ".x { color: red }\n" + kRule + "p#by-hand { display: none !important; }\n";
  Check(Selectors(css) == std::vector<std::string>({"div#ad", "p#by-hand"}), "a rule written by hand in the same form is listed, others are not");
  // Never one that is not a rule of the file.
  Check(ListZaps("/*\ndiv#ad { display: none !important; }\n*/\n").empty(), "a rule in a comment");
  Check(ListZaps("@media print {\ndiv#ad { display: none !important; }\n}\n").empty(), "a rule in a block");
  Check(ListZaps("x:\"\ndiv#ad { display: none !important; }\n").empty(), "after an unfinished string");
  Check(ListZaps("}\ndiv#ad { display: none !important; }\n").empty(), "after a stray brace");
  Check(ListZaps("div\ndiv#ad { display: none !important; }\n").empty(), "a rule with a prelude from the line before");
  Check(ListZaps("a{} div#ad { display: none !important; }\n").empty(), "not on a line of its own");
  Check(ListZaps("div#ad { display: none !important; } b{}\n").empty(), "with something after it");
  Check(ListZaps("div#ad { display:none !important; }\n").empty(), "another spelling is the person's own");
  Check(ListZaps("div#ad { display: none !important; color: red; }\n").empty(), "a rule that does more");
  Check(ListZaps("a, b { display: none !important; }\n").empty(), "a list of selectors");
  Check(ListZaps("a>b { display: none !important; }\n").empty(), "not canonical");
  Check(Selectors("div#ad { display: none !important; }") == std::vector<std::string>({"div#ad"}), "no line end at the end");
}

void Remove() {
  const std::string hand = "/* mine */\n.banner { color: red }\n";
  const std::string two = AddZap(AddZap(hand, "div#ad", "2026-12-22").text, "div.card", "2026-12-23").text;
  PreparedWrite out = RemoveZap(two, "div#ad", std::nullopt);
  Check(out.status == WriteStatus::kOk && out.text == hand + "/* zapped 2026-12-23 */\ndiv.card { display: none !important; }\n", "exactly that rule goes: " + out.text);
  out = RemoveZap(two, "div.card", std::nullopt);
  Check(out.status == WriteStatus::kOk && out.text == hand + kRule, "the last added goes and the file is as before");
  Check(RemoveZap(two, "div.card", 0).status == WriteStatus::kUnchanged, "an index that has another selector");
  Check(RemoveZap(two, "div.card", 1).status == WriteStatus::kOk, "the index that has it");
  Check(RemoveZap(two, "div.card", 2).status == WriteStatus::kUnchanged, "past the end");
  Check(RemoveZap(two, "#nothing", std::nullopt).status == WriteStatus::kUnchanged, "a selector that is not there");

  // Two the same, one between other text: the index picks which; without one, the last.
  const std::string twice = "p#a { display: none !important; }\n.keep { }\np#a { display: none !important; }\n";
  Check(RemoveZap(twice, "p#a", 0).text == ".keep { }\np#a { display: none !important; }\n", "the first of two");
  Check(RemoveZap(twice, "p#a", std::nullopt).text == "p#a { display: none !important; }\n.keep { }\n", "the last of two");

  // Only a comment of its own is the marker: a line that looks like one at the end of a longer comment, in a string or in a block is text.
  const std::string rule = "p#a { display: none !important; }\n";
  for (const std::string& before : {std::string("/* notes\nof mine\n/* zapped 2026-12-22 */\n"), std::string("/*\n/* zapped 2026-12-22 */\n")}) {
    const std::vector<ZapRule> found = ListZaps(before + rule);
    Check(found.size() == 1 && found[0].date.empty() && found[0].begin == before.size(), "no marker inside a longer comment: " + before);
    Check(RemoveZap(before + rule, "p#a", std::nullopt).text == before, "and the comment stays whole");
  }
  const std::string held = "a::after { content: \"\\\n/* zapped 2026-12-22 */\" }\n";
  Check(RemoveZap(held + rule, "p#a", std::nullopt).text == held, "a marker in a string is text");
  const std::string block = "@media print {\n/* zapped 2026-12-22 */\n}\n";
  Check(RemoveZap(block + rule, "p#a", std::nullopt).text == block, "a marker in a block is text");
  const std::string trailing = ".k { } /* zapped 2026-12-22 */\n";
  Check(RemoveZap(trailing + rule, "p#a", std::nullopt).text == trailing, "a marker after something on its line is the person's");
  const std::string apart = "/* zapped 2026-12-22 */\n\n";
  Check(RemoveZap(apart + rule, "p#a", std::nullopt).text == apart, "a marker with a line between is not the rule's");

  // A comment that is not the marker stays.
  const std::string noted = "/* zapped by me */\np#a { display: none !important; }\n";
  Check(RemoveZap(noted, "p#a", std::nullopt).text == "/* zapped by me */\n", "a person's comment stays");
  const std::string crlf = ".k { }\r\n/* zapped 2026-12-22 */\r\np#a { display: none !important; }\r\n.z { }\r\n";
  Check(RemoveZap(crlf, "p#a", std::nullopt).text == ".k { }\r\n.z { }\r\n", "CRLF");
  Check(RemoveZap("\xef\xbb\xbf" + kRule, "div#ad", std::nullopt).text == "\xef\xbb\xbf", "the byte order mark stays");
}

// What zap.css holds is what the browser reads: no selector of ours makes a stylesheet fetch anything.
void Loads() {
  const std::string css = AddZap(std::nullopt, "p[aria-label=\"url(https://x.example/a) import\"]", "2026-12-22").text;
  Check(!css.empty() && CheckBoostCss(css).loads.empty(), "a url() in a value is text");
}

}  // namespace

int main() {
  Grammar();
  Add();
  List();
  Remove();
  Loads();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
