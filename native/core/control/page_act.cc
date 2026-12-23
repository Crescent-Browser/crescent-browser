// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/control/page_act.h"

#include <algorithm>
#include <array>
#include <utility>

#include "native/core/control/page_reader.h"

namespace crescent::control {

namespace {

constexpr auto kActVerbs = std::to_array<std::string_view>({"click", "dblclick", "fill", "type", "press", "hover", "focus", "select", "check", "uncheck", "scroll",
                                                            "scrollintoview", "find.role", "find.text", "find.label", "find.placeholder", "find.testid"});
constexpr auto kFindActions = std::to_array<std::string_view>({"click", "dblclick", "fill", "type", "hover", "focus", "check", "uncheck"});

// ---- Fixed functions ----

// `up` goes from a node to what it is drawn in: a slot, a parent, a shadow root's host, and for a `::before` or the like (which the browser's hit test gives
// back as such) the element it belongs to.
// Every property of a node or the document is read through the accessor on its interface: a form (and the document) answers a name of its own with the control
// that has that name, so `form.tagName` or `document.activeElement` may be whatever the page put there. In a page, a name no interface has is nothing at all.
#define CRESCENT_ACT_PROP                                                                                                                                       \
  "var REAL=typeof Node==='function';"                                                                                                                          \
  "function P(o,n){for(var p=Object.getPrototypeOf(o);p&&p!==Object.prototype;p=Object.getPrototypeOf(p)){var d=Object.getOwnPropertyDescriptor(p,n);"            \
  "if(d){if(d.get)return d.get.call(o);return typeof d.value==='function'?d.value.bind(o):d.value;}}return REAL?undefined:o[n];}"                                   \
  "function A(e,n){var g=P(e,'getAttribute');return g?g(n):null;}"                                                                                              \
  "function T(e){return String(P(e,'tagName')||'').toLowerCase();}"                                                                                             \
  "function Y(e){return String(P(e,'type')||'').toLowerCase();}"                                                                                                \
  "function up(n){var p=P(n,'assignedSlot')||P(n,'parentNode');if(p)return p;return P(n,'nodeType')===11?P(n,'host'):P(n,'element')||null;}"

// Whether an element is one a script does not write into: a password, a one-time code, a payment field, a field the page masks. A false refusal is acceptable.
#define CRESCENT_ACT_SECRET                                                                                                                                    \
  "function sec(e){var t=T(e),y=Y(e);"                                                                                                                         \
  "if(t==='input'&&(y==='password'||y==='hidden'))return true;"                                                                                                \
  "var ac=String(A(e,'autocomplete')||'').toLowerCase().split(/\\s+/);"                                                                                        \
  "for(var i=0;i<ac.length;i++){if(/^(current-password|new-password|one-time-code|webauthn|cc-.*|transaction-.*)$/.test(ac[i]))return true;}"                  \
  "var c=getComputedStyle(e);if(c.webkitTextSecurity&&c.webkitTextSecurity!=='none')return true;"                                                              \
  "var s=['name','id','placeholder','aria-label','autocomplete'].map(function(a){return A(e,a)||'';}).join(' ').toLowerCase();"                                \
  "return /password|passwd|passcode|passphrase|pwd|\\botp\\b|one.?time|secret|token|cvv|cvc|iban|card.?(num|no\\b|holder|exp|code)|cc.?(num|no\\b|exp|csc)|credit.?card|security.?code|\\bpin\\b/.test(s);}"

// What opens a chooser or a menu of the browser's own.
#define CRESCENT_ACT_POPUP                                                                                                                                     \
  "function pop(e){if(T(e)==='label'&&P(e,'control'))e=P(e,'control');var t=T(e);return t==='select'||(t==='input'&&Y(e)==='color');}"
#define CRESCENT_ACT_FILE                                                                                                                                      \
  "function fil(e){if(T(e)==='label'&&P(e,'control'))e=P(e,'control');return T(e)==='input'&&Y(e)==='file';}"
#define CRESCENT_ACT_FRAME "function frm(e){return /^(iframe|frame|object|embed|fencedframe)$/.test(T(e));}"
#define CRESCENT_ACT_DISABLED                                                                                                                                  \
  "function off(e){var m=P(e,'matches'),c=P(e,'closest');return !!((m&&m(':disabled'))||(c&&c('[aria-disabled=\"true\"]')));}"
// The element that has the keyboard, down through open shadow roots; and whether it may hide one that a function cannot look into (a closed shadow root): then a
// frame or a password field may be in there.
#define CRESCENT_ACT_KEYBOARD                                                                                                                                  \
  "function kbd(){var a=P(document,'activeElement');for(var s,d;a&&(s=P(a,'shadowRoot'))&&(d=P(s,'activeElement'));)a=d;return a;}"                              \
  "function blind(a){var t=T(a);return !P(a,'shadowRoot')&&(t.indexOf('-')>0||"                                                                                 \
  "(/^(article|aside|blockquote|body|div|footer|h[1-6]|header|main|nav|p|section|span)$/.test(t)&&!P(a,'isContentEditable')));}"
// Whether text put in now would go into `a`. Text put in (Input.insertText) goes where the page's selection is, which is not always where the keyboard is: on a
// button, or nowhere, it lands in the last field the selection was in. So it is only for a field, and for editable text the selection has to be inside it.
#define CRESCENT_ACT_CARET                                                                                                                                     \
  "function holds(e){var r=P(e,'getRootNode')(),g=P(r,'getSelection')||(typeof getSelection==='function'?getSelection:null),s=g&&g(),n=s&&s.anchorNode;"         \
  "return !!(n&&P(e,'contains')(n));}"                                                                                                                          \
  "function field(a){var t=T(a);if(t==='textarea'||(t==='input'&&/^(text|search|email|url|tel|number|password)$/.test(Y(a))))return !P(a,'readOnly');"            \
  "return !!P(a,'isContentEditable')&&holds(a);}"
#define CRESCENT_ACT_OWN "if(P(this,'ownerDocument')!==document||!P(this,'isConnected'))return {stale:true};"
#define CRESCENT_ACT_HELPERS CRESCENT_ACT_SECRET CRESCENT_ACT_POPUP CRESCENT_ACT_FILE CRESCENT_ACT_FRAME CRESCENT_ACT_DISABLED
// A point of the window, and the same point in the document, which is what the browser's own hit test takes.
#define CRESCENT_ACT_PLACE "function place(x,y){return {x:x,y:y,dx:Math.floor(x+(globalThis.scrollX||0)),dy:Math.floor(y+(globalThis.scrollY||0))};}"

// The element at a point, down through open shadow roots, and whether pressing there reaches `el`: it or what is inside it, or a label of it. A frame, a file
// input or a menu under the point, anywhere up the chain, is said instead.
#define CRESCENT_ACT_HIT                                                                                                                                       \
  CRESCENT_ACT_PLACE                                                                                                                                           \
  "function hit(el,x,y){var h=P(document,'elementFromPoint')(x,y);if(!h)return {covered:true};"                                                                 \
  "for(var s;(s=P(h,'shadowRoot'));){var d=P(s,'elementFromPoint')(x,y);if(!d||d===h)break;h=d;}"                                                               \
  "var reaches=false;for(var n=h;n;n=up(n)){if(n===el||(T(n)==='label'&&P(n,'control')===el))reaches=true;"                                                     \
  "if(!reaches&&frm(n))return {frame:true};}"                                                                                                                  \
  "if(!reaches)return {covered:true};"                                                                                                                         \
  "for(var m=h;m;m=up(m)){if(fil(m))return {file:true};if(frm(m))return {frame:true};if(pop(m))return {popup:true};}"                                           \
  "if(off(el))return {disabled:true};return place(x,y);}"

constexpr auto kFunctions = std::to_array<ReadFunction>({
    // What the element is, for the verb to decide on.
    {"probe",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN CRESCENT_ACT_HELPERS
     "var t=T(this),y=Y(this),ce=!!P(this,'isContentEditable');"
     "var field=t==='textarea'||(t==='input'&&/^(text|search|email|url|tel|number|password)$/.test(y));var r=String(A(this,'role')||'');"
     "var box=(t==='input'&&(y==='checkbox'||y==='radio'))||r==='checkbox'||r==='radio'||r==='switch';"
     "return {type:y,disabled:off(this),readonly:!!(P(this,'readOnly')||A(this,'aria-readonly')==='true'),text:field||ce,"
     "multiline:t==='textarea'||ce,secret:sec(this),file:fil(this),frame:frm(this),popup:pop(this),select:t==='select',checkable:box,radio:y==='radio'||r==='radio',"
     "checked:(t==='input'&&(y==='checkbox'||y==='radio'))?!!P(this,'checked'):A(this,'aria-checked')==='true'};}"},
    // Where to press: the middle of the first part of the element that is on the screen, and what is there.
    {"point",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN CRESCENT_ACT_HELPERS CRESCENT_ACT_HIT
     "if(getComputedStyle(this).visibility==='hidden')return {hidden:true};var r=P(this,'getClientRects')();"
     "for(var i=0;i<r.length;i++){var x0=Math.max(r[i].left,0),x1=Math.min(r[i].right,innerWidth),y0=Math.max(r[i].top,0),y1=Math.min(r[i].bottom,innerHeight);"
     "if(x1-x0>=1&&y1-y0>=1)return hit(this,Math.floor((x0+x1)/2),Math.floor((y0+y1)/2));}return {hidden:true};}"},
    // The same point, looked at again: what the pointer or a press brought up, or a move, is seen before the next event of the pointer.
    {"recheck", "function(x,y){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN CRESCENT_ACT_HELPERS CRESCENT_ACT_HIT "return hit(this,x,y);}"},
    // `this` is what the browser's own hit test found, which may be inside a closed shadow root: from there up, is there a frame, and (when a press is meant for
    // `el`) a file input, a menu, or a way to `el` at all.
    {"under",
     "function(el){" CRESCENT_ACT_PROP CRESCENT_ACT_POPUP CRESCENT_ACT_FILE CRESCENT_ACT_FRAME
     "var reaches=!el;for(var n=this;n;n=up(n)){if(el&&(n===el||(T(n)==='label'&&P(n,'control')===el)))reaches=true;"
     "if(P(n,'nodeType')===1){if(frm(n))return {frame:true};if(el){if(fil(n))return {file:true};if(pop(n))return {popup:true};}}}"
     "return reaches?{}:{covered:true};}"},
    // Whether the keyboard is in the element, and it is still not a secret one.
    {"focus_check",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN CRESCENT_ACT_SECRET CRESCENT_ACT_FRAME CRESCENT_ACT_KEYBOARD CRESCENT_ACT_CARET
     "var a=kbd();var inside=!!(a&&a!==this&&P(this,'isContentEditable')&&P(a,'isContentEditable')&&P(this,'contains')(a)&&!frm(a)&&!blind(a));"
     "return {same:(a===this||inside)&&(!P(this,'isContentEditable')||holds(this)),secret:sec(this)||!!(a&&sec(a))};}"},
    // `fill`: everything in the field is selected, so that what is written takes its place.
    {"select_all",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN
     "if(P(this,'isContentEditable')){var r=P(document,'createRange')();r.selectNodeContents(this);var s=getSelection();s.removeAllRanges();s.addRange(r);"
     "return {empty:!P(this,'textContent')};}P(this,'select')();var v=P(this,'validity');return {empty:!P(this,'value')&&!(v&&v.badInput)};}"},
    // `type`: the caret is put at the end. A field with no caret a function can set is told to press End.
    {"caret_end",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN
     "if(P(this,'isContentEditable')){var r=P(document,'createRange')();r.selectNodeContents(this);r.collapse(false);var s=getSelection();"
     "s.removeAllRanges();s.addRange(r);return {end:false};}try{var set=P(this,'setSelectionRange');if(set){var n=String(P(this,'value')).length;set(n,n);"
     "return {end:false};}}catch(e){}return {end:true};}"},
    // `select`: by the option's value, else by its text. It says what changed as the browser does when a person chooses.
    {"select_option",
     "function(v){" CRESCENT_ACT_PROP CRESCENT_ACT_OWN CRESCENT_ACT_DISABLED
     "var o=P(this,'options'),n=o.length,i=-1,k,t0=performance.now(),seen=0;"
     "function step(){return !(++seen>200000||(seen%256===0&&performance.now()-t0>1000));}"
     "for(k=0;k<n;k++){if(!step())return {over:true};if(P(o[k],'value')===v){i=k;break;}}"
     "if(i<0){for(k=0;k<n;k++){if(!step())return {over:true};if(P(o[k],'label')===v||String(P(o[k],'text')).replace(/\\s+/g,' ').trim()===v){i=k;break;}}}"
     "if(i<0)return {none:true};var chosen=o[i],group=P(chosen,'parentNode');if(off(chosen)||(group&&P(group,'disabled')))return {disabled:true};"
     "if(P(chosen,'selected')&&P(this,'selectedOptions').length===1)return {changed:false};this.selectedIndex=i;var send=P(this,'dispatchEvent');"
     "send(new Event('input',{bubbles:true,composed:true}));send(new Event('change',{bubbles:true}));return {changed:true};}"},
    // On the page's own global: where `press` would go.
    {"focused",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_SECRET CRESCENT_ACT_POPUP CRESCENT_ACT_FILE CRESCENT_ACT_FRAME CRESCENT_ACT_KEYBOARD CRESCENT_ACT_CARET
     "var a=kbd(),b=P(document,'body');if(!a||a===b){var m=b&&P(b,'matches');return m&&m(':focus')&&blind(b)?{hidden:true}:{};}"
     "return {secret:sec(a),file:fil(a),frame:frm(a),popup:pop(a),hidden:blind(a),text:field(a)};}"},
    // A point of the window that is not over a frame, for the wheel.
    {"scroll_point",
     "function(){" CRESCENT_ACT_PROP CRESCENT_ACT_FRAME CRESCENT_ACT_PLACE
     "var w=innerWidth,h=innerHeight,c=[[0.5,0.5],[0.25,0.25],[0.75,0.25],[0.25,0.75],[0.75,0.75]];"
     "for(var i=0;i<c.length;i++){var x=Math.floor(w*c[i][0]),y=Math.floor(h*c[i][1]),e=P(document,'elementFromPoint')(x,y);if(!e||!frm(e))return place(x,y);}"
     "return {frame:true};}"},
    // `find`: the elements that match, the ones on screen first; `n` says how many there are. `text` leaves out what a person typed. The page is walked once; every
    // step counts against one budget, and each element's text is made once.
#define CRESCENT_ACT_MATCH                                                                                                                                     \
  CRESCENT_ACT_PROP                                                                                                                                            \
  "var t0=performance.now(),seen=0,over=false;"                                                                                                                 \
  "function step(){if(++seen>200000||(seen%256===0&&performance.now()-t0>1000))over=true;return !over;}"                                                         \
  "function norm(s){return String(s||'').replace(/\\s+/g,' ').trim();}"                                                                                         \
  "function m(s){s=norm(s);return exact?s===q:s.toLowerCase().indexOf(q.toLowerCase())!==-1;}"                                                                  \
  "var skip=/^(script|style|noscript|template|textarea|select|input|option|optgroup|datalist)$/,texts=new Map(),labelled=new Map();"                              \
  "function txt(e){var out=texts.get(e);if(out!==undefined)return out;out='';if(step()&&!skip.test(T(e))&&!P(e,'isContentEditable')){"                           \
  "var c=getComputedStyle(e);if(c.display!=='none'){for(var k=P(e,'firstChild');k&&!over&&out.length<=4096;k=P(k,'nextSibling')){var y=P(k,'nodeType');"          \
  "if(y===3){if(step())out+=P(k,'nodeValue');}else if(y===1)out+=txt(k);}if(c.display!=='inline'&&c.display!=='contents')out=' '+out+' ';}}"                     \
  "if(out.length>4098)out=out.slice(0,4098);texts.set(e,out);return out;}"                                                                                       \
  "function byId(e){var s=A(e,'aria-labelledby');if(!s)return '';var get=P(P(e,'getRootNode')(),'getElementById'),ids=s.split(/\\s+/),o='';"                      \
  "for(var i=0;get&&i<ids.length&&o.length<=4096&&step();i++){var l=get(ids[i]);o+=(i?' ':'')+(l?txt(l):'');}return o;}"                                          \
  "function labels(e){var o=[],l=labelled.get(e);for(var i=0;l&&i<l.length&&step();i++)o.push(txt(l[i]));var a=byId(e);if(a)o.push(a);"                           \
  "var b=A(e,'aria-label');if(b)o.push(b);return o;}"                                                                                                           \
  "function inputButton(e){return T(e)==='input'&&/^(button|submit|reset)$/.test(Y(e))?P(e,'value'):'';}"                                                       \
  "function role(e){var r=A(e,'role');if(r)return r.trim().split(/\\s+/)[0].toLowerCase();var t=T(e),y=Y(e);"                                                    \
  "if(t==='button'||t==='summary')return 'button';if(t==='a'||t==='area')return A(e,'href')!==null?'link':'';"                                                   \
  "if(t==='input'){if(/^(button|submit|reset|image)$/.test(y))return 'button';if(y==='checkbox'||y==='radio')return y;if(y==='range')return 'slider';"          \
  "if(y==='number')return 'spinbutton';if(y==='search')return P(e,'list')?'combobox':'searchbox';if(/^(text|email|url|tel)$/.test(y))return P(e,'list')?'combobox':'textbox';return '';}" \
  "if(t==='textarea')return 'textbox';if(t==='select')return (P(e,'multiple')||P(e,'size')>1)?'listbox':'combobox';if(t==='option')return 'option';"              \
  "if(/^h[1-6]$/.test(t))return 'heading';if(t==='img')return A(e,'alt')===''?'presentation':'img';if(t==='li')return 'listitem';"                               \
  "if(t==='ul'||t==='ol')return 'list';if(t==='nav')return 'navigation';if(t==='main')return 'main';if(t==='dialog')return 'dialog';"                           \
  "if(t==='table')return 'table';if(t==='tr')return 'row';if(t==='td')return 'cell';if(t==='th')return 'columnheader';if(t==='form')return 'form';"             \
  "return P(e,'isContentEditable')&&A(e,'contenteditable')!==null?'textbox':'';}"                                                                               \
  "function accName(e){var a=byId(e)||A(e,'aria-label');if(a)return a;if(labelled.get(e))return labels(e).join(' ');"                                            \
  "return A(e,'alt')||inputButton(e)||txt(e)||A(e,'title')||A(e,'placeholder')||'';}"                                                                           \
  "function is(e){if(by==='role')return role(e)===q.toLowerCase()&&(!name||(exact?norm(accName(e))===name:norm(accName(e)).toLowerCase().indexOf(name.toLowerCase())!==-1));" \
  "if(by==='placeholder')return A(e,'placeholder')!==null&&m(A(e,'placeholder'));"                                                                               \
  "if(by==='testid')return A(e,'data-testid')===q;"                                                                                                             \
  "if(by==='label')return labels(e).some(m);"                                                                                                                  \
  "var b=inputButton(e);return m(b||txt(e));}"                                                                                                                  \
  "var list=[],above=[],todo=[[document,-1]];"                                                                                                                  \
  "while(todo.length&&!over){var at=todo.pop(),kids=P(at[0],'children');for(var i=0;kids&&i<kids.length&&step();i++){var e=kids[i];"                              \
  "if(/^(script|style|noscript|template|head)$/.test(T(e)))continue;var j=list.push(e)-1;above.push(at[1]);todo.push([e,j]);"                                     \
  "var sr=P(e,'shadowRoot');if(sr)todo.push([sr,j]);if(T(e)==='label'){var c=P(e,'control');if(c){var had=labelled.get(c);if(had)had.push(e);else labelled.set(c,[e]);}}}}" \
  "var all=[],inner=[];for(var x=list.length-1;x>=0&&step();x--){var found=is(list[x]);if(found&&!(by==='text'&&inner[x]))all.push(list[x]);"                     \
  "if((found||inner[x])&&above[x]>=0)inner[above[x]]=true;}all.reverse();"                                                                                       \
  "var shown=all.filter(function(e){return P(e,'getClientRects')().length>0&&getComputedStyle(e).visibility!=='hidden';});if(shown.length)all=shown;"
    {"find_count", "function(by,q,name,exact){" CRESCENT_ACT_MATCH "return {n:all.length,over:over};}"},
    {"find_element", "function(by,q,name,exact){" CRESCENT_ACT_MATCH "return all.length===1&&!over?all[0]:null;}"},
});

#undef CRESCENT_ACT_MATCH
#undef CRESCENT_ACT_HIT
#undef CRESCENT_ACT_PLACE
#undef CRESCENT_ACT_HELPERS
#undef CRESCENT_ACT_OWN
#undef CRESCENT_ACT_CARET
#undef CRESCENT_ACT_KEYBOARD
#undef CRESCENT_ACT_DISABLED
#undef CRESCENT_ACT_FRAME
#undef CRESCENT_ACT_FILE
#undef CRESCENT_ACT_POPUP
#undef CRESCENT_ACT_SECRET
#undef CRESCENT_ACT_PROP

const std::string* StringArg(const Request& request, const char* key) {
  if (!request.args.is_object()) return nullptr;
  const Json* value = request.args.Get(key);
  return value && value->is_string() ? &value->as_string() : nullptr;
}

Error BadArgs(std::string message) { return MakeError(ErrorCode::kBadArgs, std::move(message)); }
Error Unsupported(std::string message) { return MakeError(ErrorCode::kUnsupported, std::move(message)); }

struct Named {
  std::string_view name;
  std::string_view key;
  int vk;
  std::string_view text;
};
constexpr auto kNamedKeys = std::to_array<Named>({
    {"Enter", "Enter", 13, "\r"},        {"Tab", "Tab", 9, ""},              {"Escape", "Escape", 27, ""},         {"Esc", "Escape", 27, ""},
    {"Backspace", "Backspace", 8, ""},   {"Delete", "Delete", 46, ""},       {"Space", " ", 32, " "},              {"Home", "Home", 36, ""},
    {"End", "End", 35, ""},              {"PageUp", "PageUp", 33, ""},       {"PageDown", "PageDown", 34, ""},     {"ArrowLeft", "ArrowLeft", 37, ""},
    {"ArrowUp", "ArrowUp", 38, ""},      {"ArrowRight", "ArrowRight", 39, ""}, {"ArrowDown", "ArrowDown", 40, ""},
});

bool SameWord(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, [](char x, char y) { return (x >= 'A' && x <= 'Z' ? x + 32 : x) == (y >= 'A' && y <= 'Z' ? y + 32 : y); });
}

// The bytes of the UTF-8 sequence that starts at `text[0]`, or 0 when it is broken.
size_t SequenceLength(std::string_view text) {
  if (text.empty()) return 0;
  const unsigned char lead = static_cast<unsigned char>(text[0]);
  size_t length = 0;
  uint32_t point = 0;
  if (lead < 0x80) return 1;
  if ((lead & 0xE0) == 0xC0) {
    length = 2;
    point = lead & 0x1F;
  } else if ((lead & 0xF0) == 0xE0) {
    length = 3;
    point = lead & 0x0F;
  } else if ((lead & 0xF8) == 0xF0) {
    length = 4;
    point = lead & 0x07;
  } else {
    return 0;
  }
  if (text.size() < length) return 0;
  for (size_t i = 1; i < length; ++i) {
    const unsigned char next = static_cast<unsigned char>(text[i]);
    if ((next & 0xC0) != 0x80) return 0;
    point = (point << 6) | (next & 0x3F);
  }
  constexpr std::array<uint32_t, 5> kSmallest = {0, 0, 0x80, 0x800, 0x10000};
  if (point < kSmallest[length] || point > 0x10FFFF || (point >= 0xD800 && point < 0xE000)) return 0;
  return length;
}

}  // namespace

