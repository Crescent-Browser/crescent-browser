// Copyright 2026 Crescent Authors. MIT License.
// Tests for the verbs that act on a page (native/core/control/page_act.h): the keys, the arguments, and the steps of the reader that asks the page, against a port
// that answers from a script. What the functions in the page decide is run by act_functions_test.cjs. There is no browser here.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/control/page_act.h"
#include "native/core/control/page_reader.h"
#include "native/core/control/page_rules.h"
#include "native/core/control/page_session.h"
#include "native/core/control/protocol.h"
#include "native/core/control/script_opening.h"
#include "native/core/sync/json.h"

using namespace crescent::control;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Json J(const std::string& text) { return crescent::sync::ParseJson(text); }
std::string Str(const Json& value, const char* key) {
  const Json* field = value.is_object() ? value.Get(key) : nullptr;
  return field && field->is_string() ? field->as_string() : std::string();
}
int64_t Int(const Json& value, const char* key) {
  const Json* field = value.is_object() ? value.Get(key) : nullptr;
  return field && field->is_int() ? field->as_int() : int64_t{-999};
}
bool Flag(const Json& value, const char* key) {
  const Json* field = value.is_object() ? value.Get(key) : nullptr;
  return field && field->is_bool() && field->as_bool();
}

// ---- The keys and the arguments ----

void Keys() {
  g_section = "keys";
  const auto code = [](const char* word) {
    const ParsedKey parsed = ParseKey(word);
    return parsed.error ? parsed.error->code : std::string("ok");
  };
  for (const char* word : {"Enter", "enter", "Tab", "Escape", "Esc", "Backspace", "Delete", "Space", "Home", "End", "PageUp", "PageDown", "ArrowUp", "ArrowDown", "ArrowLeft",
                           "ArrowRight", "a", "Z", "7", "?", "+", " ", "é", "Shift+Tab", "shift+a", "Shift+Enter", "Shift++"}) {
    CheckEq(code(word), "ok", std::string("a key: ") + word);
  }
  for (const char* word : {"Control+a", "Ctrl+l", "Meta+w", "Command+q", "Cmd+t", "Alt+Left", "Option+x", "Shift+Meta+n", "F1", "F5", "f12"}) {
    CheckEq(code(word), "unsupported", std::string("a shortcut: ") + word);
  }
  for (const char* word : {"", "ab", "Return2", "Hyper+a", "\n", "\t", "\x1b", "Shift+", "F13x"}) CheckEq(code(word), "bad_args", std::string("no key: ") + word);
  const KeyStroke enter = *ParseKey("Enter").stroke;
  Check(enter.key == "Enter" && enter.code == "Enter" && enter.text == "\r" && enter.windows_virtual_key == 13 && !enter.shift, "Enter");
  const KeyStroke a = *ParseKey("Shift+a").stroke;
  Check(a.key == "A" && a.text == "A" && a.code == "KeyA" && a.windows_virtual_key == 'A' && a.shift, "Shift+a writes A");
  Check(ParseKey("Tab").stroke->text.empty() && ParseKey("Tab").stroke->windows_virtual_key == 9, "Tab writes nothing");
  Check(CharStroke("\n")->key == "Enter" && !CharStroke("\t") && !CharStroke("ab") && !CharStroke("\xff") && !CharStroke("\xed\xa0\x80") && !CharStroke("\xc0\xaf"), "characters");

  std::vector<std::string> characters;
  Check(SplitCharacters("hé\n😀", &characters) && characters.size() == 4 && characters[1] == "é" && characters[3] == "😀", "split by character");
  Check(!SplitCharacters("a\tb", &characters) && !SplitCharacters("a\x7f", &characters) && !SplitCharacters("\xf0\x9f", &characters), "no control character, no broken text");
  for (const char* number : {"0", "-1", "+2", "1.5", ".5", "5.", "1e3", "1E-3"}) Check(IsNumberText(number), std::string("a number: ") + number);
  for (const char* number : {"", "a", "1a", "--1", "1e", ".", "1,5", " 1", "0x1", "inf", "nan"}) Check(!IsNumberText(number), std::string("not a number: ") + number);
}

