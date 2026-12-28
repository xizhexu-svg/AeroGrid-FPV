#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "band.h"
#include "rules.h"
#include "video.h"

namespace fpv {

struct SimultaneousBranchConfig {
  double target_mhz = 5740.0;
  kp::Kind kind = kp::Kind::Hdz;
  hdz::Band hdz_band = hdz::Band::Narrow;
  double cutoff_mhz = 9.5;
  bool comb = true;
  bool smooth_lines = true;
  kp::FrameSink on_frame;
};

struct SimultaneousBranchStatus {
  bool locked = false;
  double fps = 0.0;
  double evm_db = 0.0;
  std::string hdz_format;
  std::string aspect;
  std::string analog_std;
  uint64_t frames = 0;
  uint64_t dropped = 0;
  uint64_t queue_dropped = 0;
  uint64_t banks_processed = 0;
  double raw_rms = 0.0;
  bool narrow_no_lock_hint = false;
};

class SimultaneousDualRx {
 public:
  SimultaneousDualRx() = default;
  ~SimultaneousDualRx();
  SimultaneousDualRx(const SimultaneousDualRx &) = delete;
  SimultaneousDualRx &operator=(const SimultaneousDualRx &) = delete;

  void start(const SimultaneousBranchConfig &cfg0, const SimultaneousBranchConfig &cfg1);
  // Update both branches live WITHOUT stopping or joining worker threads.
  // If not yet running, starts the worker threads.
  void reconfigure(const SimultaneousBranchConfig &cfg0, const SimultaneousBranchConfig &cfg1);
  void stop();
  bool is_running() const;

  // Non-blocking raw bank fan-out called from kp::Radio dsp_loop().
  void push_raw_bank(const uint8_t *data, size_t n_bytes, uint32_t gen, double fs,
                     double centre_hz, double shift_hz);

  SimultaneousBranchStatus status(int branch) const;

  // Non-blocking last finished RGBA snapshot. Returns false if none yet or the worker holds the tap.
  // Never waits on a branch worker; a missed copy simply leaves the previous snapshot in place.
  bool copy_last_frame(int branch, std::vector<uint8_t> &rgba, int &width, int &height) const;

 private:
  static constexpr size_t kMaxQueue = 64;
  static constexpr size_t kMaxPool = 140;

  struct RawBankItem {
    std::shared_ptr<const std::vector<int16_t>> iq;
    uint32_t gen = 0;
    double fs = 0.0;
    double centre_hz = 0.0;
    double shift_hz = 0.0;
  };

  struct BranchState {
    SimultaneousBranchConfig cfg;
    SimultaneousBranchConfig pending_cfg;
    uint64_t cfg_gen = 0;
    std::thread worker;
    std::mutex qm;
    std::condition_variable qcv;
    std::deque<RawBankItem> queue;
    uint64_t session_gen = 0;
    bool quit = false;
    std::atomic<uint64_t> queue_dropped{0};

    mutable std::mutex st_m;
    uint64_t st_cfg_gen = 0;
    SimultaneousBranchStatus st;

    mutable std::mutex frame_m;
    std::vector<uint8_t> last_rgba;
    int last_w = 0;
    int last_h = 0;
    uint64_t last_frame_seq = 0;
  };

  void tap_last_frame(int idx, const uint8_t *rgba, int width, int height);

  std::shared_ptr<std::vector<int16_t>> acquire_iq_buffer(size_t elem_count);
  void start_unlocked(const SimultaneousBranchConfig &cfg0, const SimultaneousBranchConfig &cfg1);
  void stop_unlocked();
  void branch_loop(int idx);

  std::mutex _lifecycle_m;
  std::atomic<bool> _running{false};
  std::atomic<uint64_t> _session_gen{0};
  std::shared_ptr<std::mutex> _pool_m = std::make_shared<std::mutex>();
  std::shared_ptr<std::vector<std::vector<int16_t> *>> _pool =
      std::make_shared<std::vector<std::vector<int16_t> *>>();
  std::array<BranchState, 2> _branch;
};

}  // namespace fpv
