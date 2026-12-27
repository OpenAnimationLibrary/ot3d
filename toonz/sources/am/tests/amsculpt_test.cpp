#include "ambones.h"
#include "amfixture.h"
#include "amsculpt.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace otam;

void expect(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

template <class Function>
void rejects(Function operation) {
  try {
    operation();
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("Invalid sculpt edit or payload accepted");
}

void testKeys() {
  SculptAction action;
  SculptPose first, last;
  first.offsets[2] = {1, -2, 0};
  first.bias[3]    = {0, -0.5};
  last.offsets[2]  = {3, 0, 0};
  last.offsets[4]  = {0, 0, 2};
  last.bias[1]     = {0.25, 0};
  expect(sampleSculpt(action, 0) == SculptPose{}, "Empty track moved points");
  setSculptKey(action, 2, first);
  setSculptKey(action, 5, last);
  setSculptKey(action, 9, {});
  const auto mid = sampleSculpt(action, 3.5);
  expect(sampleSculpt(action, -1) == first && sampleSculpt(action, 5) == last &&
             mid.offsets.at(2) == Vec3{2, -1, 0} &&
             mid.offsets.at(4) == Vec3{0, 0, 1} && mid.bias.at(3)[1] == -0.25 &&
             mid.bias.at(1)[0] == 0.125 &&
             sampleSculpt(action, 7).offsets.at(2)[0] == 1.5 &&
             sampleSculpt(action, 10) == SculptPose{},
         "Sparse pose interpolation, hold or neutral key broken");
  last.offsets[4][1] = 1.0 / 3;
  setSculptKey(action, 5, last);
  expect(action.keys.size() == 3 && sampleSculpt(action, 5) == last,
         "Key replacement failed");
  const auto saved = writeSculptAction(action);
  expect(readSculptAction(saved).keys == action.keys,
         "Fractional values or neutral key lost on round trip");

  rejects([&] { setSculptKey(action, -1, {}); });
  last.bias[1][0] = std::numeric_limits<double>::infinity();
  rejects([&] { setSculptKey(action, 5, last); });
  expect(writeSculptAction(action) == saved, "Failed edit changed key");
  rejects([&] { readSculptAction(saved + " extra"); });
  rejects([] { readSculptAction("2 1 0 0 0"); });
  rejects([] { readSculptAction("1 0"); });
  rejects([] { readSculptAction("1 2 1 0 0 1 0 0"); });
  rejects([] { readSculptAction("1 1 0 2 0 1 0 0 0 1 1 0 0"); });
  rejects([] { readSculptAction("1 1 0 0 1 -1 1 0"); });
  rejects([] { readSculptAction("1 1 0 1 0 1 2 3"); });
  rejects([] { readSculptAction("1 1 0 0 1 2 201 0"); });
  rejects([] { readSculptAction("1 1 0 1 0 2 0 0 3e9"); });
  rejects([] { readSculptAction("1 1 0 4294967295 0"); });
}

void testPosedSurface() {
  const auto rest = parse(amtest::rigidBoneSource()).models.front();
  BoneAnimation animation;
  auto &track = animation.tracks[rest.bones[1].path];
  track[0]    = {};
  rotateBone(track[10], 2, std::acos(-1.0) / 2);
  SculptPose pose;
  pose.offsets[2]     = {1, 0, 0};
  pose.bias[3]        = {-0.5, 0.25};
  const auto savedRig = writeBoneAnimation(animation);
  for (double frame : {10.0, 0.0, 10.0}) {
    auto posed = rest;
    applyBoneAnimation(posed, animation, frame);
    const auto skinned = posed.points[1].position;
    expect(applySculpt(posed, pose), "Sculpt did not change the surface");
    const auto &moved = posed.points[1].position;
    expect(moved == Vec3{skinned[0] + 1, skinned[1], skinned[2]} &&
               std::abs(moved[0] - (frame == 10 ? 3 : 2)) < 1e-9,
           "Sculpt was rotated with the bone or accumulated on scrubbing");
    const auto segment = splineSegment(posed, posed.splines[1], 0);
    expect(segment.outgoing.origin == moved &&
               posed.points[2].position == rest.points[2].position &&
               segment.outgoing.bias == Bias{0, 0, 1.25} &&
               posed.points[2].bias[2] == 0.5 &&
               posed.points[1].bias == rest.points[1].bias,
           "Weld ownership or per-occurrence bias lost");
  }
  expect(writeBoneAnimation(animation) == savedRig,
         "Sculpt changed the rig animation");

  auto model     = rest;
  pose.bias[999] = {1, 1};
  rejects([&] { applySculpt(model, pose); });
  pose.bias.erase(999);
  pose.offsets[3] = {1, 2, 3};
  rejects([&] { applySculpt(model, pose); });
  pose.offsets.erase(3);
  pose.offsets[2][1] = std::numeric_limits<double>::quiet_NaN();
  rejects([&] { applySculpt(model, pose); });
  expect(model.points[1].position == rest.points[1].position &&
             model.points[2].bias == rest.points[2].bias,
         "Invalid sculpt partly changed the model");
}

void testHook() {
  auto source                = amtest::source;
  const std::string original = "262145 1 3 2 . .";
  source.replace(source.find(original), original.size(), "262161 1 3 0.5 1");
  auto model        = parse(source).models.front();
  const auto before = model.points[2].position;
  SculptPose pose;
  pose.bias[1] = {0, 1};
  expect(applySculpt(model, pose), "Bias-only sculpt ignored");
  const auto after = model.points[2].position;
  const auto curve = splineSegment(model, model.splines[0], 0).bezier();
  expect(after != before && after == sampleSpline(curve, 0.5),
         "Derived hook failed to follow new bias");
  pose.offsets[3] = {1, 0, 0};
  rejects([&] { applySculpt(model, pose); });
  expect(model.points[2].position == after && model.points[0].bias[5] == 2,
         "Hook acquired an independent position");
}
}  // namespace

int main() {
  try {
    testKeys();
    testPosedSurface();
    testHook();
    std::cout << "A:M sculpt keys and posed surface passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
