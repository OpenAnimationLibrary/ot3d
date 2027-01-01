# Deep EXR Extract FX

Add Deep EXR Extract beside Deep EXR Composite in the FX list. Enter the absolute path of one deep scanline frame and the zero-based part number. The FX reads the original file directly. It needs floating R, G, B, A and Z point samples. Tiled and volume parts are unsupported.

Choose Frontmost, Rearmost, zero-based Sample Index (nearest first, file order on ties), inclusive Depth Range or Channel ID. For an OT3D export, enter ColumnIndex and the zero-based source column number. Integer matches retain all 32 bits. Invert selects the remaining points before compositing, even behind opaque art.

RGBA uses linear premultiplied over. Alpha shows coverage in grayscale. Mask shows where any sample matched. Depth and Channel show the nearest match. Normalize Depth maps Near to black and Far to white. Selected Count reports the number of matches. Empty selections stay transparent. Use float rendering for HDR, raw depth or counts. Scalar display is float and may round large IDs.

Try a second branch on the same file with Invert enabled to inspect the complementary samples. A flat composite cannot reconstruct interleaved depths.
