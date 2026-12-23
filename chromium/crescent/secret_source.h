// Copyright 2026 Crescent Authors. MIT License.
// How a secret reaches the one use that asked for it (v0.2 step 5): a function that answers with the values of some names, or with why there are none. The program runner
// and the pages take one from whoever wires the browser (settings_services.cc, pages_profile.cc), so neither knows where secrets are kept (secrets_service.h).
#ifndef CRESCENT_SECRET_SOURCE_H_
#define CRESCENT_SECRET_SOURCE_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "base/functional/callback.h"
#include <native/core/config/secrets.h>

namespace crescent {

// The values of every name that was asked for, or `problem`: a sentence for a person, that holds names and never a value. The values are written over when it goes.
struct SecretAnswer {
  SecretAnswer();
  SecretAnswer(SecretAnswer&&);
  SecretAnswer& operator=(SecretAnswer&&);
  SecretAnswer(const SecretAnswer&) = delete;
  SecretAnswer& operator=(const SecretAnswer&) = delete;
  ~SecretAnswer();
  std::string problem;
  config::SecretValues values;
  // SecretsGeneration() when this was made, so it is made before the values are read. Another number right before the use means that they are read again.
  uint64_t generation;
};

// Goes up each time a secret is about to be added, replaced or removed. On any thread.
uint64_t SecretsGeneration();
void NoteSecretsChange();

// Always answers, once. Called on the UI thread, where it answers too, perhaps before it returns.
using SecretSource = base::RepeatingCallback<void(const std::vector<std::string>& names, base::OnceCallback<void(SecretAnswer)> done)>;

}  // namespace crescent

#endif  // CRESCENT_SECRET_SOURCE_H_
