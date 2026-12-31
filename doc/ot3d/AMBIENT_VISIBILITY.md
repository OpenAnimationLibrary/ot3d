# Ambient visibility and white studies

Connect a native A:M or GLB model, GLB Model FX or 3D Merge to
**3D → 3D Render Pass**. Choose a pass in FX Settings, then use Preview
or a normal software render. Keep Flat Render and Use Model Proxies off
to evaluate the model geometry. The node produces a raster, so place
3D transforms and other model edits upstream.

| Pass | Result |
| --- | --- |
| **Ambient Visibility (Linear)** | A numeric mask. Open surfaces have value 1. Recesses and nearby surfaces lower that value. |
| **Classic White** | Uniform white surfaces with contact shading. Composite over a white Color Card for the white-on-white modeling study. |
| **Studio Clay** | A neutral matte surface with a directional key and fill. Contact shading affects the ambient contribution. |

**Classic White** and **Studio Clay** are also available as presets under
**3D Render Pass**. Each preset selects its pass and leaves the controls
editable. The original **Coverage** and **Projected Depth** choices retain
their saved values. Coverage remains the default for a new node.

## Setting up a shot

1. For a ship on a hangar floor, feed both models to **3D Merge** and
   enable **Shared Depth**. The ship and floor need the same camera and
   projection. A Color Card can provide a backdrop. Use actual model
   geometry for a floor that receives contact shading.
2. Select **Classic White**. Raise **Radius** in scene units until the
   shadows reach across the gaps of interest. The sampling reach is
   capped at 96 output pixels per axis. Reduce **Strength** to soften
   the result. At zero strength, Classic White shows a white silhouette.
3. Switch to **Studio Clay** to see whether a shape reads under direct
   light. The material, palette, paint and lighting in the original
   branch remain available. Compare both branches at the same frame.
4. Use **Draft** (12 taps) for adjustments, **Standard** (24) for a
   starting render and **High** (48) for more sampling. Increase **Bias**
   to suppress shading on nearly flat surfaces. Reduce **Smoothing**
   when fine details soften too much.

With Shared Depth off, ordered layers keep their own visibility results.
They cannot shade one another. The pass uses the nearest participating
opaque surface at each coverage sample. Glass, ink, visible light sources,
wireframes and drawing planes do not cast or receive this effect. Composite
drawings, mist and dirt over the resulting raster as ordinary 2D layers.
Screen-space sampling cannot recover concealed geometry behind the first
opaque surface.

## Using the linear mask

Branch **Ambient Visibility (Linear)** from the same geometry used for
the beauty render. Match its radius, strength, quality, bias and smoothing
to the shot. The pass calculates its own mask directly from surface hits.
Projected Depth and its black and white endpoints have no effect on it.

The output stores the same **coverage × visibility** value in R, G and B.
Alpha stores eligible coverage. An empty pixel is transparent black.
For a straight visibility factor, divide any color channel by alpha where
alpha is positive and use 1 elsewhere. Apply that factor once to the
ambient contribution in linear light. Multiplying premultiplied RGB
directly into a second antialiased layer can darken silhouettes twice.

Use a linear floating-point path for compositing or data export. The
mask itself applies no display transfer. Classic White applies the display
transfer for display rasters, so it can look brighter than the raw mask.
The two agree on a linear raster. Studio Clay adds its own lighting.
