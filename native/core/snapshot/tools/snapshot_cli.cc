// Copyright 2026 Crescent Authors. MIT License.
// crescent_snapshot_cli <extract.json> [<out.html>]: writes a snapshot from the extractor's JSON with no pictures (each shows as left out), and prints
// what the writer reports. For checking the extractor's output against the writer (tools/snapshot-extract-check.mjs); not part of either app.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "native/core/snapshot/snapshot.h"

namespace {
class NoEncoder : public crescent::snapshot::Encoder {
 public:
  bool Encode(const crescent::snapshot::Image&, int, int, bool, crescent::snapshot::Encoded*) override { return false; }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: crescent_snapshot_cli <extract.json> [<out.html>]\n");
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  if (!in) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  NoEncoder encoder;
  const crescent::snapshot::Result r = crescent::snapshot::Write(json, {}, encoder);
  if (!r.ok) {
    std::printf("{\"ok\":false,\"error\":\"%s\"}\n", r.error.c_str());
    return 1;
  }
  std::string notes;
  for (const std::string& n : r.notes) notes += (notes.empty() ? "\"" : ",\"") + n + "\"";
  std::printf("{\"ok\":true,\"bytes\":%zu,\"text\":%zu,\"leftOut\":%d,\"notes\":[%s]}\n", r.html.size(), r.text, r.left_out, notes.c_str());
  if (argc > 2) std::ofstream(argv[2], std::ios::binary) << r.html;
  return 0;
}
