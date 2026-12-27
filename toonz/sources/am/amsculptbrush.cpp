#include "amsculptbrush.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace otam {
namespace {

bool peaked(const ControlPoint &point) { return !(point.flags & 1u); }

template <class F>
void forEachSegment(const Model &model, F visit) {
  for (const auto &spline : model.splines) {
    const auto &p = spline.points;
    if (p.size() < 2) continue;
    for (std::size_t i = 1; i < p.size(); ++i)
      visit(model.points[p[i - 1]], model.points[p[i]]);
    if (spline.closed) visit(model.points[p.back()], model.points[p.front()]);
  }
}

// One damped Laplacian step using the original pose for every neighbor.
// Count each connected head once, even across several spline occurrences.
Vec3 smoothDelta(const Model &model, const ControlPoint &point,
                 const std::set<std::size_t> &neighbors, double amount) {
  Vec3 delta{};
  if (neighbors.size() < 2) return delta;
  for (const auto head : neighbors)
    for (int axis = 0; axis < 3; ++axis)
      delta[axis] += model.points[head].position[axis] - point.position[axis];
  for (auto &value : delta) value *= 0.5 * amount / double(neighbors.size());
  return delta;
}

template <std::size_t N>
void fade(std::map<Id, std::array<double, N>> &values, Id id, double amount) {
  const auto it = values.find(id);
  if (it == values.end()) return;
  for (auto &value : it->second) value *= 1.0 - amount;
  if (it->second == std::array<double, N>{}) values.erase(it);
}

void scaleHandle(SculptPose &result, const ControlPoint &point, int side,
                 double factor) {
  const auto value = point.bias[2 + 3 * side];
  if (value == 0 || std::abs(value) > 100 || factor == 1) return;
  auto &deltas = result.bias[point.id];
  deltas[side] += std::clamp(value * factor, -100.0, 100.0) - value;
  if (deltas == std::array<double, 2>{}) result.bias.erase(point.id);
}

}  // namespace

double sculptFalloff(double distance, double radius) {
  if (!std::isfinite(distance) || !std::isfinite(radius) || radius <= 0 ||
      distance < 0 || distance >= radius)
    return 0;
  const double t = 1 - distance / radius;
  return t * t * (3 - 2 * t);
}

SculptFootprint sculptFootprint(
    const std::vector<std::pair<Id, Vec3>> &projected, double x, double y,
    double radius, double strength, bool through, double depthScale,
    bool perspective) {
  SculptFootprint result;
  if (!std::isfinite(radius) || radius <= 0 || !std::isfinite(strength) ||
      (!through && (!std::isfinite(depthScale) || depthScale <= 0)))
    return result;

  // Anchor on the nearest projected head, favoring the front on a tie.
  double nearest = radius;
  for (const auto &entry : projected) {
    const auto &p         = entry.second;
    const double distance = std::hypot(p[0] - x, p[1] - y);
    if (!std::isfinite(p[2]) || !(distance < radius)) continue;
    if (distance < nearest || (distance == nearest && p[2] > result.depth)) {
      nearest      = distance;
      result.depth = p[2];
    }
  }
  if (nearest == radius) return result;
  strength = std::clamp(strength, 0.0, 1.0);
  // Same focal distance and near plane as AMToolProjection::project.
  if (perspective && result.depth < -1) depthScale *= -1000.0 / result.depth;
  for (const auto &[id, p] : projected) {
    if (!std::isfinite(p[2])) continue;
    const double dz       = through ? 0 : (p[2] - result.depth) * depthScale;
    const double distance = std::hypot(p[0] - x, p[1] - y, dz);
    const double weight   = strength * sculptFalloff(distance, radius);
    if (weight > 0) result.weights.emplace(id, weight);
  }
  return result;
}

