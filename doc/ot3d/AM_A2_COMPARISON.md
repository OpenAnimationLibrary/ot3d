# Comparing A:M model and surface behavior

The [A2 milestone](AM_TECHREF_COMPATIBILITY.md) asks whether a rigged,
decaled character matches Animation:Master at rest and at an extreme pose.
Check the geometry, the mapping and the final image separately. A stable
UV coordinate can still sample the wrong part of a drawing.

## Independent checks

Record the OT3D revision, A:M version, source file version, units and any
repairs. Keep the source intact and make a fresh working copy for each
check. If a build lacks one of the controls, mark that check unavailable.
The other checks can still run.

| Area | Test | Expected observation |
| --- | --- | --- |
| Patch discovery, p. 202 | Use a small model with an explicit triangle and quad. Compare copies with the complete patch table, no table and an empty table. | Removing the entire table permits discovery. An empty table keeps the holes. Compare corner sets by welded CP IDs and check winding separately. A diagonal should give two triangles without a second surface above them. Check loops on a single spline and explicitly marked five-point patches separately. |
| Hooks, pp. 50–54 and 206 | Save three hooks at 25%, 50% and 75% on one curved segment. Move a host CP and bend the curve again. | The hooks remain at their fractions of the original cubic on each edit. Check the host segment and both neighboring patch edges. |
| Weights, pp. 193–197 and 207 | Give one point 80% of a stationary parent and 20% of a child. Move only the child by 10 cm in model X. Repeat on a weld. | The point moves 2 cm in X. Every attached occurrence shows the same result. A second application on another occurrence would move the point too far. |
| Group pivot, p. 71 | Save a group with an off-center pivot. Recall it by name, rotate 90° and scale. Repeat with a manual point selection. | The saved pivot stays fixed during the group transform. The manual selection uses the box center. Repeat with a pivot at the origin. |
| Surface precedence, pp. 14–19 and 71 | Give a group 78% transparency and 70% ambiance. Supply 40% ambiance on the model and only specular size on a group material. Enable inheritance on the material nodes. | Group ambiance remains 70% and opacity is about 22%. Set the group material's ambiance to zero, then to `Not Set`. Compare the two renders. Zero suppresses ambiance and the unset value restores 70%. |
| Color stamps, pp. 59–67 | Use a non-square image with different colors and labels in all four corners. Stamp it over two neighboring quads. Inspect from both sides, undo, redo, apply and reopen. | Check orientation, clipping, alpha and the shared edge. Change the linked drawing after applying paint. A static bake keeps its previous pixels. Check an updated source by stamping again on a clean surface. |

## Combined arm test

The public [Wookie model](https://github.com/OpenAnimationLibrary/extrastuff/blob/cf1bf2b6e1dac250c6cd4f6f9392d34aaafb7b8b/Data/Models/Actors/Wookie/Wookie.mdl)
is an A:M 17 text file. It contains a weighted forearm, chained hooks and
multiple saved stamps. Use `Wookie.mdl` for the bone names below. Preserve
a copy before using the existing mixed-tangent repair.

1. Keep a rest copy. On a second copy, rotate **Right Forearm** by +90°
   about local X. Leave the other local transforms at rest. Use direct
   bone keys and record whether constraints or relationships are active.
2. For a numerical comparison, sample both meshes with two subdivisions
   and use a 2048-pixel paint atlas. Compare each welded head once. Count
   movement when the Euclidean displacement exceeds 0.00000001 model units.
3. Collect unambiguous quad mappings across all stamps. Count unique patch
   indices separately from stamp records. Match triangles by patch index
   and local triangle order. Compare all three atlas UVs before and after
   the bend. Count a patch as moving if any of its vertices moved.
4. For the image comparison, use the same labeled drawing in both programs.
   Match camera, frame, model scale, lighting, background and output size.
   Capture front and oblique views at rest and at the bend. Compare the
   elbow silhouette, the welded seam, corner labels, opacity and highlights.
   Record any unsupported maps or unmatched views with the images.

### Measured OT3D results

These values came from a local integration of the six A2 changes
[#132](https://github.com/OpenAnimationLibrary/ot3d/pull/132),
[#133](https://github.com/OpenAnimationLibrary/ot3d/pull/133),
[#134](https://github.com/OpenAnimationLibrary/ot3d/pull/134),
[#135](https://github.com/OpenAnimationLibrary/ot3d/pull/135),
[#136](https://github.com/OpenAnimationLibrary/ot3d/pull/136) and
[#137](https://github.com/OpenAnimationLibrary/ot3d/pull/137) on
`d788c2c`. The repair expanded 1,880 mixed-tangent records in memory.

| Measurement | Result |
| --- | ---: |
| Bone and null frames | 100 |
| Weighted heads / resolved influences | 1,061 / 2,428 |
| Spline hooks | 127 |
| Patches / preview triangles per pose | 5,876 / 46,500 |
| Stamps / usable quad records / skipped records | 16 / 2,243 / 350 |
| Weighted heads that moved | 100 |
| Unique mapped patches that moved | 347 |
| Unique mapped patches with unchanged atlas UVs | 2,222 of 2,222 |

For a coordinate check, CP 5695 moved from approximately
`(-51.0434, 70.0348, -6.05143)` to `(-30.4675, 49.2755, -6.10206)`.
The values above are OT3D regression observations. The matching reference
images from A:M 19.5 are still needed before marking A2 complete.
