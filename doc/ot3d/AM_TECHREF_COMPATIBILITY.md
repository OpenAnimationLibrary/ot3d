# Animation:Master Technical Reference compatibility

This plan maps what Hash's *Animation:Master Technical Reference* documents
to OT3D. It adds milestones A1–A7 to the [roadmap](ROADMAP.md). Reviewed
31 December 2026 against OT3D `0c6b34bb7`.

## Source and precedence

| Source | Authority |
| --- | --- |
| Technical Reference, Hash, Inc., 294 pages, © 2008 (PDF created January 2007). "p." below is its printed page, which equals the PDF page. | What a feature means: order, units, defaults, ranges |
| A:M SDK 19.5 headers and A:M-saved files | How that feature is stored, and anything newer than the reference |
| Renders and samples from A:M 19.5 | The final word when either source is ambiguous or outdated |

The reference does not document the file formats. A page number justifies a
target behavior. It does not prove that a parser reads the matching record.
The PDF is copyrighted and is not stored in this repository.

## A1 baseline from the initial review

The reviewed revision disagreed with the reference in nine areas. The first
six were reproduced with synthetic input on the standalone `otam` library.
The remaining three came from reading the source.

| ID | Reference | Reviewed revision | Evidence |
| --- | --- | --- | --- |
| D1 | Euler rotation is applied Z, then X, then Y (p. 139, 171, 242) | Choreography import copies X/Y/Z into a column that applies X, then Y, then Z. One-axis rotations match. (30°, 40°, 50°) lands 39.9° off | Probe |
| D2 | Keys sit at exact times in seconds, and project FPS is variable (p. 11, 214) | The project importer accepts only whole 1/30 s keys. A key at `1.1125` (one frame at 24 fps) drops the whole bone Action. The muscle `.act` reader already accepts that time form | Probe |
| D3 | Each key interpolates as Default, Hold, Linear, Spline or Zero Slope (p. 212–213) | The project importer discards the key's leading flag field and always interpolates linearly, or by slerp for rotation. Muscle Actions are linear too | Probe |
| D4 | Diffuse Falloff has no maximum, with typical values of 0–300% (p. 16) | A material above 100% is rejected | Probe |
| D5 | Reflective Blend defaults to 100% (p. 19) | An unset value becomes 0%, which is additive reflection | Probe |
| D6 | Any surface property can be "Not Set" and then inherits (p. 14–15, 71) | A numeric property written as `Not Set` rejects the material. Colors accept it | Probe |
| D7 | Precedence is per property: Model, Material on Model, Group, Material on Group (p. 15) | A material replaces the whole surface, so an unset transparency makes a translucent group opaque | Source |
| D8 | A light keeps full intensity up to its Fall-Off distance. Attenuation then runs from constant (0%) through linear (50%) to quadratic (100%) (p. 98–99, 219) | Point Light uses `2/(1+(d/r)²)`: twice the set intensity at the source, equal to it at the radius, with no attenuation control | Source |
| D9 | The default specular shader is Phong (p. 229) | Blinn preview lobe, already documented as unverified | Source |

D3 needs an A:M-saved file per mode to identify the flag values. For D5, check
what A:M 19.5 writes when the property is untouched before changing the default.
Fixing D1, D7 or D8 changes existing scenes, so each needs a versioned
setting or an import-only conversion.

### Reproducing the A1 checks

Use the standalone `am` and `glb` builds for numerical checks. Record the
OT3D commit, A:M release, frame rate and source units with each comparison.
Keep the original text files and capture the matching values or frames
from A:M before importing. A successful parse alone cannot establish parity.

| Check | What to hold fixed | What to compare |
| --- | --- | --- |
| Bone axes (pp. 56, 59, 193) | Two upright bones, child rolled 90°, plus a 90° local Z roll on the parent | Compare both tips and the local Y handles before and after the roll. The tips stay fixed. The synthetic `testBoneAxes` covers both poses. Confirm the handles separately in A:M. |
| D1 | The same three-axis layout with Euler and quaternion drivers | Compare the transformed basis vectors. Multiple Euler triples can describe the same orientation. |
| D2, D3 | Two keys on a single channel. Save once per interpolation mode, recording the channel default and any per-key override separately. Repeat at 24 and 30 fps. | Record time in seconds, values at the keys and between them, the channel's Interpolation field and the entire key records. The leading integer alone does not establish the mode. |
| D4–D7 | Neutral material, then one changed property per copy. Include omitted, explicitly unset and explicit zero. | Compare falloff at 100% and 200%. With nonzero reflectivity, compare untouched Reflective Blend against explicit 0% and 100%. Add only shine to a transparent group and check alpha. |
| D8 | A white surface facing one light at half, one and twice its Fall-Off distance. Disable ambient light and use linear samples. | At twice the distance, expect relative intensity 1, 0.5 and 0.25 at 0%, 50% and 100% attenuation. Measure intermediate settings separately. |
| D9 | Black diffuse, white highlight, single light, fixed exposure and normal | Sweep the view angle. Compare peak direction and half-maximum width at several Specular Sizes. A Phong lobe alone does not establish the size conversion. |

