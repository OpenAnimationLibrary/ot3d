#pragma once

#include "ammodel.h"
#include <map>
#include <optional>
#include <set>
#include <string_view>

namespace otam {
// A:M percentages are normalized once at the file boundary. Unset colors
// inherit the evaluated diffuse/palette color, as in HAttrProperty ForRead.
struct Surface {
  std::optional<Color> diffuse, ambianceColor, specularColor;
  double diffuseFalloff = 1, ambiance = 0, ambianceBlend = 0;
  double specularSize = 0, specularIntensity = 1;
  double roughness = 0, roughnessScale = 1, transparency = 0;
  double density = 0, refraction = 1, translucency = 0;
  double reflectivity = 0, reflectivityFalloff = 0, reflectiveBlend = 0;
  double radiance = 1;
  bool glow       = false;
  bool phong = false;  // Chosen by the Material FX, independent of .mat data.
};
// Constant GROUP properties beyond the palette's diffuse RGB and opacity.
// Absence and explicit zero have different inheritance semantics.
struct GroupShading {
  std::optional<Color> ambianceColor, specularColor;
  std::map<std::string, double> numbers;
};
GroupShadingPtr readGroupShading(const Document &doc, const SourceNode &node,
                                 std::vector<std::string> &warnings);
GroupShadingPtr overlayShading(const GroupShadingPtr &lower,
                               const GroupShadingPtr &upper);

struct Material {
  std::string source, name, version;
  Surface surface;
  // Distinguish an authored zero/default from an omitted value.
  std::set<std::string> authored;
  std::vector<std::string> unsupported;
  std::vector<std::string>
      deferred;  // Retained scene reflections; no ray scene yet.
};
struct MaterialBinding {
  Material material;
  std::string group;  // Empty selects the whole model; otherwise exact name.
  bool paletteColor = false;
  bool specularOnly = false;  // Fileless controls preserve an upstream surface.
  bool previewUnsupported = false;
  bool inheritUnset       = false;
  bool overrideSpecular   = false;
  bool nativeGroupsOnly   = false;

  // Inheriting files defer opacity-dependent diagnostics until composition.
  std::vector<std::string> unsupportedBeforeComposition() const;
};
using MaterialBindings = std::vector<MaterialBinding>;

// A:M Technical Reference pp. 14–15. Within each run of inheriting files,
// apply model assignments before group assignments, preserving ties.
std::vector<std::size_t> materialOrder(const MaterialBindings &bindings);

struct ResolvedSurface {
  Surface surface;
  bool paletteColor      = true;
  bool inheritOpacity    = true;
  bool useGroupColor     = false;
  bool useGroupOpacity   = false;
  bool checkTransparency = false;
  bool previewRefraction = false;
  bool previewDensity    = false;
  bool appliedGroupShading = false;

  void apply(const Mesh &mesh, const Triangle &triangle, Color &rgb,
             float &opacity) const;
  void checkTransparentEffects(float opacity,
                               std::set<std::string_view> &omitted) const;
};
ResolvedSurface resolveMaterial(const MaterialBinding &binding,
                                const ResolvedSurface *input = nullptr,
                                const GroupShading *group    = nullptr);

// Modern tagged MATERIALFILE, one constant ATTRIBUTE. Complex material trees
// are rejected, never flattened by accidentally taking their first attribute.
Material parseMaterial(std::string source, const Limits &limits = Limits());

struct SurfaceLight {
  Vec3 direction{{0, 0, 1}};  // Unit vector from the sample toward the light.
  Color color{{1, 1, 1}};     // Linear RGB.
  double intensity = 1;
};
// Local illumination only. Specular width is an explicit preview model, not
// a claim of the proprietary Hash highlight distribution. Returns linear RGB.
Color shadeSurface(const Surface &surface, const Color &diffuse,
                   const Vec3 &normal, const Vec3 &view,
                   const std::vector<SurfaceLight> &lights, double ambient,
                   double master);
}  // namespace otam
