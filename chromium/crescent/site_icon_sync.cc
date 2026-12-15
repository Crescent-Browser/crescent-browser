// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/site_icon_sync.h"

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/containers/span.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/hash/hash.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_paths.h"
#include "components/favicon/core/favicon_service.h"
#include "components/favicon_base/favicon_types.h"
#include "components/keyed_service/core/service_access_type.h"
#include "content/public/browser/service_process_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import_parser.mojom.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/site_icon_sync_policy.h"
#include "crescent/workspace_commands.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "skia/ext/image_operations.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_rep.h"
#include "url/gurl.h"

#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_replica_service.h"
#endif

namespace crescent {

namespace {

constexpr char kMemoryFileName[] = "Crescent Icon Sync.json";
constexpr base::TimeDelta kFirstLook = base::Seconds(3);        // after the first window, a round or a window of a Profile: what the browser has settles first
constexpr base::TimeDelta kLookAgain = base::Seconds(30);       // the least between two passes
constexpr base::TimeDelta kPullIsRecent = base::Seconds(60);    // a joined computer plans from what it last pulled, so only while that is recent
constexpr base::TimeDelta kDecodeTimeout = base::Seconds(30);
constexpr size_t kIconsPerDecodeCall = 256;

int64_t NowMs() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

// Where this computer stands: the Hub computer (a personal Hub runs here), or one that joined a Hub. `held`: the Hub is being moved, or a joined computer has not pulled lately: nothing is read or
// written.
struct Place {
  bool available = false;
  bool hub = false;
  bool held = false;
};

Place WhereThisComputerStands() {
  Place place;
#if BUILDFLAG(IS_MAC)
  if (mac_sync::MacSync::Get()->view().linked) {
    const mac_sync::View joined = mac_sync::MacSync::Get()->view();
    place.available = true;
    place.held = mac_sync::MacSync::Get()->move_paused() || joined.last_synced.is_null() || base::Time::Now() - joined.last_synced > kPullIsRecent;
    return place;
  }
#endif
  phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
  place.available = hub->view().kind == phone_sync::View::Kind::kOn;
  place.hub = true;
  place.held = hub->move_hold();
  return place;
}

// The sync core's answer to `action` ("iconRecords" or "command"), or "" when it could not be asked. Never answered inside this call. A joined computer's command is queued in its replica
// and sent at once, as theme commands are (nothing else sends a command that has no snapshot behind it).
void AskTheVault([[maybe_unused]] bool joined, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC)
  if (joined) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::string args, SyncReplicaService* replica, base::FilePath) {
              std::string answer = replica->CallText(action, args);
              if (action == "command") replica->CallText("sync", "{}");
              return answer;
            },
            action, args),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  phone_sync::PhoneSync::Get()->CallHub(action, args, std::move(reply));
}

bool AnswerOk(const std::string& text) {
  const std::optional<base::DictValue> answer = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  return answer && answer->FindBool("ok").value_or(false);
}

// The icon the store has for a page, as a PNG of exactly 32 x 32 pixels that fits a record, or none: the largest picture the store holds for exactly this page (asked for with size 0, so that
// its own pixel size shows and nothing was enlarged on the way), only when it is at least 32 pixels across (a computer with only a 1x picture would otherwise send an enlarged 16 pixel
// one, blurred on every computer that shows it), scaled down to 32 when larger and encoded again, so that nothing of the source's own encoding is sent. Nothing is fetched from the network.
std::vector<uint8_t> PngFor32(const favicon_base::FaviconRawBitmapResult& stored) {
  if (!stored.is_valid() || stored.pixel_size.width() > 1024 || stored.pixel_size.height() > 1024 || !site_icons::SourceIsSharp(stored.pixel_size.width(), stored.pixel_size.height())) return {};
  SkBitmap bitmap = gfx::PNGCodec::Decode(base::span<const uint8_t>(*stored.bitmap_data));
  if (bitmap.isNull() || bitmap.width() > 1024 || bitmap.height() > 1024 || !site_icons::SourceIsSharp(bitmap.width(), bitmap.height())) return {};
  if (bitmap.width() != 32 || bitmap.height() != 32) bitmap = skia::ImageOperations::Resize(bitmap, skia::ImageOperations::RESIZE_BEST, 32, 32);
  std::optional<std::vector<uint8_t>> png = gfx::PNGCodec::EncodeBGRASkBitmap(bitmap, /*discard_transparency=*/false);
  if (!png || png->size() > sync::kMaxIconPngBytes) return {};  // too big for a record: not sent
  return std::move(*png);
}

