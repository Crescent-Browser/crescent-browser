// Copyright 2026 Crescent Authors. MIT License.
// The passes of entry sync for all the files that have entries (docs/plans/v0.2/entry-sync.md, row 6): one EntryHost for each file, one after another, in a round. A file that cannot be
// read or written, or holds something back, ends its own pass and no other. To the browser a round is one pass: one task at a time, one token (EntryHost::cancelled), one view.
//
// The notes and what is kept beside them are one for all files. A pass that is given up ends the round, and the next one begins with the first file again.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/links_map.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_host.h"

namespace crescent::sync {

class EntryHosts {
 public:
  // `adapters`: one for each file, in the order of the round. Each is asked for its file's name and for EntryAdapter::Takes only.
  EntryHosts(const crescent_crypto* crypto, EntryKept kept, std::vector<std::unique_ptr<EntryAdapter>> adapters);
  EntryHosts(const EntryHosts&) = delete;
  EntryHosts& operator=(const EntryHosts&) = delete;
  ~EntryHosts();

  // As EntryHost's.
  EntryTask Look(const EntryPlace& place, int64_t now_ms);
  EntryTask Answered(const std::string& answer, const EntryPlace& place, int64_t now_ms);
  EntryTask Read(EntryLook look, const EntryPlace& place, int64_t now_ms);
  EntryTask Written(EntryWritten written, const EntryPlace& place, int64_t now_ms);
  EntryTask Noted(EntryNoted noted, const EntryPlace& place, int64_t now_ms);
  void GiveUp();
  bool cancelled() const { return busy() && stop_; }
  bool BegunElsewhere(const EntryPlace& place) const { return busy() && files_[active_].host->BegunElsewhere(place); }
  void Answer(const std::vector<EntryShown>& asked, bool use_here);
  bool busy() const { return active_ < files_.size(); }
  std::optional<int64_t> look_in() const { return look_in_; }
  const EntryKept& kept() const { return kept_; }
  const EntryView& view() const { return view_; }

 private:
  struct File {
    File();
    File(File&&) noexcept;
    File& operator=(File&&) noexcept;
    ~File();

    std::unique_ptr<EntryHost> host;
    // That the notes were lost, or the folder is another one, is found once, in the pass of one file. The others have to say it too: they ask about more for it.
    bool notes_lost = false, folder_changed = false;
  };
  EntryHost& active() { return *files_[active_].host; }
  // What the file under way wants next, or the first task of the next file, or none at the end of the round.
  EntryTask Go(EntryTask task, const EntryPlace& place, int64_t now_ms);
  void End(std::optional<int64_t> look_in);
  void Show();

  std::vector<File> files_;
  size_t active_ = 0;  // files_.size(): no round runs
  bool stop_ = false;
  std::optional<int64_t> look_in_, soonest_;
  EntryKept kept_;
  EntryView view_;
};

// settings.toml, rules.toml, commands.jsonc, menus.toml, layout.toml and the modes, for EntryHosts. The commands come before the menus, which are read with them.
std::vector<std::unique_ptr<EntryAdapter>> EntryFileAdapters(config::PatternNormalizer normalizer, config::SiteNormalizer site_normalizer);

}  // namespace crescent::sync