bool IsActVerb(std::string_view verb) { return std::find(kActVerbs.begin(), kActVerbs.end(), verb) != kActVerbs.end(); }
bool IsFindAction(std::string_view action) { return std::find(kFindActions.begin(), kFindActions.end(), action) != kFindActions.end(); }

std::optional<KeyStroke> CharStroke(std::string_view character) {
  if (character.empty() || SequenceLength(character) != character.size()) return std::nullopt;
  KeyStroke stroke;
  if (character == "\n") {
    stroke.key = stroke.code = "Enter";
    stroke.text = "\r";
    stroke.windows_virtual_key = 13;
    return stroke;
  }
  const char first = character[0];
  if (static_cast<unsigned char>(first) < 0x20 || first == 0x7F) return std::nullopt;
  stroke.key = std::string(character);
  stroke.text = stroke.key;
  if (first >= 'a' && first <= 'z') {
    stroke.windows_virtual_key = first - 'a' + 'A';
    stroke.code = std::string("Key") + static_cast<char>(first - 'a' + 'A');
  } else if (first >= 'A' && first <= 'Z') {
    stroke.windows_virtual_key = first;
    stroke.code = std::string("Key") + first;
    stroke.shift = true;
  } else if (first >= '0' && first <= '9') {
    stroke.windows_virtual_key = first;
    stroke.code = std::string("Digit") + first;
  } else if (first == ' ') {
    stroke.windows_virtual_key = 32;
    stroke.code = "Space";
  }
  return stroke;
}