SculptPose sculptStroke(const Model &posed, const SculptPose &initial,
                        const std::map<Id, double> &weights, SculptBrush brush,
                        const Vec3 &drag, double amount) {
  if (weights.empty() || !std::isfinite(amount) ||
      !std::all_of(drag.begin(), drag.end(),
                   [](double v) { return std::isfinite(v); }))
    return initial;
  amount = std::clamp(amount, brush == SculptBrush::Bias ? -1.0 : 0.0, 1.0);
  const auto &points = posed.points;
  const auto weight  = [&](const ControlPoint &point) {
    const auto &head = points[point.head];
    const auto it    = weights.find(head.id);
    if (head.isSplineHook || it == weights.end() || !std::isfinite(it->second))
      return 0.0;
    return std::clamp(it->second, 0.0, 1.0);
  };

  SculptPose result = initial;
  if (brush == SculptBrush::Restore) {
    for (const auto &point : points) {
      const auto strength = weight(point) * amount;
      if (strength == 0) continue;
      fade(result.offsets, point.id, strength);
      fade(result.bias, point.id, strength);
    }
    return result;
  }
  if (brush == SculptBrush::Bias) {
    forEachSegment(posed, [&](const ControlPoint &a, const ControlPoint &b) {
      scaleHandle(result, a, 1, std::exp2(weight(a) * amount));
      scaleHandle(result, b, 0, std::exp2(weight(b) * amount));
    });
    return result;
  }

  std::map<std::size_t, std::set<std::size_t>> neighbors;
  if (brush == SculptBrush::Smooth) {
    forEachSegment(posed, [&](const ControlPoint &a, const ControlPoint &b) {
      if (a.head == b.head) return;
      if (weight(a) > 0) neighbors[a.head].insert(b.head);
      if (weight(b) > 0) neighbors[b.head].insert(a.head);
    });
    // A crossing can be smooth on one spline and peaked on another.
    for (const auto &point : points)
      if (peaked(point)) neighbors.erase(point.head);
  }

  std::map<std::size_t, Vec3> moves;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto &point = points[i];
    if (point.head != i) continue;
    const auto strength = weight(point);
    if (strength == 0) continue;
    auto move = drag;
    if (brush == SculptBrush::Smooth) {
      const auto it = neighbors.find(i);
      if (it == neighbors.end()) continue;
      move = smoothDelta(posed, point, it->second, amount);
    }
    for (auto &value : move) value *= strength;
    if (move == Vec3{}) continue;
    auto &offset = result.offsets[point.id];
    for (int axis = 0; axis < 3; ++axis) offset[axis] += move[axis];
    if (offset == Vec3{}) result.offsets.erase(point.id);
    moves.emplace(i, move);
  }
  if (moves.empty()) return result;

  // Handle lengths normally scale with the chord. Split the stretch between
  // preserving absolute length and preserving the authored magnitude. Only
  // the moved end owns a correction, so Restore can undo it locally.
  forEachSegment(posed, [&](const ControlPoint &a, const ControlPoint &b) {
    const auto ma = moves.find(a.head), mb = moves.find(b.head);
    if (ma == moves.end() && mb == moves.end()) return;
    const Vec3 da = ma == moves.end() ? Vec3{} : ma->second;
    const Vec3 db = mb == moves.end() ? Vec3{} : mb->second;
    if (da == db) return;
    Vec3 before, after;
    for (int i = 0; i < 3; ++i) {
      before[i] = points[b.head].position[i] - points[a.head].position[i];
      after[i]  = before[i] + (db[i] - da[i]);
    }
    const auto oldSpan = std::hypot(before[0], before[1], before[2]);
    const auto newSpan = std::hypot(after[0], after[1], after[2]);
    if (oldSpan <= 1e-12 || newSpan <= 1e-12) return;
    const auto factor = std::clamp(std::sqrt(oldSpan / newSpan), 0.5, 2.0);
    if (ma != moves.end() && !peaked(a)) scaleHandle(result, a, 1, factor);
    if (mb != moves.end() && !peaked(b)) scaleHandle(result, b, 0, factor);
  });
  return result;
}

}  // namespace otam
