# Reading decal artwork from the Xsheet

`DecalSource` supplies drawing data for a future decal placement tool. This
change adds the source reader only. It introduces no model edits, new scene
tags, placement UI or rendering effects.

Bind once when the user chooses a source. Read in the same Xsheet at the
receiver's local, zero-based time.

```cpp
const auto source = DecalSource::bind(sheet, column);
const auto exposure = source.read(sheet, frame);
```

Binding reuses the stage object's persistent identity. Keep that identity
with the future receiver. The column number is a lookup hint. Renaming or
moving the column keeps the link. Replacing a cell changes the art. Deleting
the column leaves a missing link even if another column takes its place.

| State | Handling |
| --- | --- |
| Ready | Use the returned level, complete drawing ID, image and evaluated palette. |
| Blank | Leave the underlying surface visible. Never search backward for a hold. |
| MissingSource | Offer to relink the column. |
| MissingDrawing | Report an exposed drawing whose data is unavailable. |
| Unsupported | Skip this exposure. A deep EXR needs an explicit flattening choice. |

Read on the scene thread before stage placement, visibility, column opacity
and FX. A hidden source can supply a decal without appearing twice. The
image can share data with the editor. Use the returned palette for Toonz
Raster and vector art. The reader poses Vector Actions at local time and
samples animated palettes at the exposure row, even on a held drawing.
Flat EXR uses the level's existing part, layer and color settings and asks
the loader for floating-point pixels. Retained SVG and its scale-dependent
rasterization are separate work.

The reader keeps the native canvas and drawing coordinates. A later texture
builder should use a stable field across the sequence, take ownership of
render inputs before queuing work, and avoid caching by drawing ID alone.

The `decalsource` regression (`BUILD_AM_LEVEL_TESTS=ON`) exercises column
reordering, deletion, a held palette change, a Vector Action, an unclipped
float highlight and Xsheet identity restoration.
