// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_history_run.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/i18n/case_conversion.h"
#include "base/strings/string_split.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "crescent/history_source.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"
#include <native/core/config/history_match.h>
#include <native/core/config/mod_api_refusals.h>

namespace crescent {

namespace {

// What one call keeps until it is answered.
struct Call {
  Call();
  Call(const Call&) = delete;
  Call& operator=(const Call&) = delete;
  ~Call();
  std::string method;
  ModHistoryCaller who;
  base::OnceCallback<void(ModApiResult)> done;
  base::Time since;
  std::vector<std::string> sites;  // still to be read
  std::string host;                // search
  std::vector<std::u16string> words;  // search, folded
  int max = 0;                     // search
  base::ListValue found;           // search
  std::vector<std::string> urls;   // visited, as history writes them
  std::set<std::string> seen;      // visited
  bool deleted = false;            // history was deleted since the call began
  base::CallbackListSubscription deletions;
};
Call::Call() = default;
Call::~Call() = default;

void Fail(base::OnceCallback<void(ModApiResult)> done, std::string error) {
  ModApiResult result;
  result.error = std::move(error);
  std::move(done).Run(std::move(result));
}

void Give(base::OnceCallback<void(ModApiResult)> done, base::ListValue value) {
  ModApiResult result;
  result.ok = true;
  result.values.Append(std::move(value));
  std::move(done).Run(std::move(result));
}

std::string BadArguments(std::string_view method, std::string_view what) {
  return "BAD_ARGUMENTS: crescent." + std::string(method) + " takes " + std::string(what);
}

bool IsPublicSuffix(const std::string& host) {
  return net::registry_controlled_domains::GetDomainAndRegistry(std::string_view(host), net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES).empty();
}

// The sites a caller may ask about: its history_hosts without the public suffixes.
std::vector<std::string> SitesOf(const config::ModApiCaller& caller) {
  std::vector<std::string> sites;
  for (const std::string& host : caller.history_hosts) {
    if (!IsPublicSuffix(host)) sites.push_back(host);
  }
  return sites;
}

// The gate again, with the history read: empty when the answer may still be given.
std::string Refused(const Call& call) {
  const config::ModApiCaller caller = call.who.Run();
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, call.method);
  if (!verdict.allowed) return verdict.message;
  const std::vector<std::string> sites = SitesOf(caller);
  bool named = call.host.empty() || std::ranges::find(sites, call.host) != sites.end();
  for (const std::string& url : call.urls) named = named && config::IsModHistoryAddress(url, sites);
  if (!named) return "PERMISSION(" + call.method + "): the mod's history_hosts do not name this site";
  // What was read may hold what the person has just deleted, so none of it is given.
  if (call.deleted) return "BUSY: history was deleted while this was read; ask again";
  return std::string();
}

bool Matches(const HistoryVisit& visit, const std::vector<std::u16string>& words) {
  const std::u16string text = base::i18n::FoldCase(visit.title + u" " + base::UTF8ToUTF16(visit.url));
  return std::ranges::all_of(words, [&](const std::u16string& word) { return text.find(word) != std::u16string::npos; });
}

void Next(std::unique_ptr<Call> call, HistorySource* history);

void Read(std::unique_ptr<Call> call, HistorySource* history, std::vector<HistoryVisit> visits) {
  for (const HistoryVisit& visit : visits) {
    // Nothing from before the days allowed.
    if (visit.last_visit < call->since) continue;
    if (call->host.empty()) {
      call->seen.insert(visit.url);
      continue;
    }
    if (static_cast<int>(call->found.size()) >= call->max) break;
    // The history's own narrowing is by the end of a host's name: only the site and the names under it are given.
    const std::optional<std::string> host = config::WebHost(visit.url);
    if (!host || !config::IsHostOrUnder(*host, call->host) || !Matches(visit, call->words)) continue;
    call->found.Append(base::DictValue().Set("url", visit.url).Set("title", base::UTF16ToUTF8(visit.title))
                           .Set("lastVisit", static_cast<double>(visit.last_visit.InMillisecondsSinceUnixEpoch())));
  }
  Next(std::move(call), history);
}

// One site at a time, so a call holds one question to the history however much it names.
void Next(std::unique_ptr<Call> call, HistorySource* history) {
  if (std::string error = Refused(*call); !error.empty()) {
    Fail(std::move(call->done), std::move(error));
    return;
  }
  if (!call->sites.empty()) {
    const std::string site = call->sites.back();
    call->sites.pop_back();
    const base::Time since = call->since;
    history->Query(site, since, config::kMaxModHistoryRead, nullptr, base::BindOnce(&Read, std::move(call), base::Unretained(history)));
    return;
  }
  if (!call->host.empty()) {
    Give(std::move(call->done), std::move(call->found));
    return;
  }
  base::ListValue answers;
  for (const std::string& url : call->urls) answers.Append(call->seen.contains(url));
  Give(std::move(call->done), std::move(answers));
}

}  // namespace

