// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_read.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

#include "native/core/control/verbs.h"

namespace crescent::control {

namespace {

constexpr auto kReadVerbs = std::to_array<std::string_view>({"snapshot", "get.text", "get.html", "get.value", "get.attr", "get.title", "get.url", "get.count",
                                                             "get.box", "is.visible", "is.enabled", "is.checked", "wait", "eval", "screenshot"});

// The attributes a script may read, for `get attr` and in an attribute selector: one list for every element. Beside them, `aria-*` but for the three that say
// what a control holds or is described by. Everything else (`value`, `srcdoc`, `formaction`, `data-*`, `style`, the handlers of events) is refused.
#define CRESCENT_READABLE_ATTRIBUTES                                                                                                                           \
  "id|class|name|type|role|href|src|alt|title|lang|dir|for|target|rel|width|height|colspan|rowspan|placeholder|disabled|checked|required|readonly|hidden|tabindex"
#define CRESCENT_ARIA_REFUSED "aria-valuenow|aria-valuetext|aria-describedby"

// Whether a control is not one a script may read the value of: not a textarea, a select or an input of a plain kind (`get value` is an allow-list of controls),
// an editable region, one the page marked by `autocomplete` as anything but a plain kind of detail, or one whose name, id or autocomplete says it holds a
// credential, a code or a payment (a false refusal is acceptable). Written once and put in each function that needs it. `get value` checks and reads in one
// call, so nothing can change between the two. A tag that is not a control is not secret: it has no value.
#define CRESCENT_SECRET_FIELD                                                                                                                                  \
  "function s(e){var t=e.tagName?e.tagName.toLowerCase():'';"                                                                                                  \
  "if(e.isContentEditable)return true;"                                                                                                                       \
  "if(e.hasAttribute&&e.hasAttribute('contenteditable')&&String(e.getAttribute('contenteditable')).toLowerCase()!=='false')return true;"                       \
  "if(t==='input'){var y=(e.type||'').toLowerCase();"                                                                                                          \
  "if(!/^(text|search|email|url|tel|number|range|date|time|datetime-local|month|week|color)$/.test(y))return true;}"                                           \
  "else if(t!=='textarea'&&t!=='select')return false;"                                                                                                         \
  "var ac=String(e.getAttribute('autocomplete')||'').toLowerCase();var a=ac.split(/\\s+/);"                                                                    \
  "for(var i=0;i<a.length;i++){if(a[i]!==''&&!/^(on|off|email|url|tel.*|name|given-name|family-name|country.*|postal-code|address-.*|organization|language|bday.*|sex)$/.test(a[i]))return true;}" \
  "return /pass|pwd|pin|otp|code|token|secret|key|auth|card|cc|cvv|cvc|iban|ssn|account/.test(((e.getAttribute('name')||'')+' '+(e.getAttribute('id')||'')+' '+ac).toLowerCase());}"

// A function that takes an element of the page's own document and nothing else: a node of another document (a frame's, or one that was moved) is a ref that is none.
#define CRESCENT_OWN_DOCUMENT "if(this.ownerDocument!==document)return {stale:true};"

// The most nodes a function looks at, and the most time it takes: it stops there and says it was cut.
#define CRESCENT_VISIT_BUDGET "50000"
#define CRESCENT_SNAPSHOT_NODES "20000"
#define CRESCENT_COUNT_CAP "10000"
#define CRESCENT_TIME_BUDGET "250"

// The text that shows in an element, without anything that is editable in it: not the text of a contenteditable, not a field, not a select's options. `w(root,cap)`
// gives {t, cut}. It counts the nodes it visits, not the text it makes, and looks at the clock now and then.
#define CRESCENT_TEXT_WALK                                                                                                                                      \
  "function w(r,cap){var out='';var cut=false;var seen=0;var t0=performance.now();"                                                                            \
  "var skip=/^(script|style|noscript|template|textarea|select|input|option|optgroup|datalist)$/;"                                                              \
  "function ed(e){return !!(e.isContentEditable||(e.hasAttribute&&e.hasAttribute('contenteditable')&&String(e.getAttribute('contenteditable')).toLowerCase()!=='false'));}" \
  "function go(n){if(cut||out.length>cap)return;"                                                                                                              \
  "if(++seen>" CRESCENT_VISIT_BUDGET "||(seen%256===0&&performance.now()-t0>" CRESCENT_TIME_BUDGET ")){cut=true;return;}"                                      \
  "if(n.nodeType===3){out+=n.nodeValue;return;}if(n.nodeType!==1)return;"                                                                                      \
  "if(skip.test(n.tagName.toLowerCase())||ed(n))return;var c=getComputedStyle(n);if(c.display==='none')return;"                                                \
  "var b=c.display!=='inline'&&c.display!=='contents';if(b)out+='\\n';for(var k=n.firstChild;k;k=k.nextSibling)go(k);if(b)out+='\\n';}"                      \
  "go(r);return {t:out.replace(/[ \\t\\f\\v]+/g,' ').replace(/ ?\\n ?/g,'\\n').replace(/\\n\\n+/g,'\\n').trim(),cut:cut};}"

// The most text a function sends back, as kMaxReadText says.
#define CRESCENT_READ_CAP "1048576"
static_assert(kMaxReadText == 1048576, "the functions below cut at kMaxReadText");

static_assert(kMaxSnapshotNodes == 20000, "count_nodes counts to the most a snapshot is made of");
constexpr std::string_view kReadableAttributes = CRESCENT_READABLE_ATTRIBUTES;

constexpr auto kFunctions = std::to_array<ReadFunction>({
    // On the page's own global: the first element that matches. A selector that is not valid throws, which the reader reads as one.
    {"find_one", "function(q){return document.querySelector(q);}"},
    // How many elements the document has, up to one more than the most a snapshot is made of: the work of a snapshot is bounded here, before the tree is asked for.
    {"count_nodes",
     "function(){var w=document.createTreeWalker(document,1);var n=0;var t0=performance.now();"
     "while(w.nextNode()){if(++n>" CRESCENT_SNAPSHOT_NODES "||(n%256===0&&performance.now()-t0>" CRESCENT_TIME_BUDGET "))return {n:n,over:true};}"
     "return {n:n,over:false};}"},
    // The elements that match, counted one by one and not past the most it says: `more` when it stopped.
    {"count",
     "function(q){document.documentElement.matches(q);var w=document.createTreeWalker(document,1);var n=0;var seen=0;var t0=performance.now();"
     "while(w.nextNode()){if(++seen>" CRESCENT_VISIT_BUDGET "||(seen%256===0&&performance.now()-t0>" CRESCENT_TIME_BUDGET "))return {n:n,more:true};"
     "if(w.currentNode.matches(q)&&++n>=" CRESCENT_COUNT_CAP ")return {n:n,more:true};}return {n:n,more:false};}"},
    // On an element of the page's own document. `get html` is not in this version, so there is no function for it.
    {"text",
     "function(){" CRESCENT_OWN_DOCUMENT CRESCENT_TEXT_WALK "var r=w(this,4194304);"
     "return {text:r.t.slice(0," CRESCENT_READ_CAP "),cut:r.cut||r.t.length>" CRESCENT_READ_CAP "};}"},
    {"value",
     "function(){" CRESCENT_OWN_DOCUMENT CRESCENT_SECRET_FIELD
     "if(s(this))return {secret:true};var t=this.tagName?this.tagName.toLowerCase():'';"
     "if(t!=='input'&&t!=='textarea'&&t!=='select')return {value:null};"
     "var v=this.value;return {value:v===undefined||v===null?null:String(v).slice(0," CRESCENT_READ_CAP ")};}"},
    // Only the attributes of the one list, whatever the element is.
    {"attr",
     "function(n){" CRESCENT_OWN_DOCUMENT "if(!this.getAttribute)return {value:null};var a=String(n).toLowerCase();"
     "if(!(/^(" CRESCENT_READABLE_ATTRIBUTES ")$/.test(a)||(a.indexOf('aria-')===0&&a.length>5&&!/^(" CRESCENT_ARIA_REFUSED ")$/.test(a))))return {refused:true};"
     "var v=this.getAttribute(n);return {value:v===null?null:String(v).slice(0," CRESCENT_READ_CAP ")};}"},
    {"box",
     "function(){" CRESCENT_OWN_DOCUMENT "var r=this.getBoundingClientRect();"
     "return {x:Math.round(r.x),y:Math.round(r.y),width:Math.round(r.width),height:Math.round(r.height)};}"},
    {"visible",
     "function(){" CRESCENT_OWN_DOCUMENT "var r=this.getBoundingClientRect();var c=getComputedStyle(this);"
     "return {v:r.width>0&&r.height>0&&c.visibility!=='hidden'&&c.display!=='none'};}"},
    {"enabled",
     "function(){" CRESCENT_OWN_DOCUMENT "var d=!!(this.matches&&this.matches(':disabled'));var a=!!(this.getAttribute&&this.getAttribute('aria-disabled')==='true');return {v:!(d||a)};}"},
    {"checked",
     "function(){" CRESCENT_OWN_DOCUMENT "var y=(this.type||'').toLowerCase();if(this.tagName==='INPUT'&&(y==='checkbox'||y==='radio'))return {v:!!this.checked};"
     "var a=this.getAttribute&&this.getAttribute('aria-checked');if(a==='true'||a==='false'||a==='mixed')return {v:a==='true'};return {none:true};}"},
    // On the page's own global again: whether the text that shows has these words (the text of an editable region does not count).
    {"ready_state", "function(){return document.readyState;}"},
    {"body_has_text", "function(t){" CRESCENT_TEXT_WALK "var b=document.body;return b?w(b,4194304).t.indexOf(t)!==-1:false;}"},
});

#undef CRESCENT_READ_CAP
#undef CRESCENT_TEXT_WALK
#undef CRESCENT_SECRET_FIELD
#undef CRESCENT_OWN_DOCUMENT
#undef CRESCENT_VISIT_BUDGET
#undef CRESCENT_TIME_BUDGET
#undef CRESCENT_SNAPSHOT_NODES
#undef CRESCENT_COUNT_CAP
#undef CRESCENT_ARIA_REFUSED
#undef CRESCENT_READABLE_ATTRIBUTES

Error BadArgs(std::string message) { return MakeError(ErrorCode::kBadArgs, std::move(message)); }

const std::string* StringArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_string() ? &value->as_string() : nullptr;
}
const Json* IntArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_int() ? value : nullptr;
}

