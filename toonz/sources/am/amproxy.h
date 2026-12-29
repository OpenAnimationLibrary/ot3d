#pragma once

#include "ampaintsurface.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace otam {
// A flat camera reference needs only the nearest opaque pixel and the
// Viewer's back-to-front translucent pass. Stream opaque faces directly
// into the target, even for a model with hundreds of thousands of faces.
class ProxyRasterizer {
  using UV    = std::array<double, 2>;
  using Write = std::function<void(int, int, const Color &, float, UV)>;
  // Retain only visible, potentially contributing translucent faces.
  // Normals, group IDs and other source data stay out of the sort.
  struct Overlay {
    std::array<Vec3, 3> vertices;
    Color color;
    float opacity;
    std::array<UV, 3> uv;
    double depth;
    int lo[2], hi[2];
  };
  int m_width, m_height;
  const PaintLayout *m_paint;
  Write m_write;
  std::vector<float> m_depth;
  std::vector<Overlay> m_overlays;

  void draw(const Overlay &face) {
    const auto &p  = face.vertices;
    const auto &uv = face.uv;
    const auto &lo = face.lo, &hi = face.hi;
    const auto edge = [](const Vec3 &a, const Vec3 &b, double x, double y) {
      return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
    };
    const double area = edge(p[0], p[1], p[2][0], p[2][1]);
    if (std::abs(area) < 1e-12) return;
    // Adjacent faces must contribute only once at a shared edge, especially
    // for translucent patches. Reverse the rule for reversed winding.
    bool inclusive[3];
    for (int i = 0; i < 3; ++i) {
      const auto &a = p[(i + 1) % 3], &b = p[(i + 2) % 3];
      inclusive[i] =
          (a[1] < b[1] || (a[1] == b[1] && a[0] > b[0])) == (area > 0);
    }
    for (int y = lo[1]; y <= hi[1]; ++y)
      for (int x = lo[0]; x <= hi[0]; ++x) {
        double weights[3];
        int i = 0;
        for (; i < 3; ++i) {
          const double b =
              edge(p[(i + 1) % 3], p[(i + 2) % 3], x + .5, y + .5) / area;
          if (b < 0 || (b == 0 && !inclusive[i])) break;
          weights[i] = b * p[i][2];
        }
        if (i != 3) continue;
        const double q = weights[0] + weights[1] + weights[2];
        auto &z        = m_depth[std::size_t(y) * m_width + x];
        if (float(q) < z || !(q > 0)) continue;
        if (face.opacity >= 1) z = float(q);
        UV tex{};
        if (m_paint)
          for (int k = 0; k < 2; ++k)
            tex[k] = (weights[0] * uv[0][k] + weights[1] * uv[1][k] +
                      weights[2] * uv[2][k]) /
                     q;
        m_write(x, y, face.color, face.opacity, tex);
      }
  }

public:
  ProxyRasterizer(int width, int height, const PaintLayout *paint, Write write)
      : m_width(width)
      , m_height(height)
      , m_paint(paint)
      , m_write(std::move(write)) {
    if (width <= 0 || height <= 0 || std::uint64_t(width) * height > 33554432)
      throw std::runtime_error("Invalid model proxy size");
    m_depth.resize(std::size_t(width) * height);
  }
  // Projected XY is in bottom-up image pixels, Z is reciprocal camera depth.
  void add(const Triangle &face) {
    if (face.opacity <= 0) return;
    double depth = 0;
    for (const auto &p : face.vertices) {
      for (double v : p)
        if (!std::isfinite(v) || std::abs(v) > 1e15)
          throw std::runtime_error("Invalid model proxy vertex");
      depth += p[2];
    }
    const auto &p = face.vertices;
    int lo[2], hi[2];
    for (int k = 0; k < 2; ++k) {
      const double l = std::min({p[0][k], p[1][k], p[2][k]});
      const double r = std::max({p[0][k], p[1][k], p[2][k]});
      const int last = (k ? m_height : m_width) - 1;
      if (r < .5 || l > last + .5) return;
      lo[k] = int(std::ceil(std::max(0., l - .5)));
      hi[k] = int(std::floor(std::min(double(last), r - .5)));
      if (lo[k] > hi[k]) return;
    }
    Overlay next{p,     face.color,     face.opacity,  {},
                 depth, {lo[0], lo[1]}, {hi[0], hi[1]}};
    if (m_paint) next.uv = atlasUV(*m_paint, face);
    if (face.opacity < 1)
      m_overlays.push_back(next);
    else
      draw(next);
  }
  void finish() {
    std::stable_sort(
        m_overlays.begin(), m_overlays.end(),
        [](const Overlay &a, const Overlay &b) { return a.depth < b.depth; });
    for (const auto &entry : m_overlays) draw(entry);
  }
};
}  // namespace otam
