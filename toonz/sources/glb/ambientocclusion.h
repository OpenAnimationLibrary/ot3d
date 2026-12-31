#pragma once

#include "glbrenderer.h"
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace otglb {
namespace ssao {

// Reserve a finite halo even for a perspective surface at the near plane.
// The kernel operates on the existing 2x2 coverage grid, before resolve.
constexpr int Reach  = 96;
constexpr int Margin = Reach + 4;

inline void validate(const AmbientOcclusion &a) {
  if (!(a.radius >= 0 && a.radius <= 10000 && a.strength >= 0 &&
        a.strength <= 1 && a.bias >= 0 && a.bias <= .99 && a.taps >= 1 &&
        a.taps <= 48 && a.smoothing >= 0 && a.smoothing <= 2))
    throw std::runtime_error("Invalid screen space ambient occlusion settings");
}

struct Point {
  float x = 0, y = 0, z = 0;
  Point operator-(Point b) const { return {x - b.x, y - b.y, z - b.z}; }
  float dot(Point b) const { return x * b.x + y * b.y + z * b.z; }
  Point unit() const {
    const float q = dot(*this);
    if (!(q > 0) || !std::isfinite(q)) return {};
    const float k = 1 / std::sqrt(q);
    return {x * k, y * k, z * k};
  }
  Point cross(Point b) const {
    return {y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x};
  }
};

struct Hit {
  EnvironmentColor ambient{};
  Point position, normal;
  float radiusX = 0, radiusY = 0, obscurance = 0;
  bool valid = false;
};

inline unsigned rotation(int x, int y) {
  std::uint32_t v =
      std::uint32_t(x) * 2654435761u + std::uint32_t(y) * 668265263u;
  v ^= v >> 16;
  v *= 2246822519u;
  return (v ^ (v >> 13)) & 255;
}

// Each camera owns its depth convention. Undo only the tile affine here.
// Model placements in a shared-depth group already live in the same film.
template <class Samples>
bool resolve(const AmbientOcclusion &style, const RenderTile &tile,
             const RenderScene &camera, std::vector<Hit> &hits,
             Samples &samples, const int *canceled) {
  const auto &a    = tile.affine;
  const double det = a[0] * a[4] - a[1] * a[3];
  if (!std::isfinite(det) || std::abs(det) < 1e-12)
    throw std::runtime_error("SSAO needs an invertible image transform");
  const int w = 2 * tile.width, h = 2 * tile.height;
  const auto at = [w](int x, int y) {
    return (std::size_t(y / 2) * (w / 2) + x / 2) * 4 + (y % 2) * 2 + x % 2;
  };
  const auto project = [&](double x, double y, double depth) {
    x -= a[2];
    y -= a[5];
    ProjectedVertex v{(a[4] * x - a[1] * y) / det, (a[0] * y - a[3] * x) / det,
                      depth};
    return camera.unprojectPoint ? camera.unprojectPoint(v)
                                 : EnvironmentDirection{{v.x, v.y, v.depth}};
  };
  auto extent = [&](const auto &p, const auto &q) {
    const double d = std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]);
    return d > 0 ? float(std::min(double(2 * Reach), style.radius / d)) : 0.f;
  };
  for (int y = 0; y < h; ++y) {
    if (canceled && *canceled) return false;
    for (int x = 0; x < w; ++x) {
      const auto i = at(x, y);
      auto &s      = hits[i];
      if (!s.valid) continue;
      const double u = tile.x + (x + .5) * .5, v = tile.y + (y + .5) * .5,
                   z = samples[i].depth;
      const auto p   = project(u, v, z);
      s.position     = {float(p[0]), float(p[1]), float(p[2])};
      s.radiusX      = extent(p, project(u + .5, v, z));
      s.radiusY      = extent(p, project(u, v + .5, z));
    }
  }
  // Use the shorter valid difference on each axis to avoid a normal that
  // bridges a silhouette. A missing axis gives an open, unoccluded sample.
  std::vector<std::array<float, 2>> pattern(256 * style.taps);
  for (int i = 0; i < 256; ++i)
    for (int j = 0; j < style.taps; ++j) {
      const double angle =
          2.399963229728653 * j + i * (6.283185307179586 / 256);
      const double r              = (j + .5) / style.taps;
      pattern[i * style.taps + j] = {
          {float(std::cos(angle) * r), float(std::sin(angle) * r)}};
    }
  const int seedX  = int(std::floor(2 * std::fmod(tile.x, 32768.0)));
  const int seedY  = int(std::floor(2 * std::fmod(tile.y, 32768.0)));
  const double r2  = style.radius * style.radius;
  const int filter = style.smoothing * 2;
  const int skip   = 2 * Margin - filter;
  for (int y = skip; y < h - skip; ++y) {
    if (canceled && *canceled) return false;
    for (int x = skip; x < w - skip; ++x) {
      auto &s = hits[at(x, y)];
      if (!s.valid) continue;
      const auto diff = [&](int dx, int dy) {
        const auto &l = hits[at(x - dx, y - dy)], &r = hits[at(x + dx, y + dy)];
        if (!l.valid && !r.valid) return Point{};
        const Point left  = s.position - l.position,
                    right = r.position - s.position;
        return !r.valid || (l.valid && left.dot(left) < right.dot(right))
                   ? left
                   : right;
      };
      s.normal = diff(1, 0).cross(diff(0, 1)).unit();
      if (det < 0) s.normal = Point{} - s.normal;
      const auto start =
          rotation((seedX + x) & 65535, (seedY + y) & 65535) * style.taps;
      float sum = 0;
      for (int j = 0; j < style.taps; ++j) {
        const auto &dir   = pattern[start + j];
        const int u       = x + int(std::round(s.radiusX * dir[0]));
        const int v       = y + int(std::round(s.radiusY * dir[1]));
        const auto &other = hits[at(u, v)];
        if (!other.valid) continue;
        const Point d = other.position - s.position;
        const float q = d.dot(d);
        if (!(q > 0 && q < r2)) continue;
        const float f = float(1 - q / r2);
        sum +=
            std::max(0.f, s.normal.dot(d) / std::sqrt(q) - float(style.bias)) *
            f * f;
      }
      s.obscurance = sum / style.taps;
    }
  }
  const bool mask = tile.ambientVisibility.has_value() || style.visibilityOnly;
  for (int y = 2 * Margin; y < h - 2 * Margin; ++y) {
    if (canceled && *canceled) return false;
    for (int x = 2 * Margin; x < w - 2 * Margin; ++x) {
      const auto i  = at(x, y);
      const auto &s = hits[i];
      auto &color   = samples[i].color;
      if (!s.valid) {
        if (mask) color = {};
        continue;
      }
      float weighted = s.obscurance, weights = 1;
      for (int dy = -filter; dy <= filter; ++dy)
        for (int dx = -filter; dx <= filter; ++dx) {
          if (!dx && !dy) continue;
          const auto &t = hits[at(x + dx, y + dy)];
          if (!t.valid) continue;
          const Point d = t.position - s.position;
          if (d.dot(d) >= r2) continue;
          const float n      = std::max(0.f, s.normal.dot(t.normal));
          const float weight = n * n * n * n /
                               (1 + .22f * (dx * dx + dy * dy) +
                                .055f * d.dot(d) * s.radiusX * s.radiusY /
                                    std::max(float(r2), 1e-30f));
          weighted += weight * t.obscurance;
          weights += weight;
        }
      const float blocked =
          float(style.strength) * (1 - std::exp(-9 * weighted / weights));
      if (mask) {
        float v = 1 - blocked;
        if (style.studio) {
          const auto n = s.normal;
          const float key =
              std::max(0.f, n.dot(Point{-.57f, .81f, .46f}.unit()));
          const float fill =
              std::max(0.f, n.dot(Point{.73f, .29f, .32f}.unit()));
          v = srgbToLinear(.95f) * (.54f * v + .43f * key + .115f * fill);
        }
        if (!tile.ambientVisibility) v = linearToSrgbExtended(v);
        color = {v, v, v, 1};
      } else if (blocked > 0) {
        auto shade = [&](float base, float ambient) {
          if (ambient <= 0) return base;
          const float lit = srgbToLinear(base);
          return linearToSrgbExtended(lit - blocked * std::min(lit, ambient));
        };
        color.r = shade(color.r, s.ambient[0]);
        color.g = shade(color.g, s.ambient[1]);
        color.b = shade(color.b, s.ambient[2]);
      }
    }
  }
  return true;
}
}  // namespace ssao
}  // namespace otglb
