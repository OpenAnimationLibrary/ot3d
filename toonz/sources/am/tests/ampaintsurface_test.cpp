#include "ampaintsurface.h"

#include <fstream>
#include <iostream>
#include <iterator>

namespace {
using namespace otam;

void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}

void rejects(const Model &model, int resolution = 2048) {
  try {
    makePaintLayout(model, resolution);
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("Invalid paint surface was accepted");
}

void testPad(const Model &pad) {
  const auto layout = makePaintLayout(pad);
  check(layout.resolution == 2048 && layout.islands.size() == 16,
        "SculptPad needs one island for each of its 16 patches");
  auto posed = pad;
  posed.points[6].position[2] += 3;
  const auto after = makePaintLayout(posed);
  for (std::size_t p = 0; p < layout.islands.size(); ++p) {
    const auto &island = layout.islands[p];
    check(island.patch == p && island.points == pad.patches[p].points &&
              island.uv == after.islands[p].uv,
          "Pose changed the atlas or the source identity was lost");
    const double left = 512 * (p % 4) + 2.5;
    const double top  = 512 * (p / 4) + 2.5;
    const std::vector<std::array<double, 2>> expected{{left, top},
                                                      {left + 507, top},
                                                      {left + 507, top + 507},
                                                      {left, top + 507}};
    check(island.uv.size() == expected.size(), "Wrong quad corner count");
    for (std::size_t i = 0; i < expected.size(); ++i)
      for (int axis = 0; axis < 2; ++axis)
        check(island.uv[i][axis] * layout.resolution == expected[i][axis],
              "Layout v1 changed its orientation, tile order or padding");
  }
}

void testCorners(Model pad) {
  // CP 26 is an attached occurrence of CP 1 in SculptPad.
  pad.patches = {{24, {1, 2, 7}, {}},
                 {24, {1, 2, 7, 26}, {}},
                 {24, {1, 26, 2, 7}, {}},
                 {24, {1, 2, 7, 6}, {}},
                 {1, {1, 2, 3, 7, 6}, {}}};
  for (int resolution : {1024, 4096}) {
    const auto layout = makePaintLayout(pad, resolution);
    check(layout.islands[1].uv[0] == layout.islands[1].uv[3] &&
              layout.islands[2].uv[0] == layout.islands[2].uv[1],
          "Welded triangular corners received different UVs");
    for (const auto &island : layout.islands) {
      const auto &uv = island.uv;
      check(island.points == pad.patches[island.patch].points &&
                uv.size() == island.points.size(),
            "Collapsed or five-point patch lost authored corners");
      double area = 0;
      for (std::size_t i = 0; i < uv.size(); ++i) {
        const auto &a = uv[i], &b = uv[(i + 1) % uv.size()];
        area += a[0] * b[1] - b[0] * a[1];
        for (int axis = 0; axis < 2; ++axis) {
          const auto tile    = axis ? island.patch / 3 : island.patch % 3;
          const double pixel = a[axis] * resolution;
          check(pixel >= (tile * resolution / 3) + 2.5 &&
                    pixel <= ((tile + 1) * resolution / 3) - 2.5,
                "A UV escaped the padded cell on an uneven grid");
        }
      }
      check(area > 0, "Collapsed or reversed image-space winding");
    }
  }
}

void testMappedMesh(Model pad) {
  // A collapsed straight triangle, a curved triangle, a quad and a fan.
  pad.patches           = {{24, {1, 3, 12, 26}, {}},
                           {24, {1, 2, 7}, {}},
                           {24, {1, 2, 7, 6}, {}},
                           {1, {1, 2, 8, 12, 6}, {}}};
  pad.points[0].bias[3] = 20;
  const auto layout     = makePaintLayout(pad);
  for (unsigned n : {1u, 4u}) {
    const auto mesh = previewMesh(pad, {}, n);
    check(mesh.triangles.size() == 1 + 8 * n * n, "Wrong triangle count");
    std::array<double, 4> twiceArea{};
    std::array<int, 4> corners{};
    int centers = 0;
    for (const auto &face : mesh.triangles) {
      const auto &uv     = face.patchUV;
      const auto &island = layout.islands.at(face.patch);
      const auto atlas   = atlasUV(layout, face);
      const auto &a = uv[0], &b = uv[1], &c = uv[2];
      const auto signedArea =
          (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
      check(signedArea > 0, "Collapsed or reversed triangle UVs");
      twiceArea[face.patch] += signedArea;
      for (int i = 0; i < 3; ++i) {
        if (face.patch == 3 && uv[i][0] == .5 && uv[i][1] == .5) ++centers;
        for (std::size_t j = 0; j < island.points.size(); ++j) {
          const auto &cp = pad.points.at(island.points[j] - 1);
          if (face.vertices[i] != pad.points[cp.head].position) continue;
          check(atlas[i] == island.uv[j], "Wrong image corner for CP");
          corners[face.patch] |= 1 << j;
        }
      }
    }
    check(corners == std::array<int, 4>{{15, 7, 15, 31}} && centers == 5,
          "Some corners or the pentagon's common UV center were missing");
    // The v1 pentagon is a triangle above a trapezoid with base width .625.
    check(
        twiceArea == std::array<double, 4>{{1, 1, 2, .375 + (1 + .625) * .625}},
        "Tessellation changed the area of a paint island");
  }
}

void testProjection() {
  Mesh mesh;
  Triangle face{};
  face.vertices = {{{0, 0, 0}, {1, 0, 4}, {0, 1, 0}}};
  face.patchUV  = {{{0, 0}, {1, 0}, {0, 1}}};
  face.patch    = 6;
  mesh.triangles.push_back(face);
  const auto moved = transformed(mesh, translation(2, 3, 0));
  check(moved.triangles[0].patchUV == face.patchUV, "Placement changed UVs");
  // At Z=1 each cut lies a quarter of the way from A or C toward B.
  const auto clipped = projected(moved, 0, 0, 0, 2, 1);
  using UVs          = std::array<std::array<double, 2>, 3>;
  check(
      clipped.triangles.size() == 2 && clipped.triangles[0].patch == 6 &&
          clipped.triangles[1].patch == 6 &&
          clipped.triangles[0].patchUV == UVs{{{0, 0}, {.25, 0}, {.25, .75}}} &&
          clipped.triangles[1].patchUV == UVs{{{0, 0}, {.25, .75}, {0, 1}}},
      "Near clipping distorted a patch or lost its identity");
}

void testLimits(Model pad) {
  rejects({}, 2048);
  rejects(pad, 0);
  rejects(pad, 8192);
  for (const std::vector<Id> &ids : std::vector<std::vector<Id>>{
           {1, 2, 26}, {1, 2, 26, 6}, {1, 2, 7, 99}, {1, 2, 3, 4, 5, 6}}) {
    pad.patches.back().points = ids;
    rejects(pad);
  }
  const auto first = pad.patches.front();
  pad.patches.assign(128 * 128, first);
  check(makePaintLayout(pad, 1024).islands.size() == 128 * 128,
        "Exactly fitting grid was rejected");
  pad.patches.push_back(first);
  rejects(pad, 1024);
}
}  // namespace

int main() {
  std::ifstream input(SCULPT_PAD_PATH, std::ios::binary);
  check(input.good(), "Cannot open SculptPad.mdl");
  const auto doc =
      otam::parse(std::string(std::istreambuf_iterator<char>(input), {}));
  const auto &pad = doc.models.front();
  testPad(pad);
  testCorners(pad);
  testMappedMesh(pad);
  testProjection();
  testLimits(pad);
  std::cout
      << "PASS paint surface topology, UVs, clipping, padding and limits\n";
}
