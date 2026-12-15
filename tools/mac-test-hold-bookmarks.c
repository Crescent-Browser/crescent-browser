// Copyright 2026 Crescent Authors. MIT License.
// For a QA run of the macOS browser, loaded with DYLD_INSERT_LIBRARIES into an ad-hoc signed test copy: while the file
// named by CRESCENT_TEST_HOLD exists, writing a new Profile's bookmark store (EncryptedBookmarks2, the file an import
// waits for before it publishes the Profile; the plain Bookmarks copy comes after it) waits, 25 s at most, so the
// import can be observed while that Profile is still unpublished. It says "holding" on stderr when it starts waiting.
// Build: xcrun clang -dynamiclib -o hold.dylib tools/mac-test-hold-bookmarks.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int HeldRename(const char* from, const char* to) {
  const char* hold = getenv("CRESCENT_TEST_HOLD");
  const size_t length = strlen(to);
  static const char kStore[] = "/EncryptedBookmarks2";
  const size_t store = sizeof(kStore) - 1;
  if (hold && strstr(to, "/Profile ") && length > store && strcmp(to + length - store, kStore) == 0) {
    for (int i = 0; i < 250 && access(hold, F_OK) == 0; ++i) {
      if (i == 0) fprintf(stderr, "CRESCENT_TEST_HOLD holding %s\n", to);
      usleep(100000);
    }
  }
  return rename(from, to);
}

__attribute__((used)) static const struct {
  const void* replacement;
  const void* replaced;
} kInterpose[] __attribute__((section("__DATA,__interpose"))) = {{(const void*)HeldRename, (const void*)rename}};
