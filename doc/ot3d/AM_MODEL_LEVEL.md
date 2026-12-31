# Native A:M model level — experimental foundation

## User workflow

Text `.cho` scene layouts can be loaded with **File > Import > Import A:M
Choreography…**, creating a column for each model instance. See
[choreography import](AM_CHOREOGRAPHY.md) for scope and dense-model handling.

Load an Animation:Master `.mdl` through **File > Load Level** or drop it into
an Xsheet. It becomes an **A:M model level**, also listed in Scene Cast. It is
not a GLB conversion, Plastic mesh, drawing level, or user-created Model FX.
Scene Cast **Expose** creates another instance sharing the model level.
A model has one exposure identifier (`1`). Extend that cell to keep the
model visible while an attached action plays.

The Load Level dialog recognizes models as a single exposure and disables
image-subsequence, DPI and raster-caching controls for them. Previous image
sequence settings do not affect model loading. The File Browser's **Load**
context action and local-file drag-and-drop use the same native loader; no
separate Import A:M command or plugin is needed. Numeric filename suffixes and
Unicode paths are retained. Loading still follows the Auto Expose preference:
when it is off, use Scene Cast **Expose** to place the loaded model in the Xsheet.
Missing or unsupported models report an error rather than creating empty levels.
If a control point mixes a compact default tangent with a custom tangent,
OT3D reports the first affected control point and the number of affected
records. Choose **Save Repaired Copy…** to expand the defaults and load the
new `.mdl` while keeping the original file intact. A spline hook follows its
fractional position along its host spline. Several hooks can share a segment.
For example, hooks linked in order at 25%, 50% and 75% use those positions
on the original curve. Hook positions follow edits and
poses on the host, and the Control Point Editor moves the host points.

Select its column and choose the **Animate Tool**. Position uses existing X/Y/Z.
Rotation adds **Rx/Ry**, with existing Angle presented as **Rz**. Scale adds **Z**
to X/Y and uniform Scale. Center adds **Z** to the existing X/Y center. Numeric
fields and their draggable labels use the normal stage-channel undo machinery.
Global Key includes the new channels for model columns. Function Editor curves
are `AM Rotation X`, `AM Rotation Y`, `AM Scale Z`, and `AM Pivot Z`.

The extra controls are hidden for ordinary drawing levels, cameras and pegbars.
Their existing planar placement remains unchanged. New 3D axis/ring gizmos,
world-space editing and model picking are NOT implemented; select via Xsheet.
The existing planar handles continue to edit XY/Z and Rz. Do not interpret their
2D outlines as the full 3D bounding box.

### Import control point Actions from a project

Stop playback and select the starting cell in the top Xsheet. Choose
**File > Import > Animation:Master Project…** and select a text `.prj`
with embedded models and Actions. OT3D uses the Action window's model name
when it matches a model in the project, then tries `DefaultModel`. It checks
each keyed control point and its spline reference before attaching the Action.

Each model column can receive one compact muscle Action and one separate
bone Action. The muscle offsets apply before the bone pose. The column
starts at the selected row and extends through both clips. A one-second
Action starting on frame 10 reaches its last key on frame 34 at 24 fps.
When any model is animated, the importer hides the static model columns.

The project stays unchanged. Extracted files live in a new folder under
`+extras/AM-Projects`. Use **Action > Reload Action from File…** on the
model cell to reload its extracted muscle Action. The scene also keeps
its own editable copy. Additional muscle Actions, mixed channels in the
same Action, active stride, and incompatible keys are saved separately
and reported in the import summary.

### Paint directly in the Hybrid Viewer

1. Expose [SculptPad.mdl](samples/SculptPad.mdl) or another editable A:M
   model. Select its visible, unlocked cell in the top Xsheet. Stop playback
   and turn Preview off.
2. Select the usual **Brush** tool. In Tool Options choose **Paint Color...**
   for a local color, or select a palette style to sample its main color and
   alpha. Paint Color leaves linked group styles alone. Try a contrasting
   color if the active style already matches the model.
3. Enable **Pressure**. Try a **Size** range of 2 to 24 pixels and an
   **Opacity** range of 30 to 100 percent. Drag lightly and then firmly.
   The mouse and a pen with Pressure disabled use both maximum values.
   Equal minimum and maximum values hold that setting constant.
