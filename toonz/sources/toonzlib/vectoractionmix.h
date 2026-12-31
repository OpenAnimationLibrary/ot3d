#pragma once

#include "../include/toonz/vectoractionplayback.h"

namespace vector_action_detail {

// The map contains only resolved, keyed targets. A zero key still replaces
// or attenuates a lower offset. Unkeyed points pass through unchanged.
template <class PointMap, class Sample, class Offsets>
void mixChannels(const PointMap &targets, double seconds,
                 const VectorActionPlayback &playback, Sample sample,
                 Offsets &result) {
  if (seconds < 0 || !playback.enabled(false)) return;
  for (const auto &[channel, point] : targets) {
    auto &sum = result[point];
    sum =
        sum * playback.retained() + sample(channel, seconds) * playback.gain();
    if (sum == typename Offsets::mapped_type{}) result.erase(point);
  }
}

// Invert the mix for a direct manipulation. A new Replace or Blend channel
// must compensate for the lower pose it starts to replace on the first key.
template <class Offset>
Offset movementKey(const VectorActionPlayback &playback, const Offset &sample,
                   bool keyed, const Offset &lower, double upperRetention,
                   const Offset &delta) {
  const auto correction =
      keyed ? Offset{} : lower * (1.0 - playback.retained());
  return sample + (correction + delta / upperRetention) / playback.gain();
}

}  // namespace vector_action_detail
