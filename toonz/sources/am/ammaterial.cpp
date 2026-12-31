#include "ammaterial.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace otam {
namespace {
constexpr char refractionEffect[] = "raytraced Refraction";
constexpr char densityEffect[]    = "volumetric Density";
[[noreturn]] void fail(const std::string &message) {
  throw std::runtime_error("A:M Material: " + message);
}
std::string trim(const std::string &s) {
  auto first = s.find_first_not_of(" \r\n\t");
  return first == std::string::npos
             ? std::string()
             : s.substr(first, s.find_last_not_of(" \r\n\t") - first + 1);
}
std::map<std::string, std::string> properties(const Document &d,
                                              const SourceNode &node,
                                              bool group = false) {
  std::string source;
  auto begin = node.contentBegin;
  for (auto i : node.children) {
    source += d.source.substr(begin, d.nodes[i].begin - begin) + '\n';
    begin = d.nodes[i].end;
  }
  source += d.source.substr(begin, node.contentEnd - begin);
  std::istringstream in(source);
  std::map<std::string, std::string> result;
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty()) continue;
    auto eq = line.find('=');
    if (eq == std::string::npos) {
      if (group) continue;
      fail("invalid property record");
    }
    const auto entry =
        result.emplace(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
    if (!entry.second) {
      if (!group) fail("duplicate property");
      // Ignore only the ambiguous property in a group and keep its siblings.
      entry.first->second.clear();
    }
  }
  return result;
}
double scalar(const std::string &text, double minimum, double maximum) {
  std::istringstream in(text);
  in.imbue(std::locale::classic());
  double value;
  char extra;
  if (!(in >> value) || in >> extra || !std::isfinite(value) ||
      value < minimum || value > maximum)
    fail("invalid or out-of-range value: " + text.substr(0, 80));
  return value;
}
Color color(const std::string &text) {
  std::istringstream in(text);
  in.imbue(std::locale::classic());
  Color result;
  double value;
  for (auto &c : result) {
    if (!(in >> value) || !std::isfinite(value) || value < 0 || value > 255)
      fail("invalid color");
    c = float(value / 255.0);
  }
  std::string extra;
  if (in >> extra) fail("invalid color arity");
  return result;
}
// Shared file and group units. Reflectivity Falloff is a distance.
struct ScalarProperty {
  const char *name;
  double Surface::*member;
  double maximum, divisor = 100;
};
constexpr ScalarProperty shadingProperties[] = {
    {"DiffuseFalloff", &Surface::diffuseFalloff,
     std::numeric_limits<double>::infinity()},
    {"Ambiance", &Surface::ambiance, 100},
    {"AmbianceBlend", &Surface::ambianceBlend, 100},
    {"SpecularSize", &Surface::specularSize, 10000},
    {"SpecularIntensity", &Surface::specularIntensity, 100000},
    {"Reflectivity", &Surface::reflectivity, 100},
    {"ReflectivityFalloff", &Surface::reflectivityFalloff, 100000, 1},
    {"ReflectiveBlend", &Surface::reflectiveBlend, 100}};
