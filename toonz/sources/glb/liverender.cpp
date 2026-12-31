#include "liverender.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace otglb {
namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
std::array<double, 6> multiply(const std::array<double, 6> &a,
                               const std::array<double, 6> &b) {
  return {{a[0] * b[0] + a[1] * b[3], a[0] * b[1] + a[1] * b[4],
           a[0] * b[2] + a[1] * b[5] + a[2], a[3] * b[0] + a[4] * b[3],
           a[3] * b[1] + a[4] * b[4], a[3] * b[2] + a[4] * b[5] + a[5]}};
}

using Point  = std::array<double, 3>;
using Affine = std::array<double, 6>;
constexpr Affine identity{{1, 0, 0, 0, 1, 0}};
Point difference(Point a, const Point &b) {
  for (int k = 0; k < 3; ++k) a[k] -= b[k];
  return a;
}
struct OcclusionScope {
  std::shared_ptr<LiveOcclusionGroup> group;
  const RenderScene *camera = nullptr;
  Point origin{};
  double footprint = 0;
  bool perspective = false;
  double lo = std::numeric_limits<double>::max(), hi = -lo;

  void prepare(const RenderScene &scene, const ProjectedVertex &v) {
    if (camera) {
      require(camera->depthSpace == scene.depthSpace,
              "Live SSAO requires a common camera and projection");
      return;
    }
    camera        = &scene;
    const auto &u = scene.unprojectPoint;
    require(bool(u), "Live SSAO needs model camera data. Use Preview");
    origin = u(v);
    // Derive the projection from the same inverse map as the software
    // renderer. Standalone GLB and native columns encode depth differently.
    const Point p = u({0, 0, 1}), q = u({0, 0, 2});
    const auto a             = difference(u({1, 0, 1}), p);
    const auto b             = difference(u({0, 1, 1}), p);
    const auto c             = difference(q, p);
    const auto a2            = difference(u({1, 0, 2}), q);
    const double determinant = a[0] * (b[1] * c[2] - b[2] * c[1]) +
                               a[1] * (b[2] * c[0] - b[0] * c[2]) +
                               a[2] * (b[0] * c[1] - b[1] * c[0]);
    require(std::isfinite(determinant) && determinant != 0,
            "Live SSAO cannot invert this camera. Use Preview");
    const double width = std::hypot(a[0], a[1], a[2]);
    perspective        = std::hypot(a2[0], a2[1], a2[2]) < .75 * width;
    footprint          = std::copysign(width, determinant);
  }

