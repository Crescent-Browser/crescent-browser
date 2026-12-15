// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/arc_import.h"

#include <limits>

#include "native/core/arc_import_impl.h"

namespace crescent {
namespace {
struct ChromiumArcReader {
  using Dict = const base::DictValue*;
  using List = const base::ListValue*;

  static Dict DictIn(Dict dict, const std::string& key) {
    return dict ? dict->FindDict(key) : nullptr;
  }
  static List ListIn(Dict dict, const std::string& key) {
    return dict ? dict->FindList(key) : nullptr;
  }
  static Dict DictAt(List list, size_t index) {
    return list && index < list->size() ? (*list)[index].GetIfDict() : nullptr;
  }
  static bool Contains(Dict dict, const std::string& key) {
    return dict && dict->contains(key);
  }
  static std::string Text(Dict dict, const std::string& key) {
    const auto* text = dict ? dict->FindString(key) : nullptr;
    return text ? *text : "";
  }
  static std::string StringAt(List list, size_t index) {
    const auto* text =
        list && index < list->size() ? (*list)[index].GetIfString() : nullptr;
    return text ? *text : "";
  }
  static double NumberAt(List list, size_t index) {
    return list && index < list->size()
               ? (*list)[index].GetIfDouble().value_or(
                     std::numeric_limits<double>::quiet_NaN())
               : std::numeric_limits<double>::quiet_NaN();
  }
  static size_t Size(List list) { return list ? list->size() : 0; }
};
}  // namespace

ImportResult ImportArc(const base::DictValue& root) {
  return ImportArcValue<ChromiumArcReader>(&root);
}

}  // namespace crescent
