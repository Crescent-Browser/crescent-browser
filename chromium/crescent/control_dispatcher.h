// Copyright 2026 Crescent Authors. MIT License.
// What a request of the control channel does (docs/plans/v0.2/cli-and-agents.md, sections 2.4 to 2.7 and 3.3): the checks of native/core/control/server.h,
// the verb's handler, and one line of the script log, written before the reply goes. UI thread only.
//
// The verbs so far: status, config reload and commands list. Another verb of the table is refused with `unsupported`, or with grant_required where it needs a
// grant that is asked of the person.
#ifndef CRESCENT_CONTROL_DISPATCHER_H_
#define CRESCENT_CONTROL_DISPATCHER_H_

#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "crescent/control_connection.h"
#include "native/core/control/script_log.h"
#include "native/core/control/server.h"

namespace crescent {

class ConfigService;

// What the dispatcher asks the browser around it, so that a test can answer in its place.
class ControlHost {
 public:
  virtual ~ControlHost() = default;
  // Every Profile of the data folder: whether it is loaded, and whether it is the one a script acts in when it names none.
  virtual std::vector<control::ProfileFacts> Profiles() = 0;
};

class ControlDispatcher {
 public:
  // Writes one line of the script log and runs `done` once it is written, or could not be.
  using Log = base::RepeatingCallback<void(control::LogContext, control::Request, base::OnceClosure done)>;

  // `host` outlives the dispatcher. `config` may be gone, or null in a run without a config service.
  ControlDispatcher(ControlHost* host, base::WeakPtr<ConfigService> config, Log log);
  ControlDispatcher(const ControlDispatcher&) = delete;
  ControlDispatcher& operator=(const ControlDispatcher&) = delete;
  ~ControlDispatcher();

  // The browser's version, as the hello and `status` give it.
  void SetVersion(std::string version) { version_ = std::move(version); }

  void Hello(base::OnceCallback<void(control::HelloData)> reply);
  // `reply` gets the reply's line.
  void Dispatch(ControlCall call, base::OnceCallback<void(std::string)> reply);

 private:
  struct Pending {
    Pending();
    Pending(Pending&&);
    ~Pending();
    ControlCall call;
    std::string profile_dir;
    base::TimeTicks started;
    base::OnceCallback<void(std::string)> reply;
  };

  void Reloaded(Pending pending);
  void Finish(Pending pending, control::Reply answer);

  const raw_ptr<ControlHost> host_;
  const base::WeakPtr<ConfigService> config_;
  const Log log_;
  std::string version_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlDispatcher> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_DISPATCHER_H_
