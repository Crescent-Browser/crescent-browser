// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_view.h"

#include <utility>
#include <vector>

#include "crescent/pages_fetch.h"
#include "crescent/pages_urls.h"

namespace crescent {

SectionState::SectionState() = default;
SectionState::SectionState(const SectionState&) = default;
SectionState& SectionState::operator=(const SectionState&) = default;
SectionState::SectionState(SectionState&&) = default;
SectionState& SectionState::operator=(SectionState&&) = default;
SectionState::~SectionState() = default;
FetchedItem::FetchedItem() = default;
FetchedItem::FetchedItem(const FetchedItem&) = default;
FetchedItem& FetchedItem::operator=(const FetchedItem&) = default;
FetchedItem::FetchedItem(FetchedItem&&) = default;
FetchedItem& FetchedItem::operator=(FetchedItem&&) = default;
FetchedItem::~FetchedItem() = default;
FetchedList::FetchedList() = default;
FetchedList::FetchedList(const FetchedList&) = default;
FetchedList& FetchedList::operator=(const FetchedList&) = default;
FetchedList::FetchedList(FetchedList&&) = default;
FetchedList& FetchedList::operator=(FetchedList&&) = default;
FetchedList::~FetchedList() = default;
ParsedSection::ParsedSection() = default;
ParsedSection::ParsedSection(const ParsedSection&) = default;
ParsedSection& ParsedSection::operator=(const ParsedSection&) = default;
ParsedSection::ParsedSection(ParsedSection&&) = default;
ParsedSection& ParsedSection::operator=(ParsedSection&&) = default;
ParsedSection::~ParsedSection() = default;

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
      // A `quotes` section shows its own symbols in its order; a script or a mod section shows the rows it gave.
      base::ListValue rows;
      if (definition.kind == config::SectionKind::kQuotes) {
        for (const config::QuoteRow& row : config::QuoteRowsFor(definition, data)) {
          rows.Append(base::ListValue().Append(row.symbol).Append(row.present ? row.price : std::string("\u2014")).Append(row.change));
        }
      } else {
        for (const config::DataQuote& quote : data.quotes) rows.Append(base::ListValue().Append(quote.symbol).Append(quote.price).Append(quote.change));
      }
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

base::ListValue ItemsOf(const std::vector<FetchedItem>& list) {
  base::ListValue items;
  for (const FetchedItem& item : list) {
    base::DictValue one = base::DictValue().Set("title", item.title).Set("subtitle", item.detail).Set("url", item.url).Set("badge", "").Set("tone", "normal");
    if (item.when.has_value()) one.Set("when", static_cast<double>(*item.when));
    if (item.end.has_value()) one.Set("end", static_cast<double>(*item.end));
    if (!item.day.empty()) one.Set("day", item.day);
    if (!item.last_day.empty()) one.Set("lastDay", item.last_day);
    items.Append(std::move(one));
  }
  return items;
}

void ShowFetched(const config::PageSection& definition, const SectionState& state, base::DictValue& section) {
  const FetchedList& list = *state.fetched;
  const bool unwatched = definition.kind == config::SectionKind::kUnwatched;
  base::ListValue items = ItemsOf(unwatched ? *state.unopened : list.items);
  if (items.empty()) {
    const char* message = definition.kind == config::SectionKind::kCalendar ? "Nothing on these days."
                          : unwatched && !list.items.empty()               ? "You have opened everything in this feed."
                                                                           : "Nothing to show.";
    Say(section, "empty", message);
  } else {
    section.Set("state", "ok");
    section.Set("layout", "list");
    section.Set("items", std::move(items));
  }
  std::string note = state.error.empty() ? list.note : "Could not load it again, so this is what it last had: " + state.error;
  if (unwatched && state.elsewhere != 0) {
    note += (note.empty() ? "" : " ") + std::to_string(state.elsewhere) + (state.elsewhere == 1 ? " entry is" : " entries are") +
            " on a site whose history is not read, so it counts as not opened.";
  }
  if (!note.empty()) section.Set("note", note);
  section.Set("updated", static_cast<double>(list.loaded));
}

// Where a section loads from, for a person.
std::string SourceText(const config::PageSection& section) {
  return section.ics_secret.empty() ? section.host : "the address in your secret " + section.ics_secret;
}

base::DictValue Section(const LoadedPage& page, const config::PageSection& definition, base::FunctionRef<SectionState(const config::PageSection&)> state_of) {
  base::DictValue section;
  section.Set("id", definition.id);
  section.Set("kind", config::SectionKindName(definition.kind));
  section.Set("title", definition.title);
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
  const bool unwatched = definition.kind == config::SectionKind::kUnwatched;
  if (unwatched || definition.kind == config::SectionKind::kFeed || definition.kind == config::SectionKind::kCalendar) {
    if (!state.allowed) {
      Say(section, "waiting", "Nothing is loaded from " + SourceText(definition) + " until you allow it.");
    } else if (unwatched && !state.history_allowed) {
      Say(section, "waiting", "Your history is not read for this page until you allow it.");
    } else if (state.fetched.has_value() && (!unwatched || state.unopened.has_value())) {
      ShowFetched(definition, state, section);
    } else if (!state.error.empty()) {
      Say(section, "error", "Could not load it from " + SourceText(definition) + ": " + state.error);
    } else {
      Say(section, "loading", state.fetched.has_value() ? std::string("Comparing with your history") : "Loading from " + SourceText(definition));
    }
    return section;
  }
  const std::string mod = ModOf(definition);
  if (!mod.empty() && !state.mod_on) {
    Say(section, "off", "The mod " + mod + " is off or not installed.");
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
  } else if (!mod.empty()) {
    Say(section, "empty", "The mod has sent nothing for this section yet.");
  } else {
    Say(section, "loading", "Running scripts/" + ScriptOf(definition));
  }
  return section;
}

}  // namespace

std::string FetchSource(const config::PageSection& section) {
  if (section.kind != config::SectionKind::kFeed && section.kind != config::SectionKind::kUnwatched && section.kind != config::SectionKind::kCalendar) return std::string();
  return section.ics_secret.empty() ? section.host : PagesFetch::SecretAddress(section.ics_secret);
}

std::string ModOf(const config::PageSection& section) {
  if (section.kind == config::SectionKind::kMod) return section.mod;
  return section.source == config::SectionSource::kMod ? section.source_name : std::string();
}

std::string ScriptOf(const config::PageSection& section) {
  if (section.kind == config::SectionKind::kScript) return section.run;
  return section.source == config::SectionSource::kScript ? section.source_name : std::string();
}

std::set<std::string> FetchHosts(const config::PageFile& file) {
  std::set<std::string> hosts;
  for (const config::PageSection& section : file.sections) {
    if (std::string source = FetchSource(section); !source.empty()) hosts.insert(std::move(source));
  }
  return hosts;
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
