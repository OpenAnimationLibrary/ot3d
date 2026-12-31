# Replacement hybrid Viewer — initial draft

## Save a still from 3D View

1. In the main Xsheet, stop playback and turn Preview off. Switch the Viewer
   to **3D View**. Orbit, roll, pan and zoom to frame the shot.
2. Right-click that Viewer and choose **Save 3D View as PNG...**.
3. Choose **Viewer size**, **Full HD**, **4K UHD** or **Custom**. A wider
   output shows more at the sides. A taller output shows more above and
   below. The whole Viewer frame stays centered at the same proportions.
4. Choose a transparent, white or black background. Keep **Include 2D
   drawings behind models** checked to include the artwork. Select **Show
   model wireframes** for a wireframe study. The default is solid.
5. Click **Save As...** and choose a PNG file. OT3D asks before replacing an
   existing image.

This command draws a fresh image at the chosen resolution using the current
frame's posed geometry, Camstand visibility and Viewer colors. It keeps the
scene camera, keyframes, Viewer settings and Xsheet unchanged. The resulting
8-bit PNG excludes the camera outline, 3D guides, onion skins, control points
and other tool overlays. PNG export works without FFmpeg.

The models share a depth buffer. As in the orbiting Viewer, drawings form a
separate layer behind the models. This still uses the Viewer's geometry,
including patch paint and an inspected 3D group where supported. It leaves
out the final FX composite, display calibration and downstream lighting.
It operates on the main sheet and does not traverse nested model columns.
For full compositing, use the scene render workflow.

The image limit is 8,192 pixels per side and 33,554,432 pixels total. GPU
limits may be lower. If the Viewer would substitute bounds above one million
triangles, hide some columns before exporting. Blank images and failed
captures leave existing files untouched.

### Check a saved view

Use two overlapping models, a painted or translucent surface and an
asymmetric 2D drawing. Pose a bone, roll and pan the view, then export a
transparent image at twice the Viewer dimensions. Compare the framing,
orientation, paint and depth at the overlap. Repeat on white, with drawings
disabled and with one model hidden. Check that the camera keys and Viewer
settings are unchanged and that canceling replacement preserves the first PNG.

## Drawing with a model proxy

1. In the Xsheet or Timeline, right-click the name of an A:M or GLB model
   column and check **Use Model Proxy**. Leave its Camstand visibility on.
2. Return to the normal scene camera view with Preview and Live Render off.
   Select a drawing column. The **[Proxy]** prefix identifies the model
   column even when the playhead is over a gap.
3. Draw or scrub. The Viewer captures a transparent, solid-color image of
   each exposed frame on first use. The image follows the model's stacking
   order, opacity and color filter. An empty cell stays empty.
4. Uncheck **Use Model Proxy** to switch back to the live model. Check it
   again to reuse recent frames. **Refresh Model Proxy** discards the
   current generation for that column and captures frames again on demand.

Changes to the camera, model, placement, rig, paint or palette update
the affected image on its next display. Drawing on another column, panning
and zooming reuse the same image. First visits can take longer than redraws.

The image covers the camera frame at up to 1024 pixels on its long side.
It uses the model's Viewer colors and patch paint, before downstream FX or
lighting. Each Viewer keeps up to 128 MiB of recent frames in memory.
The toggle lasts for the session. It creates no level, project file or
extra column. Parenting, exposures and visibility switches stay intact.