// What a worker thread makes of the vault's answer: the records read (SHA-256 of every image, the base64 decoded) and what the pass compares with the last (the records and this computer's
// waiting icon commands alone: the answer's size and the Hub's pages change with every edit and are not part of it).
struct RecordsRead {
  bool ok = false;
  sync::IconAnswer answer;
  uint64_t records_key = 0;
};
RecordsRead ReadRecords(std::string text) {
  RecordsRead read;
  sync::providers::OpenSslCrypto provider;
  read.ok = sync::ReadIconRecords(provider.table(), text, &read.answer);
  if (read.ok) read.records_key = base::PersistentHash(std::string_view(site_icons::RecordsFingerprint(read.answer.records)));
  return read;
}

struct LocalIcon {
  bool known = false;  // the icon store has answered
  bool has = false;    // and it has an icon for the page
  std::vector<uint8_t> png;
};

// What one pass carries from step to step.
struct Pass {
  uint64_t id = 0;
  bool joined = false;
  std::set<std::string> folders;
  sync::IconAnswer answer;
  uint64_t records_key = 0, pages_key = 0;
  std::vector<site_icons::KeptPage> kept;  // every page this computer keeps in the Profiles it reads (the Hub computer's clean-up counts them as held, as the browser spells them)
  std::vector<site_icons::KeptPage> pages;  // those of them it looks up
  std::vector<std::vector<std::string>> keys;
  std::vector<base::WeakPtr<Profile>> profiles;
  std::vector<LocalIcon> local;
  size_t lookups_left = 0;
  bool merged = false;
  // What is to be received: the picture by image id, the pages that are to be given it, and the pictures decoded so far (the sandbox's pixels, 32 x 32).
  std::map<std::string, sync::Bytes> to_decode;
  std::vector<std::pair<size_t, std::string>> receivers;
  std::deque<std::string> decode_order;
  std::vector<std::string> in_flight;  // the pictures of the batch the sandbox is decoding
  std::map<std::string, SkBitmap> decoded;
  // The commands still to send, as the arguments of the `command` action; cleanup commands follow the writes.
  std::deque<std::string> commands;
  bool cleaning = false;
  bool cleaned_all = true;
  std::map<std::string, int64_t> next_since;  // what the clean-up's plan remembers, kept once its commands have gone through
  base::CancelableTaskTracker tracker;
};

// What the Hub computer remembers between runs: when it last deleted, and since when each record has been unreferenced.
struct Memory {
  int64_t last_run_ms = 0;   // when a clean-up last deleted
  int64_t last_pass_ms = 0;  // when a clean-up pass last looked (saved at most hourly): a long gap makes what is remembered of "unreferenced since" worthless
  std::map<std::string, int64_t> since;
};

std::optional<Memory> ReadMemory(base::FilePath file) {
  std::string text;
  if (!base::ReadFileToString(file, &text)) return Memory();  // none yet
  const std::optional<base::DictValue> dict = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!dict) return std::nullopt;
  Memory memory;
  if (const std::string* last = dict->FindString("lastRun")) base::StringToInt64(*last, &memory.last_run_ms);
  if (const std::string* last = dict->FindString("lastPass")) base::StringToInt64(*last, &memory.last_pass_ms);
  if (const base::DictValue* since = dict->FindDict("since")) {
    for (const auto [key, value] : *since) {
      int64_t at = 0;
      if (value.is_string() && base::StringToInt64(value.GetString(), &at)) memory.since[key] = at;
    }
  }
  return memory;
}

