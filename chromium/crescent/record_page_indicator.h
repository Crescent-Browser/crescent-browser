// Copyright 2026 Crescent Authors. MIT License.
// The sign in the system's menu bar while something is being recorded (crescent/record_page.h): it shows also when no window of Crescent does.
#ifndef CRESCENT_RECORD_PAGE_INDICATOR_H_
#define CRESCENT_RECORD_PAGE_INDICATOR_H_

#include <memory>

namespace crescent {

class RecordPageIndicator {
 public:
  virtual ~RecordPageIndicator() = default;
  static std::unique_ptr<RecordPageIndicator> Create();
  // Shows what GetRecordPageState() says now.
  virtual void Refresh() = 0;
};

}  // namespace crescent

#endif  // CRESCENT_RECORD_PAGE_INDICATOR_H_
