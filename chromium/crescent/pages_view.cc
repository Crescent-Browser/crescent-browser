// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_view.h"

#include <utility>
#include <vector>

#include "crescent/pages_urls.h"

namespace crescent {

SectionState::SectionState() = default;
SectionState::SectionState(const SectionState&) = default;
SectionState& SectionState::operator=(const SectionState&) = default;
SectionState::SectionState(SectionState&&) = default;
SectionState& SectionState::operator=(SectionState&&) = default;
SectionState::~SectionState() = default;

namespace {

const char* ToneName(config::DataTone tone) {
  switch (tone) {
    case config::DataTone::kNormal: return "normal";
    case config::DataTone::kAccent: return "accent";
    case config::DataTone::kWarn: return "warn";
  }
  return "normal";
}

base::ListValue Texts(const std::vector<std::string>& texts) {
  base::ListValue list;
  for (const std::string& text : texts) list.Append(text);
  return list;
}

void Say(base::DictValue& section, const char* state, const std::string& message) {
  section.Set("state", state);
  section.Set("message", message);
}

// The members of a layout, and "empty" when there is nothing of it.
void ShowData(const config::PageSection& definition, const config::SectionData& data, base::DictValue& section) {
  bool empty = false;
  switch (data.layout) {
    case config::DataLayout::kList: {
      base::ListValue items;
      for (const config::DataItem& item : data.items) {
        items.Append(base::DictValue().Set("title", item.title).Set("subtitle", item.subtitle).Set("url", item.url).Set("badge", item.badge).Set("tone", ToneName(item.tone)));
      }
      empty = items.empty();
      section.Set("layout", "list");
      section.Set("items", std::move(items));
      break;
    }
    case config::DataLayout::kTable: {
      base::ListValue rows;
      for (const std::vector<std::string>& row : data.rows) rows.Append(Texts(row));
      empty = rows.empty();
      section.Set("layout", "table");
      section.Set("columns", Texts(data.columns));
      section.Set("rows", std::move(rows));
      break;
    }
    case config::DataLayout::kStat: {
      base::ListValue stats;
      for (const config::DataStat& stat : data.stats) stats.Append(base::DictValue().Set("label", stat.label).Set("value", stat.value).Set("delta", stat.delta));
      empty = stats.empty();
      section.Set("layout", "stat");
      section.Set("stats", std::move(stats));
      break;
    }
    case config::DataLayout::kText:
      empty = data.text.empty();
      section.Set("layout", "text");
      section.Set("text", data.text);
      break;
    case config::DataLayout::kQuotes: {
      base::ListValue rows;
      for (const config::DataQuote& quote : data.quotes) rows.Append(base::ListValue().Append(quote.symbol).Append(quote.price).Append(quote.change));
      empty = rows.empty();
      section.Set("layout", "table");
      section.Set("columns", base::ListValue().Append("Symbol").Append("Price").Append("Change"));
      section.Set("rows", std::move(rows));
      break;
    }
  }
  if (empty) {
    Say(section, "empty", "Nothing to show.");
  } else {
    section.Set("state", "ok");
  }
  if (data.updated.has_value()) section.Set("updated", static_cast<double>(*data.updated));
}

// What was left out of the data, so that a list that is short says so.
std::string LeftOut(const config::SectionData& data) {
  std::string note;
  if (data.dropped != 0) note = std::to_string(data.dropped) + " left out: " + (data.warnings.empty() ? std::string("not readable") : data.warnings.front());
  if (data.ignored != 0) note += (note.empty() ? "" : "; ") + std::to_string(data.ignored) + " past the limit not shown";
  return note;
}

base::DictValue Section(const LoadedPage& page, const config::PageSection& definition, base::FunctionRef<SectionState(const config::PageSection&)> state_of) {
  base::DictValue section;
  section.Set("id", definition.id);
  section.Set("kind", config::SectionKindName(definition.kind));
  section.Set("title", definition.title);
  if (IsLaterSectionKind(definition.kind)) {
    Say(section, "later", "This kind of section comes in a later version.");
    return section;
  }
  if (definition.kind == config::SectionKind::kHtml) {
    const auto found = page.html.find(definition.file);
    if (found == page.html.end() || !found->second.bytes) {
      Say(section, "error", found == page.html.end() ? definition.file + " cannot be read" : found->second.problem);
      return section;
    }
    section.Set("state", "ok");
    section.Set("layout", "frame");
    // The number changes with the file's bytes, so an edit loads the frame again and nothing else does.
    section.Set("frame", std::string(kPageHtmlURL) + page.id + "/" + definition.id + "?v=" + std::to_string(found->second.hash));
    return section;
  }
  const SectionState state = state_of(definition);
  if (definition.kind == config::SectionKind::kMod && !state.mod_on) {
    Say(section, "off", "The mod " + definition.mod + " is off or not installed.");
    return section;
  }
  if (state.data.has_value()) {
    ShowData(definition, *state.data, section);
    std::string note = !state.error.empty() ? "Showing the last answer: " + state.error : state.waiting;
    if (note.empty()) note = LeftOut(*state.data);
    if (!note.empty()) section.Set("note", note);
    return section;
  }
  if (!state.waiting.empty()) {
    Say(section, "waiting", state.waiting);
  } else if (!state.error.empty()) {
    Say(section, "error", state.error);
  } else if (definition.kind == config::SectionKind::kMod) {
    Say(section, "empty", "The mod has sent nothing for this section yet.");
  } else {
    Say(section, "loading", "Running scripts/" + definition.run);
  }
  return section;
}

}  // namespace

bool IsLaterSectionKind(config::SectionKind kind) {
  switch (kind) {
    case config::SectionKind::kUnwatched:
    case config::SectionKind::kQuotes:
    case config::SectionKind::kCalendar:
    case config::SectionKind::kFeed:
      return true;
    case config::SectionKind::kScript:
    case config::SectionKind::kHtml:
    case config::SectionKind::kMod:
      return false;
  }
  return true;
}

base::DictValue PageView(const LoadedPage& page, const std::string& folder_error, base::FunctionRef<SectionState(const config::PageSection&)> state_of) {
  base::DictValue view;
  view.Set("name", page.id);
  view.Set("title", page.file.title);
  view.Set("columns", static_cast<int>(page.file.columns));
  const std::string& why = folder_error.empty() ? page.problem : folder_error;
  view.Set("problem", why.empty() ? std::string() : (page.loaded ? "Showing the last version that read; its programs do not run until it reads again. " : "") + why);
  base::ListValue notes = Texts(page.file.warnings);
  if (page.file.more_warnings != 0) notes.Append(std::to_string(page.file.more_warnings) + " more");
  view.Set("notes", std::move(notes));
  view.Set("state", page.loaded ? "ok" : "error");
  base::ListValue sections;
  for (const config::PageSection& definition : page.file.sections) sections.Append(Section(page, definition, state_of));
  view.Set("sections", std::move(sections));
  return view;
}

base::DictValue MissingPageView(std::string_view name, const std::string& why) {
  base::DictValue view;
  view.Set("state", "missing");
  view.Set("name", config::IsPageId(name) ? std::string(name) : std::string());
  view.Set("title", "Page not found");
  view.Set("problem", why);
  return view;
}

base::DictValue PrivatePageView() {
  base::DictValue view;
  view.Set("state", "private");
  view.Set("title", "Private window");
  view.Set("problem", "Your pages are not shown in a Private window.");
  return view;
}

}  // namespace crescent
