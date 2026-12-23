// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/secret_source.h"

#include <atomic>
#include <utility>

namespace crescent {

namespace {
std::atomic<uint64_t> g_generation{0};
}  // namespace

uint64_t SecretsGeneration() { return g_generation.load(); }
void NoteSecretsChange() { g_generation.fetch_add(1); }

SecretAnswer::SecretAnswer() : generation(SecretsGeneration()) {}
SecretAnswer::SecretAnswer(SecretAnswer&&) = default;
SecretAnswer& SecretAnswer::operator=(SecretAnswer&& other) {
  config::WipeSecrets(&values);
  problem = std::move(other.problem);
  values = std::move(other.values);
  generation = other.generation;
  return *this;
}
SecretAnswer::~SecretAnswer() { config::WipeSecrets(&values); }

}  // namespace crescent
