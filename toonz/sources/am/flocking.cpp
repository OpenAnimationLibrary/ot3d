#include "flocking.h"

#include <algorithm>
#include <cmath>

namespace otflock {
namespace {
// A deterministic lateral push for coincident points. Choose the coordinate
// axis least aligned with the first heading, including for a zero heading.
Vector lateral(const Vector &heading) {
  const auto axis = std::min_element(
      heading.begin(), heading.end(),
      [](double a, double b) { return std::abs(a) < std::abs(b); });
  Vector result{};
  result[axis - heading.begin()] = 1;
  return result;
}
}  // namespace

void Agent::sampleMotion(const Vector &position, double spacing, bool first) {
  scale   = spacing;
  heading = {};
  if (!first) {
    for (int k = 0; k < 3; ++k) heading[k] = position[k] - anchor[k];
    // Preserve small differences in speed. Bound the influence of large jumps.
    const double speed = std::hypot(heading[0], heading[1], heading[2]);
    if (speed > 0)
      for (double &v : heading) v /= std::max(spacing, speed);
  }
  anchor = position;
}

void step(std::vector<Agent> &agents, const Settings &s) {
  if (agents.size() < 2) return;
  // All members read the same snapshot. Accumulate each pair just once.
  const double average = 1.0 / (agents.size() - 1);
  std::vector<Vector> forces(agents.size());
  for (std::size_t i = 0; i < agents.size(); ++i) {
    const auto &a = agents[i];
    for (std::size_t j = i + 1; j < agents.size(); ++j) {
      const auto &b = agents[j];
      Vector delta;
      for (int k = 0; k < 3; ++k)
        delta[k] = (b.anchor[k] - a.anchor[k]) + (b.offset[k] - a.offset[k]);
      const double distance = std::hypot(delta[0], delta[1], delta[2]);
      Vector away{};
      if (distance < s.spacing) {
        const double push = s.separation * (s.spacing - distance);
        if (distance < 1e-12) {
          away = lateral(a.heading);
          for (auto &v : away) v *= push;
        } else {
          for (int k = 0; k < 3; ++k) away[k] = push * delta[k] / distance;
        }
      }
      for (int k = 0; k < 3; ++k) {
        const double drift = s.cohesion * average * delta[k] - away[k];
        const double turn =
            s.alignment * average * (b.heading[k] - a.heading[k]);
        forces[i][k] += drift + turn * a.scale;
        forces[j][k] -= drift + turn * b.scale;
      }
    }
  }

  for (std::size_t i = 0; i < agents.size(); ++i) {
    auto &a = agents[i];
    // Bound dense groups without changing the direction of the force.
    const auto &force      = forces[i];
    const double magnitude = std::hypot(force[0], force[1], force[2]);
    const double limit     = magnitude > a.scale ? a.scale / magnitude : 1;
    for (int k = 0; k < 3; ++k) {
      a.velocity[k] = (1 - s.damping) * a.velocity[k] +
                      0.25 * (force[k] * limit - s.attraction * a.offset[k]);
      a.offset[k] += a.velocity[k];
    }
  }
}
}  // namespace otflock
