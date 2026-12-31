# Select Connected

Choose the Selection Tool on an editable A:M column with Preview off. Pick a
control point, then press **/** or right-click **Select Connected**. The tool
expands every selected point to its entire connected piece. Shift-click another
piece and repeat to combine pieces. Use **Create Point Group** to keep the set.

Splines connect through welded control points, explicit patches and spline
hooks. The tool follows hooks without making their derived positions editable.
Pieces that only touch in space remain separate, even in a posed model. A named
group or bone may contain several separate pieces.

On the Badger Tank example, start with one point on a tread shoe. Check that
another shoe remains unselected. Try a box selection across both, expand it,
and repeat the command to verify that the selection stays stable. No Action
keys or model edits are created by selection.

The unmodified slash key retains its normal shortcut outside an active A:M
point selection. Check Onion Skin on a drawing and again after clearing the
point selection. Shift+/ keeps its existing shortcut.
