// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "deepimage.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace otexr {
// Borrow a validated frame. Keep the source order intact, including tied Z.
class DeepPoints {
  const DeepImage &image;
  DeepLayout layout;
  using Plane = std::vector<float>;
  const Plane &plane(const std::string &name) const {
    auto &p = channel(name);
    if (p.type == SampleType::UInt)
      throw std::runtime_error("Expected floating channel: " + name);
    return std::get<Plane>(p.samples);
  }

public:
  const Plane &z, &r, &g, &b, &a;
  explicit DeepPoints(const DeepImage &im)
      : image(im)
      , layout(validateDeepImage(im, frameLimits()))
      , z(plane("Z"))
      , r(plane("R"))
      , g(plane("G"))
      , b(plane("B"))
      , a(plane("A")) {
    for (const auto &c : im.channels)
      if (c.name == "ZBack" && plane("ZBack") != z)
        throw std::runtime_error(
            "Volume intervals are unsupported. Choose a point-sample part.");
    for (size_t i = 0; i < z.size(); ++i)
      if (!std::isfinite(z[i]) || !std::isfinite(a[i]) || a[i] < 0 ||
          a[i] > 1 || !std::isfinite(r[i]) || !std::isfinite(g[i]) ||
          !std::isfinite(b[i]))
        throw std::runtime_error("Invalid deep point.");
  }
  const DeepChannel &channel(const std::string &name) const {
    for (const auto &c : image.channels)
      if (c.name == name) return c;
    throw std::runtime_error("Missing deep channel: " + name);
  }
  static double value(const DeepChannel &c, size_t i) {
    return std::visit([i](const auto &v) { return double(v[i]); }, c.samples);
  }
  template <class Visitor>
  void visit(Visitor visitor) const {
    std::vector<size_t> order;
    for (size_t p = 0; p < image.sampleCounts.size(); ++p) {
      if (!image.sampleCounts[p]) continue;
      order.resize(image.sampleCounts[p]);
      std::iota(order.begin(), order.end(), size_t(layout.offsets[p]));
      std::sort(order.begin(), order.end(), [&](size_t i, size_t j) {
        return z[i] == z[j] ? i < j : z[i] < z[j];
      });
      visitor(p, static_cast<const std::vector<size_t> &>(order));
    }
  }
  void over(std::array<float, 4> &dst, size_t i) const {
    float t = 1 - dst[3];
    dst[0] += t * r[i];
    dst[1] += t * g[i];
    dst[2] += t * b[i];
    dst[3] += t * a[i];
  }
};
}  // namespace otexr
