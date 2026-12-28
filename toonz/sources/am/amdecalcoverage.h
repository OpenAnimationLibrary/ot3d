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

DecalCoverage inspectDecalCoverage(const Document &document);

}  // namespace otam
