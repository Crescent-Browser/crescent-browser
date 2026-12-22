// Copyright 2026 Crescent Authors. MIT License.
// For the code trust smoke only (the GN source set code_trust_test_support is testonly, so no browser target links this). It makes the one click that has no button behind it.
#include "crescent/code_trust.h"
#include "crescent/code_trust_store.h"

namespace crescent {

// static
ApprovalClick CodeTrustTestAccess::Click() {
  return ApprovalClick();
}

// static
void CodeTrustTestAccess::FailTransactionWrites(bool fail) {
  CodeTrustStore::fail_transaction_writes_for_testing_ = fail;
}

}  // namespace crescent