bool PlainAttributeName(const std::string& name) {
  if (name.empty() || name.size() > kMaxAttributeName) return false;
  for (size_t i = 0; i < name.size(); ++i) {
    const char c = name[i];
    const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':';
    const bool more = (c >= '0' && c <= '9') || c == '-' || c == '.';
    if (!(letter || (i > 0 && more))) return false;
  }
  return true;
}

// One piece of a glob.
struct Piece {
  enum class Kind { kLiteral, kStar, kDoubleStar, kAny } kind = Kind::kLiteral;
  char c = 0;
};

}  // namespace

bool IsReadVerb(std::string_view verb) { return std::find(kReadVerbs.begin(), kReadVerbs.end(), verb) != kReadVerbs.end(); }

std::optional<Selector> ParseSelector(std::string_view word) {
  if (word.empty() || word.size() > kMaxSelector) return std::nullopt;
  for (const char c : word) {
    if (c == '\0' || c == '\n' || c == '\r') return std::nullopt;
  }
  Selector selector;
  if (word[0] == '@') {
    const std::optional<uint64_t> ref = ParseRefWord(word);
    if (!ref) return std::nullopt;
    selector.kind = Selector::Kind::kRef;
    selector.ref = *ref;
    return selector;
  }
  selector.kind = Selector::Kind::kCss;
  selector.css = std::string(word);
  return selector;
}

