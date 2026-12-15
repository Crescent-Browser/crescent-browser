#pragma once
#include "include/cef_values.h"
#include "native/core/arc_import_result.h"
namespace crescent {
ImportResult ImportArc(CefRefPtr<CefDictionaryValue> root);
}
