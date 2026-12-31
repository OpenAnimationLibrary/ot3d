# Screen Space Ambient Occlusion

In the FX Schematic choose **Add FX → 3D → Screen Space Ambient Occlusion**.
Connect a native A:M or GLB column, GLB Model FX or a compatible 3D branch.
Use Preview or final rendering to judge the result. A painted model keeps its
colors. A neutral diffuse material works equally well.

For a ship and a floor, place both models in **3D Merge**, enable **Shared
Depth** and connect SSAO after the merge. The two models need a common camera
and projection. An SSAO FX on an individual branch inside a Shared Depth
merge is ambiguous and reports a placement error. Multiple Models and
ordered merges compute contact separately inside each layer. A flat Color
Card can fill the background but cannot act as a receiving floor.

## Controls

* **Combined** shades the diffuse fill and diffuse image-based light. A rig
  with only direct light can show no difference. **Visibility Only** shows
  white open surfaces and darker contacts, with a display transfer for the
  viewer. Empty areas stay transparent.
* **Radius** is a distance in scene units. Increase it to reach across
  larger gaps. Sampling is bounded to 96 output pixels along each axis.
  **Strength** blends the effect. In Combined mode setting either control
  to zero bypasses it.
* **Quality** selects 12, 24 or 48 samples per covered subpixel. Increase
  **Bias** to suppress false self shading. **Smoothing** controls filtering
  across nearby surfaces with similar depth and facing.

## Rendering limits

The software renderer shades the nearest eligible opaque sample before
transparent material compositing and contours. Visible light geometry, ink,
textured planes and wireframes do not act as ambient occluders. Translucent
materials keep their normal compositing. Surfaces outside the sampled view
or hidden behind an opaque layer cannot contribute. Keep the radius small
on fine structures. Flat Render and model proxies bypass the effect.

The sample pattern uses absolute coordinates and no frame history. A
padded render area includes neighboring samples at tile and render-band
boundaries. The GLB renderer tests compare shared and single-source results,
ordered inputs, orthographic and perspective cameras, cancellation, flat
surfaces, direct lighting, transparency and split requests.
