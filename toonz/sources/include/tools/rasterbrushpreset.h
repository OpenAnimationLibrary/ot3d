#pragma once

#include "tcommon.h"
#include <map>

// The classic, round-tip part of a full-color Raster Brush preset. Consumers
// can reuse it without activating the 2D tool or restoring a palette style.
struct RasterBrushPreset {
  std::pair<int, int> size;
  std::pair<double, double> opacity;
  double hardness;
  bool pressure;
  bool lockAlpha;
  bool hasStyle;
};

using RasterBrushPresets = std::map<std::wstring, RasterBrushPreset>;

#ifdef TNZTOOLS_EXPORTS
DV_EXPORT_API
#else
DV_IMPORT_API
#endif
RasterBrushPresets getRasterBrushPresets();
