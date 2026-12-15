// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/chromium_session_import.h"
#include "base/containers/fixed_flat_set.h"
#include "base/containers/span.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "components/sessions/core/session_command.h"
#include "components/sessions/core/session_service_commands.h"
#include "components/sessions/core/session_types.h"
namespace crescent {
namespace {
// The commands Chromium's session replay reads (CreateTabsAndWindows in
// session_service_commands.cc).
// Other browsers add their own (Edge 39, 40, 50, 131 and 132; Opera 252 and
// 254; Vivaldi 22, which Chromium retired), newer Chromium adds more, and the
// replay rejects a whole session over one command it doesn't know. Those
// carry each browser's own features, not tabs, so they are skipped.
// Commands with an id Chromium knows but a payload it can't read are found
// and left out during replay (see below).
constexpr auto kReplayableCommands = base::MakeFixedFlatSet<sessions::SessionCommand::id_type>(
    {0, 2, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 23, 24, 25, 27, 28,
     29, 30, 31, 32, 33, 34, 35, 36, 37});
}  // namespace
base::DictValue DecodeChromiumSession(std::string_view bytes) {
  base::DictValue result;
  auto fail=[&](const char* reason) {result.Set("error",reason);return std::move(result);};
  if(bytes.size()<8 || bytes.size()>64*1024*1024 || bytes.substr(0,4)!="SNSS")
    return fail("invalid-session-header");
  unsigned version=0;
  for(size_t i=0;i<4;++i) version|=static_cast<unsigned char>(bytes[4+i])<<(8*i);
  // Encrypted, and the source's key was unavailable (see source_safe_storage.h).
  if(version==5) return fail("encrypted-session-locked");
  if(version!=3) return fail("unsupported-session-version");
  std::vector<std::unique_ptr<sessions::SessionCommand>> commands;
  auto remaining=base::as_byte_span(bytes).subspan(size_t{8});
  bool marker=false;
  int skipped=0;
  while(!remaining.empty()) {
    const auto size=sessions::SessionCommand::GetSerializedSize(remaining,false);
    if(commands.size()>=200000) return fail("excessive-session-commands");
    // A running browser appends to this file, so the last command may be
    // partial: a size field cut short, or a length running past the end of
    // the file (lengths are 16-bit, so this can only happen in the final
    // 64 KB). Use everything before it and report it. An empty command
    // anywhere is corruption.
    if(!size || *size>remaining.size()) {result.Set("truncated_tail",true);break;}
    if(*size<=2) return fail("invalid-session-command");
    auto command=sessions::SessionCommand::Deserialize(remaining.first(*size),nullptr);
    if(!command) return fail("invalid-session-command");
    if(command->id()==255) marker=true;
    else if(kReplayableCommands.contains(command->id())) commands.push_back(std::move(command));
    else ++skipped;
    remaining=remaining.subspan(*size);
  }
  if(!marker) return fail("uncommitted-session-snapshot");
  std::vector<std::unique_ptr<sessions::SessionWindow>> windows;
  SessionID active=SessionID::InvalidValue(); std::string platform;
  std::set<SessionID> discarded;
  auto replay=[&](const std::vector<std::unique_ptr<sessions::SessionCommand>>& list) {
    windows.clear(); active=SessionID::InvalidValue(); platform.clear(); discarded.clear();
    return sessions::RestoreSessionFromCommands(list,&windows,&active,&platform,&discarded);
  };
  // Another browser can also give a command Chromium knows a payload of its
  // own: Edge its window extra data, and Vivaldi numbers several of its own
  // commands like Chromium's (its tab data, its vertical tab strip). The
  // replay stops at the first command it can't read. Reading a command never
  // depends on the ones before it, so each is checked once on its own, and
  // only those that can't be read are left out.
  int unreadable=0;
  if(replay(commands)==sessions::SessionReplayResult::kCorruptedCommand) {
    std::vector<std::unique_ptr<sessions::SessionCommand>> readable,one;
    for(auto& command:commands) {
      one.clear(); one.push_back(std::move(command));
      std::vector<std::unique_ptr<sessions::SessionWindow>> scratch;
      SessionID scratch_active=SessionID::InvalidValue(); std::string scratch_platform;
      std::set<SessionID> scratch_discarded;
      if(sessions::RestoreSessionFromCommands(one,&scratch,&scratch_active,&scratch_platform,&scratch_discarded)==
          sessions::SessionReplayResult::kCorruptedCommand) ++unreadable;
      else readable.push_back(std::move(one.front()));
    }
    commands=std::move(readable);
    // Nothing left to show is a damaged session, not an empty one.
    if(replay(commands)==sessions::SessionReplayResult::kCorruptedCommand || windows.empty())
      return fail("unsupported-or-corrupt-session-replay");
  }
  skipped+=unreadable;
  base::ListValue projected;
  for(const auto& window:windows) {
    if(window->type!=sessions::SessionWindow::TYPE_NORMAL) continue;
    base::DictValue w;
    w.Set("id",base::NumberToString(window->window_id.id()));
    w.Set("selected",window->selected_tab_index);
    base::ListValue tabs,groups,splits;
    for(const auto& tab:window->tabs) {
      if(tab->navigations.empty()) continue;
      const auto& navigation=tab->navigations[tab->normalized_navigation_index()];
      base::DictValue t;
      t.Set("id",base::NumberToString(tab->tab_id.id()));
      t.Set("url",navigation.virtual_url().spec());
      t.Set("title",base::UTF16ToUTF8(navigation.title()));
      t.Set("pinned",tab->pinned);
      if(tab->group) t.Set("group",tab->group->ToString());
      if(tab->split_id) t.Set("split",tab->split_id->ToString());
      tabs.Append(std::move(t));
    }
    for(const auto& group:window->tab_groups) {
      base::DictValue g;g.Set("id",group->id.ToString());
      g.Set("title",base::UTF16ToUTF8(group->visual_data.title()));
      g.Set("collapsed",group->visual_data.is_collapsed());groups.Append(std::move(g));
    }
    for(const auto& split:window->split_tabs) {
      base::DictValue s;s.Set("id",split->id_.ToString());
      s.Set("ratio",split->split_visual_data_.split_ratio());
      s.Set("orientation",split->split_visual_data_.split_layout()==split_tabs::SplitTabLayout::kStacked?"vertical":"horizontal");
      splits.Append(std::move(s));
    }
    w.Set("tabs",std::move(tabs));w.Set("groups",std::move(groups));w.Set("splits",std::move(splits));
    projected.Append(std::move(w));
  }
  result.Set("windows",std::move(projected));
  if(skipped) result.Set("skipped_commands",skipped);
  return result;
}
}
