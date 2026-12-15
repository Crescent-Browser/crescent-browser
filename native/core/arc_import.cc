#include "native/core/arc_import.h"

#include <limits>

#include "native/core/arc_import_impl.h"

namespace crescent {
namespace {
struct CefArcReader {
  using Dict = CefRefPtr<CefDictionaryValue>;
  using List = CefRefPtr<CefListValue>;

  static Dict DictIn(Dict d, const std::string& key) {
    return d && d->GetType(key) == VTYPE_DICTIONARY ? d->GetDictionary(key)
                                                    : nullptr;
  }
  static List ListIn(Dict d, const std::string& key) {
    return d && d->GetType(key) == VTYPE_LIST ? d->GetList(key) : nullptr;
  }
  static Dict DictAt(List list, size_t index) {
    return list && index < list->GetSize() &&
                   list->GetType(index) == VTYPE_DICTIONARY
               ? list->GetDictionary(index)
               : nullptr;
  }
  static bool Contains(Dict d, const std::string& key) {
    return d && d->HasKey(key);
  }
  static std::string Text(Dict d, const std::string& key) {
    return d && d->GetType(key) == VTYPE_STRING ? d->GetString(key).ToString()
                                                : "";
  }
  static std::string StringAt(List list, size_t index) {
    return list && index < list->GetSize() &&
                   list->GetType(index) == VTYPE_STRING
               ? list->GetString(index).ToString()
               : "";
  }
  static double NumberAt(List list, size_t index) {
    if (list && index < list->GetSize()) {
      if (list->GetType(index) == VTYPE_DOUBLE)
        return list->GetDouble(index);
      if (list->GetType(index) == VTYPE_INT)
        return list->GetInt(index);
    }
    return std::numeric_limits<double>::quiet_NaN();
  }
  static size_t Size(List list) { return list ? list->GetSize() : 0; }
};
}  // namespace

ImportResult ImportArc(CefRefPtr<CefDictionaryValue> root) {
  return ImportArcValue<CefArcReader>(root);
}
}  // namespace crescent