ParsedKey ParseKey(std::string_view word) {
  ParsedKey parsed;
  bool shift = false;
  // Everything before the last "+" is a modifier; a lone "+" is the key.
  for (size_t plus = word.find('+'); plus != std::string_view::npos && plus + 1 < word.size(); plus = word.find('+')) {
    const std::string_view modifier = word.substr(0, plus);
    if (!SameWord(modifier, "Shift")) {
      if (SameWord(modifier, "Control") || SameWord(modifier, "Ctrl") || SameWord(modifier, "Meta") || SameWord(modifier, "Command") || SameWord(modifier, "Cmd") ||
          SameWord(modifier, "Alt") || SameWord(modifier, "Option")) {
        parsed.error = Unsupported("A key with Control, Command or Alt is a shortcut of the browser or the system, and a script does not press one.");
      } else {
        parsed.error = BadArgs("press takes a key such as Enter, Tab or a, with Shift+ before it when you want Shift.");
      }
      return parsed;
    }
    shift = true;
    word.remove_prefix(plus + 1);
  }
  for (const Named& named : kNamedKeys) {
    if (!SameWord(word, named.name)) continue;
    KeyStroke stroke;
    stroke.key = std::string(named.key);
    stroke.code = named.key == " " ? std::string("Space") : std::string(named.key);
    stroke.text = std::string(named.text);
    stroke.windows_virtual_key = named.vk;
    stroke.shift = shift;
    parsed.stroke = std::move(stroke);
    return parsed;
  }
  if (word.size() >= 2 && word.size() <= 3 && (word[0] == 'F' || word[0] == 'f') && word[1] >= '1' && word[1] <= '9') {
    parsed.error = Unsupported("The function keys are shortcuts of the browser or the system, and a script does not press them.");
    return parsed;
  }
  if (word != "\n") parsed.stroke = CharStroke(word);
  if (!parsed.stroke) {
    parsed.error = BadArgs("press takes one key: Enter, Tab, Escape, Backspace, Delete, Space, Home, End, PageUp, PageDown, an arrow or one character.");
    return parsed;
  }
  if (shift) {
    parsed.stroke->shift = true;
    if (parsed.stroke->text.size() == 1 && parsed.stroke->text[0] >= 'a' && parsed.stroke->text[0] <= 'z') {
      parsed.stroke->text[0] = static_cast<char>(parsed.stroke->text[0] - 'a' + 'A');
      parsed.stroke->key = parsed.stroke->text;
    }
  }
  return parsed;
}