### Reproducing the A2 checks

Use the [model and surface comparison procedure](AM_A2_COMPARISON.md) to
check each feature independently and to follow a stamped, weighted arm
from its rest pose through a 90° bend. Keep numerical regressions separate
from the visual comparison with A:M 19.5 required for the A2 milestone.

### Reproducing the A3 checks

Use the [Volt walk and wave](AM_A3_COMPARISON.md) to compare motion at
24 and 30 fps. The coverage table includes changes tested on top of
`964e0ac`. Numbered PRs identify the builds needed for each check.
Verify their merge status before assuming a feature is in a release.

## Coverage

**Match**: agrees with the reference. **Partial**: a bounded subset works.
**Gap**: planned but absent. **Bake**: import evaluated results from A:M first.
**Report**: keep the source data, name the omission, no evaluation planned.

### Files, time and space

| Feature | Pages | State | Target | Gate |
| --- | --- | --- | --- | --- |
| Centimeter units | 15, 53, 66 | Match | Keep. Confirms the current calibration | – |
| Bone axes: Z along the bone, Y at the roll handle | 56, 59, 193 | Match | Check local Z and the Y roll handle in `ammodel_test` | A1 |
| Quaternion channels: scaled by 100, shortest path | 138–139, 241–242 | Partial | Same rule in project and choreography readers | A1 |
| Embedded and linked project objects | 11 | Partial | Linked files through the existing locate dialog | A6 |
| Frame 0 start; Cel mode starts at 1 and changes Action ranges | 245–246 | Partial | Time 0 maps to the insertion row. Read Cel mode explicitly | A3 |
| Binary `.PRJB`, `.SEG` import, `.MOT` export | 11, 50, 127 | Report | Ask for a text project | – |

### Models and surfaces

| Feature | Pages | State | Target | Gate |
| --- | --- | --- | --- | --- |
| Splines, attached CPs, bias, hooks | 50–54, 71, 206 | Partial | Chained hooks follow the host curve. #139 preserves explicit hook owners across conflicting attachments. Check curvature and Biased Normals (p. 198) | A2 |
| Three- and four-point patches implied by closed splines; five-point patches identified individually | 202 | Partial | Apply the discovery rules when no patch list exists, including the same-spline exclusion | A2 |
| Weighted CPs | 193–197, 207 | Partial | Compare imported linear blends against A:M 19.5 at extreme bends. Weight authoring and procedural falloff remain open | A2 |
| Groups, pivots, group surface | 68–71 | Partial | Imported pivots support selection transforms. Check inherited group shading in Material FX | A2 |
| Render As Lines | 71 | Partial | #140 draws free group splines in Ink Line FX using palette color and opacity. Check native enable, width and randomness records | A2 |
| Decals: stamps, planar/cylindrical/spherical, repeat, seamless, frame | 59–67 | Partial | Compare stamp boundaries and color placement. Check native images and live links separately from static bakes | A2 |
| Decal types: color, transparency, bump, specular, diffuse, reflectivity, ambiance, cookie-cut, displacement, fractal, normal | 62–67 | Partial | Static color bakes use quad stamps. Check live color, cookie-cut, transparency and diffuse individually before normal, bump and displacement | A2, A7 |
| Constant material attributes | 16–20 | Partial | Fix D4–D7. Add Reflection Filter | A1 |
| Combiners: checker, gradient, spherical, turbulence | 21–24 | Gap | Native evaluation of the tree, never a flattened first attribute | A7 |
| Texture and shader plug-ins | 16, 42–44, 228–229 | Report | Never load native plug-ins | – |
| Boolean cutter bones | 55, 58 | Report | Diagnostic that names the bone | – |

### Actions, poses and rigs

