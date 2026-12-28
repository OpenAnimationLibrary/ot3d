#pragma once

#include "ammodel.h"

namespace otam {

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

}  // namespace otam