void Arguments() {
  g_section = "arguments";
  const auto code = [](const std::string& verb, const std::string& args) {
    Request request;
    request.verb = verb;
    request.args = J(args);
    const std::optional<Error> error = CheckActArgs(request);
    return error ? error->code : std::string();
  };
  CheckEq(code("click", R"({"selector":"#a"})"), "", "a selector");
  CheckEq(code("click", R"({"selector":"@e3"})"), "", "a ref");
  CheckEq(code("click", R"({"selector":""})"), "bad_args", "no selector");
  CheckEq(code("click", R"({"selector":"input[value^=a]"})"), "bad_selector", "a selector that asks about a value");
  CheckEq(code("fill", R"({"selector":"#a:placeholder-shown","text":""})"), "bad_selector", "one that asks whether it is empty");
  CheckEq(code("fill", R"({"selector":"#a","text":")" + std::string(kMaxFillText, 'a') + R"("})"), "", "the most fill writes");
  CheckEq(code("fill", R"({"selector":"#a","text":")" + std::string(kMaxFillText + 1, 'a') + R"("})"), "bad_args", "more than it writes");
  CheckEq(code("type", R"({"selector":"#a","text":")" + std::string(kMaxTypeText + 1, 'a') + R"("})"), "bad_args", "more than type types");
  CheckEq(code("type", R"({"selector":"#a","text":"a\tb"})"), "malformed_value", "a tab is not typed");
  CheckEq(code("press", R"({"key":"Meta+w"})"), "unsupported", "a shortcut");
  CheckEq(code("scroll", R"({"direction":"down"})"), "", "down");
  CheckEq(code("scroll", R"({"direction":"in"})"), "bad_args", "no such direction");
  CheckEq(code("scroll", R"({"direction":"up","px":0})"), "bad_args", "no distance");
  CheckEq(code("scroll", R"({"direction":"up","px":10001})"), "bad_args", "too far");
  CheckEq(code("find.role", R"({"query":"button","action":"click"})"), "", "find and click");
  CheckEq(code("find.text", R"({"query":"a","action":"delete"})"), "bad_args", "an action it does not do");
  CheckEq(code("find.text", R"({"query":"","action":"click"})"), "bad_args", "nothing to find");
  CheckEq(code("find.label", R"({"query":"a","action":"fill"})"), "bad_args", "fill with no text");
  CheckEq(code("find.label", R"({"query":"a","action":"click","value":"x"})"), "bad_args", "click with a text");
  CheckEq(code("find.label", R"({"query":"a","action":"type","value":"a\tb"})"), "malformed_value", "find type takes what type takes");
  CheckEq(code("snapshot", R"({})"), "", "not an act");
  Check(IsActVerb("scrollintoview") && IsActVerb("find.testid") && !IsActVerb("find") && !IsActVerb("snapshot") && !IsActVerb("eval"), "the verbs that act");
}

// ---- A port that answers from a script ----

struct Sent {
  std::string method;
  std::string function;  // the fixed function of a callFunctionOn
  Json params;
};

CdpReply Ok(const std::string& result) {
  CdpReply reply;
  reply.ok = true;
  reply.result = J(result);
  return reply;
}
CdpReply Value(const std::string& value) { return Ok(R"({"result":{"value":)" + value + "}}"); }

struct FakePort : CdpPort {
  std::vector<Sent> sent;
  std::map<std::string, std::string> values;                          // function to what it gives
  std::function<std::optional<CdpReply>(const Sent&)> answer;         // overrides, when it gives one
  std::function<bool(const Sent&)> silent;                            // messages never answered
  std::multimap<int64_t, std::function<void()>> tasks;
  std::set<uint64_t> closed;
  int64_t now = 0;
  uint64_t reads = 0;
  int begun = 0;
  ActEffects effects;
  std::function<bool()> main_focus;  // where the browser says the keyboard is; the main frame when empty
  std::vector<std::string> let_go;   // what was sent to let go of a button or a key

  bool FocusInMainFrame(uint64_t) override { return !main_focus || main_focus(); }
  void LetGo(uint64_t read, const std::string& method, Json params) override {
    let_go.push_back(Str(params, "type"));
    CdpPort::LetGo(read, method, std::move(params));
  }

  uint64_t Open(const std::string&, const std::string&) override { return ++reads; }
  void Send(uint64_t read, const std::string& method, Json params, std::function<void(CdpReply)> done) override {
    Sent each{method, "", std::move(params)};
    if (method == "Runtime.callFunctionOn") {
      const std::string source = Str(each.params, "functionDeclaration");
      for (const ReadFunction& function : ActFunctions()) {
        if (source == function.source) each.function = std::string(function.name);
      }
      if (each.function.empty() && source == ReadFunctionSource("find_one")) each.function = "css";
    }
    sent.push_back(each);
    Check(IsAllowedPageCdpMethod(method), "only allowed methods: " + method);
    if (silent && silent(each)) return;
    std::optional<CdpReply> reply = answer ? answer(each) : std::nullopt;
    if (!reply) reply = Default(each);
    tasks.emplace(now, [this, read, done = std::move(done), reply = std::move(*reply)] {
      if (!closed.contains(read)) done(reply);
    });
  }
  CdpReply Default(const Sent& each) const {
    if (each.method == "Page.createIsolatedWorld") return Ok(R"({"executionContextId":7})");
    if (each.method == "DOM.resolveNode") return Ok(R"({"object":{"objectId":"node"}})");
    if (each.method == "DOM.getNodeForLocation") return Ok(R"({"backendNodeId":5,"frameId":"MAIN"})");
    if (each.function == "css" || each.function == "find_element") return Ok(R"({"result":{"objectId":"node"}})");
    if (each.method == "Runtime.callFunctionOn") {
      const auto found = values.find(each.function);
      return Value(found != values.end() ? found->second : "{}");
    }
    return Ok("{}");
  }
  void Close(uint64_t read) override { closed.insert(read); }
  void BeginAct(uint64_t) override { ++begun; }
  ActEffects Effects(uint64_t) override { return effects; }
  void After(int64_t ms, std::function<void()> task) override { tasks.emplace(now + ms, std::move(task)); }
  int64_t NowMs() override { return now; }
  void Run(int64_t limit = 100000) {
    for (int guard = 0; guard < 100000 && !tasks.empty(); ++guard) {
      const auto first = tasks.begin();
      if (first->first > limit) return;
      now = std::max(now, first->first);
      std::function<void()> task = std::move(first->second);
      tasks.erase(first);
      task();
    }
  }

  const Sent& First(const std::string& method) const {
    static const Sent none;
    for (const Sent& each : sent) {
      if (each.method == method) return each;
    }
    return none;
  }

  // What was done to the page: the input messages and the function that chooses.
  std::string Inputs() const {
    std::string out;
    for (const Sent& each : sent) {
      std::string word;
      if (each.method == "Input.dispatchMouseEvent") {
        word = Str(each.params, "type") + "(" + std::to_string(Int(each.params, "x")) + "," + std::to_string(Int(each.params, "y")) +
               (Int(each.params, "clickCount") > 0 ? ",x" + std::to_string(Int(each.params, "clickCount")) : std::string()) + ")";
      } else if (each.method == "Input.dispatchKeyEvent") {
        word = Str(each.params, "type") + "(" + Str(each.params, "key") + ")";
      } else if (each.method == "Input.insertText") {
        word = "insert(" + Str(each.params, "text") + ")";
      } else if (each.method == "DOM.focus") {
        word = "focus";
      } else if (each.method == "DOM.scrollIntoViewIfNeeded") {
        word = "intoView";
      } else if (each.function == "select_option") {
        word = "choose(" + Str(each.params.Get("arguments")->items()[0], "value") + ")";
      } else {
        continue;
      }
      out += (out.empty() ? "" : " ") + word;
    }
    return out;
  }
};

struct FakeHost : PageHost {
  std::string site = "https://example.com";
  std::string frame = "MAIN";
  bool exists = true;
  std::optional<PageTabFacts> PageTab(const std::string&, const std::string&) override {
    if (!exists) return std::nullopt;
    PageTabFacts facts;
    facts.url = site + "/";
    facts.site = site;
    facts.frame = frame;
    facts.attachable = true;
    return facts;
  }
  bool TabAway(const std::string&, const std::string&) override { return false; }
  std::string NewSessionKey() override { return "key"; }
  void ShowTab(const std::string&) override {}
  CloseOutcome ClosePageTab(const std::string&) override { return CloseOutcome::kGone; }
};

struct Act {
  FakePort port;
  FakeHost host;
  ReadJob job;
  int times = 0;
  int64_t ended_at = 0;  // the port's time when it ended
  ReadOutcome outcome;
  std::shared_ptr<PageReader> reader;

  explicit Act(const std::string& verb, const std::string& selector = "#a") {
    job.verb = verb;
    job.profile_dir = "Default";
    job.live = "L1";
    job.session = 1;
    job.document = 1;
    job.site = "https://example.com";
    if (!selector.empty()) job.selector = *ParseSelector(selector);
    port.values["probe"] = R"({"type":"text","text":true,"multiline":false})";
    port.values["point"] = R"({"x":60,"y":20})";
    port.values["recheck"] = R"({"x":60,"y":20})";
    port.values["focus_check"] = R"({"same":true,"secret":false})";
    port.values["select_all"] = R"({"empty":false})";
    port.values["caret_end"] = R"({"end":false})";
    port.values["select_option"] = R"({"changed":true})";
    port.values["focused"] = R"({})";
    port.values["scroll_point"] = R"({"x":400,"y":300})";
    port.values["find_count"] = R"({"n":1})";
  }
  void Start() {
    reader = PageReader::Start(port, host, job, [this](ReadOutcome ended) {
      ++times;
      ended_at = port.now;
      outcome = std::move(ended);
    });
  }
  Act& Run() {
    Start();
    port.Run();
    Check(times == 1, job.verb + " ends once");
    return *this;
  }
  std::string code() const { return outcome.error ? outcome.error->code : std::string(); }
};

const std::string kClick = "intoView mouseMoved(60,20) mousePressed(60,20,x1) mouseReleased(60,20,x1)";

void ActVerbs() {
  g_section = "verbs";
  {
    Act act("click");
    act.Run();
    CheckEq(act.code(), "", "click");
    CheckEq(act.port.Inputs(), kClick, "click: scrolls, moves, presses once, releases");
    Check(act.outcome.acted && act.port.begun == 1, "and says it acted");
    Check(act.port.closed.size() == 1, "and lets go of the page");
  }
  {
    Act act("dblclick");
    act.Run();
    CheckEq(act.port.Inputs(), kClick + " mousePressed(60,20,x2) mouseReleased(60,20,x2)", "dblclick counts one, then two");
  }
  {
    Act act("hover");
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20)", "hover only moves");
  }
  {
    Act act("focus");
    act.Run();
    CheckEq(act.port.Inputs(), "focus", "focus");
  }
  {
    Act act("scrollintoview");
    act.Run();
    CheckEq(act.port.Inputs(), "intoView", "scrollintoview");
  }
  {
    Act act("fill");
    act.job.value = "hello";
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus insert(hello)", "fill selects what is there and writes over it, once");
  }
  {
    Act act("fill");
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(Backspace) keyUp(Backspace)", "fill with nothing clears");
    Act empty("fill");
    empty.port.values["select_all"] = R"({"empty":true})";
    empty.Run();
    CheckEq(empty.port.Inputs(), "intoView mouseMoved(60,20) focus", "an empty field is left alone");
  }
  {
    Act act("type");
    act.job.value = "a\n";
    act.port.values["probe"] = R"({"text":true,"multiline":true})";
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(a) insert(a) keyUp(a) rawKeyDown(Enter) insert(\n) keyUp(Enter)", "type, key by key");
    Check(Int(act.outcome.data, "typed") == 2, "and says how many");
  }
  {
    Act act("type");
    act.job.value = "ab";
    act.port.values["caret_end"] = R"({"end":true})";
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(End) keyUp(End) rawKeyDown(a) insert(a) keyUp(a) rawKeyDown(b) insert(b) keyUp(b)", "a field with no caret to set gets End");
  }
  {
    // The page moves the keyboard after the first character: nothing more is typed.
    Act act("type");
    act.job.value = "abc";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "focus_check" && act.port.Inputs().find("insert(a)") != std::string::npos) return Value(R"({"same":false,"secret":false})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "not_editable", "the keyboard left");
    Check(act.port.Inputs().find("(b)") == std::string::npos, "and no more is typed: " + act.port.Inputs());
    Check(act.outcome.error->message.find("after 1 characters") != std::string::npos && act.outcome.error->message.find("abc") == std::string::npos, "it says how far, never the text");
  }
  {
    // The field turns into a password as the second key goes down: the key's character is never put in, and the key comes up.
    Act act("type");
    act.job.value = "abc";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "focus_check" && act.port.Inputs().find("rawKeyDown(b)") != std::string::npos) return Value(R"({"same":true,"secret":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "secret_field", "the field turned into a password on the key");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(a) insert(a) keyUp(a) rawKeyDown(b) keyUp(b)", "b is not put in");
  }
  {
    // ... and as `fill` selects what is there.
    Act act("fill");
    act.job.value = "hello";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      bool selected = false;
      for (const Sent& before : act.port.sent) selected = selected || before.function == "select_all";
      if (each.function == "focus_check" && selected) return Value(R"({"same":true,"secret":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "secret_field", "the field turned into a password on selecting");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus", "nothing is written");
  }
  {
    Act act("press", "");
    act.job.key = "Enter";
    act.Run();
    CheckEq(act.port.Inputs(), "rawKeyDown(Enter) char(Enter) keyUp(Enter)", "press");
    for (const Sent& each : act.port.sent) {
      if (each.method != "Input.dispatchKeyEvent") continue;
      Check(!each.params.Get("nativeVirtualKeyCode"), "as a key of the page only: no native key code");
      Check(Str(each.params, "type") == "char" ? Str(each.params, "text") == "\r" : !each.params.Get("text") && Int(each.params, "windowsVirtualKeyCode") == 13,
            "the key down and up hold no text");
    }
    Act space("press", "");
    space.job.key = "Space";
    space.Run();
    CheckEq(space.port.Inputs(), "rawKeyDown( ) char( ) keyUp( )", "where there is no field, a character goes to what has the keyboard");
    Act letter("press", "");
    letter.job.key = "a";
    letter.port.values["focused"] = R"({"text":true})";
    letter.Run();
    CheckEq(letter.port.Inputs(), "rawKeyDown(a) insert(a) keyUp(a)", "a character is put in after a second look");
    Act moved("press", "");
    moved.job.key = "a";
    moved.port.answer = [&moved](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "focused" && !moved.port.Inputs().empty()) return Value(R"({"secret":true,"text":true})");
      return std::nullopt;
    };
    moved.Run();
    CheckEq(moved.code(), "secret_field", "the key moved the keyboard to a password");
    CheckEq(moved.port.Inputs(), "rawKeyDown(a) keyUp(a)", "and nothing is put in");
  }
  {
    Act act("press", "");
    act.job.key = "Shift+Tab";
    act.Run();
    const Sent& down = act.port.First("Input.dispatchKeyEvent");
    Check(Str(down.params, "type") == "rawKeyDown" && Int(down.params, "modifiers") == 8, "Shift+Tab");
    CheckEq(act.port.Inputs(), "rawKeyDown(Tab) keyUp(Tab)", "nothing to put in");
    Check(!act.outcome.data.Get("keyUpSent"), "let go where it was");
  }
  {
    Act act("select");
    act.job.value = "b";
    act.port.values["probe"] = R"({"select":true})";
    act.port.values["point"] = R"({"popup":true})";
    act.Run();
    CheckEq(act.code(), "", "select");
    CheckEq(act.port.Inputs(), "intoView choose(b)", "chosen without the pointer");
    Check(Flag(act.outcome.data, "changed"), "and says it changed");
  }
  {
    Act act("check");
    act.port.values["probe"] = R"({"checkable":true,"checked":false})";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "probe" && act.port.Inputs().find("mouseReleased") != std::string::npos) return Value(R"({"checkable":true,"checked":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "", "check");
    CheckEq(act.port.Inputs(), kClick, "by a real press");
    Check(Flag(act.outcome.data, "checked") && Flag(act.outcome.data, "changed"), "and says so");
  }
  {
    Act act("check");
    act.port.values["probe"] = R"({"checkable":true,"checked":false})";
    act.Run();
    CheckEq(act.code(), "not_checkable", "a box the page kept as it was");
  }
  {
    Act act("uncheck");
    act.port.values["probe"] = R"({"checkable":true,"checked":false})";
    act.Run();
    CheckEq(act.port.Inputs(), "", "a box that is as asked is not pressed");
    Check(act.outcome.acted && !Flag(act.outcome.data, "changed"), "and says nothing changed");
  }
  {
    for (const auto& [direction, dx, dy] : {std::tuple{"down", int64_t{0}, int64_t{50}}, {"up", int64_t{0}, int64_t{-50}}, {"left", int64_t{-50}, int64_t{0}}, {"right", int64_t{50}, int64_t{0}}}) {
      Act act("scroll", "");
      act.job.direction = direction;
      act.job.px = 50;
      act.Run();
      CheckEq(act.port.Inputs(), "mouseWheel(400,300)", "scroll is the wheel");
      const Sent& wheel = act.port.First("Input.dispatchMouseEvent");
      Check(Int(wheel.params, "deltaX") == dx && Int(wheel.params, "deltaY") == dy, std::string("scroll ") + direction);
    }
  }
  {
    Act act("find.text", "");
    act.job.query = "Save";
    act.job.action = "click";
    act.Run();
    CheckEq(act.port.Inputs(), kClick, "find and click");
    Act none("find.role", "");
    none.job.action = "click";
    none.port.values["find_count"] = R"({"n":0})";
    none.Run();
    CheckEq(none.code(), "not_found", "find nothing");
    Act many("find.role", "");
    many.job.action = "click";
    many.port.values["find_count"] = R"({"n":3})";
    many.Run();
    CheckEq(many.code(), "ambiguous", "find more than one");
    Check(many.port.Inputs().empty(), "and none is pressed");
    Act large("find.role", "");
    large.job.action = "click";
    large.port.values["find_count"] = R"({"n":1,"over":true})";
    large.Run();
    CheckEq(large.code(), "too_large", "a search that stopped");
  }
}

void Refusals() {
  g_section = "refusals";
  struct Row {
    const char* verb;
    const char* probe;
    const char* point;
    const char* value;
    const char* code;
  };
  const Row rows[] = {
      {"click", "{}", R"({"covered":true})", "", "element_covered"},
      {"click", "{}", R"({"hidden":true})", "", "element_hidden"},
      {"click", "{}", R"({"file":true})", "", "unsupported"},
      {"click", "{}", R"({"frame":true})", "", "unsupported"},
      {"click", "{}", R"({"popup":true})", "", "unsupported"},
      {"click", "{}", R"({"disabled":true})", "", "disabled"},
      {"click", R"({"file":true})", "", "", "unsupported"},
      {"click", R"({"frame":true})", "", "", "unsupported"},
      {"click", R"({"popup":true})", "", "", "unsupported"},
      {"click", R"({"disabled":true})", "", "", "disabled"},
      {"fill", R"({"text":true,"secret":true})", "", "x", "secret_field"},
      {"type", R"({"text":true,"secret":true})", "", "x", "secret_field"},
      {"select", R"({"select":true,"secret":true})", "", "x", "secret_field"},
      {"fill", R"({"text":false})", "", "x", "not_editable"},
      {"fill", R"({"text":true,"readonly":true})", "", "x", "read_only"},
      {"fill", R"({"text":true})", "", "a\nb", "malformed_value"},
      {"fill", R"({"text":true,"type":"number"})", "", "twelve", "malformed_value"},
      {"select", R"({"select":false})", "", "x", "not_editable"},
      {"check", R"({"checkable":false})", "", "", "not_checkable"},
      {"uncheck", R"({"checkable":true,"radio":true,"checked":true})", "", "", "not_checkable"},
      {"fill", R"({"text":true})", R"({"covered":true})", "x", "element_covered"},
      {"select", R"({"select":true})", R"({"covered":true})", "x", "element_covered"},
  };
  for (const Row& row : rows) {
    Act act(row.verb);
    act.job.value = row.value;
    act.port.values["probe"] = row.probe;
    if (*row.point) act.port.values["point"] = row.point;
    act.Run();
    const std::string what = std::string(row.verb) + " " + row.probe + " " + row.point;
    CheckEq(act.code(), row.code, what);
    const std::string inputs = act.port.Inputs();
    Check(inputs.empty() || inputs == "intoView", what + ": nothing is pressed or written: " + inputs);
    Check(!act.outcome.acted, what + ": and nothing was done");
  }
  {
    Act act("click");
    act.port.values["recheck"] = R"({"covered":true})";
    act.Run();
    CheckEq(act.code(), "element_covered", "covered by the time the pointer is there");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20)", "nothing is pressed");
  }
  for (const char* key : {"secret", "file", "frame", "popup", "hidden"}) {
    Act act("press", "");
    act.job.key = "a";
    act.port.values["focused"] = std::string("{\"") + key + "\":true}";
    act.Run();
    CheckEq(act.code(), std::string(key) == "secret" ? "secret_field" : "unsupported", std::string("press into ") + key);
    CheckEq(act.port.Inputs(), "", "no key is sent");
  }
  {
    Act act("press", "");
    act.job.key = "Tab";
    act.port.values["focused"] = R"({"popup":true})";
    act.Run();
    CheckEq(act.port.Inputs(), "rawKeyDown(Tab) keyUp(Tab)", "Tab leaves a list");
    Act frame("scroll", "");
    frame.job.direction = "down";
    frame.port.values["scroll_point"] = R"({"frame":true})";
    frame.Run();
    CheckEq(frame.code(), "unsupported", "nothing but frames to scroll over");
  }
  {
    Act act("click", "@e4");
    act.job.ref = SnapshotRef{4, 9, "button"};
    act.port.values["probe"] = R"({"stale":true})";
    act.Run();
    CheckEq(act.code(), "unknown_ref", "a ref whose element left the page");
    Act gone("click", "@e4");
    gone.job.ref = SnapshotRef{4, 9, "button"};
    gone.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
      if (each.method != "DOM.resolveNode") return std::nullopt;
      CdpReply reply;
      reply.error = "No node with given id";
      return reply;
    };
    gone.Run();
    CheckEq(gone.code(), "unknown_ref", "a ref that resolves to nothing");
    Act none("click");
    none.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
      if (each.function != "css") return std::nullopt;
      return Ok(R"({"result":{"type":"object","subtype":"null"}})");
    };
    none.Run();
    CheckEq(none.code(), "not_found", "a selector that finds nothing");
  }
}

void Effects() {
  g_section = "effects";
  {
    Act act("click");
    act.port.effects.dialog = true;
    act.Run();
    CheckEq(act.code(), "busy", "a dialog is open already");
    CheckEq(act.port.Inputs(), "", "nothing is sent behind it");
  }
  {
    // A dialog the press opens: the page does not answer the release.
    Act act("click");
    act.port.silent = [&act](const Sent& each) {
      if (Str(each.params, "type") != "mouseReleased") return false;
      act.port.effects.dialog = true;
      return true;
    };
    act.Run();
    CheckEq(act.code(), "", "the act is done");
    Check(Flag(act.outcome.data, "dialog") && act.ended_at < 1000, "and the dialog is said, at once");
    Check(!act.outcome.data.Get("confirmed"), "the release was the act: it is done");
  }
  {
    Act act("click");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") == "mouseReleased") {
        act.port.effects.new_tab = true;
        act.port.effects.download = "a.zip";
        act.port.effects.navigating = true;
        act.port.tasks.emplace(act.port.now + 700, [&act] { act.port.effects.navigating = false; });
      }
      return std::nullopt;
    };
    act.Run();
    Check(Flag(act.outcome.data, "newTab") && Str(*act.outcome.data.Get("download"), "name") == "a.zip" && Str(*act.outcome.data.Get("download"), "state") == "started",
          "a new tab and a download are said");
    Check(act.ended_at >= 700 && !act.outcome.data.Get("navigating"), "a navigation is waited for");
  }
  {
    Act act("click");
    act.port.effects = ActEffects{};
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") == "mouseReleased") act.port.effects.navigating = true;
      return std::nullopt;
    };
    act.Run();
    Check(Flag(act.outcome.data, "navigating") && act.ended_at >= kSettleMaxMs && act.ended_at < kActLimitMs, "one that does not end is said to be under way");
  }
  // The site changes before the first input.
  for (const char* at : {"probe", "point"}) {
    Act act("click");
    act.port.answer = [&act, at](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == at) act.host.site = "https://other.example";
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "site_not_allowed", std::string("the site changes at ") + at);
    CheckEq(act.outcome.error->grant, "page.act:https://other.example", "and names what would be asked");
    Check(act.port.Inputs().find("mouse") == std::string::npos, "nothing is sent there");
  }
  {
    // ... and after the pointer's move, which the page may have heard: not confirmed, and nothing pressed.
    Act act("click");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "recheck") act.host.site = "https://other.example";
      return std::nullopt;
    };
    act.Run();
    Check(act.code().empty() && act.outcome.data.Get("confirmed") && !Flag(act.outcome.data, "confirmed"), "a move alone is not confirmed");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20)", "nothing is pressed");
  }
  {
    // The site changes as the button goes down: nothing more is sent, and the act is not repeated.
    Act act("dblclick");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") == "mousePressed") act.host.site = "https://other.example";
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "", "what was sent was sent");
    Check(act.outcome.data.Get("confirmed") && !Flag(act.outcome.data, "confirmed"), "and is not confirmed");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) mousePressed(60,20,x1) mousePressed(-1,-1) mouseReleased(-1,-1)", "the button is let go, away from everything, and nothing else");
  }
  {
    Act act("click");
    act.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") != "mousePressed") return std::nullopt;
      CdpReply reply;
      reply.moved = true;
      return reply;
    };
    act.Run();
    CheckEq(act.code(), "", "the page changed as the press was sent");
    Check(act.outcome.data.Get("confirmed") && !Flag(act.outcome.data, "confirmed"), "not confirmed");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) mousePressed(60,20,x1) mousePressed(-1,-1) mouseReleased(-1,-1)", "it is not sent again, and the button is let go");
  }
  {
    Act act("click");
    act.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") != "mouseReleased") return std::nullopt;
      CdpReply reply;
      reply.moved = true;
      return reply;
    };
    act.Run();
    CheckEq(act.code(), "", "after the first input, a page that moved on is what the act did");
    Check(act.outcome.acted, "and it says it acted");
    Check(act.outcome.data.Get("confirmed") && !Flag(act.outcome.data, "confirmed"), "but a release whose answer is lost is not confirmed");
  }
  {
    Act act("click");
    act.port.silent = [](const Sent& each) { return Str(each.params, "type") == "mousePressed"; };
    act.Run();
    CheckEq(act.code(), "", "an answer that is lost after the input");
    Check(act.outcome.data.Get("confirmed") && !Flag(act.outcome.data, "confirmed") && act.ended_at >= kActLimitMs, "is said to be not confirmed");
    Check(act.port.Inputs() == "intoView mouseMoved(60,20) mousePressed(60,20,x1) mousePressed(-1,-1) mouseReleased(-1,-1)", "not sent again, and the button is let go: " + act.port.Inputs());
    Act before("click");
    before.port.silent = [](const Sent& each) { return each.function == "point"; };
    before.Run();
    CheckEq(before.code(), "timeout", "an answer lost before any input");
  }
  {
    // Stop, in the middle of typing.
    Act act("type");
    act.job.value = "abc";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.method == "Input.dispatchKeyEvent" && Str(each.params, "type") == "rawKeyDown") act.port.tasks.emplace(act.port.now, [&act] { act.reader->Cancel(); });
      return std::nullopt;
    };
    act.Start();
    act.port.Run();
    Check(act.times == 0 && act.port.closed.size() == 1, "a stopped act says nothing and lets go");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(a) keyUp(a)", "lets the key go, and sends nothing more");
  }
}

