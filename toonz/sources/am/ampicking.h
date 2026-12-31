#pragma once
#include "ammodel.h"
#include "amvisibility.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <unordered_set>

namespace otam {
namespace picking {
using Heads = std::set<std::size_t>;

// Patch corners and imported groups use occurrence IDs, including references
// to welded copies. Resolve them only when the user makes a selection.
inline Heads members(const Model &model, const std::vector<Id> &ids) {
  const std::unordered_set<Id> wanted(ids.begin(), ids.end());
  Heads result;
  for (const auto &point : model.points)
    if (wanted.count(point.id) && !model.points[point.head].isSplineHook)
      result.insert(point.head);
  return result;
}

inline Heads resizeSelection(const Model &model, const Heads &before,
                             bool grow) {
  auto after = before;
  for (const auto &s : model.splines) {
    const auto n = s.points.size();
    for (std::size_t i = s.closed ? 0 : 1; i < n; ++i) {
      auto a = model.points[s.points[(i + n - 1) % n]].head;
      auto b = model.points[s.points[i]].head;
      if (model.points[a].isSplineHook || model.points[b].isSplineHook)
        continue;
      if (!before.count(a)) std::swap(a, b);
      if (!before.count(a) || before.count(b)) continue;
      if (grow)
        after.insert(b);
      else
        after.erase(a);
    }
  }
  return after;
}

// Use the same cubic samples as the tool overlay. At coincident crossings
// prefer the nearer visible segment. A second spline at a weld stays separate.
template <class Project>
Heads splineAt(const Model &model, double x, double y, double radius,
               Project project, const VisibilityMask *mask = nullptr) {
  const Spline *best = nullptr;
  double distance    = radius * radius,
         depth       = -std::numeric_limits<double>::infinity();
  for (const auto &s : model.splines) {
    const auto n = s.points.size();
    for (std::size_t i = 0; i + 1 < n || (s.closed && i < n); ++i) {
      const auto segment = splineSegment(model, s, i);
      if (mask && mask->hidesSegment(model, segment)) continue;
      const auto curve = segment.bezier();
      auto a           = project(curve[0]);
      for (int j = 1; j <= 12; ++j) {
        const auto b = project(sampleSpline(curve, j / 12.));
        if (a && b) {
          const double dx = (*b)[0] - (*a)[0], dy = (*b)[1] - (*a)[1];
          const double u = x - (*a)[0], v = y - (*a)[1],
                       len = dx * dx + dy * dy;
          const double t =
              len > 0 ? std::clamp((u * dx + v * dy) / len, 0., 1.) : 0.;
          const double d =
              (u - t * dx) * (u - t * dx) + (v - t * dy) * (v - t * dy);
          const double z = (*a)[2] + t * ((*b)[2] - (*a)[2]);
          if (d < distance || (d == distance && z > depth)) {
            best     = &s;
            depth    = z;
            distance = d;
          }
        }
        a = b;
      }
    }
  }
  Heads result;
  if (best)
    for (auto i : best->points) {
      auto h = model.points[i].head;
      if (!model.points[h].isSplineHook && !(mask && mask->hidden[h]))
        result.insert(h);
    }
  return result;
}

// Intersect a ray starting at the near plane with the posed stage geometry.
// A patch keeps its authored ID across all triangles and subdivisions.
inline std::optional<std::size_t> patchAt(const Mesh &mesh, const Vec3 &origin,
                                          const Vec3 &through,
                                          bool perspective) {
  const auto sub = [](const Vec3 &a, const Vec3 &b) {
    return Vec3{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
  };
  const auto cross = [](const Vec3 &a, const Vec3 &b) {
    return Vec3{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                a[0] * b[1] - a[1] * b[0]};
  };
  const auto dot = [](const Vec3 &a, const Vec3 &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  };
  const auto ray = sub(through, origin);
  double closest = perspective ? std::numeric_limits<double>::infinity() : 1.;
  std::optional<std::size_t> result;
  for (const auto &face : mesh.triangles) {
    if (face.opacity <= 0) continue;
    const auto &p = face.vertices;
    const auto a = sub(p[1], p[0]), b = sub(p[2], p[0]);
    const auto h   = cross(ray, b);
    const auto det = dot(a, h);
    if (std::abs(det) < 1e-14) continue;
    const auto delta = sub(origin, p[0]);
    const auto u     = dot(delta, h) / det;
    if (u < 0 || u > 1) continue;
    const auto q = cross(delta, a);
    const auto v = dot(ray, q) / det;
    if (v < 0 || u + v > 1) continue;
    const auto t = dot(b, q) / det;
    if (t >= 0 && t <= closest) {
      closest = t;
      result  = face.patch;
    }
  }
  return result;
}
}  // namespace picking
}  // namespace otam
