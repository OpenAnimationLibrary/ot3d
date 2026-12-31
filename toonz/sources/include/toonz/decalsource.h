#pragma once

#include "toonz/txshcell.h"
#include "tpalette.h"
#include <string>

#undef DVAPI
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

class TXsheet;

// A scene-thread read of a drawing in its own coordinates, before stage
// placement, visibility, column opacity and downstream FX. The image may be
// shared with ImageManager. Treat it as read-only and use the evaluated
// palette below for indexed/vector drawings, not the live editor palette.
struct DecalExposure {
  enum class State { MissingSource, Blank, Unsupported, MissingDrawing, Ready };
  State state = State::MissingSource;
  int column  = -1;
  TXshCell cell;
  TImageP image;
  TPaletteP palette;
};

struct DecalSource {
  std::string identity;
  int columnHint = -1;

  // Bind only during an explicit link operation. This may assign a UUID to
  // the column's stage object. An empty identity means no usable source.
  static DVAPI DecalSource bind(TXsheet &sheet, int column);
  DVAPI int columnIndex(const TXsheet &sheet) const;
  // Zero-based local Xsheet time. A hold can still animate the palette or
  // Vector Action, so a drawing ID alone is insufficient as a cache key.
  DVAPI DecalExposure read(const TXsheet &sheet, double frame) const;
};