bool Unconfirmed(const ReadOutcome& outcome) { return !outcome.error && outcome.data.Get("confirmed") && !Flag(outcome.data, "confirmed"); }
std::string Words(const std::vector<std::string>& words) {
  std::string out;
  for (const std::string& word : words) out += (out.empty() ? "" : " ") + word;
  return out;
}
bool Sends(const Act& act, const std::string& what) { return act.port.Inputs().find(what) != std::string::npos; }

// A key goes to whatever frame has the keyboard, and an event of the pointer to whatever frame is under it.
void Frames() {
  g_section = "frames";
  {
    Act act("press", "");
    act.job.key = "a";
    act.port.main_focus = [] { return false; };
    act.Run();
    CheckEq(act.code(), "unsupported", "the browser says the keyboard is in a frame");
    CheckEq(act.port.Inputs(), "", "no key is sent");
  }
  {
    // Tab moves the keyboard into a frame: its keyup is not sent there.
    Act act("press", "");
    act.job.key = "Tab";
    act.port.main_focus = [&act] { return !Sends(act, "rawKeyDown(Tab)"); };
    act.Run();
    CheckEq(act.code(), "", "Tab into a frame");
    CheckEq(act.port.Inputs(), "rawKeyDown(Tab)", "no keyup");
    Check(act.outcome.data.Get("keyUpSent") && !Flag(act.outcome.data, "keyUpSent") && !act.outcome.data.Get("confirmed") && act.port.let_go.empty(), "and it is said");
  }
  for (const char* where : {"frame", "hidden"}) {
    // ... and so says the page's own look, when the browser has not heard yet.
    Act act("press", "");
    act.job.key = "Tab";
    act.port.answer = [&act, where](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "focused" && Sends(act, "rawKeyDown")) return Value(std::string("{\"") + where + "\":true}");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.port.Inputs(), "rawKeyDown(Tab)", std::string("no keyup into a ") + where);
    Check(act.port.let_go.empty(), "not on the way out either");
  }
  {
    // A key that moves the keyboard into a frame: nothing is put in, and nothing more is sent.
    Act act("press", "");
    act.job.key = "a";
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "focused" && Sends(act, "rawKeyDown")) return Value(R"({"frame":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "unsupported", "into a frame on the key");
    CheckEq(act.port.Inputs(), "rawKeyDown(a)", "nothing more");
  }
  {
    Act act("type");
    act.job.value = "ab";
    act.port.main_focus = [&act] { return !Sends(act, "rawKeyDown(a)"); };
    act.Run();
    CheckEq(act.code(), "not_editable", "type: the keyboard went to a frame on the key");
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) focus rawKeyDown(a)", "no insert and no keyup");
  }
  {
    // Gone between the look and the send: the send itself looks.
    Act act("fill");
    act.job.value = "x";
    int looks = 0;
    act.port.main_focus = [&act, &looks] {
      bool selected = false;
      for (const Sent& each : act.port.sent) selected = selected || each.function == "select_all";
      return !selected || ++looks < 2;
    };
    act.Run();
    Check(!Sends(act, "insert("), "nothing is written: " + act.port.Inputs());
    Check(Unconfirmed(act.outcome), "and it is not confirmed");
  }
  // What the browser's own hit test finds under the point, before each event of the pointer.
  for (const char* verb : {"click", "hover", "fill", "scroll"}) {
    for (const bool other_frame : {true, false}) {
      Act act(verb, std::string(verb) == "scroll" ? "" : "#a");
      act.job.direction = "down";
      act.job.px = 10;
      if (other_frame) {
        act.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
          if (each.method != "DOM.getNodeForLocation") return std::nullopt;
          return Ok(R"({"backendNodeId":5,"frameId":"CHILD"})");
        };
      } else {
        act.port.values["under"] = R"({"frame":true})";
      }
      act.Run();
      CheckEq(act.code(), "unsupported", std::string(verb) + " over a frame the functions did not see");
      Check(!Sends(act, "mouse"), "no event of the pointer is sent: " + act.port.Inputs());
    }
  }
  {
    Act act("click");
    act.port.values["point"] = R"({"x":60,"y":20,"dx":60,"dy":520})";
    act.Run();
    const Sent& asked = act.port.First("DOM.getNodeForLocation");
    Check(Int(asked.params, "x") == 60 && Int(asked.params, "y") == 520, "asked by the place in the document");
    bool told = false;
    for (const Sent& each : act.port.sent) {
      if (each.function == "under") told = Str(each.params.Get("arguments")->items()[0], "objectId") == "node";
    }
    Check(told, "and held to the element that is meant");
  }
  {
    Act act("click");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "under" && Sends(act, "mouseMoved")) return Value(R"({"covered":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.code(), "element_covered", "covered as the browser sees it, before the press");
    Check(!Sends(act, "mousePressed"), "not pressed");
  }
  {
    // The press brings a frame under the pointer: the button does not come up over it.
    Act act("click");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == "under" && Sends(act, "mousePressed")) return Value(R"({"frame":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.port.Inputs(), "intoView mouseMoved(60,20) mousePressed(60,20,x1) mousePressed(-1,-1) mouseReleased(-1,-1)", "let go away from it");
    Check(Unconfirmed(act.outcome), "and not said to be done");
  }
}

