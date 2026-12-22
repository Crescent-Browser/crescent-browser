// Copyright 2026 Crescent Authors. MIT License.
// Reads the pages/ folder of the config folder for the page service (crescent/pages_service.h). It blocks. Folders and files are opened below descriptors, never through
// a link, and the core reads every byte of them (native/core/config/pages_map.h). A page that stops reading cleanly keeps its last good version, with the reason.
// Not on Windows yet: the file layer used here is POSIX only.
#ifndef CRESCENT_PAGES_READ_H_
#define CRESCENT_PAGES_READ_H_

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/ref_counted.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/scoped_refptr.h"
#include <native/core/config/pages_map.h>

namespace crescent {

// All the html files of all pages together. What would pass it is not shown, and its section says so.
inline constexpr size_t kMaxAllPagesHtmlBytes = 16u * 1024 * 1024;

// The file of an `html` section: its bytes when it may be shown, else why not.
struct PageHtml {
  PageHtml();
  PageHtml(const PageHtml&);
  PageHtml& operator=(const PageHtml&);
  PageHtml(PageHtml&&);
  PageHtml& operator=(PageHtml&&);
  ~PageHtml();
  bool operator==(const PageHtml& other) const;  // the bytes, not where they are
  scoped_refptr<base::RefCountedString> bytes;  // never changed once made, so every answer shares it; null when `problem` says why
  size_t hash = 0;                              // of the bytes: the frame's address carries it
  std::string problem;
};

struct LoadedPage {
  LoadedPage();
  LoadedPage(const LoadedPage&);
  LoadedPage& operator=(const LoadedPage&);
  LoadedPage(LoadedPage&&);
  LoadedPage& operator=(LoadedPage&&);
  ~LoadedPage();
  bool operator==(const LoadedPage&) const = default;
  std::string id;
  config::PageFile file;  // the last version that read cleanly; only the id when `loaded` is false
  bool loaded = false;
  std::string problem;  // why page.toml as it is now was not taken; empty when it was
  std::map<std::string, PageHtml> html;  // by the file's name, for the `html` sections of `file`
};

struct PagesSnapshot {
  PagesSnapshot();
  PagesSnapshot(const PagesSnapshot&);
  PagesSnapshot& operator=(const PagesSnapshot&);
  PagesSnapshot(PagesSnapshot&&);
  PagesSnapshot& operator=(PagesSnapshot&&);
  ~PagesSnapshot();
  bool operator==(const PagesSnapshot&) const = default;
  const LoadedPage* Find(std::string_view id) const;
  std::vector<LoadedPage> pages;  // in the order of their ids
  // Whether pages/ was listed whole (or is not there, in a config folder that is), and then every name in it, read or not. A name that is not among them was removed.
  bool listed = false;
  std::vector<std::string> names;
  std::string folder_error;       // why pages/ as a whole could not be read; the pages of before are then kept
};

// A snapshot is read on one sequence and used on another, so it is never changed once made and never copied there.
using SharedPagesSnapshot = scoped_refptr<const base::RefCountedData<PagesSnapshot>>;

// `before` is the last answer, or null. It is given back itself when nothing differs. An empty `config_folder` (safe mode) has no pages.
SharedPagesSnapshot ReadPages(const base::FilePath& config_folder, SharedPagesSnapshot before);

}  // namespace crescent

#endif  // CRESCENT_PAGES_READ_H_
