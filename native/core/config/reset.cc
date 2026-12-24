// Copyright 2026 Crescent Authors. MIT License.
// The shipped examples, backup names and the line diff (see reset.h).
#include "native/core/config/reset.h"

#include <algorithm>
#include <charconv>
#include <vector>

namespace crescent::config {

bool HasExample(std::string_view name) {
  for (const char* file : kExampleFiles) {
    if (name == file) return true;
  }
  return false;
}

std::string UserExample(std::string_view file, std::string_view shipped) {
  constexpr std::string_view kJsonc = ".jsonc";
  const bool jsonc = file.size() >= kJsonc.size() && file.substr(file.size() - kJsonc.size()) == kJsonc;
  const std::string mark = jsonc ? "//" : "#";
  const std::string title = mark + " Crescent's shipped defaults for " + std::string(file) + ".";
  bool titled = false;
  size_t begin = 0;
  while (begin < shipped.size()) {
    const size_t end = shipped.find('\n', begin);
    if (end == std::string_view::npos) break;
    std::string_view line = shipped.substr(begin, end - begin);
    const bool crlf = !line.empty() && line.back() == '\r';
    if (crlf) line.remove_suffix(1);
    if (line.empty()) {  // the block ends here
      if (!titled) break;
      const std::string eol = crlf ? "\r\n" : "\n";
      std::string out = mark + " Your own " + std::string(file) +
                        " for Crescent Browser. Edit it freely: Crescent reads it on top of its own defaults, and updates keep your changes." + eol;
      out += mark + " Settings > Advanced > Reset " + std::string(file) + "\xE2\x80\xA6 puts Crescent's example back, keeping this file as a backup first." + eol;
      out += shipped.substr(begin);  // from the blank line on, as shipped
      return out;
    }
    if (line.substr(0, mark.size()) != mark) break;
    titled = titled || line == title;
    begin = end + 1;
  }
  return std::string(shipped);
}

std::string BackupName(std::string_view file, int64_t unix_seconds, int attempt) {
  std::string name(file);
  name += ".bak." + std::to_string(unix_seconds);
  if (attempt > 0) name += "-" + std::to_string(attempt);
  return name;
}

bool IsBackupName(std::string_view file, std::string_view name) {
  const std::string start = std::string(file) + ".bak.";
  if (!name.starts_with(start)) return false;
  const char* const end = name.data() + name.size();
  int64_t seconds = 0;
  int attempt = 0;
  std::from_chars_result read = std::from_chars(name.data() + start.size(), end, seconds);
  if (read.ec != std::errc()) return false;
  if (read.ptr != end) {
    if (*read.ptr != '-') return false;
    read = std::from_chars(read.ptr + 1, end, attempt);
    if (read.ec != std::errc() || read.ptr != end) return false;
  }
  // Written back, it is the same name: no sign, leading zero or "-0" that BackupName never writes.
  return seconds >= 0 && attempt >= 0 && attempt < kMaxBackupAttempts && BackupName(file, seconds, attempt) == name;
}

std::optional<std::string> CreateBackup(std::string_view file, int64_t unix_seconds, const std::function<CreateOutcome(const std::string&)>& create) {
  for (int attempt = 0; attempt < kMaxBackupAttempts; ++attempt) {
    std::string name = BackupName(file, unix_seconds, attempt);
    switch (create(name)) {
      case CreateOutcome::kCreated:
        return name;
      case CreateOutcome::kExists:
        break;
      case CreateOutcome::kFailed:
        return std::nullopt;
    }
  }
  return std::nullopt;
}

namespace {

// The table of the longest common subsequence holds at most this many cells (16 MB). A larger changed middle is shown as all removed, then all added.
constexpr size_t kMaxCells = 4u << 20;
constexpr size_t kContext = 3;

std::vector<std::string_view> Lines(std::string_view text) {
  std::vector<std::string_view> lines;
  size_t begin = 0;
  while (begin < text.size()) {
    size_t end = text.find('\n', begin);
    const bool ended = end != std::string_view::npos;
    if (!ended) end = text.size();
    std::string_view line = text.substr(begin, end - begin);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    lines.push_back(line);
    begin = end + 1;
  }
  return lines;
}

struct Op {
  char kind;  // ' ', '-', '+'
  std::string_view line;
};

std::vector<Op> Script(const std::vector<std::string_view>& a, const std::vector<std::string_view>& b) {
  std::vector<Op> ops;
  size_t head = 0;
  while (head < a.size() && head < b.size() && a[head] == b[head]) ++head;
  size_t tail = 0;
  while (tail < a.size() - head && tail < b.size() - head && a[a.size() - 1 - tail] == b[b.size() - 1 - tail]) ++tail;
  for (size_t i = 0; i < head; ++i) ops.push_back({' ', a[i]});
  const size_t n = a.size() - head - tail;
  const size_t m = b.size() - head - tail;
  if (n != 0 && m != 0 && (n + 1) <= kMaxCells / (m + 1)) {
    // common[i][j]: the longest common subsequence of what is left of a from i and of b from j.
    std::vector<uint32_t> common((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> uint32_t& { return common[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;) {
      for (size_t j = m; j-- > 0;) {
        at(i, j) = a[head + i] == b[head + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
      }
    }
    size_t i = 0, j = 0;
    while (i < n || j < m) {
      if (i < n && j < m && a[head + i] == b[head + j]) {
        ops.push_back({' ', a[head + i]});
        ++i;
        ++j;
      } else if (i < n && (j == m || at(i + 1, j) >= at(i, j + 1))) {
        ops.push_back({'-', a[head + i++]});
      } else {
        ops.push_back({'+', b[head + j++]});
      }
    }
  } else {
    for (size_t i = 0; i < n; ++i) ops.push_back({'-', a[head + i]});
    for (size_t j = 0; j < m; ++j) ops.push_back({'+', b[head + j]});
  }
  for (size_t i = a.size() - tail; i < a.size(); ++i) ops.push_back({' ', a[i]});
  return ops;
}

// "@@ -3,7 +3,6 @@": a side with no lines names the line before the gap, as diff(1) does.
std::string Range(size_t before_it, size_t count) {
  const size_t start = count == 0 ? before_it : before_it + 1;
  return count == 1 ? std::to_string(start) : std::to_string(start) + "," + std::to_string(count);
}

}  // namespace

LineDiff DiffLines(std::string_view before, std::string_view after, std::string_view before_name, std::string_view after_name, size_t max_lines, bool whole) {
  LineDiff diff;
  if (before == after) return diff;
  const std::vector<Op> ops = Script(Lines(before), Lines(after));
  const size_t context = whole ? ops.size() : kContext;
  for (const Op& op : ops) {
    diff.removed += op.kind == '-';
    diff.added += op.kind == '+';
  }
  // A line past the cap is only counted: no string is made for it, however large the change.
  size_t shown = 0;
  auto room = [&] {
    if (shown < max_lines) {
      ++shown;
      return true;
    }
    ++diff.hidden_lines;
    return false;
  };
  auto add = [&](std::string_view prefix, std::string_view rest) {
    if (!room()) return;
    diff.text += prefix;
    diff.text += rest;
    diff.text += '\n';
  };
  add("--- ", before_name);
  add("+++ ", after_name);
  if (diff.removed == 0 && diff.added == 0) add("(only the line endings or the final newline differ)", "");
  size_t a_seen = 0, b_seen = 0;  // lines of each side before ops[i]
  size_t i = 0;
  while (i < ops.size()) {
    if (ops[i].kind == ' ') {
      ++a_seen;
      ++b_seen;
      ++i;
      continue;
    }
    // A hunk: from three lines before this change to three after the last change that is no more than six unchanged lines from the one before it.
    const size_t first = i - std::min(i, context);
    size_t last = i;
    for (size_t j = i + 1; j < ops.size() && j - last <= 2 * context + 1; ++j) {
      if (ops[j].kind != ' ') last = j;
    }
    const size_t end = std::min(ops.size(), last + 1 + context);
    size_t a_count = 0, b_count = 0;
    for (size_t j = first; j < end; ++j) {
      a_count += ops[j].kind != '+';
      b_count += ops[j].kind != '-';
    }
    if (room()) diff.text += "@@ -" + Range(a_seen - (i - first), a_count) + " +" + Range(b_seen - (i - first), b_count) + " @@\n";
    for (size_t j = first; j < end; ++j) add(std::string_view(&ops[j].kind, 1), ops[j].line);
    for (size_t j = i; j < end; ++j) {
      a_seen += ops[j].kind != '+';
      b_seen += ops[j].kind != '-';
    }
    i = end;
  }
  if (diff.hidden_lines != 0) {
    diff.text += "\xE2\x80\xA6 " + std::to_string(diff.hidden_lines) + (diff.hidden_lines == 1 ? " more line\n" : " more lines\n");
  }
  return diff;
}

std::string DiffSummary(const LineDiff& diff) {
  auto count = [](size_t n) { return std::to_string(n) + (n == 1 ? " line" : " lines"); };
  return count(diff.removed) + " removed, " + count(diff.added) + " added";
}

}  // namespace crescent::config
