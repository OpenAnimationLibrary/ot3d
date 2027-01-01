// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "deeppoints.h"
namespace otexr {
struct DeepSelection {
  enum Mode { Front, Back, Rank, Range, Id };
  enum Output { Color, Alpha, Mask, Depth, Scalar, Count };
  int mode = Front, output = Color, index = 0;
  double nearZ = 0, farZ = 2000, id = 0;
  std::string channel = "ColumnIndex";
  bool invert = false, normalize = true;
};
inline std::vector<std::array<float, 4>> extractPoints(const DeepImage &image,
                                                       const DeepSelection &s) {
  using S = DeepSelection;
  DeepPoints pts(image);
  if (s.mode == S::Rank && s.index < 0)
    throw std::runtime_error("Choose a nonnegative sample index.");
  if ((s.mode == S::Range && s.farZ < s.nearZ) ||
      (s.output == S::Depth && s.normalize && s.farZ <= s.nearZ))
    throw std::runtime_error("Check near and far depth.");
  auto *aux = (s.mode == S::Id || s.output == S::Scalar)
                  ? &pts.channel(s.channel)
                  : nullptr;
  std::vector<std::array<float, 4>> out(image.sampleCounts.size());
  pts.visit([&](size_t p, const auto &order) {
    auto &color  = out[p];
    size_t first = 0, count = 0;
    for (size_t k = 0; k < order.size(); ++k) {
      size_t i  = order[k];
      bool take = false;
      switch (s.mode) {
      case S::Front:
        take = k == 0;
        break;
      case S::Back:
        take = k + 1 == order.size();
        break;
      case S::Rank:
        take = k == size_t(s.index);
        break;
      case S::Range:
        take = pts.z[i] >= s.nearZ && pts.z[i] <= s.farZ;
        break;
      case S::Id:
        take = pts.value(*aux, i) == s.id;
        break;
      default:
        throw std::runtime_error("Unknown deep selection.");
      }
      if (take == s.invert) continue;
      if (!count++) first = i;
      pts.over(color, i);
    }
    if (!count || s.output == S::Color) return;
    double v = 1;
    switch (s.output) {
    case S::Alpha:
      v = color[3];
      break;
    case S::Mask:
      break;
    case S::Depth:
      v = pts.z[first];
      if (s.normalize)
        v = std::clamp((v - s.nearZ) / (s.farZ - s.nearZ), 0., 1.);
      break;
    case S::Scalar:
      v = pts.value(*aux, first);
      break;
    case S::Count:
      v = double(count);
      break;
    default:
      throw std::runtime_error("Unknown deep output.");
    }
    if (!std::isfinite(v)) throw std::runtime_error("Invalid scalar sample.");
    color = {float(v), float(v), float(v), 1};
  });
  return out;
}
}  // namespace otexr
