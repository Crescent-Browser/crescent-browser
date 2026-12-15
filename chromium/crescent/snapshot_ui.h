// Copyright 2026 Crescent Authors. MIT License.
// The snapshot viewer (chrome://crescent-snapshot-viewer/) and the file it frames (chrome-untrusted://crescent-snapshot/). See snapshot_ui.cc.
#ifndef CRESCENT_SNAPSHOT_UI_H_
#define CRESCENT_SNAPSHOT_UI_H_

namespace content {
class WebUIConfigMap;
}

namespace crescent {

void RegisterSnapshotWebUIConfigs(content::WebUIConfigMap& map);

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_UI_H_