bool SplitCharacters(std::string_view text, std::vector<std::string>* out) {
  out->clear();
  while (!text.empty()) {
    const size_t length = SequenceLength(text);
    if (length == 0) return false;
    const std::string_view one = text.substr(0, length);
    if (!CharStroke(one)) return false;
    out->emplace_back(one);
    text.remove_prefix(length);
  }
  return true;
}

bool IsNumberText(std::string_view text) {
  size_t i = 0;
  const auto digits = [&] {
    size_t n = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
      ++i;
      ++n;
    }
    return n;
  };
  if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
  size_t mantissa = digits();
  if (i < text.size() && text[i] == '.') {
    ++i;
    mantissa += digits();
  }
  if (mantissa == 0) return false;
  if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
    ++i;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
    if (digits() == 0) return false;
  }
  return i == text.size();
}

std::optional<Error> CheckActArgs(const Request& request) {
  if (!IsActVerb(request.verb)) return std::nullopt;
  const std::string& verb = request.verb;
  if (const std::string* selector = StringArg(request, "selector")) {
    const std::optional<Selector> parsed = ParseSelector(*selector);
    if (!parsed) return BadArgs("Name an element by a CSS selector, or by a ref such as @e3 from `crescent snapshot`.");
    if (parsed->kind == Selector::Kind::kCss) {
      if (const std::optional<std::string> why = RefusedSelector(parsed->css)) return MakeError(ErrorCode::kBadSelector, *why);
    }
  }
  const std::string* text = StringArg(request, "text");
  if (verb == "fill" && text && text->size() > kMaxFillText) return BadArgs("fill writes at most " + std::to_string(kMaxFillText) + " bytes.");
  if (verb == "type" && text) {
    if (text->size() > kMaxTypeText) return BadArgs("type types at most " + std::to_string(kMaxTypeText) + " bytes. fill writes more at once.");
    std::vector<std::string> characters;
    if (!SplitCharacters(*text, &characters)) return MakeError(ErrorCode::kMalformedValue, "type takes text with no control character but a line break.");
  }
  if (const std::string* value = StringArg(request, "value"); value && verb == "select" && value->size() > kMaxSelectValue) {
    return BadArgs("select takes a value of at most " + std::to_string(kMaxSelectValue) + " bytes.");
  }
  if (const std::string* key = StringArg(request, "key"); key && verb == "press") return ParseKey(*key).error;
  if (verb == "scroll") {
    const std::string* direction = StringArg(request, "direction");
    if (!direction || (*direction != "up" && *direction != "down" && *direction != "left" && *direction != "right")) return BadArgs("scroll goes up, down, left or right.");
    if (request.args.is_object()) {
      if (const Json* px = request.args.Get("px"); px && px->is_int() && (px->as_int() < 1 || px->as_int() > kScrollMaxPx)) {
        return BadArgs("scroll moves from 1 to " + std::to_string(kScrollMaxPx) + " pixels.");
      }
    }
  }
  if (!verb.starts_with("find.")) return std::nullopt;
  const std::string* query = StringArg(request, "query");
  if (!query || query->empty() || query->size() > kMaxFindQuery) return BadArgs("find looks for 1 to " + std::to_string(kMaxFindQuery) + " bytes.");
  if (const std::string* name = StringArg(request, "name"); name && name->size() > kMaxFindQuery) return BadArgs("--name is at most " + std::to_string(kMaxFindQuery) + " bytes.");
  const std::string* action = StringArg(request, "action");
  if (!action || !IsFindAction(*action)) return BadArgs("find does click, dblclick, fill, type, hover, focus, check or uncheck with what it finds.");
  const std::string* value = StringArg(request, "value");
  const bool writes = *action == "fill" || *action == "type";
  if (writes != (value != nullptr)) return BadArgs(writes ? *action + " needs the text to write." : *action + " takes no value.");
  if (value && *action == "fill" && value->size() > kMaxFillText) return BadArgs("fill writes at most " + std::to_string(kMaxFillText) + " bytes.");
  if (value && *action == "type") {
    std::vector<std::string> characters;
    if (value->size() > kMaxTypeText || !SplitCharacters(*value, &characters)) {
      return MakeError(ErrorCode::kMalformedValue, "type takes at most " + std::to_string(kMaxTypeText) + " bytes, with no control character but a line break.");
    }
  }
  return std::nullopt;
}

