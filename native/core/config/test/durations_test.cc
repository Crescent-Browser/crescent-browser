// Copyright 2026 Crescent Authors. MIT License.
// Tests for ParseDuration (durations.h): "10m", "2h", and everything that is not one.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

#include "native/core/config/durations.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}

void Is(const std::string& text, int64_t seconds) {
  const std::optional<int64_t> got = ParseDuration(text);
  Check(got.has_value() && *got == seconds, "\"" + text + "\" is " + std::to_string(seconds) + " seconds, got " + (got ? std::to_string(*got) : std::string("none")));
}

void IsNot(const std::string& text) {
  const std::optional<int64_t> got = ParseDuration(text);
  Check(!got.has_value(), "\"" + text + "\" is not a duration, got " + (got ? std::to_string(*got) : std::string("none")));
}

void Units() {
  g_section = "units";
  Is("90s", 90);
  Is("5m", 300);
  Is("10m", 600);
  Is("30m", 1800);
  Is("2h", 7200);
  Is("24h", 86400);
  Is("1d", 86400);
  Is("2w", 1209600);
  Is("0s", 0);
  Is("007m", 420);  // leading zeros are digits
}

void Spaces() {
  g_section = "spaces";
  Is(" 10m", 600);
  Is("10m ", 600);
  Is("\t10m\n", 600);
  IsNot("1 0m");
  IsNot("10 m");
  IsNot("");
  IsNot("   ");
}

void NotDurations() {
  g_section = "not durations";
  IsNot("m");
  IsNot("10");
  IsNot("10x");
  IsNot("10M");   // units are lower case
  IsNot("10min");
  IsNot("10 minutes");
  IsNot("1.5h");
  IsNot("-5m");
  IsNot("+5m");
  IsNot("1h30m");
  IsNot("1e3s");
  IsNot("0x10m");
  IsNot("m10");
  IsNot("10m\xC2\xA0");  // a no-break space is not white space here
  IsNot("\xEF\xBC\x91\xEF\xBC\x90m");  // full-width digits
}

void Size() {
  g_section = "size";
  Is("999999999s", 999999999);
  Is("999999999w", int64_t{999999999} * 604800);  // the largest still fits
  IsNot("1000000000s");
  IsNot("0000000001s");  // ten digits, however small the number
  Is("000000001s", 1);   // nine digits
}

}  // namespace

int main() {
  Units();
  Spaces();
  NotDurations();
  Size();
  std::printf("config durations: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
