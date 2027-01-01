# Explode Deep EXR to Levels

Select an exposed Deep EXR cell. Choose **Level → Explode Deep EXR to Levels**. The current drawing and selected part are read from disk, without Viewer transforms or FX. Choose a parent folder. Each run creates its own DeepEXR subfolder. Keep that folder with the scene.

- **Original column** groups by zero-based ColumnIndex. Optionally restore constant ColumnZ and SO on the new columns. These are evaluated values. They do not recover original keys or parents. Placement may affect perspective.
- **ID channel** groups by an exact nonnegative integer channel value, including UINT IDs.
- **Sample index** sorts nearest first with stable ties at each pixel. Index zero is the nearest. Different objects can occupy the same index.
- **Depth slices** start at the entered depth, including each lower boundary and excluding the upper one. Points outside the range are omitted. Empty slices are skipped.

Outputs are flat, premultiplied scene-linear float RGBA EXRs aligned to the display window, with transparent padding and overscan cropped. Multiple samples in one group composite front to back. Keep the original for ancillary channels and per-pixel depth. Flat levels cannot represent arbitrary interleaving.

By default the command appends columns at this row, back to front for slices and sample indices, or in increasing ID order. Hide the source to compare. Undo removes the import, leaving the files intact. Disable append to write files only. If import stops, undo partial imports and use Load Level on the completed files.

One frame per operation. Supports deep scanline point samples with RGBA and Z. Up to 64 nonempty groups and 512 MiB combined output buffers, in addition to source and scratch memory. For large files choose fewer slices.
