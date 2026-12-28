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
  testLimits(pad);
  std::cout << "PASS automatic paint surface topology, padding and limits\n";
}
