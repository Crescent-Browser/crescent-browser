// Copyright 2026 Crescent Authors. MIT License.
// Normalization (unicode_normalize.cc) against the data its tables are made from, and against Unicode's conformance cases. The arguments are the unicode/
// folder and a file in the form of NormalizationTest.txt: test/normalization_cases.txt, or Unicode's whole file.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/unicode_normalize.h"

using crescent::config::CanonicalCombiningClass;
using crescent::config::CaselessKey;
using crescent::config::FirstDefaultIgnorable;
using crescent::config::IsDefaultIgnorable;
using crescent::config::IsNfc;
using crescent::config::ToNfc;
using crescent::config::ToNfd;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok && ++g_failures < 20) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

std::string Utf8(const std::vector<uint32_t>& codes) {
  std::string out;
  for (const uint32_t c : codes) {
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else if (c < 0x800) {
      out += static_cast<char>(0xC0 | (c >> 6));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xE0 | (c >> 12));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (c >> 18));
      out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    }
  }
  return out;
}

std::vector<uint32_t> Codes(const std::string& hex) {
  std::vector<uint32_t> out;
  std::istringstream words(hex);
  std::string word;
  while (words >> word) out.push_back(static_cast<uint32_t>(std::stoul(word, nullptr, 16)));
  return out;
}

struct Data {
  std::map<uint32_t, uint8_t> classes;
  std::map<uint32_t, std::vector<uint32_t>> decompositions;  // canonical, one step
  std::set<uint32_t> excluded;
};

Data ReadData(const std::string& folder) {
  Data data;
  std::ifstream file(folder + "/NormalizationData.txt", std::ios::binary);
  std::string line;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream row(line);
    std::vector<std::string> fields;
    std::string field;
    while (std::getline(row, field, ';')) fields.push_back(field);
    if (fields.size() < 6) continue;
    const uint32_t code = static_cast<uint32_t>(std::stoul(fields[0], nullptr, 16));
    if (fields[3] != "0") data.classes[code] = static_cast<uint8_t>(std::stoul(fields[3]));
    if (!fields[5].empty() && fields[5][0] != '<') data.decompositions[code] = Codes(fields[5]);
  }
  std::ifstream exclusions(folder + "/CompositionExclusions.txt", std::ios::binary);
  while (std::getline(exclusions, line)) {
    const std::vector<uint32_t> codes = Codes(line.substr(0, line.find('#')));
    if (!codes.empty()) data.excluded.insert(codes[0]);
  }
  return data;
}

uint8_t Class(const Data& data, uint32_t code) {
  const auto found = data.classes.find(code);
  return found == data.classes.end() ? 0 : found->second;
}

void Expand(const Data& data, uint32_t code, std::vector<uint32_t>& out) {
  const auto found = data.decompositions.find(code);
  if (found == data.decompositions.end()) {
    out.push_back(code);
    return;
  }
  for (const uint32_t part : found->second) Expand(data, part, out);
}

// Every code point: its class, its decomposition and whether composition gives it back.
void EveryCodePoint(const Data& data) {
  Check(data.classes.size() > 900 && data.decompositions.size() > 2000 && data.excluded.size() > 70, "the data was read");
  for (uint32_t code = 0; code <= 0x10FFFF; ++code) {
    if (code >= 0xD800 && code <= 0xDFFF) continue;
    const std::string name = "U+" + std::to_string(code);
    Check(CanonicalCombiningClass(code) == Class(data, code), name + " class");
    if (code >= 0xAC00 && code < 0xAC00 + 11172) continue;  // Hangul: by arithmetic, checked by the cases
    std::vector<uint32_t> full;
    Expand(data, code, full);
    // Each run of non-starters is sorted by class on its own: "a starter is never moved" is not an order a sort can be given.
    const auto starts = [&](uint32_t c) { return Class(data, c) == 0; };
    for (auto begin = full.begin(); begin != full.end();) {
      if (starts(*begin)) {
        ++begin;
        continue;
      }
      const auto end = std::find_if(begin, full.end(), starts);
      std::stable_sort(begin, end, [&](uint32_t a, uint32_t b) { return Class(data, a) < Class(data, b); });
      begin = end;
    }
    const std::string text = Utf8({code});
    Check(ToNfd(text) == Utf8(full), name + " NFD");
    const auto found = data.decompositions.find(code);
    const bool never = found != data.decompositions.end() &&
                       (data.excluded.count(code) || found->second.size() == 1 || Class(data, code) != 0 || Class(data, found->second[0]) != 0);
    Check((ToNfc(text) != text) == never, name + " NFC of itself");
    if (found != data.decompositions.end() && found->second.size() == 2) {
      Check((ToNfc(Utf8(found->second)) == text) == !never, name + " composes from its parts");
    }
  }
}

