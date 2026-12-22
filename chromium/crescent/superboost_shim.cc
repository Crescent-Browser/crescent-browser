// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_shim.h"

namespace crescent {
namespace {

// The variables are read with JSON.parse from the text that replaces __VARS__.
constexpr std::string_view kShim = R"js((() => {
  'use strict';
  if (globalThis.crescent) return;
  const send = chrome.runtime.sendMessage.bind(chrome.runtime);
  const call = async (method, ...args) => {
    const reply = await send({method, args});
    if (!reply || reply.ok !== true) throw new Error((reply && reply.error) || 'NOT_AVAILABLE: the call was not answered');
    return reply.value;
  };
  const listeners = new Set();
  const group = methods => Object.freeze(methods);
  const crescent = group({
    vars: group(JSON.parse(__VARS__)),
    onCommand: group({
      addListener: listener => { if (typeof listener === 'function') listeners.add(listener); },
      removeListener: listener => { listeners.delete(listener); },
    }),
    theme: group({get: () => call('theme.get')}),
    storage: group({
      get: key => call('storage.get', key),
      set: (key, value) => call('storage.set', key, value),
      remove: key => call('storage.remove', key),
    }),
    spaces: group({
      list: () => call('spaces.list'),
      getActive: () => call('spaces.getActive'),
      switch: id => call('spaces.switch', id),
    }),
    tabs: group({
      list: (...args) => call('tabs.list', ...args),
      getSpace: id => call('tabs.getSpace', id),
      open: (...args) => call('tabs.open', ...args),
    }),
    pins: group({list: (...args) => call('pins.list', ...args), add: (...args) => call('pins.add', ...args)}),
    folders: group({list: (...args) => call('folders.list', ...args)}),
  });
  Object.defineProperty(globalThis, 'crescent', {value: crescent});
  Object.defineProperty(globalThis, '__crescentCommand', {value: name => {
    for (const listener of listeners) {
      try { listener(name); } catch (error) { console.error(error); }
    }
  }});
})();
)js";

}  // namespace

std::string SuperBoostJsString(std::string_view text) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out = "\"";
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (byte < 0x20) {
      out += "\\u00";
      out += kDigits[static_cast<size_t>(byte >> 4)];
      out += kDigits[static_cast<size_t>(byte & 0xf)];
    } else {
      out += c;
    }
  }
  out += '"';
  return out;
}

std::string BuildSuperBoostShim(const config::BoostFile& file) {
  // A number or true or false is written as it is only when it reads as JSON; anything else is text.
  const auto is_json_number = [](std::string_view value) {
    size_t i = 0;
    const auto digits = [&value, &i] {
      const size_t start = i;
      while (i < value.size() && value[i] >= '0' && value[i] <= '9') ++i;
      return i - start;
    };
    if (i < value.size() && value[i] == '-') ++i;
    const size_t whole = i;
    if (digits() == 0 || (value[whole] == '0' && i - whole > 1)) return false;
    if (i < value.size() && value[i] == '.') {
      ++i;
      if (digits() == 0) return false;
    }
    if (i < value.size() && (value[i] == 'e' || value[i] == 'E')) {
      ++i;
      if (i < value.size() && (value[i] == '+' || value[i] == '-')) ++i;
      if (digits() == 0) return false;
    }
    return i == value.size();
  };
  std::string vars = "{";
  for (const config::BoostVar& var : file.vars) {
    if (vars.size() > 1) vars += ",";
    const bool plain = (var.kind == config::BoostVarKind::kNumber && is_json_number(var.value)) ||
                       (var.kind == config::BoostVarKind::kBool && (var.value == "true" || var.value == "false"));
    vars += SuperBoostJsString(var.name) + ":" + (plain ? var.value : SuperBoostJsString(var.value));
  }
  vars += "}";
  std::string shim(kShim);
  constexpr std::string_view kMark = "__VARS__";
  shim.replace(shim.find(kMark), kMark.size(), SuperBoostJsString(vars));
  return shim;
}

std::string SuperBoostGuardedCode(std::string_view code) {
  // A function, not a block: a "use strict" at the top of the script still counts.
  return "if (document.contentType === 'text/html' || document.contentType === 'application/xhtml+xml') (function () {\n" + std::string(code) +
         "\n}).call(globalThis);\n";
}

std::string BuildSuperBoostCommandCall(std::string_view name) {
  return "globalThis.__crescentCommand && globalThis.__crescentCommand(" + SuperBoostJsString(name) + ");";
}

}  // namespace crescent
