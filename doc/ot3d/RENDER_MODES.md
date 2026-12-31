# Render modes

Output Settings and Preview Settings each have a **Render Mode** section.
All options default to off, preserving existing scenes. Output and preview
choices are independent, including when their color settings are synchronized.
The options are saved in scenes and output presets.

## Render from 3D View

To check a shot from the side or above, turn off Preview and switch the
active Viewer to **3D View** in the main scene. Orbit, roll, pan and zoom
until the shot is framed as you want it.

1. In **Render → Output Settings**, choose the frame range, step, format
   and destination. For a still, use the same start and end frame.
2. Turn off **Use Model Proxies**. Leave **Flat Render** off to include
   lights, materials and the rest of the FX schematic.
3. Choose **Render → Render from 3D View…**. Check the range and output
   path, then click **Render**. A shot named `Landing` writes to
   `Landing-3DView` in the same folder. Repeating the command can replace
   those files.

The view stays fixed while the scene animates. The output uses the scene
camera's resolution and the usual Shrink setting. The whole viewport fits
in the frame. A different aspect ratio reveals extra space on the sides
or above and below. The scene camera and its keys stay unchanged. Regular
Render and Preview still follow their respective cameras.

This command renders the output schematic. Render visibility, column
order, model animation, patch paint and connected FX apply. Editing aids,
Viewer wireframes and temporary bounding boxes stay out of the output.
A:M and GLB **levels** use one orthographic projection. For intersecting
models use Merge 3D with Shared Depth. A flat drawing disappears when
viewed exactly edge-on. Sub-Xsheets render internally with their own
cameras and enter the main scene as flat columns.

This command runs in the application. Multiple Rendering, stereoscopic
output and separate EXR passes use other render paths. Turn them off for
this command. GLB Model FX and Image Plane FX have independent cameras.
Use a native GLB level and a drawing column for those inputs.

## Use Model Proxies

Turn this on in **Preview Settings → Render Mode** for faster checks while
drawing. For a draft movie, turn it on in **Output Settings → Render Mode**.
Leave it off in Output for full model rendering. The two settings work
independently of the per-column **Use Model Proxy** Viewer switch. The model
column's render visibility (eye) must be on.

Each visible native A:M or GLB model column becomes a transparent image of
its current pose in the camera frame. The renderer generates these images on
demand, including frames you have never visited. It keeps up to 128 MiB of
recent images across Preview and Output. The longer side is capped at 1024
pixels. Output dimensions and Preview Shrink still work normally. For example,
a 1920 × 1080 camera uses a 1024 × 576 proxy and Shrink 4 displays 480 × 270.
No project files or extra levels are created.

Proxies include stage placement, base colors and A:M patch paint. Drawings,
column visibility, enabled column filters and ordinary 2D effects still apply.
The flattened images omit downstream 3D operations such as lights, materials
and Transform 3D. Merge 3D and Multiple Models composite in port order with
the first input in front. Use full models to check lighting, geometry effects
and intersections. **Flat Render** can still bypass the entire FX schematic.

## Flat Render (No FX or Lighting)

Renders the exposed source columns with their base colors, bypassing the FX
schematic and all 3D lighting. Hidden render columns stay hidden. Stage-object
placement, camera framing, column opacity/color filters and nested xsheets still
apply. GLB source generators keep their model, material/color selection,
animation and instance placement. Other source generators keep their own source
content.

This mode also works when the schematic's Output node is disconnected. FX-based
transforms, composites and lighting nodes are bypassed along with other FX; use
stage-object placement or the GLB source's own transforms for placement that must
remain visible in a flat render.

## Disable Default Lighting

Requires explicit lighting for GLB and native Animation:Master model surfaces.
Models without a Three Point Lighting rig render black, retaining their coverage
and transparency. Connected lighting rigs, including chained rigs, continue to
illuminate their source. This overrides the GLB source's Headlight and Unlit
fallbacks. Ordinary 2D artwork and unlit image planes retain their source colors.

Flat Render takes precedence over this switch. Its checkbox is temporarily
disabled while Flat Render is on, preserving its previous choice for when Flat
Render is turned off. Background color/transparency follows the scene settings.

These controls affect rendered output and rendered preview. The interactive
camera-stand viewer keeps its existing display behavior.

## Rendering long shots with native A:M and GLB models

Normal Render prepares the requested frame range before it writes the first
image. Frames and columns that use the same level share its unchanged A:M
mesh or compact GLB geometry. Each queued instance records its placement.
For A:M palette animation, the render and proxy queues keep the changed
colors and opacity alongside the source mesh. Moving the camera, moving
a column or keying palette colors no longer requires a separate copy of
every triangle for each frame.

During rendering, each worker applies transforms to its own working mesh.
Per-pixel lighting keeps the original colors and clipped face indices.
Live Render sorts translucent triangles in a single vertex buffer.

Deformations that change the mesh can still require distinct samples.
Rendering several frames at once also uses memory for the active meshes,
images and 3D effects. If a short range works but a long one
runs out of memory, render to an image sequence and set **Frames per Chunk**
in the Tasks panel. Start with a range you know fits in memory. Movie output
requires a single chunk. Changing **Shrink** changes the pixel count but
does not reduce the number of triangles in a model.