// A press never stays down, on any way out.
void Held() {
  g_section = "held";
  const std::string down = "intoView mouseMoved(60,20) mousePressed(60,20,x1)";
  const std::string up = down + " mousePressed(-1,-1) mouseReleased(-1,-1)";  // the first of the two makes the second click nothing
  const auto pressing = [](const Sent& each) { return Str(each.params, "type") == "mousePressed"; };
  {
    Act act("click");
    act.port.silent = pressing;
    act.Start();
    act.port.Run(100);
    act.reader->Cancel();
    CheckEq(act.port.Inputs(), up, "Stop, or a lost connection");
  }
  {
    Act act("click");
    act.port.silent = pressing;
    act.Run();
    CheckEq(act.port.Inputs(), up, "a timeout");
  }
  {
    Act act("click");
    act.port.silent = [&act](const Sent& each) {
      if (Str(each.params, "type") != "mousePressed") return false;
      act.port.effects.dialog = true;
      return true;
    };
    act.Run();
    CheckEq(act.port.Inputs(), up, "a dialog");
    Check(Unconfirmed(act.outcome) && Flag(act.outcome.data, "dialog") && act.ended_at < 1000, "said at once, and not confirmed");
  }
  {
    Act act("click");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") == "mousePressed") act.host.frame = "NEW";
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.port.Inputs(), up, "another document (the port refuses what goes to a new one)");
  }
  {
    Act act("click");
    act.port.silent = [&act](const Sent& each) {
      if (Str(each.params, "type") != "mousePressed") return false;
      act.port.effects.gone = true;
      return true;
    };
    act.Run();
    Check(Words(act.port.let_go) == "mousePressed mouseReleased" && act.ended_at < 1000 && Unconfirmed(act.outcome), "the tab's end: over at once");
  }
  {
    Act act("click");
    act.Run();
    Check(act.port.let_go.empty(), "a press that came up is not let go twice");
    Act typed("type");
    typed.job.value = "a";
    typed.Run();
    Check(typed.port.let_go.empty(), "nor a key");
  }
  {
    Act act("type");
    act.job.value = "abc";
    act.port.silent = [](const Sent& each) { return each.method == "Input.insertText"; };
    act.Run();
    CheckEq(Words(act.port.let_go), "keyUp", "a key that is down when the act times out");
    Act elsewhere("type");
    elsewhere.job.value = "abc";
    elsewhere.port.silent = act.port.silent;
    elsewhere.port.main_focus = [&elsewhere] { return !Sends(elsewhere, "insert("); };
    elsewhere.Run();
    CheckEq(Words(elsewhere.port.let_go), "", "not into a frame");
  }
}

