# Vector Actions

A Vector Action stores control point offsets for a vector drawing. You can
animate a face once, mix a blink with a smile, then draw teeth on a separate
level that appears only during the smile.

## Choose what to edit

Select an exposed PLI drawing with strokes in the Xsheet. Stop playback,
unlock the column and open **Windows → Vector Actions**.

- Choose **New Action…** to save a new `.vact` and start it at the current
  frame. **Action… → Load Action…** attaches an existing file. The stack
  belongs to one level and drawing in this column. Attaching an Action to a
  different drawing in the same column prompts before replacing the stack.
- Choose **Edit Current Action** to return to the Xsheet and use the Control
  Point Editor. Select a layer in the panel to change which keys you edit.
  The other layers keep their playback order.
- Choose **Edit Base** to work in Level mode. A change to this drawing
  affects every exposure. For example, draw a new line here to keep it
  static while the original lines continue to move.
- Choose **Companion Artwork…** for a separate vector drawing with its own
  copy of the palette. The example below shows how to control its timing.

## Mix the layers

Layers play from top to bottom. **Move Up** and **Move Down** change the
order. **Settings…** sets the layer's start, loop length, mix mode and
influence. A loop length of zero holds the final key. Editing a repeated
pose changes the corresponding frame of the original cycle.

Only keyed points contribute. Suppose a lower layer moves one point 10 units
right. The next layer moves the same point 4 units right at full strength.

| Next layer at 50% influence | Result | How the offsets combine |
| --- | --- | --- |
| Add | 12 units right | Add half of 4 to 10 |
| Subtract | 8 units right | Subtract half of 4 from 10 |
| Replace | 2 units right | Use half of 4 and discard the earlier offset |
| Blend | 7 units right | Average 10 and 4 |

**Mute** and zero influence bypass the layer. When one or more enabled
layers have **Solo** on, only those layers play. Solo the layer you want
to edit if another layer completely overrides its points. Use **Action…
→ Duplicate Active Action As…** to give a variation its own file.

## Show teeth during a smile

1. Expose Face drawing 1 on frames 1–30. Leave frame 10 blank and expose
   Face drawing 2 on frame 11.
2. Attach Smile to Face drawing 1. Set **Start Frame** to 5 and
   **Loop Length (Frames)** to 12.
3. Select Smile and choose **Companion Artwork…**. Enable **Follow Action
   timing**. Enter 4 for **First Action Frame** and 7 for **Last Action
   Frame**. Both ends are included. Action frame 1 is Smile's start.
4. Draw the teeth once in the new column. Scrub, then change Smile's start
   from 5 to 7.

| Smile starts | Action frames 4–7 fall on | Teeth visible in this scene |
| --- | --- | --- |
| 5 | 8–11 and 20–23 | 8–9 and 20–23 |
| 7 | 10–13 and 22–25 | 12–13 and 22–25 |

The new column holds one drawing across the matching exposures present at
creation. The link controls its visibility without rewriting cells. When
you extend the shot, extend the companion exposures too. Gaps, other face
drawings, mute, exclusion by solo and zero influence hide the teeth.
Positive influence keeps them visible at their own opacity.

For fixed timing, leave **Follow Action timing** off, the default. Enter
scene frames 8–11 to expose the teeth only on frames 8 and 9. They stay
there when you move or mute Smile. Either option lets you **Follow source
column transforms** by parenting the new column to Face. This carries the
column motion. It does not follow individual mouth points.

Select the linked column to see the source Action and frame range. The
link follows that instance through layer selection, reordering and column
moves. If you remove Smile, the drawing stays in the scene and is hidden.
Undo the removal to restore the link, or choose **Detach Timing** to show
the drawing on every existing exposure. Detaching preserves the cells and
parenting and supports undo. Use Level mode to edit hidden artwork.
A linked column cannot supply timing for another link.

## Recover keys after a drawing edit

New Actions identify both the stroke and the point. Reordering strokes or
reversing a curve can preserve its keys even when two strokes have the same
number of points. A closed curve shares one point at the seam. Deleting a
point, splitting or joining strokes, or simplifying a curve may leave a
channel without a unique target. Its keys stay in the Action.

1. Select the affected layer and choose **Action… → Remap Control Point…**.
2. Pick the unresolved channel and choose a drawing stroke and point.
   Check the displayed anchor or handle and coordinates before accepting.
   This moves every key on that channel. A point already keyed by another
   channel in the same Action cannot receive it.
3. Scrub to check the new motion. Undo restores the previous mapping.
   Save the PLI level, the Action and the scene.

## Save and bake

The PLI holds the drawing identities. The scene stores the layer order,
timing, mix settings, embedded keys and links to companion artwork. A
reusable `.vact` carries the keys and targets. Keep the PLI with it.
**Auto Save Action (This Session)** writes committed Action edits, including
undo and redo. Check for external file changes before choosing whether to
save a separate copy or reload from disk.

OT3D reads versions 1 and 2. A legacy file with only point counts requires
confirmation when loaded by layout. If no targets match, you can attach
keys for manual recovery. New Actions and explicitly remapped legacy
Actions use version 3. **Older builds cannot read version 3.** Keep copies
of older projects before upgrading.

**Bake to Level** samples visible matching exposures into a new PLI level
in a hidden column at the right. Gaps and other drawings stay empty. Show
the baked column and hide the original to compare them. The bake captures
drawing geometry before column transforms and FX. It leaves the original
drawing and Actions editable.

## Checks for a test scene

- Add a line, reorder two equal-sized strokes, insert a point, reverse a
  closed curve and delete a keyed point. Check the remaining targets, undo
  and redo, then repair a lost channel and save and reopen the project.
- Select a later-starting layer while an earlier one plays. Compare the
  Viewer, Preview and final render before the second layer starts.
- Repeat the teeth example across loop boundaries with a live decal.
  Reorder the layers, move the source column and reopen the scene. Delete
  the source and reuse its column position. The old link should stay hidden.

## Further work

Influence is constant per layer. A Function Editor curve could sample it
at the same scene time as playback and editing. A future shared panel could
offer file and timing controls for both vector and A:M Actions while keeping
their target editors separate. A point-based Glue constraint would need to
track a uniquely resolved posed point and suspend when its target is lost.
