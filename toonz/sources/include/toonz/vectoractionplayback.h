#pragma once

#include <cmath>

struct VectorAction;

enum class VectorActionMode { Add, Replace, Blend, Subtract };

// Scene-local instance settings. The reusable .vact contains the keys only.
struct VectorActionPlayback {
  VectorActionMode mode = VectorActionMode::Add;
  double influence      = 1.0;
  int loopFrames        = 0;  // Zero holds the last key.
  bool mute             = false;
  bool solo             = false;

  bool valid() const {
    return mode >= VectorActionMode::Add &&
           mode <= VectorActionMode::Subtract && influence >= 0 &&
           influence <= 1 && loopFrames >= 0;
  }

  bool enabled(bool anySolo) const {
    return !mute && influence > 0 && (!anySolo || solo);
  }

  double localFrame(double elapsed) const {
    return loopFrames && elapsed >= 0 ? std::fmod(elapsed, loopFrames)
                                      : elapsed;
  }

  // Each keyed target receives lower * retained + sample * gain.
  double retained() const {
    if (mode == VectorActionMode::Replace) return 0;
    if (mode == VectorActionMode::Blend) return 1 - influence;
    return 1;
  }

  double gain() const {
    return mode == VectorActionMode::Subtract ? -influence : influence;
  }

  bool operator==(const VectorActionPlayback &other) const {
    return mode == other.mode && influence == other.influence &&
           loopFrames == other.loopFrames && mute == other.mute &&
           solo == other.solo;
  }
};

struct TimedVectorAction {
  const VectorAction *action;
  double seconds;
  VectorActionPlayback playback{};
};