// source;NFC;NFD;NFKC;NFKD. NFC(c1)=NFC(c2)=NFC(c3)=c2, NFC(c4)=NFC(c5)=c4, NFD(c1..c3)=c3, NFD(c4,c5)=c5.
void Cases(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::string line;
  size_t cases = 0;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#' || line[0] == '@') continue;
    std::istringstream row(line.substr(0, line.find('#')));
    std::vector<std::string> c;
    std::string field;
    while (std::getline(row, field, ';') && c.size() < 5) c.push_back(Utf8(Codes(field)));
    if (c.size() != 5) continue;
    ++cases;
    for (int i = 0; i < 3; ++i) {
      Check(ToNfc(c[i]) == c[1], "NFC " + line);
      Check(ToNfd(c[i]) == c[2], "NFD " + line);
      Check(IsNfc(c[i]) == (c[i] == c[1]), "IsNfc " + line);
    }
    for (int i = 3; i < 5; ++i) {
      Check(ToNfc(c[i]) == c[3], "NFC " + line);
      Check(ToNfd(c[i]) == c[4], "NFD " + line);
    }
  }
  Check(cases >= 4000, "only " + std::to_string(cases) + " conformance cases were read");
}

void Words() {
  Check(IsNfc("") && IsNfc("abc") && IsNfc("\xC3\xA9"), "plain text and é are in NFC");
  Check(!IsNfc("e\xCC\x81"), "e and a combining acute are not");
  Check(!IsNfc("\xFF") && !IsNfc("\xC3") && !IsNfc("\xED\xA0\x80") && !IsNfc("\xC0\xAF"), "what is not UTF-8 is in no form");
  Check(!ToNfc("\x80") && !ToNfd("\x80") && !CaselessKey("\x80"), "and has none");
  const auto same = [](const std::string& a, const std::string& b) { return CaselessKey(a) && CaselessKey(a) == CaselessKey(b); };
  Check(same("Lib/A.js", "lib/a.JS"), "capitals");
  Check(same("AMZ", "amz") && CaselessKey("AMZ") == "amz", "the whole alphabet, ends included");
  // U+11A7 sits just before the trailing consonants and composes with nothing.
  Check(IsNfc("\xEA\xB0\x80\xE1\x86\xA7") && ToNfc("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA7") == "\xEA\xB0\x80\xE1\x86\xA7", "no syllable takes U+11A7");
  Check(same("\xC3\x89", "e\xCC\x81"), "É, and e with a combining acute");
  Check(same("stra\xC3\x9F" "e", "STRASSE"), "ß folds to ss");
  Check(same("\xC4\xB0", "i\xCC\x87"), "İ folds to i and a dot above");
  Check(same("\xC5\xBF", "S"), "long s");
  Check(same("\xE2\x84\xAA", "k"), "the Kelvin sign");
  Check(same("\xCF\x82", "\xCE\xA3"), "final sigma and capital sigma");
  Check(same("\xE1\xBE\xB3", "\xCE\xB1\xCE\xB9"), "alpha with ypogegrammi folds to alpha iota");
  // U+0345 reorders after U+0301 only once it is decomposed first, as D145 has it.
  Check(same("\xCD\x85\xCC\x81", "\xCC\x81\xCE\xB9"), "the order of marks before and after folding");
  Check(!same("a", "b") && !same("i", "\xC4\xB1") && !same("o", "\xC3\xB6"), "other letters stay apart");
}

