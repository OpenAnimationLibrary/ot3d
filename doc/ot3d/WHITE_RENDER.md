# White Render

Choose **FX Schematic → Add FX → 3D → White Render**. Connect a native
A:M or GLB model, a solid GLB Model FX, or a 3D group to **Source**.
White Render substitutes a matte finish without changing the model, its
palette or paint. It keeps the camera, depth, animation, surface opacity
and separate linework. The background stays transparent. Add a white
Color Card behind the output for a white field.

For a model study, place White Render after **3D Surface Smoothing**.
To study one object against a painted set, apply White Render to that
object before **3D Merge**. Place it after the merge to coat all model
surfaces together. The last active White Render on each branch wins.

## Controls

| Control | Effect |
| --- | --- |
| Studio | The default. Camera-relative neutral key and fill show the form even without scene lights. |
| Scene Lights | Uses diffuse lighting from the model and its connected lighting FX, including diffuse image-based lighting. With no rig, the model keeps its default illumination. |
| Uniform | Shows the tint with even illumination. Useful for a flat study or a separate ambient occlusion treatment. |
| Tint | Sets the matte color. It defaults to a light neutral gray (RGB 242, 242, 242). Set all channels to 255 for pure white. |
| Strength | Mixes the original finish and matte color in linear light. At 100%, paint, specular highlights, emission and environment reflections disappear. At zero, the effect bypasses the override. |

Tint and Strength can be keyframed. Studio and Uniform ignore scene lights
on the matte portion. White Render does not add occlusion, cast shadows or
outlines. **Flat Render** bypasses the effect. Raster image planes and GLB
wireframes retain their own appearance.

## Rendering and checks

Preview and final rendering evaluate the matte at the surface before
coverage compositing. A:M group, palette and material transparency resolve
through the existing model renderer. Both GLB paths retain their existing
opacity support. This effect does not add glTF texture or alpha modes.
Use Preview for pixel comparisons. GPU Live Render evaluates supported
surfaces at vertices and has existing limits for paint and shared depth.

The standalone `glblighting` regression exercises colored source materials,
ambient and direct light, tint, linear mixing, point lights, diffuse IBL and
HDR reflections. The native `amfx_test` covers typed FX connections, model
columns, GLB Model projection caching, paint, opacity, Flat Render, animation
and scene persistence.
