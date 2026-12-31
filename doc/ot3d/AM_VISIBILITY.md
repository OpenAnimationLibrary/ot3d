# A:M visibility in the Hybrid Viewer

Choose the **Selection Tool** on a visible, unlocked A:M model column in the
top Xsheet. Stop playback and turn Preview off. Select control points, then
right-click the Viewer.

| Command | Editing view | Camera preview and rendered output |
| --- | --- | --- |
| Hide Selected | Hides selected points, their handles and fully selected patches | Unchanged |
| Isolate Selection | Keeps selected points and patches entirely inside the selection | Unchanged |
| Make Selected Invisible in Renders | Hides selected points and fully selected patches | Omits fully selected patches and ink spans with both endpoints selected |
| Show All | Clears hiding and isolation | Restores invisible geometry too |

**Show All** remains available after hiding everything. Each visibility
change supports Undo and Redo. The render option appears for selections of
two or more points. To omit a surface, select every corner. Two unrelated
points do not define a renderable span. Selecting one shared corner leaves
neighboring surfaces intact. Welded points share visibility and hooks follow
the endpoints of their host span.

Hidden points are excluded from editing and sculpt picking. In Spline mode,
a span with either endpoint hidden cannot intercept a click on a visible
spline. Clicking a visible span selects the spline's visible control points.

Visible patches keep their original paint tiles and material groups.
The mask preserves palette alpha, model topology, Action keys and the
source MDL. Live Render, selected FX group results and render proxies use
the output rules. The ordinary model editing view bypasses cached proxies
during hide and isolate.

Visibility is stored on the model level in the scene and affects all its
instances and frames. Replacing the source suspends its visibility settings
until the original returns. Keep a separate scene copy for older OT3D builds
that cannot read the new visibility block.

## Windows checks

1. Expose one model in two columns. Hide an entire patch. Check both editing
   views, then verify that the patch still appears in Preview.
2. Isolate an adjacent patch. Try point picking, named group recall, sculpt
   and painting in the Viewer. Undo, redo and choose Show All.
3. Make a complete surface invisible with a material FX attached. Verify
   Preview and output, save and reopen, then choose Show All. Check that
   the material, attached Action and paint still match the original.
4. At a crossing, hide the nearer spline and click the crossing in Spline
   mode. Check that the other spline is selected. Choose Show All and
   confirm that the nearer spline can be selected again.
