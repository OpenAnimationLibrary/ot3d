#pragma once

#include "toonz/txshcell.h"
#include "tpalette.h"
#include <string>
#include <vector>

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

  // Listing candidates must not create stage identities or decode images.
  static DVAPI bool canBind(const TXsheet &sheet, int column);
  // Bind only during an explicit link operation. This may assign a UUID to
  // the column's stage object. An empty identity means no usable source.
  static DVAPI DecalSource bind(TXsheet &sheet, int column);
  DVAPI int columnIndex(const TXsheet &sheet) const;

  // Resolve the cell without decoding a raster. Ready means the drawing ID
  // exists. Image and palette remain empty, e.g. for direct SVG rendering.
  DVAPI DecalExposure resolve(const TXsheet &sheet, double frame) const;
  // Zero-based local Xsheet time. A hold can still animate the palette or
  // Vector Action, so a drawing ID alone is insufficient as a cache key.
  DVAPI DecalExposure read(const TXsheet &sheet, double frame) const;
};

// Layer timing is in local Xsheet rows. A fixed row pins an exposure, so
// subsequent edits to the source cell are still visible.
struct DecalLayer {
  static constexpr int MaxLayers = 128;
  static constexpr int MaxRow    = 999999;

  DecalSource source;
  bool enabled = true;
  int opacity  = 100;  // Percent
  int offset   = 0;    // Added to the playhead while following the Xsheet
  int fixedRow = -1;   // Zero-based. A negative value follows the Xsheet.

  DVAPI bool operator==(const DecalLayer &other) const;
  DVAPI double sourceFrame(double localFrame) const;
  // Read the artwork even for a muted layer, e.g. to inspect its source.
  DVAPI DecalExposure read(const TXsheet &sheet, double localFrame) const;
};

// The first entry is the topmost layer.
using DecalLayers = std::vector<DecalLayer>;
