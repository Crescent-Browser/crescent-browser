// Copyright 2026 Crescent Authors. MIT License.
// The row at the foot of the sidebar while scripts have page sessions (docs/plans/v0.2/cli-and-agents.md, section 4.4): "1 script connected", whose menu has
// Stop all scripts. It is not there with no session (script_marks.h). Compiled into the browser (patch 0014).
#ifndef CRESCENT_SCRIPT_ROW_H_
#define CRESCENT_SCRIPT_ROW_H_

#include <memory>

namespace views {
class View;
}

namespace crescent {

std::unique_ptr<views::View> CreateScriptRow();

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_ROW_H_
