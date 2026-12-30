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
}  // namespace
int main() {
  using namespace otglb;
  try {
    checkTransparencyOrder();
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
    std::cout << "Live scene hierarchy, perspective, cancellation and capacity "
                 "checks passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
