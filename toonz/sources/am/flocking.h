#pragma once

#include <array>
#include <vector>

// Small, anchored flocks. Callers supply points in one common space and
// decide how to apply the resulting offsets (rotation, translation, etc.).
namespace otflock {
using Vector = std::array<double, 3>;

struct Settings {
  double separation = 0.5, alignment = 0.5, cohesion = 0.25;
  double attraction = 0.75, damping = 0.25;
  double spacing = 1;  // Preferred minimum separation, in input units.
};

struct Agent {
  Vector anchor{};   // Unconstrained position at this sample.
  Vector heading{};  // Direction or relative motion, magnitude at most one.
  double scale = 1;  // Converts a change in heading to a displacement.
  Vector offset{}, velocity{};  // Relative to the animated anchor.

  // For points without a facing direction, align by their authored motion.
  void sampleMotion(const Vector &position, double spacing, bool first);
};

// Advance one frame. Keep agents in a stable order between steps.
void step(std::vector<Agent> &agents, const Settings &settings);
}  // namespace otflock
