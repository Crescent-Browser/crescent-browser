// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_read.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

#include "base/files/file_util.h"
#include "build/build_config.h"
#if !BUILDFLAG(IS_WIN)
#include <native/core/fs/fs.h>
#endif

namespace crescent {

PageHtml::PageHtml() = default;
PageHtml::PageHtml(const PageHtml&) = default;
PageHtml& PageHtml::operator=(const PageHtml&) = default;
PageHtml::PageHtml(PageHtml&&) = default;
PageHtml& PageHtml::operator=(PageHtml&&) = default;
PageHtml::~PageHtml() = default;
bool PageHtml::operator==(const PageHtml& other) const {
  if (problem != other.problem || !bytes != !other.bytes) return false;
  return !bytes || bytes == other.bytes || bytes->as_string() == other.bytes->as_string();
}

LoadedPage::LoadedPage() = default;
LoadedPage::LoadedPage(const LoadedPage&) = default;
LoadedPage& LoadedPage::operator=(const LoadedPage&) = default;
LoadedPage::LoadedPage(LoadedPage&&) = default;
LoadedPage& LoadedPage::operator=(LoadedPage&&) = default;
LoadedPage::~LoadedPage() = default;

PagesSnapshot::PagesSnapshot() = default;
PagesSnapshot::PagesSnapshot(const PagesSnapshot&) = default;
PagesSnapshot& PagesSnapshot::operator=(const PagesSnapshot&) = default;
PagesSnapshot::PagesSnapshot(PagesSnapshot&&) = default;
PagesSnapshot& PagesSnapshot::operator=(PagesSnapshot&&) = default;
PagesSnapshot::~PagesSnapshot() = default;

const LoadedPage* PagesSnapshot::Find(std::string_view id) const {
  const auto found = std::ranges::find(pages, id, &LoadedPage::id);
  return found == pages.end() ? nullptr : &*found;
}

namespace {

SharedPagesSnapshot Shared(PagesSnapshot snapshot, SharedPagesSnapshot before) {
  if (before && snapshot == before->data) return before;
  return base::MakeRefCounted<base::RefCountedData<PagesSnapshot>>(std::move(snapshot));
}

}  // namespace

#if BUILDFLAG(IS_WIN)

SharedPagesSnapshot ReadPages(const base::FilePath& config_folder, SharedPagesSnapshot before) {
  PagesSnapshot snapshot;
  if (!config_folder.empty()) snapshot.folder_error = "pages of your own are not read on Windows yet";
  return Shared(std::move(snapshot), std::move(before));
}

#else

namespace {

// `page` is what was found now: its PageFile may not be ok. It takes the version of `before` when this one did not read.
void KeepLastGood(const LoadedPage* before, config::PageFile now, std::string problem, LoadedPage* page) {
  if (problem.empty() && !now.ok) {
    problem = "page.toml: " + now.error;
    if (now.error_line != 0) problem += " (line " + std::to_string(now.error_line) + ", column " + std::to_string(now.error_column) + ")";
  }
  page->problem = std::move(problem);
  if (page->problem.empty()) {
    page->file = std::move(now);
    page->loaded = true;
  } else if (before && before->loaded) {
    page->file = before->file;
    page->loaded = true;
  } else {
    page->file.id = page->id;
    page->file.title = page->id;
  }
}

// Takes the file's bytes into what all pages hold together, or says that there is no room.
void Hold(const std::string& file, PageHtml* html, size_t* held) {
  if (!html->bytes) return;
  const size_t size = html->bytes->as_string().size();
  if (size > kMaxAllPagesHtmlBytes - *held) {
    html->bytes = nullptr;
    html->problem = file + " is not shown: the html files of your pages are more than 16 MiB together";
    return;
  }
  *held += size;
}

void ReadHtmlFiles(const fs::Folder& folder, LoadedPage* page, size_t* held) {
  for (const config::PageSection& section : page->file.sections) {
    if (section.kind != config::SectionKind::kHtml || page->html.contains(section.file)) continue;
    PageHtml html;
    int error = 0;
    fs::Ownership owner;
    std::string bytes;
    switch (folder.ReadOwnFile(section.file, config::kMaxPageHtmlBytes, &bytes, &error, &owner)) {
      case fs::ReadOutcome::kOk:
        html.problem = config::CheckHtmlSection(bytes);
        if (!html.problem.empty()) html.problem = section.file + " " + html.problem;
        break;
      case fs::ReadOutcome::kAbsent:
        html.problem = section.file + " is not in the page's folder";
        break;
      case fs::ReadOutcome::kTooLarge:
        html.problem = section.file + " is larger than 256 KiB";
        break;
      case fs::ReadOutcome::kNotRegular:
        html.problem = section.file + " is not a file of its own (a link is not followed)";
        break;
      case fs::ReadOutcome::kFailed:
        html.problem = section.file + " cannot be read";
        break;
    }
    if (html.problem.empty()) {
      html.hash = std::hash<std::string>()(bytes);
      html.bytes = base::MakeRefCounted<base::RefCountedString>(std::move(bytes));
      Hold(section.file, &html, held);
    }
    page->html.emplace(section.file, std::move(html));
  }
}

LoadedPage ReadOnePage(const fs::Folder& pages, const std::string& id, const LoadedPage* before, size_t* held) {
  LoadedPage page;
  page.id = id;
  fs::OpenResult result = fs::OpenResult::kOk;
  int error = 0;
  const fs::Folder folder = pages.OpenChild(id, &result, &error);
  if (result != fs::OpenResult::kOk) {
    KeepLastGood(before, config::PageFile(), "the page's folder cannot be read", &page);
    // Nothing of its folder can be read, so what was shown of its html files stays.
    if (before && before->loaded) page.html = before->html;
    for (auto& [file, html] : page.html) Hold(file, &html, held);
    return page;
  }
  std::string text;
  fs::Ownership owner;
  const fs::ReadOutcome read = folder.ReadOwnFile(config::kPageFileName, config::kMaxPageFileBytes, &text, &error, &owner);
  config::PageFile now;
  std::string problem;
  if (read == fs::ReadOutcome::kOk) {
    now = config::ReadPageFile(id, text);
  } else if (read == fs::ReadOutcome::kAbsent) {
    now = config::ReadPageFile(id, std::nullopt);
  } else if (read == fs::ReadOutcome::kTooLarge) {
    problem = "page.toml is larger than 64 KiB";
  } else {
    problem = "page.toml cannot be read";
  }
  KeepLastGood(before, std::move(now), std::move(problem), &page);
  ReadHtmlFiles(folder, &page, held);
  return page;
}

}  // namespace

SharedPagesSnapshot ReadPages(const base::FilePath& config_folder, SharedPagesSnapshot before) {
  PagesSnapshot snapshot;
  if (config_folder.empty()) return Shared(std::move(snapshot), std::move(before));
  fs::OpenResult result = fs::OpenResult::kOk;
  size_t failed_at = 0;
  int error = 0;
  const fs::Folder pages = fs::Folder::OpenBelow(config_folder.value(), {config::kPagesFolderName}, false, &result, &failed_at, 0755, &error);
  // No pages folder (or a file where it would be): no pages.
  if (result == fs::OpenResult::kMissing || result == fs::OpenResult::kNotFolder) {
    snapshot.listed = result == fs::OpenResult::kMissing && base::DirectoryExists(config_folder);
    return Shared(std::move(snapshot), std::move(before));
  }
  // The pages of before are kept, with the reason.
  const auto keep = [&before](const char* why) {
    PagesSnapshot kept = before ? before->data : PagesSnapshot();
    kept.folder_error = why;
    kept.listed = false;
    return Shared(std::move(kept), before);
  };
  if (result != fs::OpenResult::kOk) return keep(result == fs::OpenResult::kLink ? "your pages folder is a link, which is not followed" : "your pages folder can't be read");
  bool cut_short = false;
  const std::vector<std::string> entries = pages.NamesUpTo(config::kMaxPageFolderEntries, &cut_short, &error);
  if (error != 0) return keep("your pages folder can't be read");
  snapshot.listed = !cut_short;
  snapshot.names = entries;
  std::vector<std::string> folders;
  for (const std::string& name : entries) {
    int kind_error = 0;
    const fs::PathKind kind = pages.Kind(name, &kind_error);
    // A link and a folder that cannot be looked at are not read, but a page that was read before under that name is kept with the reason.
    if (kind == fs::PathKind::kFolder || ((kind == fs::PathKind::kLink || kind == fs::PathKind::kInaccessible) && before && before->data.Find(name))) folders.push_back(name);
  }
  size_t held = 0;
  for (const std::string& id : config::SelectPageFolders(std::move(folders), cut_short).read) {
    snapshot.pages.push_back(ReadOnePage(pages, id, before ? before->data.Find(id) : nullptr, &held));
  }
  return Shared(std::move(snapshot), std::move(before));
}

#endif

}  // namespace crescent