bool UrlMatches(std::string_view glob, std::string_view url) {
  std::vector<Piece> pieces;
  for (size_t i = 0; i < glob.size(); ++i) {
    if (glob[i] == '*' && i + 1 < glob.size() && glob[i + 1] == '*') {
      pieces.push_back({Piece::Kind::kDoubleStar, 0});
      ++i;
    } else if (glob[i] == '*') {
      pieces.push_back({Piece::Kind::kStar, 0});
    } else if (glob[i] == '?') {
      pieces.push_back({Piece::Kind::kAny, 0});
    } else {
      pieces.push_back({Piece::Kind::kLiteral, glob[i]});
    }
  }
  // match[j]: the pieces so far match the first j characters of the address.
  std::vector<bool> match(url.size() + 1, false);
  match[0] = true;
  for (const Piece& piece : pieces) {
    std::vector<bool> next(url.size() + 1, false);
    switch (piece.kind) {
      case Piece::Kind::kDoubleStar:
        next[0] = match[0];
        for (size_t j = 1; j <= url.size(); ++j) next[j] = match[j] || next[j - 1];
        break;
      case Piece::Kind::kStar:
        next[0] = match[0];
        for (size_t j = 1; j <= url.size(); ++j) next[j] = match[j] || (next[j - 1] && url[j - 1] != '/');
        break;
      case Piece::Kind::kAny:
        for (size_t j = 1; j <= url.size(); ++j) next[j] = match[j - 1] && url[j - 1] != '/';
        break;
      case Piece::Kind::kLiteral:
        for (size_t j = 1; j <= url.size(); ++j) next[j] = match[j - 1] && url[j - 1] == piece.c;
        break;
    }
    match = std::move(next);
  }
  return match[url.size()];
}

