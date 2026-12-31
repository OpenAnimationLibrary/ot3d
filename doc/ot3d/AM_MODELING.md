# Edit an A:M model as a new copy

Choose the **Selection Tool** on a native A:M cell in the main Xsheet, with
playback stopped and Preview off. Right-click the Viewer and open **A:M
Modeling**. Every command writes a new MDL. Use **Save Copy** to keep working
in the original scene, or **Save and Load in New Column** to expose the copy
on the current row at the stage origin. Hide the original column to inspect
overlapping surfaces. Undo removes a newly loaded column and leaves the file
on disk. Existing files cannot be overwritten.

The copy uses the editable rest shape, including scene edits to control point
positions and spline biases. It retains native group properties and supported
bone assignments. Scene palettes, point selection sets, patch paint, visibility,
Actions and column transforms stay on the original. Save the scene to keep them.
The copy does not bake the displayed pose.

| Command | Select first | Result in the new model |
| --- | --- | --- |
| Save Edited Rest Model | Any selection | Export position and bias edits with the current topology. |
| Insert Control Point | Two neighboring points | Sample the cubic midpoint and add it to adjoining patch boundaries. Common group and rigid bone assignments carry over. |
| Delete Selected Control Points | One or more points | Remove welded occurrences, reconnect surviving strands, discard one-point remnants and remove faces without a valid boundary. |
| Break Segment | Two neighboring points | Open a loop or divide an open spline into two strands. Remove faces using the cut edge. |
| Connect Points | Two points without an existing edge | Add a two-point spline attached at both ends. |
| Weld Second Point to First | Two points on different strands | Keep the first position and attach the second point to it. The confirmation shows both IDs. |
| Create Patch in Selection Order | Three to five corners | Shift-click around a closed boundary to set winding. An unordered selection works if there is only one possible cycle. |
| Remove Selected Patches | All corners of one or more faces | Remove complete faces while retaining the splines. |

Insertion uses the existing cubic to locate the new point. Its initial bias is
the default, so the curve can change. Adjust it with the Control Point Editor.
The editor reconstructs affected patches and writes short patch records
without obsolete normal indices.

If the source omits its patch table, OT3D can [discover three- and four-point
patches](AM_MODEL_LEVEL.md#models-without-a-patch-table) from spline boundaries.
**Save Edited Rest Model** preserves the missing table. Editing topology on a
model with inferred faces writes the resulting patch table into the new copy.
Removing the last face leaves an empty table so the hole survives reopening.

## Limits and checks

Topology edits reject ambiguous segments, six-sided results, a weld across
different bone assignments, and deletion of the entire spline network.
Use simple native meshes. Hooks, unsupported bone rigs and embedded decal or
animation data can prevent a topology edit. Every new copy is parsed and
tessellated by OT3D before it is written. Check a copy in Animation:Master
before using it in production.

For a quick test, load the Sculpt Pad sample, select two neighboring points
on an interior row and insert a point. Check both adjacent patches. Delete the
new point in another copy and compare the original layout. Then select four
corners of a patch, remove the patch and recreate it in boundary order.