4. Start a stroke on the model. Drag across patch boundaries, or enable
   **Lock to Patch** to confine the stroke to its first patch. Switch to
   **Eraser** for pressure-sensitive erasure. **Fill** covers the clicked
   patch at the chosen opacity, including any hidden parts of that patch.
5. Press **Esc** before lifting the pen to cancel. Releasing commits one
   undo step. Save the scene to retain the paint across sessions.

The first mark creates a transparent 2048 × 2048 OT3D surface automatically.
Very dense layouts use 4096 × 4096. For a different size, create the
surface in **Patch Painter...** first. A missed click, canceled stroke or
eraser on an untouched model leaves the level unchanged. Undoing the first
mark also removes its automatically created surface.

Both camera and orbit views use the selected column's current pose. The
selected model displays solid while a paint tool is active. **View > 3D
Wireframe** still controls its appearance after you change tools. Use
Preview for final lighting and effects. Painting targets the selected
model's own visible patches. It bypasses downstream 3D effect placement
and pauses GPU Live Render. All instances of the same level share paint.

### Use Raster Brush presets on a model

With **Brush** active in the Hybrid Viewer, choose **Preset** in Tool
Options, click a preset in **Brush Presets**, or use a Raster Brush preset
shortcut. If you only see `<custom>`, save a Brush preset on a full-color
Raster level, then switch back to the model. Manage the library and its
pages on the Raster level.

The model brush takes the preset's **Size**, **Opacity**, **Hardness**,
**Pressure** and **Lock Alpha**. A softer tip fades toward the edge.
Raster presets use the Raster Brush's logarithmic size response to pen
pressure. The initial custom brush and Eraser keep their linear response.
**Lock Alpha** recolors existing paint while preserving its opacity. Turn
it off to paint on a blank surface.

Choosing a preset keeps **Paint Color**, linked group styles and **Lock to
Patch** unchanged. Select `<custom>` to return to your last manual
settings. Adjusting a preset creates a local custom brush and keeps the
preset's pressure response. Changes take effect on the next stroke.

Patch Painter uses the round brush settings even when a preset includes a
style snapshot. Tool Options marks these presets **(round tip)**. MyPaint
dynamics, texture tips, assistants, Vector and Toonz Raster presets are
outside this workflow. The dedicated Patch Painter window retains its own
controls.

### Paint in the dedicated Patch Painter window

Try [SculptPad.mdl](samples/SculptPad.mdl), a grid of 16 patches without a
baked surface.

1. Select an exposed A:M cell in the top Xsheet. Stop playback, turn Preview
   off and use an unlocked, visible column. Right-click the Viewer and choose
   **Patch Painter...**.
2. On first use, choose a texture size of 1024, 2048 (default) or 4096 pixels
   per side. **Create Paint Surface** automatically assigns a padded region to
   each patch and opens the painting window. Existing OT3D surfaces open
   directly, including blank ones created in earlier builds.
3. Choose **Color...** and drag the **Brush** across the model on the left.
   Start each stroke on the model. Try **Lock to starting patch** to keep
   color inside its first patch. The texture on the right updates as you draw.
   Use the view menu to reach the back, sides, top or bottom.
4. **Eraser** reveals the base color. **Patch Fill** and **Clear Patch**
   affect the whole clicked patch, including its hidden parts. Use **Undo**
   and **Redo** for individual strokes. **Cancel** discards the session.
   A newly created blank surface has its own entry in scene history.
5. Click **Apply Paint**. Leave **Turn off 3D Wireframe on Apply** checked
   to see the solid model, or toggle **View > 3D Wireframe** later. Scene
   Undo and Redo apply to the whole session. All exposures of the same level
   share the paint. Use Preview or render for lighting and material effects.
6. Save the scene. OT3D stores compressed paint pixels in the scene and
   keeps the original model and images untouched. If the source model
   changes, restore the original file to resume using its surface. Older
   builds may reject a scene with paint, so keep a copy for those builds.

**Mapping...** shows the layout and source decal coverage. Click a patch in
either view or enter its zero-based number. Green indicates a matching stamp
and gray indicates no confirmed match. OT3D compares control point identities
across decals, including partial projections, and reports ambiguous records.
It does not load or modify source decal images.