std::span<const ReadFunction> ActFunctions() { return kFunctions; }

std::string_view ActFunctionSource(std::string_view name) {
  for (const ReadFunction& function : kFunctions) {
    if (function.name == name) return function.source;
  }
  return std::string_view();
}

// ---- The steps (PageReader) ----

namespace {

const Json* Member(const Json& value, const char* key) { return value.is_object() ? value.Get(key) : nullptr; }
bool Said(const Json& value, const char* key) {
  const Json* member = Member(value, key);
  return member && member->is_bool() && member->as_bool();
}
int64_t NumberOf(const Json& value, const char* key) {
  const Json* member = Member(value, key);
  return member && member->is_int() ? member->as_int() : int64_t{0};
}

Error Hidden() { return MakeError(ErrorCode::kElementHidden, "The element does not show on the page. Nothing was done."); }
Error SecretError() { return MakeError(ErrorCode::kSecretField, "That is a password, code or payment field. A script does not type into it."); }
Error FileError() { return Unsupported("That opens a file chooser. A script does not choose files: the person does."); }
Error FrameError() { return Unsupported("That is a frame, and a script does not act inside one."); }
Error PopupError() { return Unsupported("That opens a menu or chooser of the browser. For a list, use `select`."); }
Error DisabledError() { return MakeError(ErrorCode::kDisabled, "The element is disabled."); }

// What the `point` and `recheck` functions say instead of a place to press.
std::optional<Error> PointRefusal(const Json& value) {
  if (Said(value, "hidden")) return Hidden();
  if (Said(value, "covered")) {
    return MakeError(ErrorCode::kElementCovered, "Something else is over the element, or it moved. Nothing was pressed. Take a new snapshot or scroll, and try again.");
  }
  if (Said(value, "file")) return FileError();
  if (Said(value, "frame")) return FrameError();
  if (Said(value, "popup")) return PopupError();
  if (Said(value, "disabled")) return DisabledError();
  return std::nullopt;
}

Json Object(std::initializer_list<std::pair<const char*, Json>> members) {
  Json object = Json::MakeObject();
  for (const auto& [key, value] : members) object.Set(key, value);
  return object;
}

}  // namespace

const std::string& PageReader::Verb() const { return job_.verb.starts_with("find.") ? job_.action : job_.verb; }

void PageReader::Report() {
  Json data = act_data_;
  const ActEffects effects = cdp_.Effects(read_);
  if (effects.new_tab) data.Set("newTab", true);
  if (effects.dialog) data.Set("dialog", true);
  if (effects.navigating) data.Set("navigating", true);
  if (!effects.download.empty()) data.Set("download", Object({{"name", Json(effects.download)}, {"state", Json("started")}}));
  if (sent_ && !landed_) data.Set("confirmed", false);
  ReadOutcome outcome;
  outcome.data = std::move(data);
  outcome.acted = true;
  Finish(std::move(outcome));
}

void PageReader::StartAct() {
  const std::string tab = job_.profile_dir + "\n" + job_.live;
  if (!cdp_.TakeTab(tab)) return Fail(MakeError(ErrorCode::kBusy, "Another command is acting on that tab. Run this one when it has answered."));
  taken_ = tab;
  cdp_.BeginAct(read_);
  // What is open before the act is the person's: a script does not type behind it, or answer it.
  if (cdp_.Effects(read_).dialog) return Fail(MakeError(ErrorCode::kBusy, "A dialog is open in that window. It is yours to answer; then run the command again."));
  if (job_.verb == "press") return ActPress();
  if (job_.verb == "scroll") return ActScroll();
  if (job_.verb.starts_with("find.")) return ActFind();
  Locate([this](std::optional<std::string> object) {
    if (!object) return Fail(MakeError(ErrorCode::kNotFound, "No element matches that selector."));
    ActElement(std::move(*object));
  });
}
void PageReader::ActInWorld(const char* function, Json arguments, std::function<void(const Json&)> then) {
  World([this, function, arguments = std::move(arguments), then = std::move(then)](int64_t context) {
    Json wrapped = Json::MakeArray();
    for (const Json& argument : arguments.items()) wrapped.Push(Object({{"value", argument}}));
    Json params = Object({{"executionContextId", Json(context)},
                          {"functionDeclaration", Json(std::string(ActFunctionSource(function)))},
                          {"arguments", std::move(wrapped)},
                          {"returnByValue", Json(true)}});
    Call("Runtime.callFunctionOn", std::move(params), [this, then](CdpReply reply) {
      if (Broken(reply)) return;
      const Json* result = Member(reply.result, "result");
      const Json* value = result ? Member(*result, "value") : nullptr;
      if (Member(reply.result, "exceptionDetails") || !value) return Fail(MakeError(ErrorCode::kInternal, "The page could not be read."));
      then(*value);
    });
  });
}

void PageReader::ActFind() {
  const std::string by = job_.verb.substr(5);
  Json arguments = Json::MakeArray();
  arguments.Push(by);
  arguments.Push(job_.query);
  arguments.Push(job_.name);
  arguments.Push(job_.exact);
  ActInWorld("find_count", arguments, [this, arguments](const Json& value) {
    if (Said(value, "over")) return Fail(MakeError(ErrorCode::kTooLarge, "The page is too large to search. Use a ref or a CSS selector."));
    const int64_t n = NumberOf(value, "n");
    if (n == 0) return Fail(MakeError(ErrorCode::kNotFound, "No element matches."));
    if (n > 1) return Fail(MakeError(ErrorCode::kAmbiguous, std::to_string(n) + " elements match. Say more (--name, --exact), or use a ref of `crescent snapshot`."));
    World([this, arguments](int64_t context) {
      Json wrapped = Json::MakeArray();
      for (const Json& argument : arguments.items()) wrapped.Push(Object({{"value", argument}}));
      Json params = Object({{"executionContextId", Json(context)},
                            {"functionDeclaration", Json(std::string(ActFunctionSource("find_element")))},
                            {"arguments", std::move(wrapped)},
                            {"returnByValue", Json(false)},
                            {"objectGroup", Json(group_)}});
      made_objects_ = true;
      Call("Runtime.callFunctionOn", std::move(params), [this](CdpReply reply) {
        if (Broken(reply)) return;
        const Json* result = Member(reply.result, "result");
        const Json* object = result ? Member(*result, "objectId") : nullptr;
        if (!object || !object->is_string()) return Fail(MakeError(ErrorCode::kNotFound, "The element is gone. Nothing was done."));
        ActElement(object->as_string());
      });
    });
  });
}

void PageReader::CallAct(const std::string& object, const char* function, Json arguments, std::function<void(const Json&)> then) {
  Json wrapped = Json::MakeArray();
  for (const Json& argument : arguments.items()) wrapped.Push(Object({{"value", argument}}));
  Json params = Object({{"objectId", Json(object)},
                        {"functionDeclaration", Json(std::string(ActFunctionSource(function)))},
                        {"arguments", std::move(wrapped)},
                        {"returnByValue", Json(true)}});
  Call("Runtime.callFunctionOn", std::move(params), [this, then = std::move(then)](CdpReply reply) {
    if (Broken(reply)) return;
    const Json* result = Member(reply.result, "result");
    const Json* value = result ? Member(*result, "value") : nullptr;
    if (Member(reply.result, "exceptionDetails") || !value) return Fail(MakeError(ErrorCode::kInternal, "The page could not be read."));
    // A node that left the page, or moved into another document: a ref that is none. After the input, the page took it away, and what became of it is not known.
    if (Said(*value, "stale")) return sent_ ? Report() : Fail(MovedError());
    then(*value);
  });
}

