// Copyright 2026 Crescent Authors. MIT License.
// Tests for entry_id.h: the one rule for the id of a config entry, [a-z0-9][a-z0-9_-]{0,47}.
#include <cstdio>
#include <string>

#include "native/core/config/entry_id.h"

using crescent::config::IsEntryId;
using crescent::config::IsMenuId;
using crescent::config::kMaxEntryIdBytes;
using crescent::config::kMaxMenuIdBytes;
using crescent::config::kMaxMenuIdParts;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

void Accepted() {
  for (const char* id : {"a", "0", "work", "github-work", "jira_1", "0-example", "a-", "a_", "a--b", "a__b", "9lives", "x0"}) Check(IsEntryId(id), std::string("accepts \"") + id + "\"");
  Check(IsEntryId(std::string(kMaxEntryIdBytes, 'a')), "accepts 48 bytes");
  Check(IsEntryId("a" + std::string(kMaxEntryIdBytes - 1, '-')), "accepts 48 bytes ending in dashes");
  Check(IsEntryId("0123456789abcdefghijklmnopqrstuvwxyz_-0123456789"), "accepts every allowed character");
}

void Refused() {
  Check(!IsEntryId(""), "refuses the empty id");
  Check(!IsEntryId(std::string(kMaxEntryIdBytes + 1, 'a')), "refuses 49 bytes");
  Check(kMaxEntryIdBytes == 48, "the limit is 48 bytes, which keeps cfg.<kind>.<id> inside 64 characters");
  for (const char* id : {"-a", "_a", "-", "_", "Work", "wOrk", "worK", "A", "a b", " a", "a ", "a\t", "a\n", "a.b", "a/b", "a:b", "a+b", "a@b", "a!", "é", "caf\xC3\xA9", "\xD0\xB0", "\xEF\xBC\xA1"})
    Check(!IsEntryId(id), std::string("refuses \"") + id + "\"");
  Check(!IsEntryId(std::string_view("a\0b", 3)), "refuses an embedded NUL");
  Check(!IsEntryId(std::string_view("\0", 1)), "refuses a lone NUL");
  Check(!IsEntryId("a\x7F"), "refuses DEL");
  Check(!IsEntryId("a\xC2\xA0"), "refuses a no-break space");
  Check(!IsEntryId("\xE2\x80\xAE" "a"), "refuses a right-to-left override");
}

// The rule is usable at compile time, so a table of ids can be checked where it is written.
static_assert(IsEntryId("github-work"));
static_assert(!IsEntryId("Work"));
static_assert(!IsEntryId(""));
static_assert(IsMenuId("a.b.c.d"));
static_assert(IsMenuId("_a"));
static_assert(!IsMenuId("a.b.c.d.e"));
static_assert(!IsMenuId("a-b"));

void MenuIds() {
  Check(kMaxMenuIdBytes == 48 && kMaxMenuIdParts == 4, "a menu id is at most 4 parts and 48 bytes");
  for (const char* id : {"a", "tab", "work", "a.b", "a.b.c", "a.b.c.d", "_a", "a_b", "a1", "9", "a.b_c.d"}) Check(IsMenuId(id), std::string("menu accepts \"") + id + "\"");
  Check(IsMenuId(std::string(kMaxMenuIdBytes, 'a')), "a menu id of 48 bytes");
  Check(!IsMenuId(std::string(kMaxMenuIdBytes + 1, 'a')), "a menu id of 49 bytes");
  for (const char* id : {"", ".", "a.", ".a", "a..b", "a.b.c.d.e", "a-b", "a.b-c", "Work", "a.B", "a/b", "a b"}) Check(!IsMenuId(id), std::string("menu refuses \"") + id + "\"");
}

}  // namespace

int main() {
  Accepted();
  Refused();
  MenuIds();
  std::printf("entry id: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