void Grants() {
  g_section = "grants";
  {
    Act act("click");
    act.job.allowed = [] { return false; };
    act.Run();
    CheckEq(act.code(), "grant_required", "taken back before the first input");
    CheckEq(act.port.Inputs(), "intoView", "nothing of the pointer or the keyboard is sent");
  }
  {
    Act act("type");
    act.job.value = "abc";
    act.job.allowed = [&act] { return !Sends(act, "insert(a)"); };
    act.Run();
    Check(!Sends(act, "(b)") && Unconfirmed(act.outcome), "taken back in the middle: nothing more, not confirmed: " + act.port.Inputs());
    CheckEq(Words(act.port.let_go), "keyUp", "and the key comes up");
  }
  {
    bool held = true;
    Act act("click");
    act.job.allowed = [&held] { return held; };
    act.port.silent = [](const Sent& each) { return Str(each.params, "type") == "mousePressed"; };
    act.Start();
    act.port.Run(100);
    held = false;
    act.reader->CheckAllowed();
    Check(act.times == 1 && Unconfirmed(act.outcome), "ends at once when told");
    CheckEq(Words(act.port.let_go), "mousePressed mouseReleased", "and lets go");
  }
}

void Twice() {
  g_section = "twice";
  const std::string one = "intoView mouseMoved(60,20) mousePressed(60,20,x1) mouseReleased(60,20,x1)";
  for (const bool under : {false, true}) {
    Act act("dblclick");
    act.port.answer = [&act, under](const Sent& each) -> std::optional<CdpReply> {
      if (each.function == (under ? "under" : "recheck") && Sends(act, "mouseReleased")) return Value(R"({"covered":true})");
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.port.Inputs(), one, "the first click brought something over it");
    Check(Unconfirmed(act.outcome), "not said to be done");
  }
  {
    Act act("dblclick");
    act.port.answer = [&act](const Sent& each) -> std::optional<CdpReply> {
      if (Str(each.params, "type") == "mouseReleased") act.port.effects.dialog = true;
      return std::nullopt;
    };
    act.Run();
    CheckEq(act.port.Inputs(), one, "the first click opened a dialog");
    Check(Unconfirmed(act.outcome), "not said to be done");
  }
  {
    // Two commands for one tab.
    FakePort port;
    FakeHost host;
    port.silent = [](const Sent& each) { return each.function == "focused"; };
    ReadJob job;
    job.verb = "press";
    job.key = "a";
    job.live = "L1";
    job.profile_dir = "Default";
    job.site = "https://example.com";
    std::string first = "?", second = "?", other = "?";
    const auto says = [](std::string* out) {
      return [out](ReadOutcome ended) { *out = ended.error ? ended.error->code : std::string(); };
    };
    auto one_reader = PageReader::Start(port, host, job, says(&first));
    auto two = PageReader::Start(port, host, job, says(&second));
    ReadJob elsewhere = job;
    elsewhere.live = "L2";
    auto three = PageReader::Start(port, host, elsewhere, says(&other));
    port.Run(100);
    CheckEq(second, "busy", "one act on a tab at a time");
    CheckEq(first, "?", "the first goes on");
    CheckEq(other, "?", "another tab is another");
    one_reader->Cancel();
    port.silent = nullptr;
    std::string next = "?";
    auto four = PageReader::Start(port, host, job, says(&next));
    port.Run(2000);
    CheckEq(next, "", "and after it, the next");
    std::string after = "?";
    auto five = PageReader::Start(port, host, job, says(&after));
    port.Run(5000);
    CheckEq(after, "", "also after one that ended by itself");
  }
}

