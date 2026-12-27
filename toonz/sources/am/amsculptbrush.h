#pragma once

#include "amsculpt.h"

namespace otam {

enum class SculptBrush { Grab, Smooth, Bias, Restore };

double sculptFalloff(double distance, double radius);

struct SculptFootprint {
  double depth = 0;  // Unscaled eye depth of the picked head, for unprojection.
  std::map<Id, double> weights;
};

// Projected heads contain screen X/Y in pixels and eye Z (larger is closer).
// depthScale converts one unit of eye depth to pixels at the film plane.
SculptFootprint sculptFootprint(
    const std::vector<std::pair<Id, Vec3>> &projected, double x, double y,
    double radius, double strength, bool through, double depthScale = 1.0,
    bool perspective = false);

// Recompute from the start of the gesture. The posed model already includes
// initial. Weights are strength times falloff, keyed by position-owning CP.
// Grab takes a model-space drag. Bias takes a signed amount in [-1, 1].
// Smooth and Restore take an amount in [0, 1].
SculptPose sculptStroke(const Model &posed, const SculptPose &initial,
                        const std::map<Id, double> &weights, SculptBrush brush,
                        const Vec3 &drag, double amount);

}  // namespace otam