Painting uses the editable shape before rigging or stage placement. Color
follows the patch as it moves. The dedicated window has seven fixed views,
a 448 × 448 picking grid and an opaque round brush. It uses the current
level style's main color when possible and offers its own color picker.
For pressure-sensitive drawing use the Hybrid Viewer. Texture export
remains future work. GPU Live Render falls back to the normal Viewer for
painted models.

### Render As Lines

For whiskers, antennae or rope, use a named group of unpatched splines
(A:M Technical Reference, p. 71). In the FX Schematic connect **Ink Line**
to the native model, then enable Preview.

1. Set **Ink Scope** to **Render As Lines (A:M Groups)**.
2. Use **Group > Choose...** for a single group, or leave it empty for all
   named groups. A segment needs both endpoints in the group. Patch
   boundaries stay uninked. The last matching group in model order wins
   at overlaps.
3. Adjust **Width / Start Width**, fades or the width profile. Edit the
   group's level palette style to change RGB and opacity, including keyed
   colors. A group without diffuse color uses the FX color. Ink alpha
   multiplies group opacity, so a 50% ink over a 50% group gives 25% opacity.

The Spline Profile color ramp overrides RGB and retains group opacity.
For complete manual control choose **Unfilled Splines / Strokes Only**.
On vector levels both scopes target unfilled strokes with manual color.
The **Roughness** slider uses OT3D's own stroke variation. Native A:M line
switches, widths, randomness and glow are not imported. Source models are
unchanged.

### Control Point Editor

Select an exposed A:M cell in the top Xsheet, turn off Preview and choose
**Control Point Editor**. The Viewer shows the model's splines and control points.
Drag a point to move its attachment stack in the current view plane. **Shift-click**
toggles a point in the selection. Drag from empty space to box-select points, or
hold **Shift** to add the box to the selection. Drag any selected point to move the
whole selection by the same model-space offset. Orbit the Camera 3D view to edit
along a different plane.

With one point selected, drag the amber incoming or purple outgoing handle to
change that spline occurrence's bias. Hold **Shift** while dragging a handle to
change its length along its current direction. The same Shift gesture works on
vector strokes and motion paths.

At a junction, **Alt-click** the selected point or choose **Next Attached A:M
Spline** from the Viewer context menu to show the next occurrence's handles.
**Escape** cancels an active drag. A finished drag can be undone or redone.

Save the OT3D scene to retain point and bias edits along with exposures and
instance keys. All exposures of the same level share the edited geometry, and
each column keeps its own transforms. Edits live in the scene and the source
`.mdl` stays intact. If the source bytes change outside OT3D, OT3D displays
the updated source and suspends the edits until the original revision is restored.

Save As recodes the same physical source. Collect Assets copies the model
source without conversion; linked material/image assets
are not recursively collected yet. Reload through the normal level-loading path
can be used after external edits; no file watcher or live synchronization exists.
An unreadable/unsupported source is a diagnostic, not a successfully loaded empty
model. Failed explicit reload drops the previous snapshot rather than hiding the
failure with stale geometry. Keep original sources and work on scene copies.

### Animate control points with an Action

1. Right-click an exposed A:M cell in the top Xsheet or Timeline and choose
   **Action > Create Action…**. Pick a location for the reusable `.act` file.
   **Load Action…** attaches an existing compact muscle action. The clicked
   scene frame is time zero for the action. The same menu is available in the
   Viewer for the selected model.
2. Select **Control Point Editor** with Preview off. Move to a frame at or
   after the action's start and drag a selected control point. The drag adds
   or updates a position key for every selected point at the current frame.
   One undo reverses the whole drag. The editor highlights keyed points in
   pink. Right-click in the Viewer to set or remove position keys for the
   selected points on that frame.
3. Scrub or play the scene. Motion is linear between keys and holds at the
   end. The model retains its base pose before the action starts. The action
   follows scene time, so extend the model's exposure over the frames you
   want to see. In a 24 fps scene, an action starting at frame 1 reaches its
   one-second key at frame 25. Use **Action > Playback Settings...** to
   [crop, repeat or retime a column](AM_ACTION_PLAYBACK.md).
4. Save the scene to retain the attachment, start frame and working copy of
   the animation. Use **Action > Save Action…** to update the external file
   or save a reusable copy. The scene can reopen its working copy if the
   external file has moved. **Set Start to This Frame** repositions the
   action on the scene timeline. **Remove Action** detaches it from that instance.

