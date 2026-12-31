# Decal Manager

Open **Windows → Decal Manager** beside **3D Library**. This dockable panel
keeps a stack of linked drawings on each A:M or GLB model column and shows
a flat artwork preview. Surface projection is a separate step. The panel
leaves the model file, Patch Painter surface and source drawings unchanged.

## Try it with a numbered emblem

1. Expose a model in one column and a logo in another. To preserve SVG detail,
   choose **Open as SVG Level** on import. You can hide the artwork column
   from the Viewer and the scene render.
2. Choose the model and source in the panel, then click **Add**. A second
   model column using the same asset has its own stack.
3. Add a number or a hand-drawn scuff from another column. The first row of
   the list appears on top. Use **Move Up**, **Move Down**, the visibility
   checkboxes and **Opacity** to compare versions over the checkerboard.
4. Scrub the Xsheet. In **Follow Xsheet**, the offset is added to the
   playhead. On frame 12 an offset of +2 shows source frame 14. Empty cells
   contribute nothing. A held cell can still change with a palette key or
   Vector Action.
5. Choose **Fixed Frame** to keep sampling a particular Xsheet row. Changing
   the drawing exposed in that row updates the layer. Returning to **Follow
   Xsheet** restores that layer's offset.
6. Move or rename a source column to verify the link follows it. If the source
   is deleted, choose another source and click **Relink** to keep the layer's
   timing and opacity. **Remove** deletes only the link. All edits support
   Undo and Redo. Locked model columns and playback prevent editing.

Save and reopen the scene to restore the links. Keep the referenced levels
available. New scene data is written only on columns with layers. Use a build
with Decal Manager support to reopen scenes containing these layers.

## Stamp artwork onto an A:M model

An A:M 19.5 model with a saved decal stamp can reuse its UV mapping with a
different drawing. Link the drawing in Decal Manager and check the preview
at the frame you want to use.

1. Select the model cell in the top Xsheet. Stop playback, turn Preview off
   and right-click the Viewer to open **Patch Painter...**. Create a paint
   surface if prompted.
2. Choose the decal and stamp by name, then click **Stamp Artwork**.
   The painter applies the current stack as color over existing paint,
   including mapped areas hidden from this view. The picker shows how many
   quads are available and how many records were skipped.
3. Inspect the result from different sides. You can undo a stamp, combine
   stamps or cancel the session. **Apply Paint** saves the result to the
   level's scene-local paint surface. Every exposure of that level shares
   this paint. Later edits to linked drawings require another stamp.

The bake samples the original cubic boundaries of unambiguous four-sided
patches. Triangles, five-point patches, duplicate mappings within one stamp
and unmatched records are skipped. Artwork uses the complete source field
up to 2048 pixels per side. Pixels outside that field leave paint unchanged.
Set opacity and timing in Decal Manager. OT3D does not open native decal image
paths or import A:M map types, repeat settings or animated image properties.

## Preview limits

- All sources are in the same Xsheet as the model. Source placement, column
  opacity, visibility and downstream FX do not change the linked drawings.
- Raster and Toonz Raster use the native canvas. Toonz Vector strokes follow
  Vector Actions. The panel approximates pressure per curve and procedural
  styles with their average colors. Vector-only stacks use the camera field.
- [Read-only SVG](SVG_LEVELS.md) is rendered directly from the original at
  the preview size. Use **Reload** after external edits.
- Flat EXR retains floating-point values in the source. The panel clamps its
  display to standard range. Deep EXR requires an explicit flattening choice
  and is excluded.
- Each model column accepts up to 128 layers. The visible panel limits its
  preview to 768 pixels per side. Its checkerboard shows transparency.

For automated checks build the existing `decalsource_test` target with
`BUILD_AM_LEVEL_TESTS=ON` and run CTest with `-R "^decalsource$"`.
