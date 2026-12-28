// SPDX-License-Identifier: GPL-2.0-only
// Pass/fail gate for --stream-test: coverage, drop ratio, and restarts.
#pragma once

#include <cstdint>

namespace fpv {

struct StreamTestGateInput {
  bool done;
  double banks;
  double expected;
  double bank_drops;
  uint64_t restarts;
};

struct StreamTestGateResult {
  bool pass;
  double coverage;
  double drop_ratio;
  const char *reason;
};

inline StreamTestGateResult evaluate_stream_test(const StreamTestGateInput &in) {
  StreamTestGateResult out{};
  out.pass = false;
  out.coverage = 0.0;
  out.drop_ratio = 0.0;
  out.reason = "ok";

  if (in.expected > 0.0) {
    out.coverage = in.banks / in.expected;
    out.drop_ratio = in.bank_drops / in.expected;
  }

  if (!in.done) {
    out.reason = "not_done";
    return out;
  }
  if (in.expected <= 0.0) {
    out.reason = "no_expected";
    return out;
  }
  if (out.coverage < 0.95) {
    out.reason = "coverage";
    return out;
  }
  if (out.drop_ratio >= 0.05) {
    out.reason = "drop_ratio";
    return out;
  }
  if (in.restarts != 0) {
    out.reason = "restarts";
    return out;
  }

  out.pass = true;
  out.reason = "ok";
  return out;
}

}  // namespace fpv