An action belongs to the model exposure's column. A second column can use the
same model with its own action and placement. Action keys are model-space
position offsets from the level's edited base shape. A welded point has one
position track. A newly animated point keyed after the start gets a neutral
key at time zero. The Control Point Editor exposes base bias handles on instances without an
attached Action. The Sculpt Tool can key bias with a muscle Action attached. Moving individual exposure cells keeps the action's start on its
existing scene frame. Exported keys carry the motion offsets and use the
recipient model's base shape on load.

**Load Action** reads one text A:M `.act` with compact muscle
position channels. OT3D checks the control-point IDs and their spline
references against the destination model. Native action time uses 135,000
ticks per second and retains fractional frame timing across frame rates.
Mixed bone, bias, stride and other unsupported action data is rejected during
load. Reopening and exporting this subset have automated coverage. Visual
comparison in A:M remains part of interchange validation.

## Pose native A:M bones

1. Load a rigged `.mdl` as a native level and expose it over the frames you
   want to animate. Select a cell in the top Xsheet and turn off Preview.
   With the Animate Tool active, click **A:M Bones** in its Tool Options bar.
   You can also choose **Level → A:M Bones Tool** in the default room
   or right-click the Viewer and choose **A:M Bones Tool**.
2. Click a bone at its pivot or tip. Drag a colored ring in **Rotate** mode,
   or a labeled axis handle in **Move** mode. Red, green, and blue correspond
   to the selected bone's local X, Y, and Z axes. Hold **Shift** for
   15-degree rotation increments or press **Esc** to cancel a drag.
3. At the first frame, right-click in the Viewer and choose **Set Bone Key**
   to hold the starting pose. Move to a later frame and drag a handle to
   key a new pose. The tool interpolates translation and rotation between
   keys, and holds the first and last key outside that range. The Viewer
   menu also provides **Set Bone Key at Rest Pose** and **Remove Bone Key**.
4. Save the scene to store the keys. Expose the model in a separate column
   for an independent pose. The native model remains the source of the
   rest rig and assignments.

OT3D reads a primary bone from `NONSKINNEDCPS` and saved fractions from
`WEIGHTEDCPS` (one CP ID and fraction per line). The primary bone gets the
remaining share unless it has its own explicit weight. For example, a point
assigned to the jaw with a 0.2 head weight follows 80% of the jaw motion and
20% of the head motion. Each bone transforms the same position after the
Control Point Action. OT3D blends these positions once per welded point before
Plastic deformation. The Control Point Editor displays the pre-rig geometry.
Preview and final rendering evaluate the animated pose.

A spline hook and a CP attached to it can name different primary bones.
When the hook itself has an explicit assignment, OT3D keeps that assignment
and reports the number of conflicting attachments. Both points still follow
the same position on the posed host spline. Multiple owners for the same CP,
conflicting assignments on an ordinary weld, or conflicting attachments
without a direct hook assignment still cause OT3D to skip the rig.

