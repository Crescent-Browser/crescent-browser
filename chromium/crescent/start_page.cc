// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/start_page.h"

namespace crescent {
namespace {

// Set once, on the UI thread, before any tab is opened.
StartPageProvider g_provider = nullptr;

}  // namespace

void SetStartPageProvider(StartPageProvider provider) { g_provider = provider; }

GURL StartPageUrlFor(Profile* profile) { return g_provider ? g_provider(profile) : GURL(kStartPageBlankURL); }

}  // namespace crescent
