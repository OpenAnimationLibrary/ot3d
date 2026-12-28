#pragma once

#include "ammodel.h"

namespace otam {

// The five shared spokes run from these corners to (.5, .5). The tessellator
// and the version 1 atlas must use the same fan regardless of the pose.
inline constexpr std::array<double, 2> paintPentagon[5] = {
    {.5, 0}, {1, .375}, {.8125, 1}, {.1875, 1}, {0, .375}};

struct PaintIsland {
  // Index in the authored model, independent of tessellation.
  std::size_t patch;
  std::vector<Id> points;
  // Normalized image coordinates, origin at top left. One UV for each original
  // CP occurrence in patch order. Collapsed corners share a UV.
  std::vector<std::array<double, 2>> uv;
};

struct PaintLayout {
  int resolution;
  std::vector<PaintIsland> islands;
};

// Layout v1. Keep this mapping stable for saved surfaces. It depends only on
// ordered topology and resolution. Reject the entire request if a patch cannot
// be mapped safely.
PaintLayout makePaintLayout(const Model &model, int resolution = 2048);

// Convert the native triangle's local coordinates to normalized image UVs.
std::array<std::array<double, 2>, 3> atlasUV(const PaintLayout &layout,
                                             const Triangle &triangle);

}  // namespace otam