void Confirmed() {
  g_section = "confirmed";
  for (const char* verb : {"hover", "focus", "scrollintoview"}) {
    Act act(verb);
    act.port.silent = [](const Sent& each) {
      return Str(each.params, "type") == "mouseMoved" || each.method == "DOM.focus" || (each.method == "DOM.scrollIntoViewIfNeeded" && each.params.Get("objectId"));
    };
    // scrollintoview's own message is the first of its kind.
    if (std::string(verb) != "scrollintoview") {
      act.port.silent = [](const Sent& each) { return Str(each.params, "type") == "mouseMoved" || each.method == "DOM.focus"; };
    }
    act.Run();
    Check(Unconfirmed(act.outcome), std::string(verb) + ": a lost answer is not done");
  }
  {
    // The move before a press was heard by the page: a later loss is not "nothing was done".
    Act act("click");
    act.port.silent = [](const Sent& each) { return each.function == "recheck"; };
    act.Run();
    Check(Unconfirmed(act.outcome), "lost after the move");
    Act focused("fill");
    focused.job.value = "x";
    focused.port.silent = [](const Sent& each) { return each.function == "focus_check"; };
    focused.Run();
    Check(Unconfirmed(focused.outcome), "lost after the focus");
  }
  {
    Act act("check");
    act.port.values["probe"] = R"({"checkable":true,"checked":false})";
    act.port.silent = [&act](const Sent& each) { return each.function == "probe" && Sends(act, "mouseReleased"); };
    act.Run();
    Check(Unconfirmed(act.outcome), "a box that could not be looked at again");
  }
  {
    Act act("select");
    act.port.values["probe"] = R"({"select":true})";
    act.port.answer = [](const Sent& each) -> std::optional<CdpReply> {
      if (each.function != "select_option") return std::nullopt;
      return Ok(R"({"exceptionDetails":{},"result":{}})");
    };
    act.Run();
    Check(Unconfirmed(act.outcome), "a choice whose answer says nothing");
    Act over("select");
    over.port.values["probe"] = R"({"select":true})";
    over.port.values["select_option"] = R"({"over":true})";
    over.Run();
    CheckEq(over.code(), "too_large", "a list too large to search");
  }
}