void WriteMemory(base::FilePath file, std::string text) { base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentIconSync"); }

class SiteIconSync {
 public:
  static SiteIconSync& Get() {
    static base::NoDestructor<SiteIconSync> instance;
    return *instance;
  }

  void WindowOpened() {
    if (!started_) Start();
    Request(kFirstLook);
  }

  void RoundApplied() {
    if (!started_) Start();
    Request(kFirstLook);
  }

 private:
  friend class base::NoDestructor<SiteIconSync>;
  SiteIconSync() = default;

  void Start() {
    started_ = true;
    file_runner_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::BEST_EFFORT});
    base::FilePath user_data;
    if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return;
    memory_file_ = user_data.AppendASCII(kMemoryFileName);
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT}, base::BindOnce(&ReadMemory, memory_file_),
                                                 base::BindOnce(&SiteIconSync::OnMemory, weak_.GetWeakPtr()));
  }

  void OnMemory(std::optional<Memory> memory) {
    memory_loaded_ = memory.has_value();  // a memory that cannot be read: no clean-up (nothing is known of how long anything has been unreferenced)
    if (memory) memory_ = std::move(*memory);
  }

  // One pass at a time; a request that comes during one is taken when it ends.
  void Request(base::TimeDelta delay) {
    if (pass_) {
      again_ = true;
      return;
    }
    if (timer_.IsRunning()) return;
    timer_.Start(FROM_HERE, delay, base::BindOnce(&SiteIconSync::Begin, weak_.GetWeakPtr()));
  }

  void Begin() {
    if (pass_) return;
    // Two passes are at least kLookAgain apart, however often a round or a window asks.
    if (!since_last_.is_null() && base::TimeTicks::Now() - since_last_ < kLookAgain) {
      timer_.Start(FROM_HERE, kLookAgain - (base::TimeTicks::Now() - since_last_), base::BindOnce(&SiteIconSync::Begin, weak_.GetWeakPtr()));
      return;
    }
    const Place place = WhereThisComputerStands();
    if (!place.available || place.held) return;  // the next round or window asks again
    pass_ = std::make_unique<Pass>();
    pass_->id = ++run_;
    pass_->joined = !place.hub;
#if BUILDFLAG(IS_MAC)
    // A joined computer reads only the Profiles it has linked to its Hub, as they are now.
    if (pass_->joined) pass_->folders = mac_sync::MacSync::Get()->LinkedFolders();
#endif
    since_last_ = base::TimeTicks::Now();
    watchdog_.Start(FROM_HERE, base::Milliseconds(site_icons::kPassTimeoutMs), base::BindOnce(&SiteIconSync::End, weak_.GetWeakPtr(), pass_->id));
    // The Hub computer asks for the pages the confirmed state keeps as well: it deletes what nothing keeps.
    std::string args = "{}";
    if (place.hub) args = "{\"held\":true}";
    AskTheVault(pass_->joined, "iconRecords", args, base::BindOnce(&SiteIconSync::OnRecords, weak_.GetWeakPtr(), pass_->id));
  }

  void End(uint64_t run) {
    if (!pass_ || pass_->id != run) return;
    watchdog_.Stop();
    decode_timeout_.Stop();
    parser_.reset();
    pass_.reset();
    if (std::exchange(again_, false)) Request(kLookAgain);
  }

  bool Current(uint64_t run) const { return pass_ && pass_->id == run; }

  // ---- 1. the vault's icon records, and what this computer keeps ----

  // The answer can be large (up to 1024 pictures in base64): it is read, and hashed, on a worker thread, and the pass goes on here with what that made.
  void OnRecords(uint64_t run, std::string text) {
    if (!Current(run)) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}, base::BindOnce(&ReadRecords, std::move(text)),
                                                 base::BindOnce(&SiteIconSync::OnRecordsRead, weak_.GetWeakPtr(), run));
  }

  void OnRecordsRead(uint64_t run, RecordsRead read) {
    if (!Current(run)) return;
    if (!read.ok) {
      End(run);  // NOT_READY (a bootstrap, a Hub move), or no answer: the next round asks again
      return;
    }
    pass_->answer = std::move(read.answer);
    pass_->records_key = read.records_key;
    // The pages are read here, on the UI thread, from the Profiles that are linked (a joined computer reads no other Profile) and have a window.
    std::map<std::string, std::string> profile_folders;
    // On the Hub computer the folders held for a Hub Profile are not read, as the publish leaves them out (a joined computer reads only its linked ones).
    phone_sync::PhoneSync* phone = phone_sync::PhoneSync::Get();
    const std::set<std::string> excluded = pass_->joined || !phone ? std::set<std::string>() : phone->FoldersNotToRead();
    const sync::PublishSnapshot snapshot = phone_sync::CollectPublishSnapshot(&profile_folders, nullptr, pass_->joined ? &pass_->folders : nullptr, &excluded);
    pass_->pages_key = phone_sync::SnapshotKey(snapshot, /*with_pin_titles=*/false);
    pass_->kept = site_icons::KeptPages(snapshot);
    if (site_icons::NothingNew(last_, pass_->records_key, pass_->pages_key, NowMs())) {
      // Nothing to look up or write; the Hub computer's clean-up has its own rule for when it deletes.
      if (pass_->joined || !pass_->answer.has_held) {
        End(run);
      } else {
        Clean(run);
      }
      return;
    }
    auto* manager = g_browser_process->profile_manager();
    if (!manager) {
      End(run);
      return;
    }
    // What was settled is trusted for ten minutes at most: the look at everything that comes then asks the icon store about every page again.
    if (site_icons::FullLookDue(settled_at_ms_, NowMs())) {
      settled_.clear();
      settled_at_ms_ = NowMs();
    }
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    for (const site_icons::KeptPage& page : pass_->kept) {
      const auto folder = profile_folders.find(page.profile);
      Profile* profile = folder == profile_folders.end() ? nullptr : manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder->second)));
      // The page is looked up under its address as the browser holds it (where a new mapping is written), and under the same address spelled the way the browser's own address type writes it.
      // The vault may spell the page's address another way again (a pin made on a phone keeps the phone's spelling there, and the Hub computer's clean-up works from that spelling):
      // see Clean(), which also counts the pages this computer's own browser holds as held.
      std::vector<std::string> keys = site_icons::PageKeys(crypto, page.profile, {page.url, GURL(page.url).spec()});
      if (!profile || keys.empty()) continue;
      pass_->pages.push_back(page);
      pass_->keys.push_back(std::move(keys));
      pass_->profiles.push_back(profile->GetWeakPtr());
    }
    pass_->local.resize(pass_->pages.size());
    const std::vector<size_t> lookups = site_icons::PagesToLookUp(pass_->keys, settled_, pass_->answer.records);
    pass_->lookups_left = lookups.size();
    if (lookups.empty()) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SiteIconSync::Looked, weak_.GetWeakPtr(), run));
      return;
    }
    for (const size_t index : lookups) LookUp(run, index);
  }

  // ---- 2. what the icon store has for each page ----

  void LookUp(uint64_t run, size_t index) {
    Profile* profile = pass_->profiles[index].get();
    favicon::FaviconService* service = profile ? FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS) : nullptr;
    const GURL url(pass_->pages[index].url);
    if (!service || !url.is_valid()) {
      OnLookup(run, index, favicon_base::FaviconRawBitmapResult());
      return;
    }
    // The largest picture of the exact page (no fallback to its host), of the type a page's own icon is: its pixel size is what it is stored at.
    service->GetRawFaviconForPageURL(url, {favicon_base::IconType::kFavicon}, /*desired_size_in_pixel=*/0, /*fallback_to_host=*/false,
                                     base::BindOnce(&SiteIconSync::OnLookup, weak_.GetWeakPtr(), run, index), &pass_->tracker);
  }

  void OnLookup(uint64_t run, size_t index, const favicon_base::FaviconRawBitmapResult& result) {
    if (!Current(run) || index >= pass_->local.size()) return;
    LocalIcon& local = pass_->local[index];
    local.known = true;
    local.has = result.is_valid();
    // A picture that the vault has put here is not sent back: it names a synthetic icon address. Nor is one made for a page the vault already has a working mapping for (a live mapping to a
    // live picture): it would not be written, so it is not decoded and scaled.
    if (local.has && !site_icons::IsSyncedIconUrl(result.icon_url.spec()) && !sync::IconFor(pass_->answer.records, pass_->keys[index])) local.png = PngFor32(result);
    if (pass_->lookups_left > 0 && --pass_->lookups_left == 0) Looked(run);
  }

  // ---- 3. sort the pages: what to give them, what to write ----

  void Looked(uint64_t run) {
    if (!Current(run)) return;
    Pass& pass = *pass_;
    for (size_t i = 0; i < pass.pages.size(); ++i) {
      const LocalIcon& local = pass.local[i];
      if (!local.known) continue;  // settled earlier: it has its icon and the vault its mapping
      if (local.has && sync::IconFor(pass.answer.records, pass.keys[i])) settled_.insert(pass.keys[i].front());
      const std::optional<site_icons::Received> picture = site_icons::PictureToReceive(pass.answer.records, pass.keys[i], local.has, failed_images_);
      if (!picture) continue;
      pass.receivers.push_back({i, picture->img});
      if (pass.to_decode.emplace(picture->img, picture->png).second) pass.decode_order.push_back(picture->img);
    }
    if (pass.to_decode.empty()) {
      Publish(run);
      return;
    }
    // The sandboxed parser decodes them (exactly 32 x 32, limits checked before anything is allocated); the browser never decodes a picture that came from another computer.
    parser_.reset();
    content::ServiceProcessHost::Launch(parser_.BindNewPipeAndPassReceiver(), content::ServiceProcessHost::Options().WithDisplayName("Crescent icon decoder").Pass());
    parser_.set_disconnect_handler(base::BindOnce(&SiteIconSync::Merge, weak_.GetWeakPtr(), run));
    decode_timeout_.Start(FROM_HERE, kDecodeTimeout, base::BindOnce(&SiteIconSync::Merge, weak_.GetWeakPtr(), run));
    DecodeNext(run);
  }

  void DecodeNext(uint64_t run) {
    if (!Current(run)) return;
    Pass& pass = *pass_;
    if (pass.decode_order.empty() || !parser_.is_bound()) {
      Merge(run);
      return;
    }
    std::vector<mojom::SyncIconPngPtr> batch;
    pass.in_flight.clear();
    while (!pass.decode_order.empty() && batch.size() < kIconsPerDecodeCall) {
      const std::string img = pass.decode_order.front();
      pass.decode_order.pop_front();
      pass.in_flight.push_back(img);
      batch.push_back(mojom::SyncIconPng::New(img, pass.to_decode[img]));
    }
    parser_->DecodeSyncIcons(std::move(batch), base::BindOnce(&SiteIconSync::OnDecoded, weak_.GetWeakPtr(), run));
  }

  void OnDecoded(uint64_t run, std::vector<mojom::SyncIconPtr> decoded) {
    if (!Current(run)) return;
    std::set<std::string> good;
    for (const mojom::SyncIconPtr& icon : decoded) {
      if (!pass_->to_decode.contains(icon->img) || icon->bitmap.isNull() || icon->bitmap.width() != sync::kIconPixels || icon->bitmap.height() != sync::kIconPixels) continue;
      // The sandbox's pixels, which the icon store encodes itself, as the import's icons are.
      SkBitmap bitmap = icon->bitmap;
      bitmap.setImmutable();
      pass_->decoded[icon->img] = std::move(bitmap);
      good.insert(icon->img);
    }
    // A picture the sandbox answered for and did not give back does not decode: not tried again this session (a sandbox that never answered says nothing of the pictures it had not reached).
    for (const std::string& img : site_icons::UndecodableImages(pass_->in_flight, good)) failed_images_.insert(img);
    pass_->in_flight.clear();
    DecodeNext(run);
  }

  // ---- 4. store them, and repaint ----

  void Merge(uint64_t run) {
    if (!Current(run) || pass_->merged) return;
    pass_->merged = true;
    decode_timeout_.Stop();
    parser_.reset();
    Pass& pass = *pass_;
    std::map<Profile*, std::set<std::string>> repaint;  // the addresses (spec) whose tabs are to be given their stored icon
    for (const auto& [index, img] : pass.receivers) {
      const auto bitmap = pass.decoded.find(img);
      Profile* profile = pass.profiles[index].get();
      if (bitmap == pass.decoded.end() || !profile) continue;
      favicon::FaviconService* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS);
      if (!service) continue;
      // Offered for the page as the browser holds it, and for the same address without its fragment; the icon address is one synthetic address per picture, so the page's next real visit, which
      // declares an icon of its own, replaces it (an on-demand icon is stored expired). The icon store writes only where the address has no icon, and decides that in the very task that
      // writes (a visit since the lookup, or a real icon of the fragment-less address, is never overwritten): the answer is not needed, the next pass's lookup sees what is there.
      for (const std::string& target : site_icons::MergeTargets(pass.pages[index].url)) {
        const GURL page(target);
        if (!page.is_valid() || !page.SchemeIsHTTPOrHTTPS()) continue;
        service->SetOnDemandFavicons(page, GURL(site_icons::SyncedIconUrl(img)), favicon_base::IconType::kFavicon, gfx::Image::CreateFrom1xBitmap(bitmap->second), base::DoNothing());
      }
      repaint[profile].insert(GURL(pass.pages[index].url).spec());
    }
    // Every window's tab of those pages that has not loaded is given its stored icon through the callback that restores an icon on a page that was put back without loading (it looks at the
    // visible entry, so a pin that has gone to another page keeps its own icon, and invalidates the tab); the sidebar and the Favorites are drawn again. The icon store runs its own tasks in
    // order, so these lookups come after the merges above.
    for (const auto& [profile, specs] : repaint) {
      for (BrowserWindowInterface* browser : GetAllBrowserWindowInterfaces()) {
        if (browser->GetProfile() != profile || !browser->GetTabStripModel()) continue;
        for (auto* tab : *browser->GetTabStripModel()) {
          content::WebContents* contents = tab->GetContents();
          if (contents && specs.contains(contents->GetVisibleURL().spec())) ShowSavedLook(contents);
        }
        RefreshSpaces(browser, /*follow_active=*/false);
      }
    }
    Publish(run);
  }

  // ---- 5. write what the vault is missing ----

  void Publish(uint64_t run) {
    if (!Current(run)) return;
    Pass& pass = *pass_;
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    sync::IconPublishInput input;
    input.records = pass.answer.records;
    for (size_t i = 0; i < pass.pages.size(); ++i) {
      if (pass.local[i].known && pass.local[i].has && !pass.local[i].png.empty()) input.pages.push_back({pass.keys[i], pass.local[i].png});
    }
    const sync::IconPublishPlan plan = sync::PlanIconPublish(crypto, input);
    for (const sync::Json& command : plan.commands) pass.commands.push_back(CommandArguments(command));
    if (plan.more) again_ = true;
    SendNext(run);
  }

  static std::string CommandArguments(const sync::Json& command) {
    sync::Json args = sync::Json::MakeObject();
    args.Set("command", command);
    return sync::CanonicalJson(args);
  }

  void SendNext(uint64_t run) {
    if (!Current(run)) return;
    Pass& pass = *pass_;
    if (pass.commands.empty()) {
      pass.cleaning ? FinishClean(run) : Clean(run);
      return;
    }
    const std::string args = std::move(pass.commands.front());
    pass.commands.pop_front();
    AskTheVault(pass.joined, "command", args, base::BindOnce(&SiteIconSync::OnCommand, weak_.GetWeakPtr(), run));
  }

  void OnCommand(uint64_t run, std::string answer) {
    if (!Current(run)) return;
    if (!AnswerOk(answer)) {
      // The vault refused it or could not be asked (a Hub move began, the state is full): the rest waits for the next pass, which finds what is still missing.
      pass_->cleaned_all = false;
      pass_->commands.clear();
      pass_->cleaning ? FinishClean(run) : EndPass(run);
      return;
    }
    SendNext(run);
  }

  // ---- 6. the Hub computer's clean-up ----

  void Clean(uint64_t run) {
    Pass& pass = *pass_;
    if (pass.joined || !pass.answer.has_held || !memory_loaded_) {
      EndPass(run);
      return;
    }
    const int64_t now = NowMs();
    // What is remembered of "unreferenced since" counts only while the passes that saw it were close together: after a gap (the Hub was elsewhere and came back, the browser was not run) it goes.
    const site_icons::MemoryUpkeep upkeep = site_icons::UpkeepOfMemory(memory_.last_pass_ms, !memory_.since.empty(), now);
    if (upkeep.drop_since) memory_.since.clear();
    if (upkeep.save) {
      memory_.last_pass_ms = now;
      SaveMemory();
    }
    sync::IconCleanupInput input;
    input.records = pass.answer.records;
    input.held = pass.answer.held;
    // The vault's pages are keyed by the address the vault has for each pin, which a pin made on a phone may spell another way than this browser does (and a joined computer writes its mappings under
    // the browser's spelling): the pages this computer's own browser keeps count as held under the browser's spellings too. Worked out only when some record would otherwise be unreferenced.
    if (std::any_of(input.records.pages.begin(), input.records.pages.end(), [&](const auto& page) { return !input.held.contains(page.first); })) {
      sync::providers::OpenSslCrypto provider;
      const sync::Crypto crypto(provider.table());
      for (const site_icons::KeptPage& page : pass.kept) {
        for (const std::string& key : site_icons::PageKeys(crypto, page.profile, {page.url, GURL(page.url).spec()})) input.held.insert(key);
      }
    }
    input.whole = true;
    input.now_ms = now;
    input.last_run_ms = memory_.last_run_ms;
    input.unreferenced_since = memory_.since;
    const sync::IconCleanupPlan plan = sync::PlanIconCleanup(input);
    pass.next_since = plan.unreferenced_since;
    for (const sync::Json& command : plan.commands) pass.commands.push_back(CommandArguments(command));
    pass.cleaning = true;
    pass.cleaned_all = true;
    if (!pass.commands.empty()) {
      SendNext(run);
      return;
    }
    if (memory_.since != pass.next_since) {  // not rewritten by every pass that finds nothing to delete
      memory_.since = std::move(pass.next_since);
      SaveMemory();
    }
    EndPass(run);
  }

  void FinishClean(uint64_t run) {
    // A command the vault did not take leaves the memory as it was: the next pass finds the same records ready and tries again.
    if (pass_->cleaned_all) {
      memory_.since = std::move(pass_->next_since);
      memory_.last_run_ms = NowMs();
      SaveMemory();
    }
    EndPass(run);
  }

  void SaveMemory() {
    if (!file_runner_ || memory_file_.empty()) return;
    base::DictValue since;
    for (const auto& [key, at] : memory_.since) since.Set(key, base::NumberToString(at));
    base::DictValue dict;
    dict.Set("v", 1);
    dict.Set("lastRun", base::NumberToString(memory_.last_run_ms));
    dict.Set("lastPass", base::NumberToString(memory_.last_pass_ms));
    dict.Set("since", std::move(since));
    if (std::optional<std::string> text = base::WriteJson(dict)) file_runner_->PostTask(FROM_HERE, base::BindOnce(&WriteMemory, memory_file_, std::move(*text)));
  }

  void EndPass(uint64_t run) {
    if (!Current(run)) return;
    // What this pass saw is what the next compares with: a pass that did not finish leaves it as it was, and the next looks again.
    if (pass_->cleaned_all && !again_) last_ = {pass_->records_key, pass_->pages_key, NowMs()};
    End(run);
  }

  bool started_ = false;
  bool again_ = false;
  uint64_t run_ = 0;
  std::unique_ptr<Pass> pass_;
  base::OneShotTimer timer_, watchdog_, decode_timeout_;
  base::TimeTicks since_last_;
  site_icons::LastLook last_;
  std::set<std::string> settled_;  // the first page key of each page this computer has an icon for and the vault a mapping for: not looked up again while the mapping stays
  int64_t settled_at_ms_ = -1;     // when that was last cleared (the look at everything, every ten minutes)
  std::set<std::string> failed_images_;  // pictures (by image id) the sandbox answered it cannot decode: this session does not try them again
  mojo::Remote<mojom::BrowserImportParser> parser_;
  Memory memory_;
  bool memory_loaded_ = false;
  base::FilePath memory_file_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;
  base::WeakPtrFactory<SiteIconSync> weak_{this};
};

}  // namespace

void NoteWindowForSiteIconSync() { SiteIconSync::Get().WindowOpened(); }

void SiteIconSyncRoundApplied() { SiteIconSync::Get().RoundApplied(); }

}  // namespace crescent
