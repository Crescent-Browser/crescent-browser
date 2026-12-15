// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/memory_relief.h"

#include <array>
#include <cstddef>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory_coordinator/memory_consumer.h"
#include "base/memory_coordinator/memory_limit.h"
#include "base/memory_coordinator/traits.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/timer/timer.h"

namespace crescent {
namespace {

// The levels' limits in memory_relief_policy.h are the ones base::MemoryLimit gives them.
static_assert(base::MemoryLimit::ModeratePressureThreshold().percent() == kModerateLimitPercent);
static_assert(base::MemoryLimit::CriticalPressureThreshold().percent() == kCriticalLimitPercent);

// Why a MemoryConsumer and not base::MemoryPressureListener (deprecated in Chromium 160, base/memory/
// memory_pressure_listener.h): in the browser process the consumer is driven by the Mac's pressure signal with no feature
// to turn on. The chain is content_main_runner_impl.cc (creates the MemoryPressureSource, the consumer registry and
// BrowserMemoryCoordinatorImpl, then InitializePolicies()), whose MemoryPressureListenerPolicy always subscribes to the
// source and, on every level but none, asks consumers to release (memory_pressure_listener_policy.cc); the Mac monitor
// feeds the source (browser_main_loop.cc, system_memory_pressure_evaluator_mac.cc). Chromium's own
// SpareRenderProcessHostManagerImpl is a consumer on the same chain.
//
// Everything given back can be made again, nothing is written to disk, and it all happens in this call.
constexpr base::MemoryConsumerTraits kReliefTraits(
    // A preview's page (tens of MBs) lives in a renderer; the pictures and backdrops are a few MBs each.
    base::MemoryConsumerTraits::EstimatedMemoryUsage::kMedium,
    // Destroying the objects touches their memory; nothing is paged out to disk.
    base::MemoryConsumerTraits::ReleaseMemoryDataAccess::kReads,
    // Previews load again, pictures and backdrops are drawn again; no state of the person's is lost.
    base::MemoryConsumerTraits::InformationRetention::kLossless,
    base::MemoryConsumerTraits::ExecutionType::kSynchronous,
    // A preview loads over the network again.
    base::MemoryConsumerTraits::RecreateMemoryCost::kExpensive,
    // Stateless: what is given back fills again (a preview closes during the pressure), so every repeat of the signal
    // must reach the hooks. A stateful consumer is told once per level change (predicate_memory_coordinator_policy.cc).
    base::MemoryConsumerTraits::IsStateful::kNo);

// Stage 2 of docs/plans/memory.md hooks in here: what only critical pressure gives back (loaded pages of tabs nobody is
// using, once stage 2 says which). Empty on purpose: stage 1 gives back the same under both levels.
void ReleaseForStage2OnCriticalPressure() {}

class MemoryRelief : public base::MemoryConsumer {
 public:
  static MemoryRelief& Get() {
    static base::NoDestructor<MemoryRelief> relief;
    return *relief;
  }

  bool Short() const { return PressureForLimitPercent(memory_limit().percent()) != PressureLevel::kNone; }

  void Add(ReliefKind kind, ReliefHook hook) {
    ReliefHook& slot = hooks_[static_cast<size_t>(kind)];
    if (!slot) slot = std::move(hook);
  }

 private:
  friend class base::NoDestructor<MemoryRelief>;
  MemoryRelief()
      : registration_("CrescentMemoryRelief", kReliefTraits, this,
                      // A process-wide object that is never destroyed.
                      base::MemoryConsumerRegistration::CheckUnregister::kDisabled) {}

  // base::MemoryConsumer: the limit is read when asked to release, not kept here.
  void OnUpdateMemoryLimit() override {}
  void OnReleaseMemory() override { Release(/*retries=*/0); }

  void Release(int retries) {
    // The limit is updated before the request to release arrives (content/common/memory_coordinator/
    // memory_consumer_registry.cc).
    const PressureLevel level = PressureForLimitPercent(memory_limit().percent());
    const ReliefPlan plan = PlanRelief(level);
    bool busy = false;
    for (size_t kind = 0; kind < kReliefKindCount; ++kind) {
      if (!plan.release[kind] || !hooks_[kind]) continue;
      if (!hooks_[kind].Run()) busy = true;
    }
    // Once per signal, not on each retry. The signal repeats while the pressure lasts, and each repeat starts again here.
    if (plan.critical_hook && retries == 0) ReleaseForStage2OnCriticalPressure();
    if (ShouldRetryBusy(level, busy, retries)) {
      retry_.Start(FROM_HERE, base::Milliseconds(kBusyRetryDelayMs),
                   base::BindOnce(&MemoryRelief::Release, base::Unretained(this), retries + 1));
    } else {
      retry_.Stop();
    }
  }

  std::array<ReliefHook, kReliefKindCount> hooks_;
  base::OneShotTimer retry_;
  base::MemoryConsumerRegistration registration_;
};

}  // namespace

void RegisterMemoryRelief(ReliefKind kind, ReliefHook hook) { MemoryRelief::Get().Add(kind, std::move(hook)); }

bool MemoryIsShort() { return MemoryRelief::Get().Short(); }

}  // namespace crescent