bool PageReader::StillAllowed() const { return !job_.allowed || job_.allowed(); }

void PageReader::Revoked() {
  if (sent_) return Report();
  Fail(MakeError(ErrorCode::kGrantRequired, "The permission for this site was taken back. Nothing was done."));
}

void PageReader::CheckAllowed() {
  if (!finished_ && IsActVerb(job_.verb) && !StillAllowed()) Revoked();
}

bool PageReader::KeyboardHere() { return cdp_.FocusInMainFrame(read_); }

// One message that changes the page. Everything up to the first of them refuses; after it, a page that moved on is what the act did, and nothing is sent again.
// Each is sent only while the grant is held, the tab is there and no dialog is open.
void PageReader::SendInput(const std::string& method, Json params, bool last, std::function<void(const CdpReply&)> then) {
  if (finished_ || !Guard(nullptr)) return;
  if (!StillAllowed()) return Revoked();
  const ActEffects effects = cdp_.Effects(read_);
  if (effects.gone) return sent_ ? Report() : Fail(MakeError(ErrorCode::kTabGone, "The tab is gone."));
  if (effects.dialog) return sent_ ? Report() : Fail(MakeError(ErrorCode::kBusy, "A dialog is open in that window. It is yours to answer; then run the command again."));
  const bool keys = method == "Input.dispatchKeyEvent" || method == "Input.insertText";
  if (keys && !KeyboardHere()) {
    const Error elsewhere = MakeError(ErrorCode::kUnsupported, "The keyboard is in a frame, and a script does not type into one.");
    return sent_ ? Report() : Fail(elsewhere);
  }
  const bool first = !sent_;
  sent_ = true;
  if (last) final_ = true;
  Call(method, std::move(params), [this, last, method, then = std::move(then)](CdpReply reply) {
    if (!reply.ok) {
      if (reply.gone || reply.moved) return Report();
      if (method == "DOM.focus") return Fail(MakeError(ErrorCode::kNotEditable, "That element cannot take the keyboard."));
      return Fail(MakeError(ErrorCode::kInternal, "The page did not take the input."));
    }
    if (last) landed_ = true;
    then(reply);
  });
  if (first && !finished_) Watch();
}

void PageReader::Input(const std::string& method, Json params, bool last, std::function<void()> then) {
  SendInput(method, std::move(params), last, [then = std::move(then)](const CdpReply&) { then(); });
}

// A dialog the act opened holds the page's answer back: it is said, and left to the person. A grant taken back, or a tab that went, ends the act too.
void PageReader::Watch() {
  Later(kDialogPollMs, [this] {
    if (!StillAllowed()) return Revoked();
    const ActEffects effects = cdp_.Effects(read_);
    if (effects.gone) return Report();
    if (effects.dialog) {
      if (final_) landed_ = true;
      return Report();
    }
    Watch();
  });
}

void PageReader::Settle() {
  settle_from_ms_ = cdp_.NowMs();
  Later(kSettleMs, [this] { SettleStep(); });
}

void PageReader::SettleStep() {
  const ActEffects effects = cdp_.Effects(read_);
  if (effects.navigating && !effects.dialog && !effects.gone && cdp_.NowMs() - settle_from_ms_ < kSettleMaxMs) {
    Later(kSettlePollMs, [this] { SettleStep(); });
    return;
  }
  Report();
}

void PageReader::Mouse(const char* type, int64_t x, int64_t y, int64_t click_count, bool last, std::function<void()> then) {
  Json params = Object({{"type", Json(type)}, {"x", Json(x)}, {"y", Json(y)}});
  const bool press = std::string_view(type) == "mousePressed";
  if (click_count > 0) {
    params.Set("button", "left");
    params.Set("buttons", press ? int64_t{1} : int64_t{0});
    params.Set("clickCount", click_count);
  }
  // Held from the send, not from the answer: a press whose answer never comes is let go too.
  SendInput("Input.dispatchMouseEvent", std::move(params), last, [this, press, click_count, then = std::move(then)](const CdpReply&) {
    if (!press && click_count > 0) mouse_down_ = false;
    then();
  });
  if (press && !finished_) mouse_down_ = true;
}

void PageReader::LetGoAll() {
  if (read_ == 0) return;
  if (mouse_down_) {
    mouse_down_ = false;
    // A release anywhere after a press is a click on what holds both places, the whole page if nothing smaller does. A press with a count of 0, outside the
    // window, sets that count first: the release after it clicks nothing.
    for (const char* type : {"mousePressed", "mouseReleased"}) {
      cdp_.LetGo(read_, "Input.dispatchMouseEvent",
                 Object({{"type", Json(type)}, {"x", Json(int64_t{-1})}, {"y", Json(int64_t{-1})}, {"button", Json("left")},
                         {"buttons", Json(std::string_view(type) == "mousePressed" ? int64_t{1} : int64_t{0})}, {"clickCount", Json(int64_t{0})}}));
    }
  }
  if (!key_up_.is_null()) {
    Json up = std::move(key_up_);
    key_up_ = Json();
    if (KeyboardHere()) cdp_.LetGo(read_, "Input.dispatchKeyEvent", std::move(up));
  }
}

void PageReader::Stroke(const KeyStroke& stroke, bool last, std::function<void(std::function<void()>)> then_type, std::function<void()> then) {
  const auto event = [&stroke](const char* type) {
    Json params = Object({{"type", Json(type)}, {"key", Json(stroke.key)}, {"modifiers", Json(stroke.shift ? int64_t{8} : int64_t{0})}});
    if (!stroke.code.empty()) params.Set("code", stroke.code);
    if (stroke.windows_virtual_key) params.Set("windowsVirtualKeyCode", static_cast<int64_t>(stroke.windows_virtual_key));
    return params;
  };
  const Json up = event("keyUp");
  std::function<void()> after = [this, then = std::move(then)] { LetUp(then); };
  // With nothing to put in, the key going down is the act. Said before `then_type` is moved: the order of the arguments below is the compiler's.
  const bool down_is_last = last && !then_type;
  // No native key code is given: the browser then keeps the key to the page, and none of its own shortcuts or suggestion lists sees it.
  Input("Input.dispatchKeyEvent", event("rawKeyDown"), down_is_last, [then_type = std::move(then_type), after = std::move(after)] {
    if (then_type) return then_type(after);
    after();
  });
  if (!finished_) key_up_ = up;
}

// A key that moved the keyboard into a frame, or into what cannot be looked into (Tab does), is not let go there: an event would go to that frame. The page
// gets no keyup for it; the browser holds no state for a key sent this way.
void PageReader::LetUp(std::function<void()> then) {
  ActInWorld("focused", Json::MakeArray(), [this, then = std::move(then)](const Json& value) {
    if (Said(value, "frame") || Said(value, "hidden") || !KeyboardHere()) {
      key_up_ = Json();
      act_data_.Set("keyUpSent", false);
      return then();
    }
    // Held until its answer: a navigation under way refuses it here, and LetGoAll sends it then.
    Input("Input.dispatchKeyEvent", key_up_, false, [this, then] {
      key_up_ = Json();
      then();
    });
  });
}

namespace {

// Why nothing may be typed where the keyboard is, as `focused` says it.
std::optional<Error> KeyboardRefusal(const Json& value) {
  if (Said(value, "secret")) return SecretError();
  if (Said(value, "file")) return FileError();
  if (Said(value, "frame")) return FrameError();
  if (Said(value, "hidden")) return Unsupported("The keyboard is in a part of the page a script cannot see, so no key is pressed.");
  return std::nullopt;
}

}  // namespace

