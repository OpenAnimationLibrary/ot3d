#include "liverender.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
void checkTransparencyOrder() {
  using namespace otglb;
  RenderScene scene;
  scene.textureWidth = scene.textureHeight = 1;
  scene.texture = std::make_shared<const std::vector<ColorPixel>>(
      1, ColorPixel{1, 0, 0, 1});
  // Include ties, a difference lost at float precision, and an opaque
  // textured face which must stay in the transparent pass.
  const std::array<double, 8> depth{{1 + 1e-10, 4, 2, 1, 2, 1, 3, .5}};
  for (std::size_t i = 0; i < depth.size(); ++i) {
    RenderTriangle t{};
    t.textured = i == 4;
    for (int j = 0; j < 3; ++j) {
      t.vertices[j] = {double(i), double(j), depth[i]};
      t.uv[j]       = {{.5, j / 2.}};
    }
    scene.triangles.push_back(t);
  }
  std::size_t calls  = 0;
  scene.sampleShader = [&](std::size_t i, const std::array<double, 3> &bary) {
    ++calls;
    const bool opaque = i == 1 || i == 4 || i == 6;
    return ColorPixel{0, 0, 0, opaque || bary[2] == 0 ? 1.f : .5f};
  };
  const auto live = prepareLiveFrame(scene);
  check(live.batches.size() == 1 && calls == 3 * depth.size(),
        "Live Render evaluated a vertex more than once");
  const auto &batch = live.batches.front();
  check(batch.vertices.size() == calls && batch.opaqueVertices == 6,
        "incorrect opaque/transparent boundary");
  std::size_t index = 0;
  for (int id : {1, 6, 7, 3, 5, 0, 2, 4})
    for (int j = 0; j < 3; ++j) {
      const auto &v = batch.vertices[index++];
      check(v.position[0] == id && v.position[1] == j &&
                v.uv[1] == (id == 4 ? j / 2.f : -1.f),
            "Live Render changed transparent order or corner attributes");
    }
}