bool IsReadableAttribute(std::string_view name) {
  std::string lowered(name);
  for (char& c : lowered) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  if (lowered.starts_with("aria-")) return lowered.size() > 5 && lowered != "aria-valuenow" && lowered != "aria-valuetext" && lowered != "aria-describedby";
  size_t at = 0;
  while (at <= kReadableAttributes.size()) {
    size_t end = kReadableAttributes.find('|', at);
    if (end == std::string_view::npos) end = kReadableAttributes.size();
    if (kReadableAttributes.substr(at, end - at) == lowered) return true;
    at = end + 1;
  }
  return false;
}

namespace {

// The grammar of a selector a script may use, parsed and not scanned: what is not in it is refused. See RefusedSelector.
class SelectorParser {
 public:
  explicit SelectorParser(std::string_view css) : s_(css) {}

  // Nothing when the selector is in the grammar, else why not.
  std::optional<std::string> Run() {
    if (s_.size() > kMaxCssSelector) return std::string("A selector is at most " + std::to_string(kMaxCssSelector) + " bytes.");
    if (s_.find('\\') != std::string_view::npos) return std::string("A selector has no CSS escapes.");
    if (!List()) return why_.empty() ? std::string("That selector is not one a script may use.") : why_;
    return std::nullopt;
  }

 private:
  bool No(std::string why) {
    if (why_.empty()) why_ = std::move(why);
    return false;
  }
  bool End() const { return i_ >= s_.size(); }
  char Peek() const { return End() ? '\0' : s_[i_]; }
  static bool Space(char c) { return c == ' ' || c == '\t' || c == '\f'; }
  size_t SkipSpace() {
    const size_t before = i_;
    while (!End() && Space(s_[i_])) ++i_;
    return i_ - before;
  }
  static bool Letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
  static bool Digit(char c) { return c >= '0' && c <= '9'; }
  static bool High(char c) { return static_cast<unsigned char>(c) >= 0x80; }
  static bool NameStart(char c) { return Letter(c) || c == '_' || High(c); }
  static bool NameChar(char c) { return NameStart(c) || Digit(c) || c == '-'; }