void Finishing() {
  g_section = "finishing";
  PageSessions sessions;
  PageSession* session = sessions.Start("Default", "default", "key", 0);
  sessions.Add(*session, "L1", "id-1", "", true);
  sessions.Activate(*session, "L1");
  const std::string site = "https://example.com";
  const std::string other = "https://other.example";
  ReadJob job;
  job.verb = "click";
  job.live = "L1";
  job.session = session->serial;
  job.document = sessions.TabOf("L1")->document;
  job.site = site;
  Reply start;
  start.ok = true;
  start.data = J(R"({"tab":"t1"})");
  ReadOutcome acted;
  acted.acted = true;
  acted.data = J(R"({"newTab":true})");

  Reply same = FinishRead(start, acted, job, sessions, &site);
  Check(same.ok && Str(same.data, "tab") == "t1" && Flag(same.data, "newTab") && !same.data.Get("navigated"), "an act on a page that stayed");
  Reply away = FinishRead(start, acted, job, sessions, &other);
  Check(away.ok && Flag(away.data, "navigated") && Str(away.data, "site") == other && away.data.Get("refsValid") && !Flag(away.data, "refsValid"), "one that went to another site");
  ReadJob old = job;
  old.document = job.document + 1;
  Reply next = FinishRead(start, acted, old, sessions, &site);
  Check(next.ok && Flag(next.data, "navigated") && !next.data.Get("site") && !Flag(next.data, "refsValid"), "one that brought another page");
  Reply closed = FinishRead(start, acted, job, sessions, nullptr);
  Check(closed.ok && Flag(closed.data, "tabClosed"), "one that closed the tab");
}

// ---- Whose click opened a page ----

// One page whose activations last five seconds, a script and a person in it.
struct Pressed {
  ScriptOpening opening{5000};
  // A click as an act sends it, heard at once; the page's activation comes `slow` later.
  void Script(int64_t at, int64_t slow = 5) {
    opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mouseMoved"})"), at);
    opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","button":"left","clickCount":1})"), at);
    opening.InputHeard(true, at + 1);
    opening.Activated(at + slow);
    opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mouseReleased","button":"left"})"), at + slow);
  }
  void Person(int64_t at) {
    opening.InputHeard(false, at);
    opening.Activated(at + 5);
  }
};

