// Copyright 2026 Crescent Authors. MIT License.
// The changeover between the blocking pack and the blocker in the app (blocking_handover.h). Standard library only: CMake and the Chromium build both run it.
#include "crescent/blocking_handover.h"

#include <iostream>
#include <string>

using crescent::BlockingHandover;

static int failures = 0;
static void Check(bool ok, const std::string& what) {
  if (ok) return;
  ++failures;
  std::cerr << "FAIL " << what << "\n";
}

int main() {
  {
    BlockingHandover h(false);
    auto a = h.Started();
    Check(!a.wait && !a.write && !h.pack_blocks(), "without a pack the floor blocks and nothing waits");
    a = h.Written();
    Check(!a.wait && !a.write && !a.save, "a switch without a pack waits for nobody");
    a = h.PackLoaded();
    Check(a.write && a.wait && !h.pack_blocks(), "a new pack is told the state, and the floor blocks until it answers");
    a = h.PackAcknowledged();
    Check(a.write && a.save && a.stop_waiting && h.pack_blocks(), "its answer hands over");
    a = h.PackAcknowledged();
    Check(!a.write && !a.save, "a second answer changes nothing");
    a = h.Written();
    Check(a.wait && h.pack_blocks(), "a switch waits for the pack");
    a = h.WaitEnded();
    Check(a.disable_pack && a.write && a.save && !h.pack_blocks(), "a silent pack is switched off and the floor takes over");
    a = h.PackUnloaded(false);
    Check(!a.write && !a.save, "its unloading then says nothing new");
  }
  {
    BlockingHandover h(true);
    auto a = h.Started();
    Check(a.wait && !a.write && h.pack_blocks(), "a start believes the last state");
    a = h.PackLoaded();
    Check(a.write && a.wait && h.pack_blocks(), "the pack is told this run's state; the floor stays off");
    a = h.PackAcknowledged();
    Check(!a.write && !a.save && a.stop_waiting, "an ordinary start changes nothing");
    a = h.PackUnloaded(true);
    Check(a.wait && !a.write && h.pack_blocks(), "an update waits for the new version");
    a = h.PackLoaded();
    a = h.PackAcknowledged();
    Check(h.pack_blocks() && !a.write, "the new version carries on");
    a = h.PackUnloaded(false);
    Check(a.write && a.save && a.stop_waiting && !h.pack_blocks(), "a removed pack leaves the floor at once");
    a = h.PackAcknowledged();
    Check(!h.pack_blocks() && !a.write, "a late answer of a removed pack is not believed");
  }
  {
    BlockingHandover h(true);
    h.Started();
    auto a = h.WaitEnded();
    Check(!a.disable_pack && a.write && a.save && !h.pack_blocks(), "a pack that never comes back after a start leaves the floor");
    {
      BlockingHandover away(true);
      away.Started();
      auto b = away.Written();
      Check(b.write && b.save && b.stop_waiting && !away.pack_blocks(), "a switch while the pack is away does not wait for it");
    }
    h.PackLoaded();
    a = h.WaitEnded();
    Check(a.disable_pack && !a.write && !a.save, "a silent new pack is switched off; the floor was on all along");
  }
  std::cout << (failures ? "BLOCKING_HANDOVER_FAIL" : "BLOCKING_HANDOVER_PASS") << "\n";
  return failures ? 1 : 0;
}
