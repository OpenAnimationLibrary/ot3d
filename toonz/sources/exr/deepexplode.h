// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "deeppoints.h"
#include <map>
namespace otexr {
struct SplitOptions {
  enum Mode { Column, Identifier, Rank, Slice };
  int mode            = Column;
  std::string channel = "ObjectID";
  double start = 0, width = 100;
  int slices   = 10;
  bool restore = false;
};
using FlatPoint = std::array<float, 4>;
struct SplitLayer {
  std::vector<FlatPoint> pixels;
  float stageZ = 0, so = 0;
};
using SplitLayers = std::map<uint32_t, SplitLayer>;
inline SplitLayers splitPoints(const DeepImage &im, const SplitOptions &s) {
  DeepPoints pts(im);
  auto w = im.displayWindow, d = im.dataWindow;
  const uint64_t width  = int64_t(w.maxX) - w.minX + 1,
                 height = int64_t(w.maxY) - w.minY + 1;
  const auto limits     = frameLimits();
  if (width > limits.pixels || height > limits.pixels ||
      width * height > limits.pixels)
    throw std::runtime_error("Display window exceeds the frame budget.");
  auto *ids = s.mode == s.Column       ? &pts.channel("ColumnIndex")
              : s.mode == s.Identifier ? &pts.channel(s.channel)
                                       : nullptr;
  if (s.mode == s.Slice && (!(s.width > 0) || s.slices < 1 || s.slices > 64 ||
                            !std::isfinite(s.width) || !std::isfinite(s.start)))
    throw std::runtime_error("Choose 1 to 64 positive-width depth slices.");
  auto *stage = s.restore ? &pts.channel("ColumnZ") : nullptr;
  auto *stack = s.restore ? &pts.channel("SO") : nullptr;
  SplitLayers layers;
  size_t stride = int64_t(d.maxX) - d.minX + 1;
  pts.visit([&](size_t p, const auto &order) {
    int64_t x = int64_t(d.minX) - w.minX + int64_t(p % stride);
    int64_t y = int64_t(d.minY) - w.minY + int64_t(p / stride);
    if (x < 0 || y < 0 || uint64_t(x) >= width || uint64_t(y) >= height) return;
    for (size_t k = 0; k < order.size(); ++k) {
      auto i = order[k];
      uint32_t key;
      if (ids) {
        double value = pts.value(*ids, i);
        if (!(value >= 0 && value <= UINT32_MAX) || std::floor(value) != value)
          throw std::runtime_error("Use a nonnegative integer ID channel.");
        key = uint32_t(value);
      } else if (s.mode == s.Slice) {
        double bin = std::floor((pts.z[i] - s.start) / s.width);
        if (bin < 0 || bin >= s.slices) continue;
        key = uint32_t(s.slices - 1 - bin);
      } else
        key = UINT32_MAX - uint32_t(k);
      auto &layer = layers[key];
      bool fresh  = layer.pixels.empty();
      if (fresh) {
        if (layers.size() > 64 ||
            layers.size() * width * height * sizeof(FlatPoint) > limits.bytes)
          throw std::runtime_error(
              "Split exceeds 64 levels or 512 MiB of output. Select fewer "
              "depth slices.");
        layer.pixels.resize(width * height);
      }
      if (s.restore) {
        double z = pts.value(*stage, i), so = pts.value(*stack, i);
        if (!std::isfinite(z) || !std::isfinite(so) ||
            (!fresh && (z != layer.stageZ || so != layer.so)))
          throw std::runtime_error(
              "Mixed stage values. Disable placement restoration.");
        layer.stageZ = float(z);
        layer.so     = float(so);
      }
      pts.over(layer.pixels[y * width + x], i);
    }
  });
  if (layers.empty())
    throw std::runtime_error(
        "No samples in the selected display window and range.");
  return layers;
}
}  // namespace otexr
