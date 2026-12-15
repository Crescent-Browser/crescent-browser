// Copyright 2026 Crescent Authors. MIT License.
// Crescent's own export and its import back (port plan later backlog: round-
// trip export/import). Settings › Advanced › Export Crescent Data writes
// crescent-local-export/v2 (settings_view.cc); the import sheet reads v1 and
// v2 as the "Crescent" source (browser_import.cc), and the Profile it makes
// gets the theme and settings below. Pure; tested in settings_actions_smoke
// (CRESCENT_EXPORT_PASS).
#pragma once

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "crescent/archive_export.h"
#include "crescent/settings_features.h"
#include "crescent/themes.h"

namespace crescent {

inline constexpr char kCrescentExportSchema[] = "crescent-local-export/v2";
// Per Profile: names the Profile in its exports, so importing a newer export
// updates the Profile an earlier one made instead of adding another.
inline constexpr char kExportIdPref[] = "crescent.export_id";

// The Profile's export id, made on its first export.
inline std::string EnsureExportId(PrefService* prefs) {
  const auto* pref = prefs ? prefs->FindPreference(kExportIdPref) : nullptr;
  if (!pref || !pref->GetValue()->is_string()) return std::string();
  std::string id = pref->GetValue()->GetString();
  if (!base::Uuid::ParseLowercase(id).is_valid()) {
    id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    if (pref->IsUserModifiable()) prefs->SetString(kExportIdPref, id);
  }
  return id;
}

// The Profile's whole-window theme: which theme, every theme's options (those
// of the person's own themes with their rules and name), and Prism's colour mode.
inline base::DictValue ExportAppearance(const PrefService* prefs) {
  base::DictValue appearance;
  if (!ThemePrefsRegistered(prefs)) return appearance;
  const ThemeRef current = ReadTheme(prefs);
  appearance.Set(kExportDefaultsVersionKey, kThemeDefaultsVersion);
  appearance.Set("theme", current.id);
  base::DictValue options;
  for (Theme theme : kAllThemes) options.Set(ThemeId(theme), ThemeSettingsToDict(ReadThemeSettings(prefs, theme)));
  if (!current.built_in()) options.Set(current.id, ThemeSettingsToStore(ReadThemeSettings(prefs, current), StoredThemeOptions(prefs, current.id)));
  if (const auto* stored = prefs->FindPreference(kThemeOptionsPref)->GetValue(); stored->is_dict()) {
    for (const auto [id, value] : stored->GetDict()) {
      if (ParseTheme(id) || id == current.id || !config::IsThemeId(id) || !value.is_dict()) continue;
      options.Set(id, value.GetDict().Clone());
    }
  }
  appearance.Set("options", std::move(options));
  // The Profile's own mode, not the one in effect: settings.toml may set it for every Profile, and that is not this Profile's to carry to another computer.
  if (const auto own = ReadOwnAppearanceMode(prefs)) appearance.Set("mode", AppearanceModeName(*own));
  return appearance;
}

// Applies an exported theme: an unknown theme is ignored, and each theme's
// options are read as that theme's settings (unknown or bad values fall back
// to its defaults). A theme of the exporter's own that is not on this computer
// is known by the rules or name stored with it. An older export's options are
// brought up first, as a Profile's are (MigrateStoredLook). False when the theme
// prefs are managed or absent.
inline bool ImportAppearance(PrefService* prefs, const base::DictValue& appearance) {
  const auto* id = appearance.FindString("theme");
  const auto* given = appearance.FindDict("options");
  base::DictValue migrated = given ? given->Clone() : base::DictValue();
  const int version = appearance.FindInt(kExportDefaultsVersionKey).value_or(0);
  for (auto [each, value] : migrated) {
    if (value.is_dict()) MigrateStoredLook(version, each, value.GetDict());
  }
  const base::DictValue* options = given ? &migrated : nullptr;
  if (!id || !ThemeChoiceKnown(*id, options ? options->FindDict(*id) : nullptr) || !ThemePrefsWritable(prefs)) return false;
  const auto* mode_name = appearance.FindString("mode");
  const AppearanceMode mode = mode_name ? ParseAppearanceMode(*mode_name) : ReadOwnAppearanceMode(prefs).value_or(AppearanceMode::kSpectrum);
  if (options) {
    for (const auto [each, value] : *options) {
      const base::DictValue* dict = value.GetIfDict();
      if (!dict || each == *id || !ThemeChoiceKnown(each, dict)) continue;
      ThemeSettings settings = ThemeSettingsFromDict(ThemeRefFromStored(each, dict), dict);
      settings.prism_mode = mode;
      WriteThemeSettings(prefs, settings);  // Stores its options.
    }
  }
  const base::DictValue* chosen_options = options ? options->FindDict(*id) : nullptr;
  ThemeSettings chosen = ThemeSettingsFromDict(ThemeRefFromStored(*id, chosen_options), chosen_options);
  chosen.prism_mode = mode;
  // Prism's colour mode is kept whichever theme is chosen (WriteThemeSettings
  // writes it only for Prism).
  // (The Profile's own value, also while settings.toml sets the mode.)
  if (mode_name) WriteOwnAppearanceMode(prefs, mode);
  return WriteThemeSettings(prefs, chosen);  // Last, so the chosen theme is current.
}

// A bookmarks file (the Netscape format every browser imports) of an export
// (`data`, as Export Data builds it): Favorites, then each Space as a folder
// with its sidebar folders and pinned pages in the sidebar's order (a folder
// before the pin it sat before, else at its row, else at the top of a Space
// or after a folder's own pins). A pin every window shows is written once;
// open tabs aren't bookmarks.
inline std::string EscapeBookmarkText(std::string_view text) {
  std::string out;
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default:
        // A control character (a line break in a title) would split the
        // line Chromium's importer reads an entry from.
        out += (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) ? ' ' : c;
    }
  }
  return out;
}
inline std::string ExportBookmarksHtml(const base::DictValue& data) {
  struct Pin {
    std::string id, url, title, split;
    size_t window = 0;
  };
  const auto* organization = data.FindDict("organization");
  const base::ListValue* space_list = nullptr;
  const base::ListValue* folder_list = nullptr;
  if (organization) {
    if (const auto* registry = organization->FindDict("crescent.workspace_registry")) space_list = registry->FindList("spaces");
    if (const auto* registry = organization->FindDict("crescent.sidebar_folders")) folder_list = registry->FindList("folders");
  }
  auto text = [](const base::DictValue& d, const char* key) {
    const auto* value = d.FindString(key);
    return value ? *value : std::string();
  };
  std::vector<std::pair<std::string, std::string>> spaces;  // id, name
  if (space_list)
    for (const auto& value : *space_list)
      if (const auto* record = value.GetIfDict(); record && !record->FindBool("draft").value_or(false))
        spaces.emplace_back(text(*record, "id"), text(*record, "name"));
  std::map<std::string, const base::DictValue*> folders;
  std::map<std::pair<std::string, std::string>, std::vector<std::string>> children;  // (Space, parent) -> folders
  if (folder_list)
    for (const auto& value : *folder_list)
      if (const auto* record = value.GetIfDict()) folders.emplace(text(*record, "id"), record);
  auto folder_space = [&](const std::string& id) {
    const auto it = folders.find(id);
    return it == folders.end() ? std::optional<std::string>() : std::optional<std::string>(text(*it->second, "space_id"));
  };
  if (folder_list)
    for (const auto& value : *folder_list) {
      const auto* record = value.GetIfDict();
      if (!record) continue;
      const auto id = text(*record, "id");
      auto parent = text(*record, "parent_id");
      if (folder_space(parent) != text(*record, "space_id")) parent.clear();
      children[{text(*record, "space_id"), parent}].push_back(id);
    }
  std::map<std::pair<std::string, std::string>, std::vector<Pin>> pins;  // (Space, folder) -> pins
  std::vector<Pin> favorites;
  std::set<std::string> seen;
  if (const auto* windows = data.FindList("windows"))
    for (size_t w = 0; w < windows->size(); ++w) {
      const auto* tabs = (*windows)[w].is_dict() ? (*windows)[w].GetDict().FindList("tabs") : nullptr;
      if (!tabs) continue;
      std::map<std::string, size_t> copies;
      for (const auto& value : *tabs) {
        const auto* tab = value.GetIfDict();
        if (!tab || !tab->FindBool("pinned").value_or(false)) continue;
        const bool favorite = tab->FindBool("favorite").value_or(false);
        auto space = text(*tab, "space");
        // A Space the registry doesn't list (as the import does): the first.
        if (!spaces.empty() && !std::ranges::any_of(spaces, [&](const auto& s) { return s.first == space; }))
          space = spaces.front().first;
        auto folder = favorite ? std::string() : text(*tab, "folder");
        if (!folder.empty() && folder_space(folder) != space) folder.clear();
        const auto name = text(*tab, "pinName");
        const auto what = space + "\n" + folder + "\n" + (favorite ? "*" : "") + text(*tab, "url") + "\n" + name;
        const auto id = text(*tab, "id");
        if (!seen.insert(!id.empty() ? id : what + "#" + base::NumberToString(copies[what]++)).second) continue;
        Pin pin{id, text(*tab, "url"), !name.empty() ? name : text(*tab, "title"), text(*tab, "split"), w};
        if (pin.title.empty()) pin.title = pin.url;
        (favorite ? favorites : pins[{space, folder}]).push_back(std::move(pin));
      }
    }
  std::string out =
      "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n<!-- This is an automatically generated file.\n"
      "     It will be read and overwritten.\n     DO NOT EDIT! -->\n"
      "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
      "<TITLE>Bookmarks</TITLE>\n<H1>Bookmarks</H1>\n<DL><p>\n";
  auto indent = [](size_t depth) { return std::string(4 * (depth + 1), ' '); };
  auto link = [&](const Pin& pin, size_t depth) {
    out += indent(depth) + "<DT><A HREF=\"" + EscapeBookmarkText(pin.url) + "\">" + EscapeBookmarkText(pin.title) + "</A>\n";
  };
  auto open_folder = [&](const std::string& name, size_t depth) {
    out += indent(depth) + "<DT><H3>" + EscapeBookmarkText(name.empty() ? "Folder" : name) + "</H3>\n" + indent(depth) + "<DL><p>\n";
  };
  auto close_folder = [&](size_t depth) { out += indent(depth) + "</DL><p>\n"; };
  std::set<std::string> written;
  std::function<void(const std::string&, const std::string&, size_t)> list =
      [&](const std::string& space, const std::string& folder, size_t depth) {
        if (depth > 64) return;
        const auto& items = pins[{space, folder}];
        std::vector<size_t> rows;
        std::vector<size_t> row_of(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
          const bool second = i > 0 && !items[i].split.empty() && items[i - 1].split == items[i].split &&
                              items[i - 1].window == items[i].window;
          if (!second) rows.push_back(i);
          row_of[i] = rows.back();
        }
        std::vector<std::pair<size_t, std::string>> placed;
        for (const auto& id : children[{space, folder}]) {
          if (written.contains(id)) continue;
          const auto& record = *folders[id];
          const auto* before = record.FindString("before_pin");
          const auto slot = record.FindInt("slot");
          size_t at = folder.empty() ? 0 : items.size();
          if (before && before->empty()) {
            at = items.size();
          } else if (before) {
            bool found = false;
            for (size_t i = 0; i < items.size() && !found; ++i)
              if (items[i].id == *before) { at = row_of[i]; found = true; }
            if (!found && slot) at = static_cast<size_t>(std::max(*slot, 0)) < rows.size() ? rows[static_cast<size_t>(std::max(*slot, 0))] : items.size();
          } else if (slot) {
            at = static_cast<size_t>(std::max(*slot, 0)) < rows.size() ? rows[static_cast<size_t>(std::max(*slot, 0))] : items.size();
          }
          placed.emplace_back(at, id);
        }
        std::stable_sort(placed.begin(), placed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        size_t next = 0;
        for (size_t i = 0; i <= items.size(); ++i) {
          while (next < placed.size() && placed[next].first == i) {
            const auto& id = placed[next++].second;
            if (!written.insert(id).second) continue;
            open_folder(text(*folders[id], "name"), depth);
            list(space, id, depth + 1);
            close_folder(depth);
          }
          if (i < items.size()) link(items[i], depth);
        }
      };
  if (!favorites.empty()) {
    open_folder("Favorites", 0);
    for (const auto& pin : favorites) link(pin, 1);
    close_folder(0);
  }
  for (const auto& [id, name] : spaces) {
    open_folder(name.empty() ? "Space" : name, 0);
    list(id, "", 1);
    // Folders a cycle left out sit at their Space.
    for (const auto& [folder_id, record] : folders)
      if (text(*record, "space_id") == id && written.insert(folder_id).second) {
        open_folder(text(*record, "name"), 1);
        list(id, folder_id, 2);
        close_folder(1);
      }
    close_folder(0);
  }
  return out + "</DL><p>\n";
}

// Adds an export's Archive records (their Spaces already the Profile's, as the
// parser maps them) to the Profile's own list, each page once. How many were
// added; 0 when the list is managed or absent.
inline size_t ImportArchive(PrefService* prefs, const base::ListValue& archive) {
  const auto* pref = prefs ? prefs->FindPreference(kImportedArchivePref) : nullptr;
  if (!pref || !pref->IsUserModifiable()) return 0;
  const auto existing = ParseArchiveList(&prefs->GetList(kImportedArchivePref));
  const auto merged = MergeArchive(existing, ParseArchiveList(&archive));
  if (merged == existing) return 0;
  prefs->SetList(kImportedArchivePref, ArchiveListToValue(merged));
  // How many of the list's records are new (at the cap, newer ones replace the oldest).
  std::set<std::string> had;
  for (const auto& record : existing) had.insert(record.id);
  size_t added = 0;
  for (const auto& record : merged) added += had.contains(record.id) ? 0 : 1;
  return added;
}

// What an import of a Crescent export does to the Profile it makes: the
// theme, then the settings (crescent_profile, from the parser).
inline void ApplyImportedProfile(PrefService* prefs, const base::DictValue& crescent_profile) {
  if (const auto* appearance = crescent_profile.FindDict("appearance")) ImportAppearance(prefs, *appearance);
  if (const auto* settings = crescent_profile.FindDict("settings")) ImportOrganizationSettings(prefs, *settings);
  if (const auto* archive = crescent_profile.FindList("archive")) ImportArchive(prefs, *archive);
}

}  // namespace crescent