| Feature | Pages | State | Target | Gate |
| --- | --- | --- | --- | --- |
| Muscle, skeletal and pose motion in one Action | 122–123 | Partial | #144 binds separate muscle and skeletal Actions to the same model. A single mixed Action, bias and pose channels remain open | A3 |
| Bone scale; Euler and Vector rotation drivers | 137–140 | Partial | #141 samples independent Euler channels in Z, X, Y order and preserves turns at scene rate. Add scale and Vector drivers | A3 |
| Interpolation, and pre/post extrapolation | 212–213, 240–241 | Gap | Store modes with the keys. Do not resample them away | A3 |
| Crop Range, Chor Range, Repeat, Hold Last Frame, Ease | 125–126 | Partial | #142 supports per-column muscle playback with whole repeats and linear ease. Check custom curves and imported choreography settings | A3 |
| Several Actions: Replace, Add, Blend, ratio 0–500%, transition | 123–126, 190 | Partial | #143 bakes each bone mix to editable keys. Add live layers, transitions and additive muscle offsets (p. 127) | A3 |
| Stride Length on a path | 126, 128–129 | Gap | Connect to 3D motion paths | A5 |
| Reuse by bone name, with Reusable Translations scaling | 56, 126, 193 | Partial | #143 checks bone names and rejects ambiguous matches. Verify retargeting and translation scaling across different rigs | A3 |
| Pose sliders: Percentage and On/Off | 73–79 | Gap | Keyable model channels that evaluate stored relationships | A4 |
| Smartskin and other relationships: enforcement −200–200%, lag, radius factor, Add/Blend | 73–77, 209–210 | Bake | One-axis relationships natively, then multi-axis from sampled A:M data | A4 |
| Distortion box: 1–10 divisions per axis, default 2, on a bone and its children | 80–83, 209 | Partial | Limits and default already agree. Add import, nesting and box bones | A4 |
| Aim At, Orient Like, Translate To, Roll Like, Scale Like | 141–150 | Partial | Exists between columns only. Add bone level, offsets and list order | A5 |
| Kinematic, with limits, damping and roll | 156–158 | Bake | Two-bone chains, then a limit-aware solver | A5 |
| Euler, Spherical and Translate Limits | 150–156 | Gap | Evaluate in constraint-list order | A5 |
| Path and Surface constraints | 158–162 | Partial | Map Path to 3D motion paths: Ease, Translate Only, Store Roll | A5 |
| Roll methods and Euler Order | 48–49, 57–58 | Gap | Z-Singularity for geometry bones, Y-Poles for lights, cameras and models | A5 |
| Expressions | 171–172, 243 | Bake | Keep the text. A safe evaluator is a later decision | – |

### Choreography, camera and light

| Feature | Pages | State | Target | Gate |
| --- | --- | --- | --- | --- |
| Model shortcuts and instances | 177–178 | Partial | Animated transforms, and Active as column visibility | A6 |
| Swapping a shortcut between proxy and final model | 82, 178 | Gap | Replace the level while keeping column animation | A6 |
| Camera: focal length, perspective/orthogonal, resolution, pixel aspect | 84–87 | Gap | Import to an OT3D camera. Measure film-back from A:M frames, since the reference omits it | A6 |
| Bulb, Klieg and Sun lights | 95–100 | Partial | Same three types exist in Point Light. Import after D8. Add width, softness, and separate diffuse/specular switches | A6 |
| Shadows: ray-traced, Z-buffered, darkness, tint | 95, 99–100 | Gap | Needs the shared ray scene | A7 |
| Light Lists | 178–179 | Gap | One FX light branch per model | A6 |
| Hierarchical lights and cameras | 80 | Gap | Parent to a posed bone | A6 |
| Layers | 115–119 | Gap | Import as drawing columns with depth. Full tilt waits for M6 | A6 |
| Rotoscopes, including On Top | 72–73, 94–95 | Gap | Background or overlay columns | A6 |
| Sounds | 13–14 | Gap | Sound column with start and crop | A6 |

### Rendering

| Feature | Pages | State | Target | Gate |
| --- | --- | --- | --- | --- |
| Toon lines: bias, thickness, specified or percent color | 19–20, 89–90, 222 | Partial | Toon Line covers color and width. Add bias and percent color, and match thickness units | A7 |
| Toon shading: four methods and a gradient | 20, 90–92, 221 | Gap | Gradient shading FX with the documented light rules | A7 |
| OpenEXR half-float output with one buffer per light | 87, 219–220 | Partial | Test layer import with an A:M-rendered file, then a relight template | A7 |
| Depth `.dep` and normal `.nml` Targa buffers | 87 | Gap | Import as data passes, without color conversion | A7 |
| Global ambiance, image-based lighting, occlusion | 85, 89, 173–174 | Partial | Import map, exposure and azimuth into Image Based Lighting | A7 |
| Fog, motion blur, depth of field, multi-pass | 88–89, 222–224 | Gap | Import values. Map to existing FX where they agree | A7 |
| Soft reflections and the Fresnel term, both driven by Specular Size | 17, 89, 222, 234 | Gap | After the ray scene | A7 |
| Hair, particles, volumetrics, lens flares, flocks | 25–42, 108–115, 275–287 | Report | Render in A:M and composite as EXR | – |
| Cloth, springs, rigid bodies, dynamic constraints | 162–170, 181–185, 207–209 | Bake | Import simulated results | – |
| Radiosity, stereo, motion-capture devices | 93–94, 174–175, 179–181 | Report | Render or bake in A:M | – |