void Openings() {
  g_section = "openings";
  const auto opens = [](auto&& before, int64_t at) {
    Pressed page;
    before(page);
    return page.opening.OpensForScript(at);
  };
  Check(opens([](Pressed& p) { p.Script(1000); }, 1020), "a script's click opens a page");
  Check(opens([](Pressed& p) { p.Script(1000); }, 6005), "as long as the page has the activation");
  Check(!opens([](Pressed& p) { p.Script(1000); }, 6006), "and no longer");
  Check(!opens([](Pressed&) {}, 1000), "nobody's is not the script's");
  Check(!opens([](Pressed& p) { p.Person(1000); }, 1020), "the person's click");

  // The person and the script at about the same time: never the script's.
  Check(!opens([](Pressed& p) { p.Script(1000); p.Person(1010); }, 1020), "the person's after the script's");
  Check(!opens([](Pressed& p) { p.Person(990); p.Script(1000); }, 1020), "the person's before the script's");
  Check(!opens([](Pressed& p) { p.Person(1000); p.Script(5900); }, 5990), "still while the person's activation could last");
  Check(!opens([](Pressed& p) { p.Person(1000); p.Script(3000); }, 6005), "to its last moment");
  Check(opens([](Pressed& p) { p.Person(1000); p.Script(5900); }, 6006), "and not after it");
  Check(!opens([](Pressed& p) { p.Script(1000); p.opening.InputHeard(false, 1500); }, 1600), "a click of theirs that gave no activation counts");
  Check(!opens([](Pressed& p) { p.Script(1000); p.opening.PersonActed(1200); p.opening.PersonActed(300); }, 6005), "a button they hold, and an older time does not undo it");
  {
    // Both presses are heard before the page gives either activation: which is whose cannot be told.
    Pressed page;
    page.opening.InputHeard(false, 999);
    page.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","clickCount":1})"), 1000);
    page.opening.InputHeard(true, 1001);
    page.opening.Activated(1005);
    page.opening.Activated(1006);
    Check(!page.opening.OpensForScript(1010), "mixed");
  }
  {
    // The person's press comes after the script's was sent, and its activation is taken for that one's. Hearing the press says whose it was.
    Pressed page;
    page.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","clickCount":1})"), 1000);
    page.opening.InputHeard(false, 1001);
    page.opening.Activated(1002);
    Check(!page.opening.OpensForScript(1010), "the person's press between the script's and what the page hears of it");
  }

  // An activation with no input that is heard: a screen reader's press, a bookmark that runs a script.
  Check(!opens([](Pressed& p) { p.opening.Activated(1000); }, 1010), "an activation from nothing that was sent");
  Check(!opens([](Pressed& p) { p.Script(1000); p.opening.Activated(1010); }, 1020), "also right after the script's");
  // Another client of the protocol, such as the developer tools: only as many as this script sent are its.
  Check(!opens([](Pressed& p) { p.opening.InputHeard(true, 1000); p.opening.Activated(1001); }, 1010), "another client's press");
  Check(!opens([](Pressed& p) { p.Script(1000); p.opening.InputHeard(true, 1010); }, 1020), "one more than was sent");

  // What is late is not taken for the script's.
  Check(opens([](Pressed& p) { p.Script(1000, kScriptInputMs); }, 3100), "a slow page");
  Check(!opens([](Pressed& p) { p.Script(1000, kScriptInputMs + 1); }, 3100), "a page that is too slow");
  // Each by its own time: a press that nothing came of is not kept by the keys after it.
  const auto typing = [](int64_t to_ms, bool heard) {
    return [to_ms, heard](Pressed& p) {
      p.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","clickCount":1})"), 1000);
      if (heard) p.opening.InputHeard(true, 1001);
      for (int64_t at = 1500; at <= to_ms; at += 500) {
        p.opening.ScriptSends("Input.dispatchKeyEvent", J(R"({"type":"rawKeyDown","key":"a"})"), at);
        p.opening.InputHeard(true, at + 1);
        p.opening.Activated(at + 2);
      }
    };
  };
  Check(opens(typing(4000, true), 4020), "a press that gave no activation, and typing");
  Check(!opens([&](Pressed& p) { typing(4000, true)(p); p.opening.Activated(4010); }, 4020), "an activation in a long typing is not that press's");
  Check(!opens([&](Pressed& p) { typing(4000, false)(p); p.opening.InputHeard(true, 4010); }, 4020), "nor is another client's press");

  // Keys, and text that is put in.
  const auto key = [](const char* name, const char* type = "rawKeyDown") {
    return [name, type](Pressed& p) {
      p.opening.ScriptSends("Input.dispatchKeyEvent", J(std::string(R"({"type":")") + type + R"(","key":")" + name + "\"}"), 1000);
      p.opening.InputHeard(true, 1001);
      p.opening.Activated(1005);
    };
  };
  Check(opens(key("Enter"), 1010), "a key");
  Check(!opens(key("Escape"), 1010) && !opens(key("Shift"), 1010), "a key that gives none: the activation is somebody else's");
  Check(!opens(key("Enter", "keyUp"), 1010) && !opens(key("a", "char"), 1010), "a key that is let go, or its character, gives none");
  Check(opens([](Pressed& p) { p.opening.ScriptSends("Input.insertText", J(R"({"text":"x"})"), 1000); p.opening.Activated(1002); }, 1010), "text put in");
  // A press outside the window that only lets the button go gives the page an activation too. It is nobody's click.
  const auto let_go = [](Pressed& p, int64_t at) {
    p.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","button":"left","clickCount":0,"x":-1,"y":-1})"), at);
    p.opening.InputHeard(true, at + 1);
    p.opening.Activated(at + 5);
  };
  Check(!opens([&](Pressed& p) { let_go(p, 1000); }, 1010), "a press that only lets the button go opens nothing for the script");
  Check(opens([&](Pressed& p) { let_go(p, 1000); p.Script(1500); }, 1510), "nor is it the person's: the script's next click counts");
  Check(opens([&](Pressed& p) { p.Script(1000); let_go(p, 1100); }, 1200), "and so does its click before");
  Check(!opens([&](Pressed& p) { p.Script(1000); let_go(p, 4000); }, 6006), "but for no longer than without it");
  Check(!opens([&](Pressed& p) { p.Script(1000); p.opening.OpensForScript(1010); let_go(p, 1100); }, 1200), "a click that has opened a page opens no second one with it");
  Check(!opens([](Pressed& p) { p.opening.ScriptSends("DOM.focus", J("{}"), 1000); p.opening.Activated(1002); }, 1010), "what gives no activation");
  Check(!opens([](Pressed& p) { p.opening.ScriptSends("Input.dispatchMouseEvent", Json(), 1000); p.opening.Activated(1002); }, 1010), "no parameters");

  {
    Pressed page;
    page.Script(1000);
    Check(page.opening.OpensForScript(1010) && !page.opening.OpensForScript(1011), "one click opens one page");
    page.Script(2000);
    Check(page.opening.OpensForScript(2010), "the next click another");
    page.Script(3000);
    page.opening.NewDocument();
    Check(!page.opening.OpensForScript(3010), "another document has none of it");
    page.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","clickCount":1})"), 4000);
    page.opening.NewDocument();
    page.opening.Activated(4005);
    Check(!page.opening.OpensForScript(4010), "nor what was on its way to the last one");
    page.Script(5000);
    Check(!page.opening.OpensForScript(5010), "and the person's is remembered across documents");
  }
  Check(!opens([](Pressed& p) { p.Person(1000); p.opening.NewDocument(); p.Script(2000); }, 2010), "also when it was heard before the new one came");
  {
    Pressed page;
    page.Person(1000);
    page.Script(3000);
    Check(!page.opening.OpensForScript(5990) && !page.opening.OpensForScript(6010), "the script's is spent by a page that opened for the person");
  }
  {
    Pressed page;
    page.opening.ScriptSends("Input.dispatchMouseEvent", J(R"({"type":"mousePressed","clickCount":1})"), 1000);
    page.opening.NewDocument();
    page.opening.InputHeard(true, 1001);
    page.Script(1010);
    Check(!page.opening.OpensForScript(1020), "a press that another client sends to the next document is not the one sent to the last");
    page.Script(9100);
    Check(page.opening.OpensForScript(9110), "until it is over");
  }
}

}  // namespace

int main() {
  Keys();
  Arguments();
  ActVerbs();
  Refusals();
  Effects();
  Frames();
  Held();
  Grants();
  Twice();
  Confirmed();
  Finishing();
  Openings();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