void PageReader::ActPress() {
  ActInWorld("focused", Json::MakeArray(), [this](const Json& value) {
    if (std::optional<Error> refused = KeyboardRefusal(value)) return Fail(std::move(*refused));
    const ParsedKey parsed = ParseKey(job_.key);
    if (!parsed.stroke) return Fail(MakeError(ErrorCode::kInternal, "That is not a key."));
    const KeyStroke stroke = *parsed.stroke;
    // Tab leaves a list and Escape closes it; any other key opens it or changes it.
    if (Said(value, "popup") && stroke.key != "Tab" && stroke.key != "Escape") return Fail(PopupError());
    std::function<void(std::function<void()>)> type;
    if (!stroke.text.empty()) {
      // What the key types is put in by a second message, after a second look: the page may have moved the keyboard, or made the field a password, on the key.
      type = [this, text = stroke.text, key = stroke.key](std::function<void()> next) {
        ActInWorld("focused", Json::MakeArray(), [this, text, key, next = std::move(next)](const Json& again) {
          std::optional<Error> refused = KeyboardRefusal(again);
          if (!refused && Said(again, "popup")) refused = PopupError();
          if (Said(again, "frame") || Said(again, "hidden")) key_up_ = Json();  // never to another frame
          if (refused) return Fail(MakeError(*ParseErrorCode(refused->code), "The key went down and the keyboard moved. Nothing was typed."));
          // Enter has no text to insert: it is a character event, which sends a form.
          // Anywhere but a field it is a character event too, which goes to what has the keyboard (Space ticks a box by it): text put in would go to wherever
          // the page's selection was left, maybe a field nobody looked at.
          if (text == "\r" || !Said(again, "text")) {
            return Input("Input.dispatchKeyEvent", Object({{"type", Json("char")}, {"key", Json(key)}, {"text", Json(text)}, {"unmodifiedText", Json(text)}}), true, next);
          }
          Input("Input.insertText", Object({{"text", Json(text)}}), true, next);
        });
      };
    }
    Stroke(stroke, true, std::move(type), [this] { Settle(); });
  });
}

void PageReader::ActScroll() {
  ActInWorld("scroll_point", Json::MakeArray(), [this](const Json& value) {
    if (Said(value, "frame")) return Fail(FrameError());
    const int64_t x = NumberOf(value, "x");
    const int64_t y = NumberOf(value, "y");
    LookUnder(std::string(), value, [this, x, y](const Json& under) {
      if (Said(under, "frame")) return Fail(FrameError());
      const std::string& direction = job_.direction;
      const int64_t by = job_.px;
      Json params = Object({{"type", Json("mouseWheel")},
                            {"x", Json(x)},
                            {"y", Json(y)},
                            {"deltaX", Json(direction == "left" ? -by : direction == "right" ? by : int64_t{0})},
                            {"deltaY", Json(direction == "up" ? -by : direction == "down" ? by : int64_t{0})}});
      Input("Input.dispatchMouseEvent", std::move(params), true, [this] { Settle(); });
    });
  });
}

// The browser's hit test sees what a function of the page cannot: a frame or a file input inside a closed shadow root.
void PageReader::LookUnder(const std::string& object, const Json& at, std::function<void(const Json&)> then) {
  Json params = Object({{"x", Json(NumberOf(at, "dx"))}, {"y", Json(NumberOf(at, "dy"))}});
  Call("DOM.getNodeForLocation", std::move(params), [this, object, then = std::move(then)](CdpReply hit) {
    if (!hit.ok && !hit.moved && !hit.gone) return then(Object({{"covered", Json(true)}}));
    if (Broken(hit)) return;
    const Json* frame = Member(hit.result, "frameId");
    const Json* backend = Member(hit.result, "backendNodeId");
    if (!frame || !frame->is_string() || frame->as_string() != main_frame_) return then(Object({{"frame", Json(true)}}));
    if (!backend || !backend->is_int()) return then(Object({{"covered", Json(true)}}));
    World([this, object, then, node = backend->as_int()](int64_t context) {
      made_objects_ = true;
      Json resolve = Object({{"backendNodeId", Json(node)}, {"executionContextId", Json(context)}, {"objectGroup", Json(group_)}});
      Call("DOM.resolveNode", std::move(resolve), [this, object, then](CdpReply reply) {
        if (Broken(reply)) return;
        const Json* found = Member(reply.result, "object");
        const Json* id = found ? Member(*found, "objectId") : nullptr;
        if (!id || !id->is_string()) return then(Object({{"covered", Json(true)}}));
        Json arguments = Json::MakeArray();
        if (!object.empty()) arguments.Push(Object({{"objectId", Json(object)}}));
        Json params = Object({{"objectId", Json(id->as_string())},
                              {"functionDeclaration", Json(std::string(ActFunctionSource("under")))},
                              {"arguments", std::move(arguments)},
                              {"returnByValue", Json(true)}});
        Call("Runtime.callFunctionOn", std::move(params), [this, then](CdpReply checked) {
          if (Broken(checked)) return;
          const Json* result = Member(checked.result, "result");
          const Json* value = result ? Member(*result, "value") : nullptr;
          if (Member(checked.result, "exceptionDetails") || !value) return then(Object({{"covered", Json(true)}}));
          then(*value);
        });
      });
    });
  });
}

void PageReader::LookAgain(const std::string& object, int64_t x, int64_t y, std::function<void(const Json&)> then) {
  Json arguments = Json::MakeArray();
  arguments.Push(x);
  arguments.Push(y);
  CallAct(object, "recheck", std::move(arguments), [this, object, then = std::move(then)](const Json& again) {
    if (PointRefusal(again)) return then(again);
    LookUnder(object, again, then);
  });
}

void PageReader::ActElement(std::string object) {
  CallAct(object, "probe", Json::MakeArray(), [this, object](const Json& is) {
    const std::string& verb = Verb();
    if (verb == "scrollintoview") {
      Json params = Object({{"objectId", Json(object)}});
      Input("DOM.scrollIntoViewIfNeeded", std::move(params), true, [this] { Settle(); });
      return;
    }
    if (Said(is, "frame")) return Fail(FrameError());
    if (Said(is, "file") && verb != "hover") return Fail(FileError());
    const bool writes = verb == "fill" || verb == "type";
    if (Said(is, "secret") && (writes || verb == "select")) return Fail(SecretError());
    if (Said(is, "disabled") && verb != "hover" && verb != "focus") return Fail(DisabledError());
    if (verb == "focus") {
      Input("DOM.focus", Object({{"objectId", Json(object)}}), true, [this] { Settle(); });
      return;
    }
    if (writes) {
      if (!Said(is, "text")) return Fail(MakeError(ErrorCode::kNotEditable, "Text cannot be typed into that element."));
      if (Said(is, "readonly")) return Fail(MakeError(ErrorCode::kReadOnly, "That field is read only."));
      const Json* type = Member(is, "type");
      const bool multiline = Said(is, "multiline");
      if (!multiline && job_.value.find('\n') != std::string::npos) return Fail(MakeError(ErrorCode::kMalformedValue, "That field takes one line."));
      if (type && type->is_string() && type->as_string() == "number" && verb == "fill" && !job_.value.empty() && !IsNumberText(job_.value)) {
        return Fail(MakeError(ErrorCode::kMalformedValue, "That field takes a number."));
      }
    }
    if (verb == "select" && !Said(is, "select")) return Fail(MakeError(ErrorCode::kNotEditable, "That element is not a list to choose from."));
    if (verb == "check" || verb == "uncheck") {
      if (!Said(is, "checkable")) return Fail(MakeError(ErrorCode::kNotCheckable, "That element is not something that is checked."));
      if (verb == "uncheck" && Said(is, "radio")) return Fail(MakeError(ErrorCode::kNotCheckable, "A radio button is not unticked: choose another one."));
      if (Said(is, "checked") == (verb == "check")) {
        act_data_ = Object({{"checked", Json(verb == "check")}, {"changed", Json(false)}});
        return Report();
      }
    }
    // A list opens no menu here: it is chosen from without the pointer, once nothing is over it.
    if (Said(is, "popup") && (verb == "click" || verb == "dblclick")) return Fail(PopupError());
    ActAt(object);
  });
}