  // An identifier: it starts with a letter, "_" or "-" (then not a digit), and has letters, digits, "-" and "_".
  bool Ident(std::string* out) {
    const size_t start = i_;
    if (Peek() == '-') {
      ++i_;
      if (!(NameStart(Peek()) || Peek() == '-')) {
        i_ = start;
        return false;
      }
    } else if (!NameStart(Peek())) {
      return false;
    }
    while (!End() && NameChar(Peek())) ++i_;
    if (out) {
      out->assign(s_.substr(start, i_ - start));
      for (char& c : *out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return true;
  }

  bool List() {
    SkipSpace();
    for (;;) {
      if (!Complex()) return No("A selector names something: a type, #id, .class, [attribute] or a few pseudo-classes.");
      SkipSpace();
      if (Peek() != ',') break;
      ++i_;
      SkipSpace();
    }
    if (!End()) return No(Unexpected());
    return true;
  }

  std::string Unexpected() const {
    switch (Peek()) {
      case '/':
        return "A selector has no comments.";
      case '|':
        return "A selector has no namespaces.";
      case ':':
        return "That pseudo-class is not one a script may use.";
      default:
        return "That selector is not one a script may use.";
    }
  }

  bool Complex() {
    if (!Compound()) return false;
    for (;;) {
      const size_t spaces = SkipSpace();
      const char c = Peek();
      if (c == '>' || c == '+' || c == '~') {
        ++i_;
        SkipSpace();
        if (!Compound()) return false;
      } else if (spaces > 0 && !End() && c != ',') {
        if (!Compound()) return false;
      } else {
        return true;
      }
    }
  }

  bool Compound() {
    bool any = false;
    if (Peek() == '*') {
      ++i_;
      any = true;
    } else if (NameStart(Peek()) || Peek() == '-') {
      if (!Ident(nullptr)) return false;
      any = true;
    }
    for (;;) {
      const char c = Peek();
      if (c == '#' || c == '.') {
        ++i_;
        if (!Ident(nullptr)) return No("A # or . is followed by a name.");
      } else if (c == '[') {
        if (!Attribute()) return false;
      } else if (c == ':') {
        if (!Pseudo()) return false;
      } else {
        break;
      }
      any = true;
    }
    return any;
  }

  bool Attribute() {
    ++i_;  // [
    SkipSpace();
    std::string name;
    if (!Ident(&name)) return No(Peek() == '*' || Peek() == '|' ? "A selector has no namespaces." : "An attribute selector names an attribute.");
    if (Peek() == '|' && !(i_ + 1 < s_.size() && s_[i_ + 1] == '=')) return No("A selector has no namespaces.");
    if (!IsReadableAttribute(name)) return No("The attribute " + name + " is not one a script may use in a selector: they are those `get attr` may read.");
    SkipSpace();
    if (Peek() == ']') {
      ++i_;
      return true;
    }
    const char op = Peek();
    if (op == '=') {
      ++i_;
    } else if ((op == '~' || op == '|' || op == '^' || op == '$' || op == '*') && i_ + 1 < s_.size() && s_[i_ + 1] == '=') {
      i_ += 2;
    } else {
      return No("An attribute selector is [name], or [name=value] with =, ~=, |=, ^=, $= or *=.");
    }
    SkipSpace();
    if (Peek() == '"' || Peek() == '\'') {
      const char quote = Peek();
      ++i_;
      while (!End() && Peek() != quote) {
        if (Peek() == '\n' || Peek() == '\r') return No("A string in a selector is on one line.");
        ++i_;
      }
      if (End()) return No("A string in a selector is closed.");
      ++i_;
    } else if (!Ident(nullptr)) {
      return No("The value of an attribute selector is a name or a string.");
    }
    SkipSpace();
    if (Peek() == 'i' || Peek() == 'I') {
      ++i_;
      SkipSpace();
    }
    if (Peek() != ']') return No("An attribute selector ends with ].");
    ++i_;
    return true;
  }

  bool Pseudo() {
    ++i_;  // :
    if (Peek() == ':') return No("A selector has no pseudo-elements.");
    std::string name;
    if (!Ident(&name)) return No("That pseudo-class is not one a script may use.");
    static constexpr auto kPlain = std::to_array<std::string_view>({"checked", "disabled", "enabled", "first-child", "last-child", "only-child", "first-of-type", "last-of-type"});
    if (std::find(kPlain.begin(), kPlain.end(), name) != kPlain.end()) {
      if (Peek() == '(') return No("That pseudo-class takes no arguments.");
      return true;
    }
    if ((name == "nth-child" || name == "nth-of-type") && Peek() == '(') {
      ++i_;
      if (!Nth()) return No("The argument of :" + name + " is An+B, odd or even.");
      return true;
    }
    return No("The pseudo-class :" + name + " is not one a script may use. They are :checked, :disabled, :enabled, :first-child, :last-child, :only-child, :first-of-type, :last-of-type, :nth-child() and :nth-of-type().");
  }

  // `odd`, `even`, an integer, or An+B; then the closing parenthesis.
  bool Nth() {
    SkipSpace();
    std::string word;
    const size_t before = i_;
    if (Letter(Peek()) && Ident(&word) && (word == "odd" || word == "even")) {
      SkipSpace();
      if (Peek() != ')') return false;
      ++i_;
      return true;
    }
    i_ = before;
    if (Peek() == '+' || Peek() == '-') ++i_;
    size_t digits = 0;
    while (Digit(Peek())) {
      ++i_;
      ++digits;
    }
    if (digits > 9) return false;
    if (Peek() == 'n' || Peek() == 'N') {
      ++i_;
      SkipSpace();
      if (Peek() == '+' || Peek() == '-') {
        ++i_;
        SkipSpace();
        size_t more = 0;
        while (Digit(Peek())) {
          ++i_;
          ++more;
        }
        if (more == 0 || more > 9) return false;
      }
    } else if (digits == 0) {
      return false;
    }
    SkipSpace();
    if (Peek() != ')') return false;
    ++i_;
    return true;
  }

  std::string_view s_;
  size_t i_ = 0;
  std::string why_;
};

}  // namespace

std::optional<std::string> RefusedSelector(std::string_view css) { return SelectorParser(css).Run(); }

std::optional<Error> CheckReadArgs(const Request& request) {
  if (!IsReadVerb(request.verb)) return std::nullopt;
  const std::string& verb = request.verb;
  if (const std::string* selector = StringArg(request, "selector")) {
    const std::optional<Selector> parsed = ParseSelector(*selector);
    if (!parsed) {
      return BadArgs("Name an element by a CSS selector, or by a ref such as @e3 from `crescent snapshot`. It is not empty, has no line break and is at most " +
                     std::to_string(kMaxSelector) + " bytes.");
    }
    if (verb == "get.count" && parsed->kind == Selector::Kind::kRef) return BadArgs("get count takes a CSS selector, not a ref.");
    if (parsed->kind == Selector::Kind::kCss) {
      if (const std::optional<std::string> why = RefusedSelector(parsed->css)) return MakeError(ErrorCode::kBadSelector, *why);
    }
  }
  if (verb == "get.attr") {
    const std::string* name = StringArg(request, "name");
    if (!name || !PlainAttributeName(*name)) return BadArgs("An attribute's name is letters, digits, \"-\", \"_\", \".\" and \":\", and starts with a letter.");
    if (!IsReadableAttribute(*name)) return MakeError(ErrorCode::kUnsupported, "A script may not read that attribute. It may read the attributes that say what an element is, not what a person typed.");
  }
  if (verb == "eval") {
    const std::string* script = StringArg(request, "script");
    if (!script || script->empty()) return BadArgs("eval needs a script to run.");
    if (script->size() > kMaxEvalScript) return MakeError(ErrorCode::kTooLarge, "A script for eval is at most " + std::to_string(kMaxEvalScript >> 10) + " KiB.");
  }
  if (verb != "wait") return std::nullopt;

  const char* const kinds[] = {"selector", "ms", "text", "url", "load"};
  int given = 0;
  for (const char* kind : kinds) {
    if (request.args.is_object() && request.args.Has(kind)) ++given;
  }
  if (given != 1) return BadArgs("wait takes one thing to wait for: an element, a number of milliseconds, --text, --url or --load.");
  if (const Json* ms = IntArg(request, "ms"); ms && (ms->as_int() < 0 || ms->as_int() > kWaitMaxMs)) {
    return BadArgs("wait waits for at most " + std::to_string(kWaitMaxMs / 1000) + " seconds.");
  }
  if (const Json* timeout = IntArg(request, "timeout")) {
    if (timeout->as_int() < 1 || timeout->as_int() > kWaitMaxMs) return BadArgs("--timeout is from 1 to " + std::to_string(kWaitMaxMs) + " milliseconds.");
    if (IntArg(request, "ms")) return BadArgs("--timeout is for waiting on something else than a number of milliseconds.");
  }
  if (const std::string* text = StringArg(request, "text"); text && (text->empty() || text->size() > kMaxWaitText)) {
    return BadArgs("--text is from 1 to " + std::to_string(kMaxWaitText) + " bytes.");
  }
  if (const std::string* url = StringArg(request, "url"); url && (url->empty() || url->size() > kMaxUrlGlob)) {
    return BadArgs("--url is from 1 to " + std::to_string(kMaxUrlGlob) + " bytes.");
  }
  if (const std::string* load = StringArg(request, "load")) {
    if (*load == "networkidle") return MakeError(ErrorCode::kUnsupported, "wait --load networkidle is not in this version of Crescent.");
    if (*load != "load" && *load != "domcontentloaded") return BadArgs("--load is load or domcontentloaded.");
  }
  return std::nullopt;
}

std::optional<PictureArea> PictureAreaFor(int64_t width, int64_t height, double scale) {
  if (width < 1 || height < 1 || !std::isfinite(scale) || scale <= 0) return std::nullopt;
  const double page_width = std::ceil(static_cast<double>(width) / scale);
  const double page_height = std::ceil(static_cast<double>(height) / scale);
  const double side = kMaxPictureSide / scale;
  const double wide = std::max(1.0, std::floor(std::min(page_width, side)));
  const double high = std::max(1.0, std::floor(std::min({page_height, side, kMaxPicturePixels / (wide * scale * scale)})));
  PictureArea area;
  area.width = static_cast<int64_t>(wide);
  area.height = static_cast<int64_t>(high);
  area.cut = wide < page_width || high < page_height;
  return area;
}

Error UnknownRefError(uint64_t number) {
  return MakeError(ErrorCode::kUnknownRef,
                   RefWord(number) + " is not in this tab's last snapshot: it is from an earlier one, from another tab or session, or the page has changed since. Take a "
                                     "new snapshot with `crescent snapshot`.");
}

Error EvalNotAllowed() {
  return MakeError(ErrorCode::kEvalNotAllowed,
                   "A script runs its own code only in a throwaway session, never in your Profile, whatever is allowed. `crescent open --isolated <url>` starts one.");
}

Error SiteChangedError(const std::string& site, bool acting) {
  Error error = MakeError(ErrorCode::kSiteNotAllowed,
                          "The tab went to " + (site.empty() ? std::string("another page") : site) +
                              (acting ? " before anything was done, and that is not the site you allowed. Run the command again to be asked."
                                      : " while it was read, and that is not the site you allowed. Nothing was read. Run the command again to be asked."));
  error.site = site;
  if (!site.empty()) error.grant = (acting ? "page.act:" : "page.read:") + site;
  return error;
}

Reply FinishRead(Reply reply, ReadOutcome outcome, const ReadJob& job, PageSessions& sessions, const std::string* site_now) {
  const auto refuse = [&reply](Error error) {
    Reply refused;
    refused.id = reply.id;
    refused.error = std::move(error);
    return refused;
  };
  if (!reply.ok) return reply;
  if (outcome.error) return refuse(std::move(*outcome.error));
  // A pause names no tab.
  if (job.live.empty()) {
    reply.data = std::move(outcome.data);
    return reply;
  }
  const PageSession* const holder = sessions.HolderOf(job.live);
  SessionTab* const tab = sessions.TabOf(job.live);
  // What a script gave back came from the page it was sent to, and may well have sent the tab elsewhere.
  if (job.verb == "eval") {
    reply.data = std::move(outcome.data);
    if (!tab || !holder || holder->serial != job.session || !site_now) {
      reply.data.Set("tabClosed", true);
    } else if (tab->document != job.document) {
      reply.data.Set("navigated", true);
      reply.data.Set("refsValid", false);
    }
    return reply;
  }
  // In a throwaway session no site was asked about, and none is refused.
  const bool any_site = IsIsolatedPlace(job.profile_dir);
  // An act that was done is said to be done, with what it did to the tab: the page has another document, another site, or is gone.
  if (outcome.acted) {
    Json data = std::move(outcome.data);
    if (const Json* named = reply.data.is_object() ? reply.data.Get("tab") : nullptr) data.Set("tab", *named);
    if (!site_now || !tab || !holder || holder->serial != job.session) {
      data.Set("tabClosed", true);
    } else if (!any_site && *site_now != job.site) {
      data.Set("navigated", true);
      data.Set("site", *site_now);
      data.Set("refsValid", false);
    } else if (tab->document != job.document) {
      data.Set("navigated", true);
      data.Set("refsValid", false);
    }
    reply.data = std::move(data);
    return reply;
  }
  if (!holder || !tab || holder->serial != job.session || !site_now) return refuse(MakeError(ErrorCode::kTabGone, "The session no longer has the tab."));
  // Only what was read on the site that was allowed is given.
  if (!any_site && *site_now != job.site) return refuse(SiteChangedError(*site_now));
  // The page has another document: what was read belongs to the one that is gone, and a ref of the old one is none. So does a `wait`, but for one that waits for
  // an address, which is for another page by its nature.
  if (tab->document != job.document && !(job.verb == "wait" && !job.url.empty())) {
    if (job.ref) return refuse(UnknownRefError(job.ref->number));
    return refuse(MakeError(ErrorCode::kNavigationFailed, "The page changed while it was read. Run the command again."));
  }
  if (!outcome.snapshot) {
    reply.data = std::move(outcome.data);
    return reply;
  }
  SnapshotOptions options;
  options.interactive = job.interactive;
  options.first_ref = sessions.next_ref();
  options.main_frame = outcome.snapshot->main_frame;
  Snapshot snapshot = RenderSnapshot(outcome.snapshot->tree, options);
  // This snapshot's refs replace the tab's last ones, and their numbers are not used again by any tab of any session.
  sessions.SkipRefs(snapshot.refs.size());
  tab->refs = snapshot.refs;
  Json refs = Json::MakeObject();
  for (const SnapshotRef& ref : snapshot.refs) {
    Json item = Json::MakeObject();
    item.Set("role", ref.role);
    refs.Set("e" + std::to_string(ref.number), std::move(item));
  }
  Json data = Json::MakeObject();
  data.Set("snapshot", std::move(snapshot.text));
  data.Set("refs", std::move(refs));
  data.Set("refsValid", true);
  if (snapshot.truncated) data.Set("truncated", true);
  reply.data = std::move(data);
  return reply;
}

std::span<const ReadFunction> ReadFunctions() { return kFunctions; }

std::string_view ReadFunctionSource(std::string_view name) {
  for (const ReadFunction& function : kFunctions) {
    if (function.name == name) return function.source;
  }
  return std::string_view();
}

}  // namespace crescent::control
