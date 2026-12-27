// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack_loader.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "content/public/browser/browser_context.h"
#include "extensions/browser/disable_reason.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/uninstall_reason.h"
#include "extensions/common/extension.h"

namespace crescent {
namespace {

constexpr base::TimeDelta kAgain = base::Minutes(1);
constexpr base::TimeDelta kSilentAgain = base::Hours(3);  // less than the time between two checks, which end here

base::DictValue ListingFor(const std::optional<BlockingPackFile>& pack) {
  base::DictValue listing;
  if (!pack) return listing;
  base::DictValue entry;
  entry.Set("external_crx", pack->crx.AsUTF8Unsafe());
  entry.Set("external_version", pack->version.GetString());
  listing.Set(BlockingPackId(), std::move(entry));
  return listing;
}

}  // namespace

BlockingPackLoader::BlockingPackLoader(content::BrowserContext* context) : context_(context) {}
BlockingPackLoader::~BlockingPackLoader() = default;

void BlockingPackLoader::StartLoading() {
  owed_ = true;
  if (!registry_.IsObserving()) {
    changes_ = SubscribeToBlockingPackChanges(base::BindRepeating(&BlockingPackLoader::Read, base::Unretained(this)));
    registry_.Observe(extensions::ExtensionRegistry::Get(context_));
  }
  Read();
}

void BlockingPackLoader::Read() {
  if (!has_owner()) return;
  if (reading_) {
    changed_ = true;
    return;
  }
  reading_ = true;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&ReadBlockingPackState, BlockingPackDirectory()), base::BindOnce(&BlockingPackLoader::OnRead, base::WrapRefCounted(this)));
}

void BlockingPackLoader::OnRead(BlockingPackState state) {
  reading_ = false;
  if (std::exchange(changed_, false)) return Read();
  known_ = state.read == BlockingPackState::Read::kGood;
  if (known_) {
    wanted_.reset();
    if (state.record.has_pack()) wanted_ = BlockingPackFile{BlockingPackDirectory().AppendASCII(state.record.file), base::Version(state.record.version)};
    return Reconcile();
  }
  // Not known: nothing is offered and nothing is taken away. The provider needs an answer at a start, and naming the version that is here installs nothing.
  if (owed_) {
    const extensions::Extension* here = Managed();
    Publish(here ? ListingFor(BlockingPackFile{BlockingPackDirectory(), here->version()}) : base::DictValue());
  }
  again_.Start(FROM_HERE, kAgain, this, &BlockingPackLoader::Read);
}

const extensions::Extension* BlockingPackLoader::Installed() const {
  return registry_.IsObserving() ? extensions::ExtensionRegistry::Get(context_)->GetInstalledExtension(BlockingPackId()) : nullptr;
}

const extensions::Extension* BlockingPackLoader::Managed() const {
  const extensions::Extension* installed = Installed();
  return IsManagedBlockingPack(installed) ? installed : nullptr;
}

void BlockingPackLoader::Reconcile() {
  if (!known_ || reading_ || !has_owner() || !registry_.IsObserving()) return;  // a read under way ends here again, with what is true then
  const extensions::Extension* here = Managed();
  if (Installed() && !here) {
    // An extension that a developer loaded under the same id is theirs. Naming the pack would do nothing, and naming it no more would have Chromium remove theirs.
    if (owed_) Publish(base::DictValue());
    return;
  }
  // A Profile with no window does no work for the pack: what it has is named again, which installs and removes nothing.
  if (BlockingPackHeldFor(context_->GetPath())) {
    if (owed_) Publish(here ? ListingFor(BlockingPackFile{BlockingPackDirectory(), here->version()}) : base::DictValue());
    return;
  }
  // Newer than the one to have, or here when there is to be none.
  if (!removing_ && here && (!wanted_ || wanted_->version < here->version())) {
    removing_ = true;
    extensions::ExtensionRegistrar::Get(context_)->UninstallExtension(
        BlockingPackId(), extensions::UNINSTALL_REASON_ORPHANED_EXTERNAL_EXTENSION, nullptr,
        base::BindOnce(
            [](scoped_refptr<BlockingPackLoader> loader) {
              loader->removing_ = false;
              loader->ReconcileSoon();
            },
            base::WrapRefCounted(this)));
    here = nullptr;
  }
  Publish(ListingFor(removing_ ? std::nullopt : wanted_));
  if (!removing_ && here && wanted_ && wanted_->version == here->version()) TryAgainIfSilent();
}

// The pack was switched off for not answering (content_blocking_mirror.cc), for example on a computer that was very busy. Nobody else can have done it: it is on no page. At a start and
// after a check that found all in order, not more often, and only the pack that is to be here: browsers stay open for weeks.
void BlockingPackLoader::TryAgainIfSilent() {
  if (!tried_.is_null() && base::TimeTicks::Now() - tried_ < kSilentAgain) return;
  tried_ = base::TimeTicks::Now();
  if (extensions::ExtensionRegistry::Get(context_)->disabled_extensions().Contains(BlockingPackId()) &&
      extensions::ExtensionPrefs::Get(context_)->HasOnlyDisableReason(BlockingPackId(), extensions::disable_reason::DISABLE_USER_ACTION)) {
    extensions::ExtensionRegistrar::Get(context_)->EnableExtension(BlockingPackId());
  }
}

void BlockingPackLoader::ReconcileSoon() {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&BlockingPackLoader::Reconcile, base::WrapRefCounted(this)));
}

void BlockingPackLoader::Publish(base::DictValue listing) {
  if (std::exchange(owed_, false)) {
    published_ = listing.Clone();
    LoadFinished(std::move(listing));
    return;
  }
  // The same list again starts an installation that failed before, and nothing where the pack is in place.
  const extensions::Extension* here = Managed();
  const bool missing = known_ && !listing.empty() && wanted_ && !(here && here->version() == wanted_->version);
  if (listing != published_ || missing) {
    published_ = listing.Clone();
    OnUpdated(std::move(listing));
  }
}

// An installation that was under way when the pack to have changed ends here.
void BlockingPackLoader::OnExtensionInstalled(content::BrowserContext*, const extensions::Extension* extension, bool) {
  if (IsBlockingPack(extension->id())) ReconcileSoon();
}

void BlockingPackLoader::OnShutdown(extensions::ExtensionRegistry*) {
  registry_.Reset();
  changes_ = {};
  again_.Stop();
  context_ = nullptr;
}

}  // namespace crescent
