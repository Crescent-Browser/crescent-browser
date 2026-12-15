// Copyright 2026 Crescent Authors. MIT License.
// A Profile's Crescent export (crescent_export.h, crescent-local-export/v2) built without a dialog, so that a joined Mac can save a Profile's own Spaces and pins to a file BEFORE it merges them into the
// Hub's (docs/design/mac-to-mac-sync.md, B5): a merge sets the names and addresses of what both Macs have under one id to the Hub's, and this file is what the person can go back to. The same text
// Settings > Advanced > Export Crescent Data saves. Implemented in settings_view.cc, which builds it.
#ifndef CRESCENT_CRESCENT_EXPORT_WRITER_H_
#define CRESCENT_CRESCENT_EXPORT_WRITER_H_

#include <optional>
#include <string>

class BrowserWindowInterface;

namespace crescent {

struct ExportAttempt {
  std::optional<std::string> text;  // the export, pretty-printed JSON
  std::string why;                  // when there is none: SPACES_MALFORMED (the saved organization does not read), ARCHIVE_LOADING (closed tabs are still loading: try again in a moment), NOT_WRITTEN
  bool archive_loading = false;
};
// On the UI thread, from a window of the Profile to export.
ExportAttempt BuildCrescentExportText(BrowserWindowInterface* browser);

}  // namespace crescent

#endif  // CRESCENT_CRESCENT_EXPORT_WRITER_H_
