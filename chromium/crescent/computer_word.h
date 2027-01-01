// Copyright 2026 Crescent Authors. MIT License.
// What the texts a person reads call a computer. Macros, so that a text stays one literal: u"this " CRESCENT_COMPUTER ".".
#pragma once

#if defined(_WIN32)
#define CRESCENT_COMPUTER "PC"                  // the computer the browser runs on
#define CRESCENT_HUB_COMPUTER "Hub computer"    // the Hub, which may be a Mac or a PC
#define CRESCENT_PEER "computer"                // any other computer of the library, likewise
#else
#define CRESCENT_COMPUTER "Mac"
#define CRESCENT_HUB_COMPUTER "Hub Mac"
#define CRESCENT_PEER "Mac"
#endif
