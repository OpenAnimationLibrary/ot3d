#include "amsculptbrush.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace otam;

void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}

Model fixture() {
  return parse(R"(<MODELFILE>
ProductVersion=19.5
<MODEL>
<MESH>
<SPLINE>
262145 0 1 0 0 0 . .
262145 0 2 2 0 0 15 20 2 30 -25 -1
262145 0 3 4 0 0 . .
</SPLINE>
<SPLINE>
262145 1 22 2 0 0 1 10 5 3
262145 0 4 2 2 0 . .
</SPLINE>
<SPLINE>
262161 1 5 0.5 1
262145 0 6 1 0 2 . .
</SPLINE>
<PATCHES>
24 1 2 4 6
</PATCHES>
</MESH>
</MODEL>
</MODELFILE>
)")
      .models.front();
}

void testFootprint() {
  const std::vector<std::pair<Id, Vec3>> projected{{1, {40, 20, -520}},
                                                   {2, {40, 20, -500}},
                                                   {3, {43, 20, -502}},
                                                   {4, {50, 20, -500}},
                                                   {5, {41, 20, -490}}};
  auto hit = sculptFootprint(projected, 40, 20, 10, 0.5, false, 2);
  check(hit.depth == -500 && hit.weights.size() == 2 &&
            hit.weights.at(2) == 0.5 &&
            std::abs(hit.weights.at(3) - 0.25) < 1e-12,
        "Screen picking, front tie or scaled depth falloff failed");
  hit = sculptFootprint(projected, 40, 20, 10, 1, false, 1, true);
  check(hit.depth == -500 && hit.weights.size() == 2 &&
            std::abs(hit.weights.at(3) - 0.5) < 1e-12,
        "Perspective scaling must use the unscaled anchor depth");
  hit = sculptFootprint(projected, 40, 20, 10, 2, true);
  check(hit.depth == -500 && hit.weights.size() == 4 &&
            hit.weights.at(1) == 1 && hit.weights.at(2) == 1 &&
            hit.weights.at(3) == sculptFalloff(3, 10),
        "Through should ignore depth and clamp strength");
  check(sculptFootprint(projected, 40, 20, 10, -1, true).weights.empty() &&
            sculptFootprint(projected, 60, 20, 10, 1, false).weights.empty(),
        "Negative strength or a boundary-only hit produced a stroke");
}

void testGrab() {
  const auto start  = fixture();
  const auto result = sculptStroke(start, {}, {{2, 0.5}, {5, 1}, {22, 1}},
                                   SculptBrush::Grab, {2, 0, 0}, 0);
  check(result.offsets.size() == 1 && result.offsets.at(2) == Vec3{1, 0, 0},
        "Grab should move only the shared head, once");
  check(result.bias.size() == 2 && result.bias.at(22)[0] == 0 &&
            result.bias.at(22)[1] < 0,
        "Only connected, moved handles should change");
  auto posed = start;
  applySculpt(posed, result);
  const auto &bias = posed.points[1].bias;
  check(bias[0] == 15 && bias[1] == 20 && bias[3] == 30 && bias[4] == -25 &&
            std::abs(bias[2] - 2 * std::sqrt(2.0 / 3.0)) < 1e-10 &&
            std::abs(bias[5] + std::sqrt(2.0)) < 1e-10,
        "Compensation should preserve angles and handle signs");
  check(start.points[1].position[0] == 2 &&
            start.points[5].position != posed.points[5].position,
        "Brush changed the source or left a stale spline hook");
  const auto restore =
      sculptStroke(posed, result, {{2, 1}}, SculptBrush::Restore, {}, 1);
  check(restore.offsets.empty() && restore.bias.empty(),
        "Restore left a displacement or compensation behind");
  const auto shift = sculptStroke(start, {}, {{1, 1}, {2, 1}, {3, 1}, {4, 1}},
                                  SculptBrush::Grab, {1, 2, 3}, 0);
  check(shift.bias.empty(), "Rigid translation must preserve bias");
}

void testBias() {
  auto start = fixture();
  auto posed = start;
  applySculpt(posed,
              sculptStroke(start, {}, {{2, 1}}, SculptBrush::Bias, {}, -1));
  const auto before = previewMesh(start, {}, 2);
  const auto after  = previewMesh(posed, {}, 2);
  check(before.triangles.size() == 8 && after.triangles.size() == 8 &&
            before.triangles[0].vertices != after.triangles[0].vertices,
        "A bias-only stroke failed to deform the preview patch");

  start.points[1].bias[2] = 0;
  start.points[3].bias[5] = 80;
  const auto bias =
      sculptStroke(start, {}, {{2, 1}, {5, 1}}, SculptBrush::Bias, {}, 1);
  check(bias.offsets.empty() && bias.bias.size() == 2 &&
            bias.bias.at(2) == std::array<double, 2>{0, -1} &&
            bias.bias.at(22) == std::array<double, 2>{0, 20},
        "Bias must preserve zero handles, limit magnitude and skip hooks");
  applySculpt(start, bias);
  const auto next =
      sculptStroke(start, bias, {{2, 1}}, SculptBrush::Bias, {}, -1);
  check(next.bias.size() == 1 && next.bias.at(22)[1] == -30,
        "A second stroke should use the current posed magnitude");
}

void testSmooth() {
  auto start = fixture();
  const auto smooth =
      sculptStroke(start, {}, {{1, 1}, {2, 1}}, SculptBrush::Smooth, {}, 1);
  check(smooth.offsets.size() == 1 &&
            smooth.offsets.at(2) == Vec3{0, 1.0 / 3.0, 0},
        "Smooth must use attached neighbors and protect free ends");
  start.points[3].flags &= ~1u;
  const auto pinned =
      sculptStroke(start, {}, {{2, 1}}, SculptBrush::Smooth, {}, 1);
  check(pinned.offsets.empty(), "Smooth moved a peaked crossing");
  const auto grab =
      sculptStroke(start, {}, {{2, 1}}, SculptBrush::Grab, {2, 0, 0}, 0);
  check(!grab.bias.count(22) && grab.bias.at(2)[1] == 0,
        "Peaked and collapsed handles must be left alone");

  start.splines.front().closed = true;
  const auto closed =
      sculptStroke(start, {}, {{1, 1}}, SculptBrush::Smooth, {}, 1);
  check(closed.offsets.at(1) == Vec3{1.5, 0, 0} && closed.bias.at(1)[0] > 0,
        "Smooth missed the closing segment");
}

}  // namespace

int main() {
  try {
    check(sculptFalloff(0, 10) == 1 && sculptFalloff(5, 10) == 0.5 &&
              sculptFalloff(10, 10) == 0 && sculptFalloff(20, 10) == 0 &&
              sculptFalloff(1, 0) == 0 &&
              sculptFalloff(std::numeric_limits<double>::quiet_NaN(), 1) == 0,
          "Unexpected brush falloff");
    testFootprint();
    testGrab();
    testBias();
    testSmooth();
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
