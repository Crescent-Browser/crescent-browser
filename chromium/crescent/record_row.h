// Copyright 2026 Crescent Authors. MIT License.
// The row at the foot of the sidebar while something is being recorded, by the person or by a script: what and how long, Stop, and a menu with the rest (crescent/record_page.h). It is not there
// otherwise. Compiled into the browser (patch 0031).
#ifndef CRESCENT_RECORD_ROW_H_
#define CRESCENT_RECORD_ROW_H_

#include <memory>

namespace views {
class View;
}

namespace crescent {

std::unique_ptr<views::View> CreateRecordRow();

}  // namespace crescent

#endif  // CRESCENT_RECORD_ROW_H_
