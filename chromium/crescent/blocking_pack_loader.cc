// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack_loader.h"

#include <optional>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "crescent/blocking_pack.h"

namespace crescent {
namespace {

base::DictValue ListingFor(const std::optional<InstalledBlockingPack>& pack) {
  base::DictValue listing;
  if (!pack) return listing;
  base::DictValue entry;
  entry.Set("external_crx", pack->crx.AsUTF8Unsafe());
  entry.Set("external_version", pack->version.GetString());
  listing.Set(BlockingPackId(), std::move(entry));
  return listing;
}

}  // namespace

BlockingPackLoader::BlockingPackLoader() = default;
BlockingPackLoader::~BlockingPackLoader() = default;

void BlockingPackLoader::StartLoading() {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce([](const base::FilePath& directory) { return ReadBlockingPackState(directory); }, BlockingPackDirectory()),
      base::BindOnce([](scoped_refptr<BlockingPackLoader> loader, std::optional<InstalledBlockingPack> pack) { loader->LoadFinished(ListingFor(pack)); },
                     base::WrapRefCounted(this)));
}

}  // namespace crescent
