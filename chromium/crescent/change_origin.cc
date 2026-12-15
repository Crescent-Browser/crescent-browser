// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/change_origin.h"

#include "base/no_destructor.h"

namespace crescent {

ChangeOrigin& CurrentChangeOrigin() {
  static base::NoDestructor<ChangeOrigin> origin;
  return *origin;
}

}  // namespace crescent
