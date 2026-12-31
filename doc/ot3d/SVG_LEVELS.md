# Read-only SVG levels

Load an SVG or numbered SVG sequence using **Load Level**. Choose **Open as
SVG Level** to keep the original artwork. Choose **Convert to Toonz Vector
Level** when you want editable Toonz strokes. Cancel closes the choice before
project import. A retained level already in the Cast can be exposed again.

## Working with a retained level

- Time the drawings in the Xsheet and position the column with the Animate
  Tool. Drawing tools cannot edit the SVG. Level Settings identifies the
  level as read-only.
- Make changes in an external SVG editor, then select a cell or drawing and
  use **Reload**. This refreshes the level, including held drawings. If you
  imported a project copy, edit the copy referenced in Level Settings.
- Scene save keeps the SVG path, source DPI and exposures. **Save Level As**
  copies the original SVG bytes to another SVG path, including the numbered
  files of a sequence. It will refuse to replace the source. Copy any
  externally linked resources separately.
- Keep the source files available to every render machine. Use the conversion
  option if a scene needs to open in builds without retained SVG support.

## Resolution and limits

The work area and icons use a cached raster preview, normally twice the SVG
viewport size. The preview is capped at 16 megapixels and 16,384 pixels per
axis. Its DPI compensates for scaling so the field stays the same size.

Column FX in Preview and output rendering draw the SVG again with the requested
transform. The renderer splits large requests into tiles up to 2,048 pixels
per side. A future decal sampler can use `SvgLevel::renderTile` at the
projected size without enlarging the cached preview. The mapping takes the
centered preview field into a bottom-up output tile. No surface placement or
model editing is included.

The renderer uses Qt SVG with premultiplied 8-bit RGBA. SVG features outside
Qt's supported subset may differ from an external editor. Embedded bitmaps
retain their own resolution. Use separate numbered drawings for animation.

## Checks

Configure with `BUILD_SVG_LEVEL_TESTS=ON` and build `svgrender_test` and
`svg_level_test`. Run CTest with `-R "^(svgrender|svg_level)$"`. For a visual
check, expose the same SVG on a hold, enlarge it with the Animate Tool and
compare Preview and final output. Edit one source color externally and use
Reload. Check the hold again, then save and reopen the scene.

Adapted for OT3D from [Groundzero #249](https://github.com/OpenAnimationLibrary/groundzero/pull/249)
and [#250](https://github.com/OpenAnimationLibrary/groundzero/pull/250).