void checkOcclusion() {
  using namespace otglb;
  auto source            = std::make_shared<RenderScene>();
  source->unprojectPoint = [](const ProjectedVertex &p) {
    return EnvironmentDirection{{p.x / p.depth, p.y / p.depth, -2 / p.depth}};
  };
  source->worldBounds = {{-2, 0, 0, 8, 1, 1}};
  RenderTriangle t{};
  t.toonSurface = true;
  t.vertices    = {{{0, 0, .5}, {1, 0, 1}, {0, 1, 2}}};
  t.color       = {{1, .5f, .25f}};
  t.ambient     = {{.4f, 0, 0}};
  source->triangles.push_back(t);
  auto plain = prepareLiveFrame(*source);
  check(
      !plain.batches[0].occlusion && plain.batches[0].occlusionVertices.empty(),
      "SSAO was active by default");

  // A Viewer-only toggle must work without an SSAO node, even below an
  // affine. It must never edit the original scene or merge unrelated views.
  RenderScene over;
  over.layers        = {{source, {{2, 0, 3, 0, 2, 7}}}, {source}};
  const auto preview = prepareLiveFrame(over, nullptr, nullptr, true);
  const auto &batch  = preview.batches.front();
  check(!source->ambientOcclusion && batch.occlusion &&
            batch.occlusion != preview.batches.back().occlusion &&
            batch.occlusion->affine[2] == 3 &&
            std::abs(batch.occlusion->settings.radius - .6) < 1e-6,
        "SSAO preview merged layers or lost placement/size");
  check(batch.vertices.at(0).position[3] == 2 &&
            batch.occlusionVertices.at(0).world[3] == 2 &&
            batch.occlusionVertices.at(2).world[3] == .5 &&
            batch.occlusionVertices.at(2).world[2] == 3,
        "Live SSAO lost perspective positions");
  check(batch.occlusionVertices.at(0).ambient[0] == .4f &&
            batch.occlusionVertices.at(0).ambient[1] == 0,
        "Live SSAO lost the ambient contribution");

  auto merged         = std::make_shared<RenderScene>(over);
  merged->sharedDepth = true;
  RenderScene node;
  node.layers.push_back({merged});
  node.ambientOcclusion.emplace();
  node.ambientOcclusion->radius = .75;
  node.ambientOcclusion->taps   = 48;
  auto group = prepareLiveFrame(node, nullptr, nullptr, true);
  check(group.batches[0].occlusion == group.batches[1].occlusion &&
            group.batches[0].occlusion->count == 2 &&
            group.batches[0].occlusion->settings.radius == .75 &&
            group.batches[0].occlusion->settings.taps == 48 &&
            group.batches[0].occlusionVertices.at(0).world[0] == 6,
        "Explicit SSAO lost its settings, shared camera or placement");

  auto rejects = [&](const char *reason) {
    bool rejected = false;
    try {
      prepareLiveFrame(node);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    check(rejected, reason);
  };
  merged->sharedDepth = false;
  rejects("Live SSAO silently combined layered models");
  merged->sharedDepth     = true;
  auto other              = std::make_shared<RenderScene>(*source);
  merged->layers[1].scene = other;
  other->depthSpace       = {99};
  rejects("Live SSAO compared incompatible depths");
  other->depthSpace.clear();
  other->colorScale[3] = .5f;
  rejects("Live SSAO ignored non-opaque column");
  other->colorScale[3] = 1;
  other->sampleShader  = [](std::size_t, const std::array<double, 3> &) {
    return ColorPixel{.25f, 0, 0, .25f};
  };
  rejects("Live SSAO ignored a transparent surface");
  other->sampleShader         = {};
  node.ambientOcclusion->taps = 49;
  rejects("Live SSAO ignored invalid settings");
  int cancel = 1;
  check(prepareLiveFrame(node, &cancel).batches.empty(),
        "Live SSAO ignored cancel");
}
}  // namespace
int main() {
  using namespace otglb;
  try {
    checkTransparencyOrder();
    checkOcclusion();
    auto scene = std::make_shared<RenderScene>();
    RenderTriangle t{};
    t.vertices = {{{-1, -1, .5}, {1, -1, 1}, {0, 1, 2}}};
    scene->triangles.push_back(t);
    scene->surfaceCount       = 1;
    scene->surfacePerspective = true;
    scene->surfaceShader      = [](std::size_t, const std::array<double, 3> &) {
      SurfaceSample s;
      s.local        = {{.1f, .2f, .3f}};
      s.view         = {{0, 0, 100}};
      s.reflectivity = .5;
      s.blend        = 1;
      return s;
    };
    const auto live = prepareLiveFrame(*scene);
    check(live.batches.size() == 1 && live.batches[0].vertices.size() == 3,
          "live surface missing");
    check(live.batches[0].vertices[0].position[3] == 2 &&
              live.batches[0].vertices[2].position[3] == .5,
          "live perspective interpolation lost reciprocal depth");
    RenderScene parent;
    parent.layers.push_back({scene, {{2, 0, 3, 0, 2, 4}}});
    parent.colorScale[3] = .25;
    const auto group     = prepareLiveFrame(parent);
    check(group.batches[0].affine[2] == 3 &&
              group.batches[0].colorScale[3] == .25,
          "live group lost source placement/opacity");
    RenderScene artwork;
    auto plane     = t;
    plane.textured = true;
    plane.uv       = {{{{0, 0}}, {{1, 0}}, {{0, 1}}}};
    artwork.triangles.push_back(plane);
    artwork.texturePerspective = true;
    artwork.textureWidth = artwork.textureHeight = 1;
    artwork.texture = std::make_shared<const std::vector<ColorPixel>>(
        1, ColorPixel{1, 0, 0, 1});
    const auto liveArtwork = prepareLiveFrame(artwork);
    check(liveArtwork.batches[0].vertices[0].position[3] == 2 &&
              liveArtwork.batches[0].vertices[2].position[3] == .5,
          "spatial drawing lost GPU perspective texture interpolation");
    std::atomic<bool> obsolete{true};
    check(prepareLiveFrame(*scene, nullptr, &obsolete).batches.empty(),
          "obsolete preparation escaped");
    t.vertices[0].x     = std::numeric_limits<double>::infinity();
    scene->triangles[0] = t;
    bool rejected       = false;
    try {
      prepareLiveFrame(*scene);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    check(rejected, "non-finite GPU geometry accepted");
    scene->triangles[0].vertices[0].x = -1;
    scene->triangles.resize(LiveFrame::MaxVertices / 3 + 1,
                            scene->triangles[0]);
    rejected = false;
    try {
      prepareLiveFrame(*scene);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    check(rejected, "GPU triangle capacity silently truncated");
    std::cout
        << "Live scene hierarchy, SSAO, perspective, cancellation and capacity "
           "checks passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