  void store(LiveOcclusionVertex &out, const ProjectedVertex &v,
             const Affine &a, const SurfaceSample &sample,
             const EnvironmentColor &color) const {
    const auto point = difference(
        camera->unprojectPoint({a[0] * v.x + a[1] * v.y + a[2],
                                a[3] * v.x + a[4] * v.y + a[5], v.depth}),
        origin);
    for (int k = 0; k < 3; ++k) {
      out.world[k] = float(point[k]);
      const float local =
          sample.ambient[k] < 0 ? sample.local[k] : sample.ambient[k];
      // The difference contains diffuse IBL. Reflections are still pending.
      out.ambient[k] = std::clamp(local + (color[k] - sample.local[k]), 0.f,
                                  std::max(0.f, color[k]));
      require(std::isfinite(out.world[k]) && std::isfinite(out.ambient[k]),
              "Invalid Live SSAO surface");
    }
    out.world[3] = float(footprint / (perspective ? v.depth : 1.0));
    require(std::isfinite(out.world[3]) && out.world[3] != 0,
            "Invalid Live SSAO projection");
  }
};
void append(LiveFrame &out, const RenderScene &scene,
            const std::array<double, 6> &affine, std::array<float, 4> scale,
            std::size_t &count, unsigned depth, const int *canceled,
            const std::atomic<bool> *obsolete, OcclusionScope *scope = nullptr,
            const Affine &placement = identity, bool previewSsao = false) {
  require(depth < 64, "Live Render group nesting exceeds 64");
  if ((canceled && *canceled) || (obsolete && obsolete->load())) return;
  const bool previewModel =
      previewSsao &&
      (scene.sharedDepth || (!scene.triangles.empty() && !scene.texture));
  if (!scope && (scene.ambientOcclusion || previewModel)) {
    auto settings = scene.ambientOcclusion.value_or(AmbientOcclusion{});
    // Viewer-only preview follows the model's scale. A saved SSAO node
    // always wins, including its radius, sampling quality and output mode.
    if (!scene.ambientOcclusion && scene.worldBounds) {
      const auto &b   = *scene.worldBounds;
      settings.radius = std::clamp(
          .06 * std::max({b[3] - b[0], b[4] - b[1], b[5] - b[2]}), 0., 10000.);
    }
    require(settings.radius >= 0 && settings.radius <= 10000 &&
                settings.strength >= 0 && settings.strength <= 1 &&
                settings.bias >= 0 && settings.bias <= .99 &&
                settings.smoothing >= 0 && settings.smoothing <= 2 &&
                settings.taps >= 1 && settings.taps <= 48,
            "Invalid Live SSAO settings");
    OcclusionScope local;
    local.group           = std::make_shared<LiveOcclusionGroup>();
    local.group->settings = settings;
    local.group->first    = out.batches.size();
    local.group->affine   = affine;
    std::size_t remaining = (LiveFrame::MaxVertices - count) / 3;
    for (const auto &source : depthSources(scene, canceled)) {
      require(source.scene->triangles.size() <= remaining,
              "Live Render exceeds the 500000 triangle budget");
      remaining -= source.scene->triangles.size();
      if ((canceled && *canceled) || (obsolete && obsolete->load())) return;
      // Normalize once over every model in this depth space so that
      // overlapping batches retain the same order in both GPU passes.
      for (const auto &t : source.scene->triangles)
        for (const auto &v : t.vertices) {
          require(std::isfinite(v.x) && std::isfinite(v.y) &&
                      std::isfinite(v.depth),
                  "Non-finite Live SSAO vertex");
          local.lo = std::min(local.lo, v.depth);
          local.hi = std::max(local.hi, v.depth);
        }
    }
    append(out, scene, affine, scale, count, depth, canceled, obsolete, &local,
           identity);
    if ((canceled && *canceled) || (obsolete && obsolete->load())) return;
    local.group->count = out.batches.size() - local.group->first;
    return;
  }
  require(!scope || scene.layers.size() <= 1 || scene.sharedDepth,
          "Live SSAO requires Shared Depth on merged models. Use Preview");
  require(scope || !scene.sharedDepth || scene.layers.empty(),
          "Shared Depth groups need Live Render SSAO or Preview");
  require(!scene.toonLine, "Toon Line uses the software renderer; use Preview");
  // This path only evaluates surface callbacks at vertices. A brush stroke
  // entirely inside a face must never disappear when Live Render is enabled.
  require(!scene.paint,
          "Patch Painter uses the normal Viewer. Use Preview for shading.");
  for (int k = 0; k < 3; ++k)
    scale[k] = 1 - (1 - scale[k]) * (1 - scene.colorScale[k]);
  scale[3] *= scene.colorScale[3];
  out.warnings.insert(out.warnings.end(), scene.warnings.begin(),
                      scene.warnings.end());
  for (const auto &layer : scene.layers) {
    if (!layer.scene) continue;
    require(!scope || !layer.scene->ambientOcclusion,
            "Nested Live SSAO is unsupported. Use Preview");
    append(out, *layer.scene, multiply(affine, layer.affine), scale, count,
           depth + 1, canceled, obsolete, scope,
           scope ? multiply(placement, layer.affine) : identity, previewSsao);
  }
  if (scene.triangles.empty()) return;
  require(scene.triangles.size() <= (LiveFrame::MaxVertices - count) / 3,
          "Live Render exceeds the 500000 triangle budget");
  count += scene.triangles.size() * 3;
  LiveBatch batch;
  if (scope) {
    require(scale[3] == 1, "Live SSAO needs opaque models. Use Preview");
    scope->prepare(scene, scene.triangles.front().vertices.front());
    batch.occlusion = scope->group;
    batch.occlusionVertices.resize(scene.triangles.size() * 3);
  }
  batch.affine     = affine;
  batch.colorScale = scale;
  require(!scene.wireframe, "Live Render wireframe requires the normal viewer");
  batch.wireframe     = scene.wireframe;
  batch.texture       = scene.texture;
  batch.textureWidth  = scene.textureWidth;
  batch.textureHeight = scene.textureHeight;
  std::vector<EnvironmentLayer> diffuse;
  for (const auto &layer : scene.environments)
    if (layer.map) {
      if (layer.diffuseLighting)
        diffuse.push_back(layer);
      else
        batch.reflections.push_back(layer);
    }
  require(batch.reflections.size() <= LiveFrame::MaxReflections,
          "Live Render supports at most four reflection environments per "
          "source; use Preview");
  double lo = std::numeric_limits<double>::max(), hi = -lo;
  if (scope) {
    lo = scope->lo;
    hi = scope->hi;
  } else
    for (const auto &t : scene.triangles)
      for (const auto &v : t.vertices) {
        require(
            std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.depth),
            "Non-finite Live Render vertex");
        lo = std::min(lo, v.depth);
        hi = std::max(hi, v.depth);
      }
  // Pack opaque faces from the front and transparent faces from the back.
  // Only depth and arrival order need sorting, never a second vertex buffer.
  std::vector<std::pair<double, std::size_t>> transparent;
  batch.vertices.resize(scene.triangles.size() * 3);
  for (std::size_t i = 0; i < scene.triangles.size(); ++i) {
    if ((i & 255) == 0 &&
        ((canceled && *canceled) || (obsolete && obsolete->load())))
      return;
    const auto &t = scene.triangles[i];
    require(!scope || (t.toonSurface && !t.textured),
            "Live SSAO supports solid model surfaces. Use Preview for "
            "ink, visible emitters and drawing planes");
    LiveVertex triangle[3]{};
    bool opaque      = !t.textured;
    double meanDepth = 0;
    require(!t.textured || (batch.texture && batch.textureWidth > 0 &&
                            batch.textureHeight > 0),
            "Live Render image plane has no texture");
    for (int j = 0; j < 3; ++j) {
      const auto &p = t.vertices[j];
      auto &v       = triangle[j];
      std::array<double, 3> bary{};
      bary[j] = 1;
      SurfaceSample s;
      const bool surface = scene.surfaceShader && i < scene.surfaceCount;
      if (surface) {
        s = scene.surfaceShader(i, bary);
        if (s.ambient[0] < 0) s.ambient = t.ambient;
      } else {
        s.diffuse = {{0, 0, 0}};
        s.ambient = t.ambient;
        ColorPixel c{t.color[0], t.color[1], t.color[2], 1};
        if (scene.sampleShader) c = scene.sampleShader(i, bary);
        s.alpha = c.alpha;
        if (c.alpha > 0)
          s.local = {{srgbToLinear(c.r / c.alpha), srgbToLinear(c.g / c.alpha),
                      srgbToLinear(c.b / c.alpha)}};
      }
      const auto color = shadeEnvironment(s.local, s.normal, s.view, diffuse, 0,
                                          0, 0, s.diffuse, s.diffuseFalloff);
      v.position[0]    = float(p.x);
      v.position[1]    = float(p.y);
      v.position[2] = hi > lo ? float(1 - 2 * (p.depth - lo) / (hi - lo)) : 0;
      const bool perspective =
          scope ? scope->perspective
                : (surface && scene.surfacePerspective) ||
                      (t.textured && scene.texturePerspective);
      v.position[3] = perspective ? float(1 / p.depth) : 1;
      require(std::isfinite(v.position[3]) && v.position[3] > 0,
              "Invalid Live Render perspective depth");
      if (scope) {
        require(s.alpha == 1, "Live SSAO needs opaque materials. Use Preview");
        scope->store(batch.occlusionVertices[i * 3 + j], p, placement, s,
                     color);
      }
      for (int k = 0; k < 3; ++k) {
        v.normal[k] = float(s.normal[k]);
        v.view[k]   = float(s.view[k]);
        v.color[k]  = color[k];
      }
      v.color[3]      = s.alpha;
      v.reflection[0] = s.distanceFalloff > 0 ? 0 : float(s.reflectivity);
      v.reflection[1] = float(s.blend);
      v.reflection[2] = surface ? 1 : 0;
      v.uv[0]         = t.textured ? float(t.uv[j][0]) : -1;
      v.uv[1]         = t.textured ? float(t.uv[j][1]) : -1;
      opaque &= s.alpha == 1;
      meanDepth += p.depth / 3;
      std::array<float, sizeof(LiveVertex) / sizeof(float)> values;
      std::memcpy(values.data(), &v, sizeof(v));
      for (float value : values)
        require(std::isfinite(value), "Non-finite Live Render surface");
    }
    if (opaque) {
      std::copy_n(triangle, 3, batch.vertices.data() + batch.opaqueVertices);
      batch.opaqueVertices += 3;
    } else {
      transparent.emplace_back(meanDepth, transparent.size());
      std::copy_n(triangle, 3, batch.vertices.end() - 3 * transparent.size());
    }
  }
  if ((canceled && *canceled) || (obsolete && obsolete->load())) return;
  // The arrival index breaks equal-depth ties in source order. Convert the
  // reversed source slots to draw order one cycle at a time, marking each
  // consumed slot with n. No need to shade a vertex twice.
  std::sort(transparent.begin(), transparent.end());
  const auto n = transparent.size();
  auto *faces  = batch.vertices.data() + batch.opaqueVertices;
  for (std::size_t i = 0; i < n; ++i) {
    if (transparent[i].second == n) continue;
    auto slot = i;
    for (;;) {
      const auto from          = n - 1 - transparent[slot].second;
      transparent[slot].second = n;
      if (from == i) break;
      std::swap_ranges(faces + 3 * slot, faces + 3 * (slot + 1),
                       faces + 3 * from);
      slot = from;
    }
  }
  out.batches.push_back(std::move(batch));
}
}  // namespace
LiveFrame prepareLiveFrame(const RenderScene &scene, const int *canceled,
                           const std::atomic<bool> *obsolete,
                           bool previewSsao) {
  LiveFrame frame;
  std::size_t count = 0;
  append(frame, scene, {{1, 0, 0, 0, 1, 0}}, {{0, 0, 0, 1}}, count, 0, canceled,
         obsolete, nullptr, identity, previewSsao);
  if ((canceled && *canceled) || (obsolete && obsolete->load())) return {};
  return frame;
}

}  // namespace otglb