void RunModHistory(std::string_view method, const base::ListValue& args, ModHistoryCaller who, config::ModActionLimit* limit, const std::string& extension_id,
                   HistorySource* history, base::OnceCallback<void(ModApiResult)> done) {
  const config::ModApiCaller caller = who.Run();
  const config::ModApiVerdict verdict = config::CheckModApiCall(caller, method);
  if (!verdict.allowed) {
    Fail(std::move(done), verdict.message);
    return;
  }
  const bool visited = method == "history.visited";
  if (!visited && method != "history.search") {
    Fail(std::move(done), "NOT_AVAILABLE: crescent." + std::string(method) + " is not part of version 1 of chrome.crescent");
    return;
  }
  const std::string_view takes = visited ? "{urls}, 1 to 200 web addresses" : "{host, text, since, max}: a host name, up to 200 bytes of text, a time and 1 to 100";
  const base::DictValue* wanted = args.size() == 1 ? args[0].GetIfDict() : nullptr;
  if (!wanted) {
    Fail(std::move(done), BadArguments(method, takes));
    return;
  }
  auto call = std::make_unique<Call>();
  call->method = std::string(method);
  call->who = std::move(who);
  const base::Time oldest = base::Time::Now() - base::Days(config::kModHistoryDays);
  call->since = oldest;
  const std::vector<std::string> sites = SitesOf(caller);
  const std::string outside = "PERMISSION(" + call->method + "): the mod's history_hosts do not name this site";
  if (visited) {
    const base::ListValue* urls = wanted->FindList("urls");
    if (!urls || urls->empty() || urls->size() > config::kMaxModHistoryUrls) {
      Fail(std::move(done), BadArguments(method, takes));
      return;
    }
    for (const base::Value& url : *urls) {
      if (!url.is_string() || url.GetString().size() > config::kMaxModHistoryUrlBytes) {
        Fail(std::move(done), BadArguments(method, takes));
        return;
      }
      call->urls.push_back(url.GetString());
    }
    // All of them, before any is looked up: one outside refuses the call.
    for (std::string& url : call->urls) {
      const GURL address(url);
      if (!config::IsModHistoryAddress(url, sites) || !address.is_valid()) {
        Fail(std::move(done), outside);
        return;
      }
      url = address.spec();
    }
    // The sites of the mod that any of them is on, each read once.
    for (const std::string& site : sites) {
      if (std::ranges::any_of(call->urls, [&](const std::string& url) { return config::IsModHistoryAddress(url, {site}); })) call->sites.push_back(site);
    }
  } else {
    const std::string* host = wanted->FindString("host");
    const base::Value* words = wanted->Find("text");
    const base::Value* since = wanted->Find("since");
    const base::Value* max = wanted->Find("max");
    if (!host || (words && (!words->is_string() || words->GetString().size() > config::kMaxModHistoryText)) || (since && !since->GetIfDouble().has_value()) ||
        (max && (!max->is_int() || max->GetInt() < 1 || max->GetInt() > config::kMaxModHistoryResults))) {
      Fail(std::move(done), BadArguments(method, takes));
      return;
    }
    if (std::ranges::find(sites, *host) == sites.end()) {
      Fail(std::move(done), outside);
      return;
    }
    call->host = *host;
    call->sites = {*host};
    call->max = max ? max->GetInt() : config::kMaxModHistoryResults;
    if (words) {
      call->words = base::SplitString(base::i18n::FoldCase(base::UTF8ToUTF16(words->GetString())), u" ", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    }
    if (since) {
      const double asked = *since->GetIfDouble();
      if (std::isfinite(asked)) call->since = std::max(oldest, base::Time::FromMillisecondsSinceUnixEpoch(asked));
    }
  }
  if (!history) {
    Fail(std::move(done), "NOT_AVAILABLE: this Profile keeps no history");
    return;
  }
  const int64_t now = (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds();
  if (!limit || !limit->Allows(extension_id, now)) {
    Fail(std::move(done), "LIMIT: a mod may ask about history at most " + std::to_string(config::kModActionsPerWindow) + " times in " +
                              std::to_string(config::kModActionWindowMs / 1000) + " seconds");
    return;
  }
  limit->Count(extension_id, now);
  call->done = std::move(done);
  // The subscription is the call's own, so it goes with it.
  call->deletions = history->OnDeleted(base::BindRepeating([](Call* held) { held->deleted = true; }, base::Unretained(call.get())));
  Next(std::move(call), history);
}

}  // namespace crescent