See the A:M Technical Reference, pp. 193–197 for assigning weights and p. 207
for linear blending. The saved fractions and primary shares follow the rig
records in [HairlessWookie and Wookie](https://github.com/OpenAnimationLibrary/extrastuff/tree/cf1bf2b6e1dac250c6cd4f6f9392d34aaafb7b8b/Data/Models/Actors/Wookie)
from A:M 17. Visual comparison with an A:M 19.5 bend remains open.

An invalid weight or an incomplete blend without a remaining owner leaves the
base geometry available and reports a skipped rig. Null parents supply bone
frames. Weight editing, falloff calculation, A:M relationships, constraints
and IK remain outside this scope. Bone-specific cages still use primary
assignment.

### Import a bone Action into a column

1. Stop playback. Right-click a rigged model cell in the top Xsheet or
   Viewer and choose **Action > Import Bone Action...**. The clicked row
   is the first frame of the imported motion.
2. Choose a text `.act` with one skeletal Action. Check the matched bone
   count, frame range, target rig and frame rate. Bone names must be
   unique and match exactly. Check orientations when reusing an Action
   on a different rig. Translation distances keep their original scale.
3. Choose how to combine the imported channels with the column's existing
   motion and click **Import Keys**. Extend the exposure as needed.

| Method | Result on matched channels |
| --- | --- |
| Replace | Use the imported movement. This is the default. |
| Add | Apply an extra displacement or local rotation to the current pose. Use this to add a wave to a walk. |
| Cross Blend | Move from the existing pose toward the imported pose. At 50% the result is halfway between them. |

Add and Cross Blend accept ratios from 0% to 500%. Zero leaves the column
unchanged. Values above 100% exaggerate the displacement or turn. Rotation
mixing uses the shortest local turn for each sample.

The command bakes one key per scene row through the last source key.
It preserves other bones, unkeyed translation axes, muscle animation
and flock settings. Earlier motion stays intact. Later motion resumes
on the next row if the bone had future keys. Otherwise its final pose
holds. Undo restores the previous keys. Save the scene to keep the bake.
The external file stays unchanged. Later edits to it require a new import.

The command uses the same bone channel reader as project import.
It handles named bone transforms and rejects mixed muscle, constraint
and pose Actions. Interpolation follows the project preview. Continuous
Action layers, stride motion and transitions remain future work.
See the A:M Technical Reference, pp. 123–126 and 138–139.

## Bone Flocking Constraint

Use this OT3D constraint to let bones react to one another. Choose a mode
for the group. Both modes preserve bone length and leave the model and
original keys editable.

- **Rotate** (default) swings the tips around their attached pivots.
  Use it for joints and feathers. **Max rotation** limits each local
  correction in degrees.
- **Translate** moves each bone as a whole, keeping its animated orientation.
  Use it for independently moving parts, such as floating debris. A pivot
  can move away from its joint. **Max translation** limits the distance
  from the authored pivot in model units, before applying enforcement.
  For example, a limit of 2 at 50% enforcement allows up to 1 unit of travel.

### Try it on a feather fan

1. Load [FeatherFan.mdl](samples/FeatherFan.mdl) and expose it through
   frame 13. In the top Xsheet, turn off Preview and select **A:M Bones Tool**.
2. On frame 1, right-click in the Viewer and choose **Bone Flocking
   Constraint...**. Check **Feather 1** through **Feather 5**. Leave
   **Wing** unchecked so the handle stays still.
3. Set **Tip spacing** to 6 model units. Set **Alignment** and **Cohesion**
   to 0% to isolate separation. Check **Key enforcement** and set
   **Enforcement** to 0%. Click **OK**.
4. On frame 13, open the dialog again, check **Key enforcement** and set
   **Enforcement** to 100%. Scrub the shot. The outer feathers spread apart.
   To see the neighbors react, key the aqua center feather at rest on frame
   1 and rotate it toward a neighbor on frame 13.

To compare modes, switch the same group to **Translate**, set **Pivot
spacing** to 1 and **Max translation** to 0.5. Keep the enforcement keys.
Scrub frames 1 to 13. The feather bases now spread along with their tips.
Switch back to **Rotate** to anchor the bases again. The group shares its
spacing and steering settings across modes and remembers both limits.

**Separation** pushes tips or pivots apart within the spacing distance.
**Cohesion** draws them together. **Alignment** follows the group's mean
bone direction in Rotate mode and recent pivot movement in Translate mode.
**Pose attraction** pulls members toward their animated positions.
**Damping** reduces carryover from previous motion. Spacing is a steering
preference, so overlapping geometry is still possible.

In Translate mode, unselected descendants follow their parent. A selected
descendant gets its own displacement from its authored pose, even when its
parent is also selected. This prevents cumulative travel down a chain.

One group per column can contain 2 to 128 native rigid bones. Enforcement
keys interpolate linearly and hold outside their range. Uncheck the key on
a keyed frame to remove it. Disable the constraint to compare against the
authored animation or use **Remove Constraint** to delete only the flock.
Both edits support undo. Missing members suspend the group until the
selection is repaired. Zero-length bones are valid in Translate mode only.

The solver samples the current pose and seven preceding poses in model
space, including fractional frames. It rebuilds this small history for each
request so scrubbing and out-of-order rendering agree. A static pose stays
still. The scene stores the group and enforcement keys with the column.
Columns without a flock keep the original bone-key format. Existing rotation
flocks still open in Rotate mode. Translate mode or a custom translation
limit uses a newer scene format that earlier builds cannot read.

## Sculpt a posed model

Use **A:M Sculpt Tool** to make a shot-specific correction on a low-density
model. Try [SculptPad.mdl](samples/SculptPad.mdl), a small OT3D test fixture
with 25 welded positions, 16 patches and one rigid bone on the upper two rows.

1. Extend the model through frame 25. With Preview off, use **A:M Bones Tool**
   to key the rest pose at frame 1 and a small Z rotation at frame 13.
2. Return to frame 1. Choose **Level → A:M Sculpt Tool** in the default room
   or **A:M Sculpt Tool** from the Viewer context menu, then
   right-click again and choose **Set Neutral Sculpt Key**.
3. At frame 13, place the brush over a point on the rotated upper edge. Drag
   with **Grab**. The amber points move with a soft falloff. Try **Bias** on
   the same point while watching the cyan spline spans. Press **Esc** during
   a drag to cancel. A finished stroke makes one undo step.
4. At frame 25, set another neutral sculpt key. Scrub back and forth. The
   correction grows and fades while the bone continues to hold its rotation.
   Switch to Animate, compare Preview and a render, then save and reopen the
   scene. A second column exposing the same model should stay unchanged.

| Brush | Gesture | Surface behavior |
| --- | --- | --- |
| Grab | Drag in the current view plane. Orbit to change planes. | Moves shared positions once. Adjusts the moved ends of smooth spline spans to temper handle stretching. |
| Smooth | Drag farther to relax more, or hold Shift at the start of a drag. | Moves points toward connected neighbors. Protects free ends and junctions with a peaked occurrence. |
| Bias | Drag up to lengthen or down to shorten. | Scales incoming and outgoing magnitudes on each affected spline. Preserves alpha, gamma, handle signs and zero lengths. |
| Restore | Drag farther to remove more of the correction. | Fades the local position and bias deltas toward the current rigged pose. |

**Radius** uses screen pixels. **Strength** sets the peak effect. Put at least
one control point inside the circle. A stroke keeps the points and weights from
its start. Falloff accounts for depth relative to the nearest projected control
point. **Through** ignores depth. Overlapping surfaces can both be affected,
so check the highlighted points or orbit first. Hooks follow their host curves.
No brush adds points, splits patches or edits the source file.

Each column has one **Sculpt Action** for a single model. A stroke automatically
keys the resulting correction on the current scene frame. Pink points indicate
a keyed frame. The Viewer menu can key the current interpolated shape, key a
neutral correction, jump between keys, remove a key, or detach the whole action.
Keys interpolate linearly and hold outside the keyed interval. A single key
therefore makes a constant correction. The scene stores the keys. **Save Action**
still exports only the compact muscle-position subset of A:M `.act`. If the
model file changes, restore its original bytes to resume sculpting or use the
undoable **Detach Sculpt Action (Source Changed)** command.

The level's base edits and muscle Action feed the existing cage and rig stages.
Native bones and Plastic run before the sculpt correction. Position offsets use
posed model axes, so rotating a bone later moves the base point but does not
rotate the correction vector. Bias follows each spline occurrence. OT3D then
refreshes hooks and evaluates patches. While sculpting, the Viewer pauses Live
Render and shows the posed column without downstream FX. The Control Point
Editor and A:M Selection Tool still edit the pre-rig shape. Use Preview or
render to check the full FX chain, including Distortion Cage.

## Ownership and implementation

`TXshAMLevel` / `AM_XSHLEVEL` is a distinct `TXshLevel` subclass. The Scene Cast
resource retains its original document bytes, parsed source ranges, CP occurrences,
attachment graph, splines, patch topology and basic group colors. Unsupported
sections remain in the source document for later typed readers. There is no
promise of native A:M round-trip writing.

A model uses an ordinary level column with a compatibility guard: model cells
cannot be mixed with 2D cells in one column. Loading into an incompatible column
inserts a new column. Two columns share the native level while their
`TStageObject`s own independent transforms. The new channel identifiers are
appended, not inserted among old identifiers. Old scenes default to Rx/Ry/PivotZ
zero and ScaleZ one; no new saved tags are emitted for default ordinary levels.
The level capability is restored from exposed cells when a scene is loaded.

The standalone `otam` library owns parsing, approximate preview tessellation,
4x4 math, near clipping and an opaque raster reference. It has no dependency on
Hash SDK import libraries, A:M, MFC, Qt, Python, a plugin, or a GPU context.
The SDK informs semantics but is not linked or bundled.

Viewer and final FX-tree construction request owned snapshots from
`prepareAMLevelGeometry`. The internal hidden `amModelSnapshot` raster adapter
is an output adapter, not the identity or storage of the model level. Parse and
preview tessellation happen at load/reload; instance/camera evaluation operates
on those retained snapshots. Geometry is not serialized to an intermediate GLB.

## Spatial and time contract

Current calibration is explicit and **experimental**: source units are interpreted
as centimeters, Y up, +Z toward the existing OT camera. Model coordinates convert
by `Stage::inch / 2.54`. Existing stage XYZ channel units are preserved.
Column-local evaluation is translation, Rz*Ry*Rx, existing XY shear, uniform and
per-axis scale, then negative pivot (column-vector convention); ancestor matrices
compose before it. Euler channels retain the existing scalar interpolation and
multi-turn keys. Quaternion interpolation is not claimed.

Only model column placement consumes Rx/Ry/ScaleZ/PivotZ. Existing 2D ancestors
contribute their existing local affine and depth; 3D-enabled model ancestors can
contribute full spatial placement to other model instances. Ordinary 2D children
still use their legacy planar path. Legacy 2D IK on a model column is rejected.
Spatial Sub-Xsheet flattening/edit-in-place and every camera/no-scale variant
remain validation gates; the initial interactive model pass visits top-level
columns only. The attached muscle action subset is evaluated independently of
embedded A:M rigs, actions, relationships, cameras and choreographies. The
native model reader retains those embedded records as source data.

Final projection clips triangle portions at the camera near plane. Viewport and
final-render paths share the snapshot evaluator, but existing hybrid Viewer
limitations remain: no shared opaque depth with 2D drawings, no full FX DAG
propagation, and no cross-column final-render 3D occlusion. Separate model columns
are composited through the existing column/FX system. Transparent materials,
textures, lighting, decals, motion-blur/temporal FX parity and picking are deferred.

## Developer's notebook — evidence and fidelity

**Confirmed by examined 19.5 fixtures:** position-bearing CP and attachment records
have distinct source IDs; equal XYZ does not imply attachment. Incoming/outgoing
bias fields must remain separate. Both short four-corner patch records and richer
four-corner records with trailing metadata exist. The reader also accepts
short and normal-index five-corner records and retains their source text. Model
files use a mixed text/tag container; FileInfoPos and unsupported sections are
retained verbatim in memory.

**SDK reference:** `OpenAnimationLibrary/amsdk`, current 19.5 `HCP`, `HPatch`,
`HModel`, `HAction` and time headers. Historical documentation in `docs` identifies
itself as v12 (2005), and its tangent explanation explicitly predates later changes.
`GetPointOnPatch` and `BuildExportModel` are host APIs, not a portable evaluator
implementation supplied by the SDK. No SDK source is copied into this change.

**Inferred/experimental:** loop flags observed in fixtures, axis/unit calibration,
neighbor-based tangents, magnitude application and Coons surface interpolation.
The preview is NOT the proprietary Hash patch evaluator. Special CP flags are retained with limited evaluation. Warnings identify this.
Four-corner patches use a Coons approximation and curved three-corner patches
use a cubic triangular surface. Five-corner patches use five cubic sectors
with shared interior edges and shading normals. Shared boundaries use the
same cubic splines drawn by the editor. Gamma rotates in the local spline
plane, alpha tilts out of it and magnitude scales the tangent. The plane and
tangent are approximations informed by the SDK's
[HCP documentation](https://github.com/OpenAnimationLibrary/amsdk/blob/ee3dd9fb82bf80de8cdd75e00273e2eeab925e33/docs/classHCP__02.md).
Coincident but unattached points remain separate.

### Models without a patch table

When a model omits `<PATCHES>`, OT3D looks for closed boundaries of three or
four distinct welded control points. It skips a boundary if one spline contains
all its corners, including attached occurrences. Five-point patches need an
explicit record. These rules follow the A:M Technical Reference, page 202.
An existing table takes precedence, even when it is empty.

OT3D skips quads with a diagonal to avoid covering two triangles twice. It
chooses consistent winding across shared edges where possible. The importer
reports inferred patches, skipped diagonals, ambiguous seams and unsupported
partial hook spans. If discovery exceeds the search or preview triangle budget,
OT3D keeps the splines and discards the entire inferred surface for that model.
The original document bytes stay intact.

Exact modern tangent rules, interior subdivision, peaked or special CP flags,
Hash hook and five-point evaluation, and exact patch orientation remain open.
Complex surfaces can differ from Animation:Master.

## Validation and acceptance

`ammodel_test` uses generated synthetic fixtures for document retention, CP identity,
forward references, cycle/duplicate/missing-reference rejection, rich patch layout,
limits, transforms, clipping and rasterization. No user's original model or SDK is
redistributed. `amlevel_test` exercises production native classes: load/exposure,
shared model with independent stage keys, global keys, key removal/restoration,
scene persistence, 2D isolation, final raster output, Save As and missing files.
It also checks action binding, fractional poses, per-instance isolation and
reopening the embedded action with its external file unavailable. The portable
action test covers file parsing, offsets, timing and export round-trips. Passing these tests does not validate exact
A:M evaluation or native visual interaction.

Manual release gate: use an asymmetric A:M-authored fixture; load/expose, hold its
cell, select Animate, key XYZ/Rx/Ry/Rz/scale/pivot, scrub and reopen. Repeat with a
second instance and a parent pegbar. Compare camera Viewer/Preview/final output,
undo/redo and Function Editor, then switch to vector/raster/Toonz Raster levels
and verify unchanged controls/rendering. Record A:M version, GPU, driver and
scaling (100%/150%). Compare five-point patches with adjacent quads and check
that spline hooks follow their host curves in the Viewer and final output.
Unsupported hook records and rigs must show explicit limits.

This is an experimental native model level with an approximate surface preview.
Older OpenToonz builds do not understand
`amModelLevel` or the new transform tags; backward round-trip is unsupported.

## Native model FX and accessible XYZ rotation

For an A:M model column, the Animate Tool offers a **3D Rotation** button next
to the object selector. Its popup exposes X, Y and Z in degrees using the
existing keyed/undoable channel fields. The ordinary canvas rotation gesture
still edits Z; this does not add a three-axis canvas manipulator. Ordinary 2D
columns do not show the model-only control.

Connect the native model column directly to **3D Transform** or **Three Point
Lighting**, or use **Model -> 3D Transform -> Three Point Lighting**. Chain
lighting nodes to combine rigs and view the result in Preview or a render.
Under **Placement**, choose **Positional** and key the XYZ fields to move the
whole rig in stage coordinates. Radius sets how far the key, fill and rim sit
from the rig center along their respective azimuth and elevation. Positional
lights fall off with distance. Directional remains the default for saved scenes.
Unsupported ordinary drawing connections are rejected before modifying the
connection or undo history.
The optional connection policy does not change the existing TFxPort vtable.

The render tree retains an immutable world-space preview mesh until downstream
3D transforms and lighting have been applied, then projects through the native
camera mapping. Column tint and opacity remain available without hiding the 3D
source behind a raster-only wrapper. FX translation values operate in stage
coordinates; column transforms retain their existing units. Rendering uses the
same bounded tile rasterizer as the other 3D sources. No source .mdl data is
rewritten. Lighting here is simple two-sided diffuse shading of the experimental
preview patches, not A:M materials, normals, decals or faithful surface shading.

The native `amfx` regression covers both direct connections, a transform/light
chain, out-of-plane X/Y rotation, unsupported connection preservation, pixels,
lighting, clone/opacity behavior, render-tree construction, cancellation and
empty exposures. Interactive acceptance is still required in a platform build.

## Smooth patch seams in Preview and renders

Connect the model column to **3D Surface Smoothing** in the **3D** FX
category. The node also works with native GLB levels. Add **Three Point
Lighting** after it for scene lights, or use its built-in headlight to
inspect the result directly in Preview.

**Strength** blends the corner normals. **Crease Angle** controls which
edges can share normals. Lower it to keep mechanical edges sharp. A:M patch
smoothing follows welded control-point boundaries. Material colors, splines,
silhouettes, and geometry stay in their authored positions. The node acts on
shading, so geometry gaps and unmatched patch tessellation still need a
model or tessellation edit. Flat Render bypasses the effect.