Use the live model to inspect geometry outside the camera or intersections
between models. A proxy participates as a flat layer. Orbit, model editing
tools on the selected model, 3D FX inspection and nested scenes can bypass
the proxy. Live Render keeps its geometry. Preview and final output have
independent [Use Model Proxies settings](RENDER_MODES.md#use-model-proxies)
and respect the render visibility switch.

## Bake Model Proxy to Level

In the Xsheet or Timeline, right-click the name of an A:M or GLB model
column and choose how many columns to bake.

- **Bake Model Proxy to Level...** bakes the column you clicked.
- **Bake Selected Model Proxies to Levels...** bakes the model columns in
  the selection. Select column headers first, then right-click one of the
  selected models. Drawing columns in the selection are skipped.
- **Bake All Model Proxies to Levels...** bakes every model column in the
  current sheet, including hidden ones. It leaves child sheets alone.

The Viewer proxy toggle can be off and the playhead can be over a gap.
Each model column gets its own raster level, even if several columns use
the same model file.

1. Check the drawing count and choose one resolution for the whole batch.
   Choose full, half or quarter camera dimensions, or enter a custom width
   and height in pixels. The limit is 8192 pixels per side and 33,554,432
   pixels total. Preview Shrink and the Viewer cache do not affect this size.
2. Leave the visibility option checked to show the new drawings and hide
   the source models in Camstand and Preview. Uncheck it to create hidden
   raster columns and keep each model's original visibility.
3. Click **Bake**. Each raster column appears beside its model. Exposed rows
   get transparent PNGs numbered by scene frame. Gaps stay empty. Each
   sequence goes into a new folder in the project's raster level location.

The drawings follow the main camera and retain the source column's opacity,
color filter and stacking depth. They include animation and patch paint before
downstream effects. Each image is flat. For example, a ship can show through
a transparent opening in a hangar proxy, but the ship and the hangar no longer
share 3D depth. Bake again after edits to create updated levels.

**Cancel** finishes the current frame and discards every pending sequence in
the batch. A single **Undo** removes the batch from the scene and restores
the original visibility. Completed PNGs stay on disk for redo or reuse.

## Implemented slice

`HybridSceneViewer` derives from the existing `SceneViewer` and replaces it
in `BaseViewerPanel`, so both ordinary and Combo Viewer panels gain the same
implementation. The persistent `SceneViewer` panel ID is unchanged. Locator
and other specialized uses can retain the base class. Tablet input, drawing,
onion skin, navigation, playback, full-screen, room persistence and Preview
remain inherited; this is not a second incompatible drawing-tool stack.

An exposed, camera-stand-visible GLB Model FX column supplies an immutable,
bounded, unprojected triangle snapshot through `T3DViewerSource`. The Viewer
draws triangles with OpenGL without requesting a Preview or FX raster render.
The snapshot expands triangle lists, strips and fans while preserving winding,
XYZ, node transforms and supported node animation,
the Model FX instance transform, material color overrides and wireframe mode.
Frame changes and changed file revisions invalidate the snapshot.

The initial coordinate bridge uses the existing GLB FX's 1000-unit reference
height divided by its Orthographic Height. Node and instance transforms apply
before this bridge; column placement then applies in OT stage coordinates.
Camera-stand/camera views use the existing column-perspective transform;
the navigable 3D view uses the inherited orbit/pan/zoom matrix and column Z.
The GLB FX's own perspective camera is not a second scene camera in this path.

GL attributes, matrix mode/stack and the active shader program are restored.
No persistent GPU objects are introduced, so floating/docking a Viewer does
not leave resources tied to a destroyed context. Initial loading and geometry
preparation are synchronous; background preparation is still required.

## Explicit completion gates

This draft is not ready to replace a production Viewer yet:

- Windows/macOS/Linux visual and GPU checks. Native application compilation
  passed on all three platforms at the original PR head; corrections must
  pass updated platform CI too.
- Fixture-tested shared scene camera/units/clipping and 2D/3D depth. The first
  pass has **mesh-to-mesh depth only**, draws models after 2D, and clears depth
  for that pass. It does not claim correct interleaving with drawings.
- Sub-Xsheet ancestor transforms/edit-in-place, column masks/filter colors,
  and final FX DAG lighting/transform propagation. Direct GLB columns only.
- Skinning, morphs, transparent/alpha-cutout materials, textures and lighting.
  Unsupported geometry is skipped with diagnostics instead of a false pose.
- 3D picking, selection handles, renderer parity, async loading/cancellation,
  and large-scene GPU batching. Current immediate-mode drawing is a first slice.
- Reconcile the normal camera view with per-FX perspective, near/far and
  inherited Viewer depth clipping; current output is a staging approximation.
- EXR Inspector, color-management and deep-image viewing integration.

Preview retains the final-render path and suppresses the extra model pass.
Level editing, picking and camera-test rendering retain base Viewer behavior.

## Acceptance and validation

The standalone `glbviewer` regression compares transformed XY and retained Z
against the existing CPU renderer, checks node animation, indexed geometry,
list/strip/fan topology and winding, capacity rejection, malformed vertices,
opaque-alpha handling and unsupported-feature diagnostics.
It runs in the existing three-platform GLB workflow, including its Linux
sanitizer build. It does not validate a GL context or the native application.

Native acceptance: insert a GLB Model FX, choose a redistributable opaque
triangle/cube, expose its column, turn Preview off, and verify it appears.
Change instance transforms, scrub, hide/unexpose the column, reload the file,
orbit in 3D view, float/redock the Viewer, switch rooms, draw in a 2D level,
and toggle Preview to verify no duplicated model. Repeat at 100%/150% scaling.
Record platform, GPU and driver. Keep this PR draft until those checks pass.
