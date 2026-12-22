// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/history_source.h"

#include <utility>

namespace crescent {

HistoryVisit::HistoryVisit() = default;
HistoryVisit::HistoryVisit(std::string address, std::u16string page_title, base::Time visited)
    : url(std::move(address)), title(std::move(page_title)), last_visit(visited) {}
HistoryVisit::HistoryVisit(const HistoryVisit&) = default;
HistoryVisit& HistoryVisit::operator=(const HistoryVisit&) = default;
HistoryVisit::HistoryVisit(HistoryVisit&&) = default;
HistoryVisit& HistoryVisit::operator=(HistoryVisit&&) = default;
HistoryVisit::~HistoryVisit() = default;

}  // namespace crescent
