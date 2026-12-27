#pragma once

#include "ammodel.h"

#include <map>

namespace otam {

// Additive deltas in the posed model's axes. Positions belong to welded heads,
// while each spline occurrence has its own incoming and outgoing magnitudes.
struct SculptPose {
  std::map<Id, Vec3> offsets;
  std::map<Id, std::array<double, 2>> bias;

  bool operator==(const SculptPose &other) const {
    return offsets == other.offsets && bias == other.bias;
  }
  bool operator!=(const SculptPose &other) const { return !(*this == other); }
};

// Each zero-based scene row holds a complete sparse pose. An empty pose keys
// the unsculpted surface without disturbing the underlying animation.
struct SculptAction {
  std::map<int, SculptPose> keys;
};

void setSculptKey(SculptAction &action, int row, const SculptPose &pose);
SculptPose sampleSculpt(const SculptAction &action, double frame);
// Apply once to a fresh pose after native bones and Plastic. Invalid targets
// reject the entire edit. Derived hooks follow the resulting host splines.
bool applySculpt(Model &model, const SculptPose &pose);

// Versioned OT3D scene payload, separate from A:M compact muscle .act data.
SculptAction readSculptAction(const std::string &source);
std::string writeSculptAction(const SculptAction &action);

}  // namespace otam