OT3D's Bone Flocking Constraint is its own feature. It is unrelated to A:M
Flocks (p. 111–115) and must not be used to interpret them.

## Bake route

The Action window's **Bake** command copies an Action with its constraints
turned into keys (p. 271–272). **Bake All Actions into Chor Action** collapses
every Action on an object into one (p. 122). The reference does not say
whether that second command also bakes constraints, so test it first.
That gives A4 and A5 rigs a usable path before OT3D can evaluate them:

1. In A:M, work on a copy. Bake, then save the Action, or use **Export Action As…** from a choreography.
2. Import the result through the A3 reader.
3. Show the clip as baked. Its constraints and sliders are no longer editable.

A3 therefore comes before native poses and constraints.

## Milestones

| Gate | Outcome | Exit test |
| --- | --- | --- |
| **A1 — Correct current imports** | D1–D9 fixed, or explicitly reported | Three-axis Euler, 24 fps, every interpolation mode and unset properties agree with samples from A:M |
| **A2 — Model and surface data** | Weighted CPs, patch discovery, per-property precedence, color decals | One rigged, decaled A:M character matches at rest and at an extreme pose |
| **A3 — Actions** | One Action reader, stored interpolation, ordered blending, baked clips | A walk plus an additive wave matches A:M on every frame at 24 and 30 fps |
| **A4 — Poses and relationships** | Pose sliders and one-axis Smartskin | Stacked sliders at −100, 0, 50 and 100% match |
| **A5 — Constraints** | Ordered bone constraints, limits, IK, paths | A constrained foot stays planted through a walk |
| **A6 — Choreography** | Animated models, cameras, lights, Layers, sound | One `.cho` opens with matching framing and timing |
| **A7 — Look** | Toon shading, A:M EXR, decal maps, combiners, shadows | Agreed image tolerance against A:M renders |

A1 comes before any new import scope. A2 and A3 can run in parallel.
A4–A6 depend on A3, and A6 also needs D8. A7 items can land individually.

## Evaluation order

Import must preserve this order, because changing it changes the pose:

1. Actions run in list order. Skeletal motion replaces by default, and muscle offsets add (p. 123, 127).
2. Pose motion adds in pose-list order (p. 79).
3. Constraints and expressions stored in poses run after Actions, unless **Apply Before Action** is on (p. 150, 172).
4. Constraints run in list order. The last one wins, and neighbors of the same type blend by enforcement (p. 140–141).
5. Enforcement keys hold by default. They do not ramp (p. 150).

OT3D's cage, bone, Plastic and sculpt stages stay as they are. Imported A:M
evaluation finishes before Plastic and sculpt corrections.

## Fixtures needed from A:M 19.5

Save each as text, with an A:M frame or sampled values beside it.

1. One bone with one key pair per interpolation mode, and the same Action at 24 fps.
2. A model rotated (30°, 40°, 50°) in a choreography, as Euler and as quaternion.
3. A material with untouched properties, and one with falloff 200%.
4. A two-bone tube with weighted CPs, bent 90°.
5. A model, a group and a material on each, with one property set per level.
6. One light of each type, with attenuation at 0, 50 and 100%.
7. Two overlapping Actions in Blend mode at 30%. The reference disagrees with
   itself here: the remainder goes to the *previous* Action on p. 126 and to
   the *next* one on p. 190.
8. A camera at focal lengths 20, 50 and 200, aimed at a measured grid.
9. An EXR sequence with each light in its own buffer.

## Rules for every row

- Cite the page in the code comment, test name or feature document.
- Use the documented default when A:M omits a value, once a saved file confirms it.
- Name each omitted feature on import. Silent partial support is a defect.
- Leave the source file unchanged. New A:M files come only from an explicit save or export.
- Move a row to **Match** only with an A:M-authored fixture. Synthetic tests do not qualify.
