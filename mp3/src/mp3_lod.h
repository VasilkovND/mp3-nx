#pragma once

#include <algorithm>
#include <cstdint>

namespace mp3 {

// Wall time between guest swaps, in windows of actual scene frames. Spend
// less time over budget before lowering detail than before raising it again.
class PedLodBudget {
 public:
  double Update(double ms, uint64_t draws, uint64_t material_indices, bool enabled, bool crowd_lod) {
    if (!enabled) {
      *this = {};
      return 1.0;
    }
    if (!crowd_lod) level_ = std::min(level_, 3);
    if (ms <= 0 || ms > 150 || draws < 300) {
      elapsed_ = 0;
      indices_ = 0;
      frames_ = recovery_ = severe_frames_ = 0;
      return Scale();
    }
    // A cut into the dance floor can add several million character indices at once.
    // Wait for a second real scene frame, but do not spend a full window at the old distance.
    if (crowd_lod && ms >= 45 && material_indices >= 1000000) {
      if (severe_frames_ < 2 && ++severe_frames_ == 2) {
        level_ = 5;
        recovery_ = frames_ = 0;
        elapsed_ = 0;
        indices_ = 0;
      }
    } else {
      severe_frames_ = 0;
    }
    elapsed_ += ms;
    indices_ += material_indices;
    ++frames_;
    if (elapsed_ >= 750) {
      const double mean = elapsed_ / frames_;
      // Two crowd materials drew 2.9M indices in a club frame. Only extend the
      // original LOD range under sustained geometry load, independently of shader mode.
      const uint64_t per_frame = indices_ / frames_;
      const bool crowded = crowd_lod && mean >= 42 && per_frame >= 400000;
      if (mean > 35 && (level_ < 3 || crowded)) {
        level_ = std::min(crowded ? 5 : 3, level_ + (crowded ? 2 : 1));
        recovery_ = 0;
      } else if (mean <= 33.4 || (level_ > 3 && per_frame < 150000)) {
        if (++recovery_ == 4) {
          level_ = std::max(0, level_ - 1);
          recovery_ = 0;
        }
      } else {
        recovery_ = 0;
      }
      elapsed_ = 0;
      indices_ = 0;
      frames_ = 0;
    }
    return Scale();
  }

 private:
  double Scale() const {
    constexpr double scales[] = {1.0, 0.85, 0.70, 0.55, 0.43, 0.35};
    return scales[level_];
  }
  uint64_t indices_ = 0;
  double elapsed_ = 0;
  int level_ = 0, frames_ = 0, recovery_ = 0, severe_frames_ = 0;
};

}  // namespace mp3
