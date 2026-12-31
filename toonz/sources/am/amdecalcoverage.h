#pragma once

#include "ammodel.h"

namespace otam {

// Read-only inspection of one parsed MODEL. Coverage is the union of recognized
// stamp records across decals. It does not imply a usable color image or UV
// map.
struct DecalCoverage {
  bool hasDecals = false;
  bool hasBake   = false;      // Conventional BakedSurface or BakedStamp name.
  std::vector<bool> mapped;    // In authored patch order.
  std::size_t unresolved = 0;  // Malformed, unmatched or ambiguous records.
};

// Cubic UV boundaries in welded model corner order. The first edge runs
// through controls 0,1,2,3. V increases down the source image.
struct StampQuad {
  using UV = std::array<double, 2>;
  std::size_t patch;
  std::array<UV, 12> controls;
  UV sample(double u, double v) const;
};

struct DecalStamp {
  std::string decal, name;
  std::vector<StampQuad> quads;
  std::size_t skipped = 0;
};

// Optionally collect usable four-sided maps per stamp. No DECALIMAGE
// reference is opened. Coverage also includes triangles and five-pointers.
DecalCoverage inspectDecalCoverage(const Document &document,
                                   std::vector<DecalStamp> *stamps = nullptr);

}  // namespace otam
