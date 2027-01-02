// Copyright 2026 Crescent Authors. MIT License.
// The other words that find Crescent's own rows in the command bar, by the id the row has in the command registry. The bar shows the rows (chromium/crescent/command_bar.cc);
// a shared file may bring no command that answers to one of these words (bundle.h). Plain letters in small case, at most three for a row.
#pragma once

#include <array>
#include <cstdlib>
#include <string_view>

namespace crescent::config {

struct CommandBarWords {
  std::string_view id;
  std::array<std::u16string_view, 3> words;  // empty: none
};

inline constexpr std::array<CommandBarWords, 17> kCommandBarWords = {{
    {"split.add_right", {u"split right", u"new split", u"split view"}},
    {"split.add_left", {u"split left", u"", u""}},
    {"space.create", {u"new space", u"add space", u""}},
    {"today.clear", {u"archive today", u"close today", u""}},
    {"url.copy_clean", {u"copy link", u"copy current url", u""}},
    {"sidebar.toggle", {u"hide sidebar", u"show sidebar", u"sidebar"}},
    {"site.toggle_blocking", {u"turn off blocking", u"turn on blocking", u"block ads"}},
    {"superboost.toggle_site", {u"turn off superboost", u"turn on superboost", u"boost"}},
    {"superboost.zap", {u"zap", u"hide element", u"remove element"}},
    {"capture.record_page", {u"record screen", u"stop recording", u"video"}},
    {"snapshot.take", {u"snapshot", u"save page", u"save a copy"}},
    {"snapshot.open_live_page", {u"live page", u"original page", u""}},
    {"settings.open", {u"preferences", u"options", u""}},
    {"welcome.open", {u"onboarding", u"import browser", u""}},
    {"guide.open", {u"tutorial", u"learn crescent", u"guide"}},
    {"mode.off", {u"mode off", u"leave mode", u""}},
    {"mode.show", {u"modes", u"switch mode", u""}},
}};

// Of a row that is in the list: another id does not compile.
consteval std::array<std::u16string_view, 3> CommandBarWordsOf(std::string_view id) {
  for (const CommandBarWords& row : kCommandBarWords) {
    if (row.id == id) return row.words;
  }
  std::abort();
}

}  // namespace crescent::config
