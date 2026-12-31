#pragma once

#include "glbrenderer.h"

#include <cmath>
#include <stdexcept>

namespace otglb {

inline void validateWhiteRender(const WhiteRender &style) {
  if (!std::isfinite(style.strength) || style.strength < 0 ||
      style.strength > 1 || style.lighting < WhiteRender::Studio ||
      style.lighting > WhiteRender::Uniform)
    throw std::runtime_error("Invalid White Render parameters");
  for (float v : style.tint)
    if (!std::isfinite(v) || v < 0 || v > 1)
      throw std::runtime_error("Invalid White Render tint");
}

// Matte replacement is evaluated at the surface, in linear light. Keep
// coverage and the diffuse ambient contribution independent of the color.
// Native lights are world-relative, GLB Model also supports camera lights.
inline void applyWhiteRender(SurfaceSample &s, const WhiteRender &style,
                             const EnvironmentDirection &cameraNormal,
                             const LightingRig *rig,
                             const EnvironmentDirection &position,
                             double defaultLight, double defaultAmbient,
                             bool cameraLights) {
  const float mix = style.strength;
  if (mix <= 0) return;
  EnvironmentColor energy{{1, 1, 1}}, ambient = energy;
  if (style.lighting == WhiteRender::Studio) {
    const auto lambert = [&](double x, double y, double z) {
      const double d =
          x * cameraNormal[0] + y * cameraNormal[1] + z * cameraNormal[2];
      return std::max(0.0, d) / std::sqrt(x * x + y * y + z * z);
    };
    ambient.fill(.54f);
    energy.fill(float(.54 + .43 * lambert(-.57, .81, .46) +
                      .115 * lambert(.73, .29, .32)));
  } else if (style.lighting == WhiteRender::Scene) {
    if (rig && !rig->preserveDefaultLighting) {
      ambient.fill(float(rig->ambient +
                         (rig->includeDefaultLighting ? defaultAmbient : 0)));
      energy.fill(float(rig->ambient +
                        (rig->includeDefaultLighting ? defaultLight : 0)));
      for (const auto &light : rig->lights) {
        const auto &normal =
            cameraLights && !light.point && !light.worldDirection ? cameraNormal
                                                                  : s.normal;
        const double d = light.diffuse(normal, position);
        for (int k = 0; k < 3; ++k)
          energy[k] += float(d * srgbToLinear(light.color[k]));
      }
      for (int k = 0; k < 3; ++k) {
        energy[k]  = float(std::max(0.f, energy[k]) * rig->master);
        ambient[k] = std::min(energy[k], float(ambient[k] * rig->master));
      }
    } else {
      energy.fill(float(defaultLight));
      ambient.fill(float(defaultAmbient));
    }
  }

  auto original        = s.local;
  auto originalAmbient = s.ambient[0] < 0 ? s.local : s.ambient;
  // Resolve environment effects for the original side of the mix only.
  // The matte side can receive diffuse IBL but cannot reflect a panorama.
  if (rig && !rig->environments.empty()) {
    if (mix < 1) {
      auto view      = s.view;
      const double l = std::hypot(view[0], view[1], view[2]);
      if (l > 0)
        for (auto &v : view) v /= l;
      original = shadeEnvironment(s.local, s.normal, view, rig->environments,
                                  s.reflectivity, s.blend, s.distanceFalloff,
                                  s.diffuse, s.diffuseFalloff);
    }
    float retained = 1;
    for (const auto &layer : rig->environments) {
      if (!layer.map) continue;
      if (!layer.diffuseLighting) {
        const double r = layer.overrideMaterial  ? layer.reflectivity
                         : s.distanceFalloff > 0 ? 0
                                                 : s.reflectivity;
        retained *=
            float(1 - r * (layer.overrideMaterial ? layer.blend : s.blend));
        continue;
      }
      const auto n = layer.direction(s.normal);
      if (style.lighting == WhiteRender::Scene) {
        const auto e = layer.map->irradiance(n);
        for (int k = 0; k < 3; ++k) {
          energy[k] += e[k] * layer.gain[k];
          ambient[k] += e[k] * layer.gain[k];
        }
      }
      if (mix < 1) {
        const auto e = layer.map->irradiance(n, s.diffuseFalloff);
        for (int k = 0; k < 3; ++k)
          originalAmbient[k] += s.diffuse[k] * layer.gain[k] * e[k];
      }
    }
    for (auto &v : originalAmbient) v *= retained;
  }
  for (int k = 0; k < 3; ++k) {
    s.local[k] = (1 - mix) * original[k] + mix * style.tint[k] * energy[k];
    s.ambient[k] =
        (1 - mix) * originalAmbient[k] + mix * style.tint[k] * ambient[k];
  }
  s.illumination = (1 - mix) * (s.illumination < 0 ? 1 : s.illumination) +
                   mix * lightLuminance(energy[0], energy[1], energy[2]);
  s.reflectivity = s.blend = s.distanceFalloff = 0;
  s.diffuse                                    = style.tint;
}

}  // namespace otglb
