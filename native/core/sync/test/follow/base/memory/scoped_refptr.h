// Copyright 2026 Crescent Authors. MIT License.
// A stand-in for Chromium's base/memory/scoped_refptr.h (see ../time/time.h).
#ifndef CRESCENT_TEST_FOLLOW_BASE_MEMORY_SCOPED_REFPTR_H_
#define CRESCENT_TEST_FOLLOW_BASE_MEMORY_SCOPED_REFPTR_H_

#include <memory>

template <typename T>
using scoped_refptr = std::shared_ptr<T>;

#endif