// Scrolls the element into view and finds where it is, and that nothing is over it there.
void PageReader::ActAt(const std::string& object) {
  Call("DOM.scrollIntoViewIfNeeded", Object({{"objectId", Json(object)}}), [this, object](CdpReply reply) {
    if (!reply.ok && !reply.moved && !reply.gone) return Fail(Hidden());
    if (Broken(reply)) return;
    CallAct(object, "point", Json::MakeArray(), [this, object](const Json& at) {
      // A list is meant to say it opens a menu: it is chosen from without the pointer.
      if (Verb() == "select" && Said(at, "popup")) return ActSelect(object);
      if (std::optional<Error> refused = PointRefusal(at)) return Fail(std::move(*refused));
      if (Verb() == "select") return ActSelect(object);
      const int64_t x = NumberOf(at, "x");
      const int64_t y = NumberOf(at, "y");
      // The pointer's move is input too: the page hears it, and it goes to whatever frame is under it.
      LookUnder(object, at, [this, object, x, y](const Json& under) {
        if (std::optional<Error> refused = PointRefusal(under)) return Fail(std::move(*refused));
        const bool hover = Verb() == "hover";
        Mouse("mouseMoved", x, y, 0, hover, [this, object, x, y, hover] {
          if (hover) return Settle();
          LookAgain(object, x, y, [this, object, x, y](const Json& again) {
            if (std::optional<Error> refused = PointRefusal(again)) return Fail(std::move(*refused));
            if (Verb() == "fill" || Verb() == "type") return ActWrite(object);
            ActPressAt(object, x, y);
          });
        });
      });
    });
  });
}

// The one function that changes the page: it is the input of `select`, so it is sent once.
void PageReader::ActSelect(const std::string& object) {
  Json argument = Object({{"value", Json(job_.value)}});
  Json arguments = Json::MakeArray();
  arguments.Push(std::move(argument));
  Json params = Object({{"objectId", Json(object)},
                        {"functionDeclaration", Json(std::string(ActFunctionSource("select_option")))},
                        {"arguments", std::move(arguments)},
                        {"returnByValue", Json(true)}});
  SendInput("Runtime.callFunctionOn", std::move(params), true, [this](const CdpReply& reply) {
    const Json* result = Member(reply.result, "result");
    const Json* value = result ? Member(*result, "value") : nullptr;
    // A listener of the page that throws leaves the value unsaid: the choice may have been made.
    if (!value) {
      landed_ = false;
      return Report();
    }
    if (Said(*value, "stale")) return Fail(MovedError());
    if (Said(*value, "over")) return Fail(MakeError(ErrorCode::kTooLarge, "The list is too large to search. Nothing was chosen."));
    if (Said(*value, "none")) return Fail(MakeError(ErrorCode::kOptionNotFound, "The list has no such option. Nothing was chosen."));
    if (Said(*value, "disabled")) return Fail(DisabledError());
    act_data_ = Object({{"changed", Json(Said(*value, "changed"))}});
    Settle();
  });
}

void PageReader::ActPressAt(const std::string& object, int64_t x, int64_t y) {
  const bool box = Verb() == "check" || Verb() == "uncheck";
  // One press and release. What the press brought up under the pointer is looked at before the button comes up: else it comes up where it clicks nothing.
  auto press = [this, object, x, y](int64_t count, bool last, std::function<void()> then) {
    Mouse("mousePressed", x, y, count, false, [this, object, x, y, count, last, then = std::move(then)] {
      LookAgain(object, x, y, [this, x, y, count, last, then](const Json& again) {
        // Finish lets the button go, away from everything.
        if (PointRefusal(again)) return Report();
        Mouse("mouseReleased", x, y, count, last, then);
      });
    });
  };
  if (box) {
    return press(1, false, [this, object] {
      // Whether the box took the press: a page may stop it.
      CallAct(object, "probe", Json::MakeArray(), [this](const Json& is) {
        const bool want = Verb() == "check";
        if (Said(is, "checked") != want) return Fail(MakeError(ErrorCode::kNotCheckable, "The box did not change: the page kept it as it was."));
        act_data_ = Object({{"checked", Json(want)}, {"changed", Json(true)}});
        landed_ = true;
        Settle();
      });
    });
  }
  if (Verb() != "dblclick") return press(1, true, [this] { Settle(); });
  press(1, false, [this, object, x, y, press] {
    // The first click may have changed everything: the element, what is over it, and whether a dialog is up.
    LookAgain(object, x, y, [this, press](const Json& again) {
      if (PointRefusal(again)) return Report();
      press(2, true, [this] { Settle(); });
    });
  });
}

// `fill` and `type`: the keyboard is put in the field, and only then is anything written.
void PageReader::ActWrite(const std::string& object) {
  Input("DOM.focus", Object({{"objectId", Json(object)}}), false, [this, object] {
    CheckKeyboard(object, [this, object] {
      if (Verb() == "fill") {
        CallAct(object, "select_all", Json::MakeArray(), [this, object](const Json& selected) {
          act_data_ = Json::MakeObject();
          const bool empty = Said(selected, "empty");
          // Selecting is heard by the page: the field is looked at again before anything is written over it.
          CheckKeyboard(object, [this, object, empty] {
            if (!job_.value.empty()) {
              Input("Input.insertText", Object({{"text", Json(job_.value)}}), true, [this] { Settle(); });
              return;
            }
            if (empty) {
              landed_ = true;
              return Report();
            }
            const KeyStroke backspace = *ParseKey("Backspace").stroke;
            Stroke(backspace, true, nullptr, [this] { Settle(); });
          });
        });
        return;
      }
      SplitCharacters(job_.value, &characters_);
      act_data_ = Object({{"typed", Json(int64_t{0})}});
      CallAct(object, "caret_end", Json::MakeArray(), [this, object](const Json& at) {
        if (!Said(at, "end")) return TypeNext(object, 0);
        Stroke(*ParseKey("End").stroke, false, nullptr, [this, object] { TypeNext(object, 0); });
      });
    });
  });
}

// Goes on only while the keyboard is in the field and the field is no secret one: a page may move it, or turn the field into a password, as it is typed in.
void PageReader::CheckKeyboard(const std::string& object, std::function<void()> then) {
  CallAct(object, "focus_check", Json::MakeArray(), [this, then = std::move(then)](const Json& value) {
    if (Said(value, "secret")) return Fail(SecretError());
    if (!Said(value, "same") || !KeyboardHere()) {
      const Json* typed = Member(act_data_, "typed");
      const int64_t n = typed && typed->is_int() ? typed->as_int() : 0;
      return Fail(MakeError(ErrorCode::kNotEditable, "The keyboard left the field" + (n ? " after " + std::to_string(n) + " characters" : std::string()) + ". Nothing more was typed."));
    }
    then();
  });
}

void PageReader::TypeNext(const std::string& object, size_t at) {
  if (at >= characters_.size()) {
    if (characters_.empty()) landed_ = true;
    return Settle();
  }
  CheckKeyboard(object, [this, object, at] {
    const std::string& one = characters_[at];
    const bool last = at + 1 == characters_.size();
    auto type = [this, object, at, last](std::function<void()> next) {
      CheckKeyboard(object, [this, at, last, next = std::move(next)] {
        Input("Input.insertText", Object({{"text", Json(characters_[at])}}), last, [this, at, next] {
          act_data_.Set("typed", static_cast<int64_t>(at + 1));
          next();
        });
      });
    };
    Stroke(*CharStroke(one), false, std::move(type), [this, object, at] { TypeNext(object, at + 1); });
  });
}

}  // namespace crescent::control
