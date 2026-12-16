// Copyright 2026 Crescent Authors. MIT License.
// Boosts (crescent/boost_policy.h, crescent/boost_store.h), checked without a browser: what a stored Boost may hold, how a record is put right on reading and refused on
// writing, the list operations, the search, the stylesheet each look makes, the text of the scripts the browser injects, and a round trip through a preference.
// Prints "BOOST_PASS <n>" and exits 0 when every check holds.
#include <iostream>
#include <string>
#include <vector>

#include "base/values.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"

namespace {

int g_checks = 0, g_failures = 0;
#define EXPECT(x)                                                  \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(x)) {                                                    \
      ++g_failures;                                                \
      std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; \
    }                                                              \
  } while (0)

using namespace crescent::boost;

std::string Id(int n) {
  std::string tail = std::to_string(n);
  tail.insert(0, 12 - tail.size(), '0');
  return "00000000-0000-4000-8000-" + tail;
}
Boost Make(int n, const std::string& host = "example.com") { return NewBoost(Id(n), host, 1700000000000 + n); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void Limits() {
  EXPECT(kMaxBoosts == 200);
  EXPECT(kMaxCodeBytes == 65536);
  EXPECT(kMaxZapped == 500);
  EXPECT(kMaxSelectorChars == 512);
  EXPECT(kMaxNameChars == 60);
  EXPECT(std::string(kBoostsPref) == "crescent.boosts");
  EXPECT(std::string(kDefaultName) == "My Boost");
  EXPECT(kDefaultScalePercent == 100);
}

void Hosts() {
  for (const char* ok : {"example.com", "docs.google.com", "localhost", "a-b.example.co.uk", "xn--bcher-kva.example", "127.0.0.1", "a", "1.2"})
    EXPECT(IsValidHost(ok));
  for (const char* bad : {"", ".", "example.", ".example.com", "exa mple.com", "Example.com", "example.com:8080", "example.com/path", "-a.com", "a-.com", "a..com", "[::1]", "exa_mple.com",
                           "https://example.com", "ex\xc3\xa4mple.com", "a@b.com"})
    EXPECT(!IsValidHost(bad));
  EXPECT(IsValidHost(std::string(63, 'a') + ".com"));
  EXPECT(!IsValidHost(std::string(64, 'a') + ".com"));
  std::string long_host;
  while (long_host.size() < 254) long_host += "abcdefghi.";
  EXPECT(!IsValidHost(long_host + "com"));  // over 253
  EXPECT(IsValidHost(std::string(253, 'a').substr(0, 63) + "." + std::string(63, 'b') + "." + std::string(63, 'c') + "." + std::string(60, 'd')));
}

void Ids() {
  EXPECT(IsValidId(Id(1)));
  EXPECT(IsValidId("0123456789abcdef-0123-4567-89ab-0123456789ab") == false);  // too long a first group
  EXPECT(IsValidId("01234567-89ab-cdef-0123-456789abcdef"));
  EXPECT(!IsValidId("01234567-89AB-cdef-0123-456789abcdef"));  // lowercase only as stored
  EXPECT(!IsValidId("01234567-89ab-cdef-0123-456789abcde"));
  EXPECT(!IsValidId("01234567x89ab-cdef-0123-456789abcdef"));
  EXPECT(!IsValidId(""));
  EXPECT(!IsValidId("g1234567-89ab-cdef-0123-456789abcdef"));
}

void Utf8AndNames() {
  EXPECT(IsValidUtf8(""));
  EXPECT(IsValidUtf8("plain"));
  EXPECT(IsValidUtf8("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x8c\x99"));
  EXPECT(!IsValidUtf8("\xc3"));
  EXPECT(!IsValidUtf8("\xc3\x28"));
  EXPECT(!IsValidUtf8("\xc0\xaf"));          // overlong
  EXPECT(!IsValidUtf8("\xed\xa0\x80"));      // a surrogate
  EXPECT(!IsValidUtf8("\xf4\x90\x80\x80"));  // above U+10FFFF
  EXPECT(!IsValidUtf8("\xe2\x82"));
  EXPECT(!IsValidUtf8("\xff"));
  EXPECT(CountChars("caf\xc3\xa9") == 4);
  EXPECT(CountChars("\xf0\x9f\x8c\x99\xf0\x9f\x8c\x99") == 2);
  EXPECT(TruncateChars("abcdef", 3) == "abc");
  EXPECT(TruncateChars("ab\xc3\xa9" "def", 3) == "ab\xc3\xa9");
  EXPECT(TruncateChars("ab", 5) == "ab");

  EXPECT(NameFrom("") == "My Boost");
  EXPECT(NameFrom("   \t\n ") == "My Boost");
  EXPECT(NameFrom("  News  ") == "News");
  EXPECT(NameFrom("Dark\n\n  reader") == "Dark reader");
  EXPECT(NameFrom("\xff\xfe") == "My Boost");
  const std::string long_name(100, 'x');
  EXPECT(NameFrom(long_name) == std::string(60, 'x'));
  EXPECT(CountChars(NameFrom(std::string(70, 'x') + " y")) == 60);
  std::string accents;
  for (int i = 0; i < 80; ++i) accents += "\xc3\xa9";
  EXPECT(CountChars(NameFrom(accents)) == 60);
  EXPECT(NameFrom(std::string(59, 'a') + " " + "bbb") == std::string(59, 'a'));  // the cut ends in a blank, which goes
}

void Selectors() {
  for (const char* ok : {"#main", ".card", "div.card.big", "body > div:nth-of-type(2) > p", "#a\\:b", "a[href]", "ul li:nth-of-type(3)"})
    EXPECT(IsUsableSelector(ok));
  for (const char* bad : {"", "   ", "a{b}", "a}", "{", "a/*x*/", "a */", "@import url(x)", "a;b", "a<b", "a\nb", "a\tb"})
    EXPECT(!IsUsableSelector(bad));
  EXPECT(IsUsableSelector(std::string(512, 'a')));
  EXPECT(!IsUsableSelector(std::string(513, 'a')));
  EXPECT(!IsUsableSelector("\xff"));
}

void Validity() {
  Boost b = Make(1);
  EXPECT(IsValid(b));
  EXPECT(b.color_mode == ColorMode::kOff && b.font.empty() && b.font_scale_percent == 100 && b.text_case == TextCase::kNone && b.enabled);
  EXPECT(ChangesNothing(b));
  Boost c = b;
  c.id = "nope";
  EXPECT(!IsValid(c));
  c = b; c.host = "Example.com"; EXPECT(!IsValid(c));
  c = b; c.name = ""; EXPECT(!IsValid(c));
  c = b; c.name = std::string(61, 'a'); EXPECT(!IsValid(c));
  c = b; c.name = std::string(60, 'a'); EXPECT(IsValid(c));
  c = b; c.name = " padded "; EXPECT(!IsValid(c));
  c = b; c.name = "two  spaces"; EXPECT(!IsValid(c));
  c = b; c.hue = 361; EXPECT(!IsValid(c));
  c = b; c.hue = -1; EXPECT(!IsValid(c));
  c = b; c.hue = 360; EXPECT(IsValid(c));
  c = b; c.hue = 0; EXPECT(IsValid(c));
  c = b; c.saturation = 1.01; EXPECT(!IsValid(c));
  c = b; c.saturation = 0; EXPECT(IsValid(c));
  c = b; c.hue = std::nan(""); EXPECT(!IsValid(c));
  c = b; c.font = "Comic Sans MS"; EXPECT(IsValid(c));
  c = b; c.font = "Papyrus"; EXPECT(!IsValid(c));
  c = b; c.font_scale_percent = 125; EXPECT(IsValid(c));
  c = b; c.font_scale_percent = 80; EXPECT(!IsValid(c));
  c = b; c.created_ms = -1; EXPECT(!IsValid(c));
  c = b; c.css = std::string(65536, 'a'); EXPECT(IsValid(c));
  c = b; c.css = std::string(65537, 'a'); EXPECT(!IsValid(c));
  c = b; c.js = std::string(65536, 'a'); EXPECT(IsValid(c));
  c = b; c.js = std::string(65537, 'a'); EXPECT(!IsValid(c));
  c = b; c.css = "\xff"; EXPECT(!IsValid(c));
  c = b; for (size_t i = 0; i < 500; ++i) c.zapped.push_back("#e" + std::to_string(i)); EXPECT(IsValid(c));
  c.zapped.push_back("#extra"); EXPECT(!IsValid(c));
  c = b; c.zapped = {"a{x}"}; EXPECT(!IsValid(c));
  EXPECT(!(b == c));
  EXPECT(b == Make(1));
}

void SanitizeRules() {
  Boost b = Make(2);
  b.id = "ABCDEF01-0000-4000-8000-000000000002";
  EXPECT(Sanitize(&b) && b.id == "abcdef01-0000-4000-8000-000000000002");
  b = Make(3); b.id = "bad"; EXPECT(!Sanitize(&b));
  b = Make(3); b.host = "Bad Host"; EXPECT(!Sanitize(&b));
  b = Make(3);
  b.name = "  hello   world  "; b.hue = 999; b.saturation = -3; b.font = "Papyrus"; b.font_scale_percent = 7; b.created_ms = -5;
  b.zapped = {"#a", "#a", "bad{", "#b"}; b.css = std::string(70000, 'x'); b.js = "ok";
  EXPECT(Sanitize(&b));
  EXPECT(b.name == "hello world" && b.hue == 360 && b.saturation == 0 && b.font.empty() && b.font_scale_percent == 100 && b.created_ms == 0);
  EXPECT((b.zapped == std::vector<std::string>{"#a", "#b"}));
  EXPECT(b.css.empty() && b.js == "ok");
  EXPECT(IsValid(b));
  b = Make(3); b.hue = std::nan(""); b.saturation = std::nan(""); EXPECT(Sanitize(&b) && b.hue == kDefaultHue && b.saturation == kDefaultSaturation);
  b = Make(3); b.name = ""; EXPECT(Sanitize(&b) && b.name == "My Boost");
  b = Make(3);
  for (int i = 0; i < 600; ++i) b.zapped.push_back("#z" + std::to_string(i));
  EXPECT(Sanitize(&b) && b.zapped.size() == 500 && b.zapped.back() == "#z499");
}

void ListOperations() {
  std::vector<Boost> list;
  EXPECT(AddBoost(&list, Make(1)) == AddResult::kAdded);
  EXPECT(AddBoost(&list, Make(1)) == AddResult::kDuplicate);
  Boost invalid = Make(2); invalid.host = "";
  EXPECT(AddBoost(&list, invalid) == AddResult::kInvalid);
  EXPECT(list.size() == 1);
  for (int i = 2; i <= 200; ++i) EXPECT(AddBoost(&list, Make(i)) == AddResult::kAdded);
  EXPECT(list.size() == 200);
  EXPECT(AddBoost(&list, Make(201)) == AddResult::kFull);
  EXPECT(FindBoost(list, Id(7)) && FindBoost(list, Id(7))->id == Id(7));
  EXPECT(!FindBoost(list, Id(999)));
  EXPECT(RemoveBoost(&list, Id(7)) && list.size() == 199 && !FindBoost(list, Id(7)));
  EXPECT(!RemoveBoost(&list, Id(7)));
  EXPECT(AddBoost(&list, Make(201)) == AddResult::kAdded);

  // Which Boosts a page gets: on, the exact host, oldest first.
  std::vector<Boost> some;
  Boost a = Make(1, "docs.example.com"); a.created_ms = 300;
  Boost b = Make(2, "docs.example.com"); b.created_ms = 100;
  Boost off = Make(3, "docs.example.com"); off.enabled = false;
  Boost other = Make(4, "example.com");
  Boost sub = Make(5, "a.docs.example.com");
  for (const Boost& x : {a, b, off, other, sub}) EXPECT(AddBoost(&some, x) == AddResult::kAdded);
  const auto active = ActiveFor(some, "docs.example.com");
  EXPECT(active.size() == 2 && active[0]->id == Id(2) && active[1]->id == Id(1));
  EXPECT(ActiveFor(some, "example.com").size() == 1);
  EXPECT(ActiveFor(some, "www.example.com").empty());
  EXPECT(ActiveFor(some, "other.org").empty());
  EXPECT(ActiveFor(some, "").empty());
  EXPECT(ActiveFor(some, "DOCS.example.com").empty());  // hosts come lowercase from a URL
}

void Search() {
  Boost b = Make(1, "docs.example.com");
  b.name = "Reading Mode";
  EXPECT(MatchesSearch(b, ""));
  EXPECT(MatchesSearch(b, "   "));
  EXPECT(MatchesSearch(b, "read"));
  EXPECT(MatchesSearch(b, "READ"));
  EXPECT(MatchesSearch(b, "docs"));
  EXPECT(MatchesSearch(b, "example.com"));
  EXPECT(MatchesSearch(b, "mode docs"));
  EXPECT(!MatchesSearch(b, "mode news"));
  EXPECT(!MatchesSearch(b, "zzz"));
  EXPECT(!MatchesSearch(b, "readingdocs"));  // the name and the host are not run together
}

void Zapping() {
  Boost b = Make(1);
  EXPECT(AddZapped(&b, "#ad"));
  EXPECT(!AddZapped(&b, "#ad"));
  EXPECT(!AddZapped(&b, "a{b}"));
  EXPECT(AddZapped(&b, ".banner"));
  EXPECT(b.zapped.size() == 2);
  EXPECT(UndoZapped(&b) && b.zapped.size() == 1 && b.zapped[0] == "#ad");
  EXPECT(UndoZapped(&b) && !UndoZapped(&b));
  for (int i = 0; i < 500; ++i) EXPECT(AddZapped(&b, "#n" + std::to_string(i)));
  EXPECT(!AddZapped(&b, "#one-too-many"));
}

void Cycles() {
  int p = 100;
  std::vector<int> seen;
  for (int i = 0; i < 5; ++i) { p = NextScale(p); seen.push_back(p); }
  EXPECT((seen == std::vector<int>{110, 125, 150, 90, 100}));
  EXPECT(NextScale(7) == 100);
  for (int step : ScaleSteps()) EXPECT(IsKnownScale(step));
  EXPECT(!IsKnownScale(80));
  EXPECT(NextCase(TextCase::kNone) == TextCase::kUpper && NextCase(TextCase::kUpper) == TextCase::kLower && NextCase(TextCase::kLower) == TextCase::kNone);
  ColorMode mode;
  for (ColorMode m : {ColorMode::kOff, ColorMode::kTint, ColorMode::kInvert}) EXPECT(ParseMode(ModeName(m), &mode) && mode == m);
  EXPECT(!ParseMode("sepia", &mode));
  TextCase value;
  for (TextCase t : {TextCase::kNone, TextCase::kUpper, TextCase::kLower}) EXPECT(ParseCase(CaseName(t), &value) && value == t);
  EXPECT(!ParseCase("title", &value));
}

void FontList() {
  const auto& fonts = Fonts();
  EXPECT(fonts.size() >= 15 && fonts.size() <= 20);
  for (const Font& font : fonts) {
    EXPECT(FindFont(font.key) == &font);
    const std::string stack = font.stack;
    // each ends in a generic family, so a computer without the others still gets a font
    EXPECT(stack.rfind("serif") != std::string::npos || stack.rfind("sans-serif") != std::string::npos || stack.rfind("monospace") != std::string::npos ||
           stack.rfind("cursive") != std::string::npos);
    EXPECT(!Has(stack, "{") && !Has(stack, "}") && !Has(stack, ";") && !Has(stack, "\n"));
  }
  EXPECT(FindFont("System UI") && FindFont("Serif") && FindFont("Monospace"));
  EXPECT(!FindFont("Papyrus") && !FindFont(""));
}

void Stylesheets() {
  Boost b = Make(1);
  EXPECT(BuildStylesheet(b).empty());
  b.color_mode = ColorMode::kTint;
  b.hue = 120; b.saturation = 1;
  std::string css = BuildStylesheet(b);
  EXPECT(Has(css, "html::after") && Has(css, "html::before") && Has(css, "mix-blend-mode:multiply") && Has(css, "pointer-events:none"));
  EXPECT(Has(css, "hsl(120 100% 60%)"));  // the multiplying layer: lightness 100 - 40
  EXPECT(Has(css, "hsl(120 100% 50% / 22%)"));
  b.saturation = 0;
  EXPECT(BuildStylesheet(b).empty());  // no saturation, no colour
  b.saturation = 0.5; b.hue = 360;
  EXPECT(Has(BuildStylesheet(b), "hsl(0 50% 80%)"));
  b.color_mode = ColorMode::kInvert;
  css = BuildStylesheet(b);
  EXPECT(Has(css, "invert(1) hue-rotate(180deg)") && Has(css, "img,picture,video,canvas") && !Has(css, "html::after"));
  b.color_mode = ColorMode::kOff;
  EXPECT(BuildStylesheet(b).empty());
  b.font = "Georgia";
  css = BuildStylesheet(b);
  EXPECT(Has(css, "font-family:Georgia") && Has(css, "!important") && Has(css, ":where(:not(code,pre") && Has(css, "[class*=\"icon\" i]"));
  b.font = "Papyrus";
  EXPECT(BuildStylesheet(b).empty());
  b.font.clear();
  b.font_scale_percent = 125;
  EXPECT(BuildStylesheet(b) == "html{zoom:125% !important}\n");
  b.font_scale_percent = 80;  // not a size the editor makes
  EXPECT(BuildStylesheet(b).empty());
  b.font_scale_percent = 100;
  b.text_case = TextCase::kUpper;
  EXPECT(BuildStylesheet(b) == "body,body *{text-transform:uppercase !important}\n");
  b.text_case = TextCase::kLower;
  EXPECT(BuildStylesheet(b) == "body,body *{text-transform:lowercase !important}\n");
  b.text_case = TextCase::kNone;
  b.zapped = {"#ad", ".a > b:nth-of-type(2)", "bad{x}"};
  EXPECT(BuildStylesheet(b) == "#ad{display:none !important}\n.a > b:nth-of-type(2){display:none !important}\n");  // one rule each; an unusable one is not written
  b.css = "a{color:red}";
  EXPECT(BuildStylesheet(b).substr(BuildStylesheet(b).size() - 13) == "a{color:red}\n");  // the person's CSS comes last
  b.css.clear(); b.zapped.clear();
  EXPECT(BuildStylesheet(b).empty());

  // The order: colour, font, size, case, zapped, own CSS.
  Boost all = Make(2);
  all.color_mode = ColorMode::kInvert; all.font = "Serif"; all.font_scale_percent = 150; all.text_case = TextCase::kLower; all.zapped = {"#x"}; all.css = "p{margin:0}";
  css = BuildStylesheet(all);
  EXPECT(css.find("invert(1)") < css.find("font-family") && css.find("font-family") < css.find("zoom") && css.find("zoom") < css.find("text-transform") &&
         css.find("text-transform") < css.find("#x{") && css.find("#x{") < css.find("p{margin:0}"));
  EXPECT(BuildStylesheetFor({}).empty());
  Boost second = Make(3); second.css = "b{x:y}";
  EXPECT(BuildStylesheetFor({&all, &second}) == BuildStylesheet(all) + "b{x:y}\n");

  Boost reset = all;
  ResetLook(&reset);
  EXPECT(ChangesNothing(reset) && reset.id == all.id && reset.name == all.name && reset.host == all.host && reset.enabled == all.enabled && reset.created_ms == all.created_ms);
  EXPECT(IsValid(reset));
}

void Scripts() {
  EXPECT(JsLiteral("plain") == "\"plain\"");
  EXPECT(JsLiteral("a\"b\\c") == "\"a\\\"b\\\\c\"");
  EXPECT(JsLiteral("l1\nl2\r\t") == "\"l1\\nl2\\r\\t\"");
  EXPECT(JsLiteral("</script>") == "\"\\u003c/script\\u003e\"");
  EXPECT(JsLiteral("a&b") == "\"a\\u0026b\"");
  EXPECT(JsLiteral("\x01") == "\"\\u0001\"");
  EXPECT(JsLiteral("\xe2\x80\xa8" "x\xe2\x80\xa9") == "\"\\u2028x\\u2029\"");
  EXPECT(JsLiteral("caf\xc3\xa9") == "\"caf\xc3\xa9\"");
  EXPECT(JsLiteral("\xe2\x82\xac") == "\"\xe2\x82\xac\"");  // another character that starts with 0xE2 is kept
  const std::string apply = ApplyScript("example.com", "a{b:c}\n\"q\"");
  EXPECT(Has(apply, "location.hostname!==host") && Has(apply, "adoptedStyleSheets") && Has(apply, "replaceSync") && Has(apply, "\"example.com\""));
  EXPECT(Has(apply, "\\\"q\\\"") && !Has(apply, "\n\"q\""));
  EXPECT(Has(apply, "crescent-boost-style"));  // the fallback where constructed sheets do not exist
  EXPECT(Has(apply, "__crescentZap"));          // the picker's own preview rules go when the sheet has them
  const std::string remove = RemoveScript("example.com");
  EXPECT(Has(remove, "location.hostname!==host") && Has(remove, "adoptedStyleSheets.filter") && Has(remove, "\"example.com\""));
  const std::string user = UserScript("example.com", "document.title='x';");
  EXPECT(Has(user, "location.hostname!==\"example.com\"") && Has(user, "document.title='x';") && Has(user, "catch(error)"));
  // The host check is outside the person's code, which cannot come before it.
  EXPECT(user.find("location.hostname") < user.find("document.title"));
  const std::string zap = ZapStartScript("example.com");
  EXPECT(Has(zap, "location.hostname!==host") && Has(zap, "'Escape'") && Has(zap, "nth-of-type") && Has(zap, "LIMIT=512") && Has(zap, "(\"example.com\")"));
  EXPECT(Has(ZapPollScript("example.com"), "queue.splice(0,64)") && Has(ZapStopScript("example.com"), "z.stop(true)"));
  // Poll and stop do nothing on another host, like every other script; the picker takes only events the person made, and its queue is bounded.
  EXPECT(Has(ZapPollScript("example.com"), "location.hostname!==host") && Has(ZapStopScript("example.com"), "location.hostname!==host"));
  EXPECT(Has(ZapPollScript("example.com"), "(\"example.com\")") && Has(ZapStopScript("example.com"), "(\"example.com\")"));
  // The picker's preview rules go with a stop that asks for it, the page leaving and a new session; the remove script clears them too.
  EXPECT(Has(zap, "function stop(clear)") && Has(zap, "pagehide:function(){stop(true);}") && Has(zap, "g.__crescentZap.stop(true)") && Has(zap, "z.sheet=null"));
  EXPECT(Has(remove, "z.sheet.replaceSync('')"));
  EXPECT(Has(zap, "e.isTrusted!==true") && Has(zap, "QUEUE=64") && Has(zap, "z.queue.length<QUEUE"));
  EXPECT(kMaxPickQueue == 64);
}

// The preference: written and read back, and the rules on the way in and out.
void Store() {
  TestingPrefServiceSimple prefs;
  crescent::boost::RegisterBoostPrefs(prefs.registry());
  EXPECT(ReadBoosts(&prefs).empty());
  EXPECT(ReadBoosts(nullptr).empty());

  Boost a = Make(1, "docs.example.com");
  a.name = "Docs \xe2\x80\x93 dark";
  a.color_mode = ColorMode::kTint; a.hue = 213.5; a.saturation = 0.25;
  a.font = "Menlo"; a.font_scale_percent = 110; a.text_case = TextCase::kLower;
  a.zapped = {"#ad", ".x > y:nth-of-type(2)"}; a.css = "a{b:c}\n"; a.js = "console.log('x');"; a.enabled = false;
  a.created_ms = 1796860800123;
  Boost b = Make(2, "example.org");
  EXPECT(WriteBoosts(&prefs, {a, b}));
  const std::vector<Boost> read = ReadBoosts(&prefs);
  EXPECT(read.size() == 2 && read[0] == a && read[1] == b);
  EXPECT(read[0].created_ms == 1796860800123);

  // The record's shape.
  const base::DictValue record = ToValue(a);
  EXPECT(*record.FindString("id") == Id(1) && *record.FindString("host") == "docs.example.com" && *record.FindString("font") == "Menlo" && *record.FindString("text_case") == "lower");
  EXPECT(*record.FindBool("enabled") == false && *record.FindInt("font_scale_percent") == 110 && *record.FindDouble("created_ms") == 1796860800123.0);
  EXPECT(*record.FindDict("color")->FindString("mode") == "tint" && *record.FindDict("color")->FindDouble("hue") == 213.5 && *record.FindDict("color")->FindDouble("saturation") == 0.25);
  EXPECT(record.FindList("zapped")->size() == 2 && *record.FindString("css") == "a{b:c}\n" && *record.FindString("js") == "console.log('x');");
  EXPECT(record.size() == 12);

  // Writing refuses a list that breaks a rule, and leaves what was there.
  Boost bad = Make(3); bad.host = "NOT A HOST";
  EXPECT(!WriteBoosts(&prefs, {a, bad}));
  EXPECT(ReadBoosts(&prefs).size() == 2);
  EXPECT(!WriteBoosts(&prefs, {a, a}));  // an id twice
  std::vector<Boost> many;
  for (int i = 1; i <= 201; ++i) many.push_back(Make(i));
  EXPECT(!WriteBoosts(&prefs, many));
  many.pop_back();
  EXPECT(WriteBoosts(&prefs, many) && ReadBoosts(&prefs).size() == 200);
  EXPECT(!WriteBoosts(nullptr, many));
  EXPECT(WriteBoosts(&prefs, {}) && ReadBoosts(&prefs).empty());

  // Reading puts right, and leaves out what cannot be put right.
  base::ListValue stored;
  stored.Append(5);  // not a record
  stored.Append(base::DictValue());  // no id
  base::DictValue no_host; no_host.Set("id", Id(10)); stored.Append(std::move(no_host));
  base::DictValue bad_host; bad_host.Set("id", Id(11)); bad_host.Set("host", "Bad Host"); stored.Append(std::move(bad_host));
  base::DictValue rough;
  rough.Set("id", "00000000-0000-4000-8000-00000000000A");  // upper-case digits are read as lower
  rough.Set("host", "example.com");
  rough.Set("name", "   ");
  rough.Set("created_ms", -4.0);
  base::DictValue color; color.Set("mode", "sepia"); color.Set("hue", 700.0); color.Set("saturation", 9.0);
  rough.Set("color", std::move(color));
  rough.Set("font", "Papyrus");
  rough.Set("font_scale_percent", 33);
  rough.Set("text_case", "title");
  base::ListValue zapped; zapped.Append("#ok"); zapped.Append(7); zapped.Append("a{"); zapped.Append("#ok");
  rough.Set("zapped", std::move(zapped));
  rough.Set("css", std::string(70000, 'c'));
  stored.Append(std::move(rough));
  base::DictValue dup; dup.Set("id", "0000000a-0000-4000-8000-000000000000"); dup.Set("host", "a.example");
  stored.Append(dup.Clone());
  stored.Append(std::move(dup));  // the same id again: the first is kept
  prefs.SetList(kBoostsPref, std::move(stored));
  const std::vector<Boost> fixed = ReadBoosts(&prefs);
  EXPECT(fixed.size() == 2);
  if (fixed.size() == 2) {
    const Boost& r = fixed[0];
    EXPECT(r.id == "00000000-0000-4000-8000-00000000000a" && r.name == "My Boost" && r.created_ms == 0 && r.color_mode == ColorMode::kOff && r.hue == 360 && r.saturation == 1);
    EXPECT(r.font.empty() && r.font_scale_percent == 100 && r.text_case == TextCase::kNone && r.zapped == std::vector<std::string>{"#ok"} && r.css.empty() && !r.enabled);  // no flag: off
    EXPECT(IsValid(r));
    EXPECT(fixed[1].host == "a.example" && IsValid(fixed[1]));
  }

  // A record is on only when it says true: nothing else turns on a saved script.
  {
    base::ListValue flags;
    for (int i = 0; i < 4; ++i) {
      base::DictValue r = ToValue(Make(20 + i));
      r.Set("js", "x();");
      if (i == 0) r.Remove("enabled");
      if (i == 1) r.Set("enabled", "yes");
      if (i == 2) r.Set("enabled", 1);
      flags.Append(std::move(r));
    }
    base::DictValue on = ToValue(Make(24));
    on.Set("enabled", true);
    flags.Append(std::move(on));
    prefs.SetList(kBoostsPref, std::move(flags));
    const std::vector<Boost> got = ReadBoosts(&prefs);
    EXPECT(got.size() == 5 && !got[0].enabled && !got[1].enabled && !got[2].enabled && got[3].enabled && got[4].enabled);  // only an explicit true is on
    EXPECT(NewBoost(Id(1), "example.com", 0).enabled);  // a new one is on
  }

  // All together, the code and zapped elements stay inside one MiB: a write over it is refused, a read keeps the record and loses what is over.
  {
    EXPECT(kMaxTotalPayloadBytes == 1024 * 1024);
    std::vector<Boost> fat;
    for (int i = 1; i <= 16; ++i) {
      Boost big = Make(i);
      big.css = std::string(32 * 1024, 'c');
      big.js = std::string(32 * 1024, 'j');
      fat.push_back(big);
    }
    EXPECT(TotalPayloadBytes(fat) == kMaxTotalPayloadBytes && FitsBudget(fat));
    EXPECT(WriteBoosts(&prefs, fat));
    Boost one_more = Make(17);
    one_more.zapped = {"#a"};
    fat.push_back(one_more);
    EXPECT(PayloadBytes(one_more) == 2 && !FitsBudget(fat));
    EXPECT(!WriteBoosts(&prefs, fat) && ReadBoosts(&prefs).size() == 16);  // refused, and what was there is kept
    fat.pop_back();
    fat[3].zapped = {"#x"};
    EXPECT(!FitsBudget(fat));
    base::ListValue over;
    for (const Boost& kept : fat) over.Append(ToValue(kept));  // as an older build or a hand edit could have left it
    over.Append(ToValue(one_more));
    prefs.SetList(kBoostsPref, std::move(over));
    const std::vector<Boost> trimmed = ReadBoosts(&prefs);
    EXPECT(trimmed.size() == 17 && FitsBudget(trimmed));
    EXPECT(trimmed[3].zapped == std::vector<std::string>{"#x"});  // earlier records keep theirs
    EXPECT(trimmed[15].css.empty() && trimmed[15].js.empty() && trimmed[15].id == Id(16));  // the one that went over lost its code
    EXPECT(trimmed[16].id == Id(17) && trimmed[16].zapped == std::vector<std::string>{"#a"});  // the next one fits in what the cleared one gave back
    EXPECT(WriteBoosts(&prefs, {}));
  }

  // Many records: only the first kMaxBoosts are read.
  base::ListValue lots;
  for (int i = 1; i <= 230; ++i) lots.Append(ToValue(Make(i)));
  prefs.SetList(kBoostsPref, std::move(lots));
  EXPECT(ReadBoosts(&prefs).size() == 200);
}

}  // namespace

int main() {
  Limits();
  Hosts();
  Ids();
  Utf8AndNames();
  Selectors();
  Validity();
  SanitizeRules();
  ListOperations();
  Search();
  Zapping();
  Cycles();
  FontList();
  Stylesheets();
  Scripts();
  Store();
  if (g_failures) {
    std::cerr << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }
  std::cout << "BOOST_PASS " << g_checks << "\n";
  return 0;
}
