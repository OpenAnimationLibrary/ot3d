# Select a spline, patch or imported A:M group

On an editable A:M column with Preview off, choose the **Selection Tool**.
In **Type**, choose **Spline** and click the curve between junctions. Choose
**Patch** and click inside a surface to select its corners. The first
nontransparent patch under the pointer on the active model wins. These modes
use the same pre-rig Action pose as the control point overlay.

Shift-click adds the picked points. Ctrl-click subtracts them. A plain click
in empty space clears the selection. Switch back to Rectangular or Freehand
to move, scale or rotate selected points with the existing controls.

Right-click in the Viewer to use these commands.

- **Select A:M Group...** lists the imported model groups in file order.
  The indices distinguish duplicate names. In Badger, try **Select Cannon**
  to select the whole assembly. The existing scene point groups stay separate.
- **Grow Selection** adds one neighbor along each spline.
- **Shrink Selection** removes selected points next to unselected points.
  These operations respect closed loops and stop at derived hook points.

Selection works on welded control points. Editing a shared corner will affect
all its adjoining patches. Picking never changes the source model or its groups.
