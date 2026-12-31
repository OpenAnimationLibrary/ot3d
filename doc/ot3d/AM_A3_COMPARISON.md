# A3 comparison — a walk with an additive wave

[Walk.prj](samples/Volt/Walk.prj) contains Volt, an original 12-bone robot,
and a one-second walk. [Wave.act](samples/Volt/Wave.act) rotates only
`Right Arm` and `Right Forearm`. Both files are synthetic OT3D test inputs.
Keep both files from the same revision. They share the arm bones’ local axes.
The walk works on `964e0ac`. The wave step uses the standalone bone
importer in [#143](https://github.com/OpenAnimationLibrary/ot3d/pull/143).
Check which changes your build includes before testing.

## Try the walk and wave

1. Start with an empty scene at **24 fps**. Select frame 1 and choose
   **File > Import > Animation:Master Project...**. Open **Walk.prj**.
   View the model from the front and fit the whole figure in view. The feet
   alternate and the arms swing. OT3D reports its interpolation fallback.
2. Keep a copy of the walk. Right-click the first exposed model cell and
   choose **Action > Import Bone Action...**. Open **Wave.act**. Check that
   the dialog reports **2 matched bones**. Choose **Add**, set **Ratio**
   to **100%** and click **Import Keys**.
3. Scrub the result. The arm on the viewer's right rises and waves as the
   feet keep stepping. Compare the head, opposite arm and feet with the
   walk alone. The first and final poses coincide. For continuous playback
   leave the duplicate endpoint out of the loop.
4. Undo once to get the walk back. Redo, save the scene, close it and
   reopen it. Check the combined motion again. Import writes editable keys
   to the column. A second Add on those keys would add the wave again.
5. Repeat in a fresh **30 fps** scene. Set the rate before importing.
   Then try starting both imports at frame 6. All frame numbers below
   move forward by five.

| Scene rate | Whole second including both endpoints | Halfway | Loop without duplicate endpoint |
| --- | --- | --- | --- |
| 24 fps | 1–25 | 13 | 1–24 |
| 30 fps | 1–31 | 16 | 1–30 |

## Check the sample files

Run `python doc/ot3d/samples/Volt/check_volt.py` from the repository root
with Python 3.8 or later. This checks the sample independently of the OT3D
reader. Each of the 308 positions and 372 attachments has two bias fields.
At a shared junction each new attachment links to the preceding occurrence.
Each quad corner identifies the point on the spline leading to the next
corner. Referencing only the shared position can hide a broken edge in
the OT3D preview.

The check also verifies the 12 bone axes against their endpoints and the
two arm rotation frames against the wave. Opening and saving the project
in A:M 19.5 remains a separate check.

## Numerical checks

With the standalone `otam` library, parse the project at each rate and
insertion row, read the wave against the extracted model and apply
`mixBoneAction` with `BoneMix::Add` and a ratio of 1. The following
checks passed on the combined changes in #139–#144.

- Volt has 680 control point records, 93 quads and 12 color groups.
  At subdivision 2 each pose produced 744 finite triangles.
- The two rotation tracks changed. The other ten tracks matched the walk
  exactly. At every interior row, at least one control point moved relative
  to the walk alone. All control points returned to their starting positions.
- At both insertion rows, writing and reading the combined bone animation
  preserved every key. Test full scene persistence separately in the UI.

## Other Action checks

Each row can be tested independently. The muscle tests need a matching
model and a compact control point Action. Volt uses skeletal motion.

| Change | Procedure | Expected result |
| --- | --- | --- |
| [#141](https://github.com/OpenAnimationLibrary/ot3d/pull/141) · Rotation, pp. 138–139 | In the standalone `amproject` test, compare a 0° to 720° Y rotation over one second with a directly rotated basis at each row. Also check a three-axis pose. | The model faces backwards at ¼ and ¾ second. It faces forward halfway and at the end. Three-axis order is Z, X, Y. |
| [#142](https://github.com/OpenAnimationLibrary/ot3d/pull/142) · Playback, pp. 125–126 | On a muscle Action at least one second long, choose **Action > Playback Settings...**. Trim to 0.25–0.75 s, set **Scene span (frames)** to 24, **Repeat** to 2 and extend the exposure beyond the end. | Relative rows 0, 6, 12, 18 and 24 sample 0.25, 0.5, 0.25, 0.5 and 0.75 s. Toggle **Hold last frame** and compare row 25. |
| [#144](https://github.com/OpenAnimationLibrary/ot3d/pull/144) · Embedded motion, pp. 122–127 | Import a text project with a compact muscle Action and a separate bone Action for the same model. Swap their order and repeat. | Both start on the insertion row. The longer motion sets the exposure. The extracted source remains available for reload. |

## Comparison with Animation:Master

For the [A3 milestone](AM_TECHREF_COMPATIBILITY.md), record a matching
walk and additive wave in A:M 19.5. Capture bone transforms and control
point positions on every row at both rates. Record the time in seconds,
units, active interpolation, mix settings and the largest difference with
its bone or point and frame. Keep the source project and reference renders
together. A rendered comparison against A:M is still outstanding.

OT3D samples scalar channels linearly and interpolates quaternions on
the shortest arc. Native key modes, custom ease curves, continuous Action
layers, bone scale, vector rotation drivers and a single Action combining
muscle, bone and pose channels remain open.
