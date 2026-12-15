// Copyright 2026 Crescent Authors. MIT License.
// Deceptive download names (port plan later backlog; the Crest security
// study, item 13). Chromium already keeps format characters out of the name
// on disk (base::i18n::ReplaceIllegalCharactersInPath). These rules cover
// what Crescent shows and what it warns about. Pure; tested in
// sidebar_policy_smoke (DOWNLOAD_NAMES_PASS).
#pragma once

#include <algorithm>
#include <string>
#include <string_view>

#include "base/containers/fixed_flat_set.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversion_utils.h"
#include "third_party/icu/source/common/unicode/uchar.h"

namespace crescent {

// Code points that change how a name reads without being seen: controls,
// format characters (bidi embeddings, overrides, isolates and marks — an
// override turns "invoice‮fdp.exe" into what looks like "invoiceexe.pdf" —
// zero-width spaces, soft hyphens, tags, the byte-order mark) and line and
// paragraph separators. The zero-width joiner and non-joiner stay: they shape
// Arabic, Indic and emoji text and can't reorder anything.
inline bool IsDeceptiveNameCodePoint(UChar32 c) {
  if (c == 0x200C || c == 0x200D) return false;
  switch (u_charType(c)) {
    case U_CONTROL_CHAR:
    case U_FORMAT_CHAR:
    case U_LINE_SEPARATOR:
    case U_PARAGRAPH_SEPARATOR:
      return true;
    default:
      return false;
  }
}

// A download's name as Crescent shows it (the Library, the downloads popover,
// their search, tooltips, accessibility names and the delete prompt): the
// same letters in the order they're stored, so the extension shown is the
// real one. Unpaired surrogates are dropped too.
inline std::u16string DownloadDisplayName(std::u16string_view name) {
  std::u16string shown;
  shown.reserve(name.size());
  for (size_t i = 0; i < name.size(); ++i) {
    const size_t start = i;
    UChar32 c = 0;
    if (!base::ReadUnicodeCharacter(name, &i, &c) || IsDeceptiveNameCodePoint(c)) continue;
    shown.append(name.substr(start, i - start + 1));
  }
  return shown;
}

// A long name shortened in the middle, keeping its end (and so its
// extension) in view: padding can't push the real extension out of the row.
inline std::u16string ElideDownloadName(std::u16string_view name, size_t max_length = 80) {
  if (name.size() <= max_length) return std::u16string(name);
  const size_t tail_length = std::min<size_t>(24, max_length / 3);
  size_t head_end = max_length - tail_length - 1;
  size_t tail_start = name.size() - tail_length;
  // Never split a surrogate pair.
  if (head_end > 0 && (name[head_end] & 0xFC00) == 0xDC00) --head_end;
  if ((name[tail_start] & 0xFC00) == 0xDC00) ++tail_start;
  return std::u16string(name.substr(0, head_end)) + u"…" + std::u16string(name.substr(tail_start));
}

// A name Windows reserves for a device ("CON", "PRN", "AUX", "NUL", "COM1" to
// "COM9", "LPT1" to "LPT9"), judged on the part before the first dot, as
// Windows does ("con.txt" is the console), without regard to case.
inline bool IsWindowsDeviceName(std::u16string_view name) {
  std::u16string stem(name.substr(0, name.find(u'.')));
  for (char16_t& c : stem) {
    if (c >= u'a' && c <= u'z') c = static_cast<char16_t>(c - u'a' + u'A');
  }
  while (!stem.empty() && stem.back() == u' ') stem.pop_back();
  if (stem == u"CON" || stem == u"PRN" || stem == u"AUX" || stem == u"NUL") return true;
  return stem.size() == 4 && (stem.starts_with(u"COM") || stem.starts_with(u"LPT")) && stem[3] >= u'1' &&
         stem[3] <= u'9';
}

// The Save panel's suggested name for a portrait capture
// (crescent/page_capture_policy.h): the page's title with what a file name
// can't hold turned to spaces and the invisible and reordering characters
// dropped, then " portrait.png". At most 60 characters of title; "Page" for
// one that is empty; a name Windows keeps for a device ("CON.example") gets
// an underscore in front.
inline std::u16string PortraitFileName(std::u16string_view title) {
  std::u16string clean;
  bool space = true;  // trims the start and collapses runs
  for (const char16_t c : DownloadDisplayName(title)) {
    const bool unsafe = c == u'/' || c == u'\\' || c == u':' || c == u'*' || c == u'?' || c == u'"' || c == u'<' ||
                        c == u'>' || c == u'|' || c == u' ' || c == u'\t' || c == 0xA0;
    if (unsafe) {
      if (!space) clean.push_back(u' ');
      space = true;
    } else {
      clean.push_back(c);
      space = false;
    }
  }
  while (!clean.empty() && (clean.back() == u' ' || clean.back() == u'.')) clean.pop_back();
  while (!clean.empty() && clean.front() == u'.') clean.erase(clean.begin());  // never hidden
  if (clean.size() > 60) {
    size_t end = 60;
    if ((clean[end] & 0xFC00) == 0xDC00) --end;  // not between a surrogate pair
    clean.resize(end);
    while (!clean.empty() && clean.back() == u' ') clean.pop_back();
  }
  if (clean.empty()) clean = u"Page";
  std::u16string name = clean + u" portrait.png";
  if (IsWindowsDeviceName(name)) name.insert(name.begin(), u'_');
  return name;
}

// Extensions whose content is text (scripts, XML property lists and
// launchers): served as text/*, the server is telling the truth.
inline bool IsTextFormatExtension(std::string_view extension) {
  static constexpr auto kText = base::MakeFixedFlatSet<std::string_view>(
      {"applescript", "as", "atloc", "bash", "bat", "cmd", "command", "configprofile", "csh", "dart", "fileloc",
       "ftploc", "inetloc", "internetconnect", "jnlp", "js", "ksh", "mobileconfig", "networkconnect", "pl",
       "ps1", "py", "pyw", "rb", "sh", "tcsh", "vbs", "webloc", "zsh"});
  std::string lower = base::ToLowerASCII(extension);
  if (!lower.empty() && lower.front() == '.') lower.erase(0, 1);
  return kText.contains(lower);
}

// The server's declared type contradicts the file it sends: it calls a file
// that runs or installs something (one Chromium would let through on a
// gesture) an image, a PDF, audio, video or a font, or calls a binary one
// text. Scripts and property lists served as text are honest.
inline bool ContentTypeContradictsFile(std::string_view mime_type, std::string_view extension) {
  const std::string type =
      base::ToLowerASCII(base::TrimWhitespaceASCII(mime_type.substr(0, mime_type.find(';')), base::TRIM_ALL));
  for (const std::string_view prefix : {"image/", "audio/", "video/", "font/"}) {
    if (type.starts_with(prefix) && type.size() > prefix.size()) return true;
  }
  if (type == "application/pdf") return true;
  if (type.starts_with("text/") && type.size() > 5) return !IsTextFormatExtension(extension);
  return false;
}

}  // namespace crescent