// Default_Ignorable_Code_Point: every code point against the lines of unicode/DefaultIgnorable.txt, which are those of Unicode's DerivedCoreProperties.txt.
void Ignorable(const std::string& folder) {
  std::set<uint32_t> listed;
  std::ifstream file(folder + "/DefaultIgnorable.txt", std::ios::binary);
  std::string line;
  size_t runs = 0;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#') continue;
    const std::string range = line.substr(0, line.find(' '));
    const size_t dots = range.find("..");
    const uint32_t first = static_cast<uint32_t>(std::stoul(range.substr(0, dots), nullptr, 16));
    const uint32_t last = dots == std::string::npos ? first : static_cast<uint32_t>(std::stoul(range.substr(dots + 2), nullptr, 16));
    for (uint32_t code = first; code <= last; ++code) listed.insert(code);
    ++runs;
  }
  Check(runs == 27 && listed.size() == 4174, "the data was read: " + std::to_string(runs) + " lines, " + std::to_string(listed.size()) + " code points");
  size_t wrong = 0;
  for (uint32_t code = 0; code <= 0x10FFFF; ++code) {
    if (IsDefaultIgnorable(code) != (listed.count(code) != 0)) ++wrong;
  }
  Check(wrong == 0, std::to_string(wrong) + " code points are not as DefaultIgnorable.txt has them");
  Check(!IsDefaultIgnorable(0x110000) && !IsDefaultIgnorable(0xFFFFFFFF), "and nothing past Unicode");
  // The bidirectional controls (Bidi_Control in PropList.txt) are all among them.
  for (const uint32_t code : {0x061Cu, 0x200Eu, 0x200Fu, 0x202Au, 0x202Bu, 0x202Cu, 0x202Du, 0x202Eu, 0x2066u, 0x2067u, 0x2068u, 0x2069u}) {
    Check(IsDefaultIgnorable(code), "a bidi control is ignorable: " + std::to_string(code));
  }
  for (const uint32_t code : {0x00ADu, 0x200Bu, 0x200Du, 0xFE0Fu, 0xFEFFu, 0x3164u, 0xFFA0u, 0xE0001u, 0xE01EFu}) Check(IsDefaultIgnorable(code), "ignorable: " + std::to_string(code));
  for (const uint32_t code : {0x0041u, 0x00A0u, 0x00ACu, 0x00AEu, 0x2000u, 0x200Au, 0x2010u, 0x2070u, 0xFE10u, 0xFEFEu, 0xFFA1u, 0xE1000u, 0x10FFFFu}) {
    Check(!IsDefaultIgnorable(code), "not ignorable: " + std::to_string(code));
  }
  // In text: the first one, with the code point.
  Check(!FirstDefaultIgnorable("") && !FirstDefaultIgnorable("review.js") && !FirstDefaultIgnorable("caf\xC3\xA9 \xE6\x97\xA5"), "text with none");
  Check(FirstDefaultIgnorable("review\xC2\xAD.js") == 0xADu, "a soft hyphen");
  Check(FirstDefaultIgnorable("a\xE2\x80\xAE" "b\xC2\xAD") == 0x202Eu, "the first of two");
  Check(FirstDefaultIgnorable("\xF3\xA0\x87\xAF") == 0xE01EFu, "one of four bytes");
  Check(!FirstDefaultIgnorable("\xFF\xC2\xAD") && !FirstDefaultIgnorable("\xC2"), "text that is not UTF-8 is not read");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <unicode folder> <cases file>\n", argv[0]);
    return 2;
  }
  EveryCodePoint(ReadData(argv[1]));
  Cases(argv[2]);
  Words();
  Ignorable(argv[1]);
  std::printf("unicode normalize: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