double dot(const Vec3 &a, const Vec3 &b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
float linear(float v) {
  return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
}  // namespace

GroupShadingPtr readGroupShading(const Document &doc, const SourceNode &node,
                                 std::vector<std::string> &warnings) {
  const auto warn = [&] {
    const std::string message =
        "Ignored invalid or animated A:M group shading properties.";
    if (std::find(warnings.begin(), warnings.end(), message) == warnings.end())
      warnings.push_back(message);
  };
  auto values = properties(doc, node, true);
  GroupShading result;
  const auto read = [&](const std::string &key, auto assign) {
    try {
      auto value = values.find(key);
      for (auto i : node.children) {
        const auto &child = doc.nodes[i];
        if (child.name != key) continue;
        if (value != values.end() || !child.children.empty()) return warn();
        const auto props = properties(doc, child);
        if (props.size() != 1 || !props.count("Value")) return warn();
        value = values.emplace(key, props.at("Value")).first;
      }
      if (value != values.end() && value->second != "Not Set")
        assign(value->second);
    } catch (const std::runtime_error &) {
      warn();
    }
  };
  read("AmbianceColor",
       [&](const auto &v) { result.ambianceColor = color(v); });
  read("SpecularColor",
       [&](const auto &v) { result.specularColor = color(v); });
  for (const auto &p : shadingProperties)
    read(p.name, [&](const auto &v) {
      result.numbers.emplace(p.name, scalar(v, 0, p.maximum) / p.divisor);
    });
  if (!result.ambianceColor && !result.specularColor && result.numbers.empty())
    return {};
  return std::make_shared<const GroupShading>(std::move(result));
}

GroupShadingPtr overlayShading(const GroupShadingPtr &lower,
                               const GroupShadingPtr &upper) {
  if (!lower || !upper) return upper ? upper : lower;
  auto result = std::make_shared<GroupShading>(*lower);
  if (upper->ambianceColor) result->ambianceColor = upper->ambianceColor;
  if (upper->specularColor) result->specularColor = upper->specularColor;
  for (const auto &item : upper->numbers)
    result->numbers[item.first] = item.second;
  return result;
}

Material parseMaterial(std::string source, const Limits &limits) {
  const auto d = parseSource(std::move(source), "MATERIALFILE", limits);
  Material result;
  result.source              = d.source;
  result.version             = d.version;
  const SourceNode *material = nullptr;
  for (auto i : d.nodes[0].children) {
    const auto &container = d.nodes[i];
    if (container.name != "MATERIALS") continue;
    for (auto j : container.children) {
      if (d.nodes[j].name != "MATERIAL" || material)
        fail("expected exactly one MATERIAL");
      material = &d.nodes[j];
    }
  }
  if (!material) fail("missing MATERIAL");
  const auto info = properties(d, *material);
  auto name       = info.find("Name");
  if (name != info.end()) result.name = name->second;
  const SourceNode *attribute = nullptr;
  for (auto i : material->children) {
    const auto &child = d.nodes[i];
    if (child.name == "FileInfo") continue;
    if (child.name != "ATTRIBUTE" || attribute)
      fail("procedural, layered and plugin material trees are not supported (" +
           child.name + ")");
    attribute = &child;
  }
  if (!attribute) fail("missing constant ATTRIBUTE");
  auto values = properties(d, *attribute);
  // A:M writes some properties as a child with Value=, even when unanimated.
  for (auto i : attribute->children) {
    const auto &child = d.nodes[i];
    auto p            = properties(d, child);
    if (!child.children.empty() || p.size() != 1 || !p.count("Value"))
      fail("animated or structured attribute is not supported: " + child.name);
    if (!values.emplace(child.name, p.at("Value")).second)
      fail("duplicate attribute: " + child.name);
  }
  auto &s         = result.surface;
  const auto take = [&](const std::string &key) {
    auto i = values.find(key);
    if (i == values.end()) return std::optional<std::string>();
    if (i->second != "Not Set") result.authored.insert(key);
    auto value = i->second;
    values.erase(i);
    // Technical Reference pp. 14–15. Treat a known, explicitly unset
    // property exactly like an omitted one, after checking for duplicates.
    if (value == "Not Set") return std::optional<std::string>();
    return std::optional<std::string>(std::move(value));
  };
  for (auto entry : {std::make_pair("DiffuseColor", &s.diffuse),
                     std::make_pair("AmbianceColor", &s.ambianceColor),
                     std::make_pair("SpecularColor", &s.specularColor)})
    if (auto value = take(entry.first)) *entry.second = color(*value);
  const auto read = [&](const char *key, double &target, double maximum,
                        double divisor = 100.0, double minimum = 0.0) {
    if (auto value = take(key))
      target = scalar(*value, minimum, maximum) / divisor;
  };
  // Technical Reference p. 16. Accept any finite, nonnegative percentage.
  for (const auto &p : shadingProperties)
    read(p.name, s.*p.member, p.maximum, p.divisor);
  read("Roughness", s.roughness, 100000);
  read("RoughnessScale", s.roughnessScale, 100000);
  read("Transparency", s.transparency, 100);
  read("Density", s.density, 100, 1);
  read("Refraction", s.refraction, 2, 1, 1);
  read("Translucency", s.translucency, 100);
  read("Radiance", s.radiance, 100000);
  if (auto value = take("Glow")) {
    if (*value != "TRUE" && *value != "FALSE") fail("invalid Glow value");
    s.glow = *value == "TRUE";
  }
  for (const auto &entry : values) {
    if (entry.first == "Name" || entry.first == "ClassName" ||
        entry.first == "Modified" || entry.first == "Expanded")
      continue;
    if ((entry.first == "IsDiffuseShader" ||
         entry.first == "IsSpecularShader") &&
        entry.second == "FALSE")
      continue;
    result.unsupported.push_back(entry.first);
  }
  if (s.roughness > 0) result.unsupported.push_back("Roughness turbulence");
  if (s.reflectivity > 0)
    result.deferred.push_back("scene reflections (Reflectivity/Falloff/Blend)");
  if (s.transparency > 0 && s.refraction != 1)
    result.unsupported.push_back(refractionEffect);
  if (s.transparency > 0 && s.density > 0)
    result.unsupported.push_back(densityEffect);
  if (s.translucency > 0)
    result.unsupported.push_back("raytraced Translucency");
  if (s.glow) result.unsupported.push_back("Glow post effect");
  if (s.radiance != 1) result.unsupported.push_back("Radiosity Radiance");
  return result;
}

std::vector<std::string> MaterialBinding::unsupportedBeforeComposition() const {
  auto result = material.unsupported;
  if (inheritUnset)
    result.erase(std::remove_if(result.begin(), result.end(),
                                [](const std::string &name) {
                                  return name == refractionEffect ||
                                         name == densityEffect;
                                }),
                 result.end());
  return result;
}

std::vector<std::size_t> materialOrder(const MaterialBindings &bindings) {
  std::vector<std::size_t> order;
  order.reserve(bindings.size());
  // Legacy file assignments and fileless overrides retain their FX order.
  for (std::size_t i = 0; i < bindings.size();) {
    if (!bindings[i].inheritUnset || bindings[i].specularOnly) {
      order.push_back(i++);
      continue;
    }
    const auto first = i;
    while (i < bindings.size() && bindings[i].inheritUnset &&
           !bindings[i].specularOnly) {
      if (bindings[i].group.empty()) order.push_back(i);
      ++i;
    }
    for (auto j = first; j < i; ++j)
      if (!bindings[j].group.empty()) order.push_back(j);
  }
  return order;
}

ResolvedSurface resolveMaterial(const MaterialBinding &binding,
                                const ResolvedSurface *input,
                                const GroupShading *group) {
  ResolvedSurface result{binding.material.surface, binding.paletteColor,
                         binding.specularOnly};
  result.previewRefraction = result.previewDensity = binding.previewUnsupported;
  if (!binding.inheritUnset || binding.specularOnly) return result;

  result.checkTransparency = true;
  const auto &set          = binding.material.authored;
  auto &s                  = result.surface;
  const bool model         = binding.group.empty();
  // A group value wins over a model file, but a group file can replace it.
  result.useGroupColor = result.useGroupOpacity = model || !input;
  if (!set.count("Transparency")) {
    result.inheritOpacity = !input || input->inheritOpacity;
    if (input) {
      s.transparency         = input->surface.transparency;
      result.useGroupOpacity = model || input->useGroupOpacity;
    }
  } else {
    result.useGroupOpacity = model;
  }
  if (binding.paletteColor || s.diffuse) {
    result.useGroupColor = model;
  } else if (input) {
    result.paletteColor  = input->paletteColor;
    result.useGroupColor = model || input->useGroupColor;
    s.diffuse            = input->surface.diffuse;
  }
  if (input) {
    const auto &prev = input->surface;
    // Each property retains the preview policy of the node that supplied it.
    if (!set.count("Refraction")) {
      s.refraction             = prev.refraction;
      result.previewRefraction = input->previewRefraction;
    }
    if (!set.count("Density")) {
      s.density             = prev.density;
      result.previewDensity = input->previewDensity;
    }
    if (!s.ambianceColor) s.ambianceColor = prev.ambianceColor;
    if (!s.specularColor) s.specularColor = prev.specularColor;
    for (const auto &p : shadingProperties)
      if (!set.count(p.name)) s.*p.member = prev.*p.member;
  }
  // Place native GROUP constants between the model and group files. Once
  // applied, a later group file must inherit overrides from the earlier file.
  result.appliedGroupShading = input && input->appliedGroupShading;
  if (group && (model || !result.appliedGroupShading)) {
    const auto accepts = [&](const char *key) {
      if (binding.overrideSpecular &&
          std::string_view(key).find("Specular") == 0)
        return false;
      return model || !set.count(key);
    };
    if (group->ambianceColor && accepts("AmbianceColor"))
      s.ambianceColor = group->ambianceColor;
    if (group->specularColor && accepts("SpecularColor"))
      s.specularColor = group->specularColor;
    for (const auto &p : shadingProperties) {
      const auto v = group->numbers.find(p.name);
      if (v != group->numbers.end() && accepts(p.name)) s.*p.member = v->second;
    }
    result.appliedGroupShading = true;
  }
  return result;
}

void ResolvedSurface::apply(const Mesh &mesh, const Triangle &triangle,
                            Color &rgb, float &opacity) const {
  if (!paletteColor && surface.diffuse &&
      !(useGroupColor && triangle.colorGroup >= 0))
    rgb = *surface.diffuse;
  if (useGroupOpacity) {
    if (triangle.patch < mesh.patchOpacity.size()) {
      const auto &group = mesh.patchOpacity[triangle.patch];
      if (group.group >= 0) {
        // Keep animated palette alpha for a group with its own style.
        if (group.group != triangle.colorGroup) opacity = group.value;
        return;
      }
    }
    if (triangle.colorGroup >= 0 && opacity != 1) return;
  }
  if (!inheritOpacity) opacity = float(1 - surface.transparency);
}

void ResolvedSurface::checkTransparentEffects(
    float opacity, std::set<std::string_view> &omitted) const {
  if (!checkTransparency || opacity >= 1) return;
  const auto report = [&](const char *effect, bool preview) {
    if (!preview)
      fail(
          std::string("cannot render ") + effect +
          "; use Supported Attributes Preview to inspect the supported subset");
    omitted.insert(effect);
  };
  if (surface.refraction != 1) report(refractionEffect, previewRefraction);
  if (surface.density > 0) report(densityEffect, previewDensity);
}

Color shadeSurface(const Surface &s, const Color &diffuse, const Vec3 &normal,
                   const Vec3 &view, const std::vector<SurfaceLight> &lights,
                   double ambient, double master) {
  Color energy{}, specular{};
  const double ndotv = dot(normal, view);
  for (const auto &light : lights) {
    const double ndotl = std::max(0.0, dot(normal, light.direction));
    // HAttrProperty's Lambert SDK example uses min(1, N.L/falloff).
    const double shade =
        ndotl > 0
            ? (s.diffuseFalloff > 0 ? std::min(1.0, ndotl / s.diffuseFalloff)
                                    : 1.0)
            : 0;
    double highlight = 0;
    if (s.specularSize > 0 && s.specularIntensity > 0 && ndotl > 0 &&
        ndotv > 0) {
      double alignment = 0;
      if (s.phong) {
        // A:M Technical Reference p. 229 and SDK Phong sample. With L and V
        // pointing away from the surface, the reflected light is 2(N.L)N - L.
        alignment = std::clamp(2 * ndotl * ndotv - dot(light.direction, view),
                               0.0, 1.0);
      } else {
        Vec3 half{};
        for (int k = 0; k < 3; ++k) half[k] = view[k] + light.direction[k];
        const double length = std::sqrt(dot(half, half));
        if (length > 1e-12) {
          for (double &v : half) v /= length;
          alignment = std::max(0.0, dot(normal, half));
        }
      }
      // Both modes use OT3D's preview width until A:M's mapping is verified.
      const double exponent = std::max(0.01, 2.0 / s.specularSize);
      highlight = s.specularIntensity * ndotl * std::pow(alignment, exponent);
    }
    for (int k = 0; k < 3; ++k) {
      energy[k] += float(shade * light.color[k] * light.intensity);
      specular[k] += float(highlight * light.color[k] * light.intensity);
    }
  }
  Color result;
  const auto &ac = s.ambianceColor ? *s.ambianceColor : diffuse;
  const auto &sc = s.specularColor ? *s.specularColor : diffuse;
  for (int k = 0; k < 3; ++k)
    result[k] = float(linear(diffuse[k]) * std::max(0.0, ambient + energy[k]) *
                          master * (1 - s.ambiance * s.ambianceBlend) +
                      linear(ac[k]) * s.ambiance +
                      linear(sc[k]) * std::max(0.0f, specular[k]) * master);
  return result;
}
}  // namespace otam
