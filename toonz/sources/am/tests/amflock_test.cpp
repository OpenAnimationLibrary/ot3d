#include "ambones.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace otam;

void check(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

double distance(const Vec3 &a, const Vec3 &b) {
  return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// The two members are siblings with off-axis tips. An unselected child
// and its control point must still follow the first member.
Model rig() {
  Model model;
  const Vec3 tip{0, 0.6, 0.8};
  const auto base  = multiply(translation(3, 4, 5), rotation(20, 30, 40));
  const auto left  = translation(-0.2, 0, 0);
  const auto right = translation(0.2, 0, 0);
  const auto child = translation(0, 0.6, 0.8);
  const auto bind  = multiply(multiply(base, left), child);
  model.bones      = {
           {"Root", "Root", -1, base, inverse(base), {0, 0, 1}},
           {"L", "Wing L", 0, left, inverse(multiply(base, left)), tip},
           {"R", "Wing R", 0, right, inverse(multiply(base, right)), tip},
           {"Child", "Child", 1, child, inverse(bind), {0, 0, 1}},
  };
  model.points.resize(1);
  model.points[0].position = transform(bind, {});
  model.boneByHead         = {3};
  return model;
}

BoneAnimation separation() {
  BoneAnimation animation;
  auto &flock     = animation.flock;
  flock.members   = {"Wing L", "Wing R"};
  flock.alignment = flock.cohesion = 0;
  return animation;
}

void testPointSolver() {
  otflock::Agent point;
  point.sampleMotion({7, 1, 0}, 2, true);
  check(point.heading == Vec3{}, "first sample should have no velocity");
  point.sampleMotion({8, 1, 0}, 2, false);
  check(point.heading == Vec3{0.5, 0, 0}, "small motion lost its magnitude");
  point.sampleMotion({8, 4, 4}, 2, false);
  check(distance(point.heading, {0, 0.6, 0.8}) < 1e-9,
        "large motion did not keep a bounded direction");

  // No model, bones or runtime. Close points with no heading still separate.
  otflock::Settings s;
  s.cohesion = 0;
  std::vector<otflock::Agent> pair(2);
  otflock::step(pair, s);
  check(pair[0].offset[0] < 0 && pair[0].offset[0] == -pair[1].offset[0],
        "coincident points did not receive opposite corrections");
  s.separation    = 0;
  s.attraction    = 0;
  s.damping       = 1;
  const auto held = pair;
  otflock::step(pair, s);
  check(pair[0].offset == held[0].offset, "damping left residual velocity");
  s.attraction = 1;
  otflock::step(pair, s);
  check(pair[0].offset[0] > held[0].offset[0],
        "pose attraction did not restore the anchor");

  pair.assign(2, {});
  pair[1].anchor = {6, 8, 0};
  s.cohesion     = 1;
  otflock::step(pair, s);
  check(distance(pair[0].offset, {0.15, 0.2, 0}) < 1e-9,
        "clamping the steering force changed its direction");
}

void testSteering() {
  const auto model = rig();
  auto anim        = separation();
  auto &flock      = anim.flock;
  const auto rest  = poseBones(model, nullptr, 10);
  const auto tip   = [&](const auto &poses, int i) {
    return transform(poses[i].frame, model.bones[i].tip);
  };
  auto gap = [&] {
    const auto poses = poseBones(model, &anim, 10);
    return distance(tip(poses, 1), tip(poses, 2));
  };
  flock.maxAngle   = 5;
  const auto poses = poseBones(model, &anim, 10);
  check(!anim.empty() && anim.tracks.empty() && gap() > 0.4 + 1e-6,
        "separation without bone keys failed");
  check(poses[0].frame == rest[0].frame, "unselected parent changed");
  for (int i : {1, 2}) {
    const auto pivot = transform(poses[i].frame, {});
    check(distance(pivot, transform(rest[i].frame, {})) < 1e-9 &&
              std::abs(distance(pivot, tip(poses, i)) - 1) < 1e-9,
          "flocking changed pivot or length");
    check(distance(tip(poses, i), tip(rest, i)) <=
              2 * std::sin(5 * std::acos(-1.) / 360) + 1e-9,
          "flocking exceeded the angular limit");
  }
  auto copy = model;
  check(distance(tip(poses, 1), transform(poses[3].frame, {})) < 1e-9 &&
            applyBoneAnimation(copy, anim, 10) &&
            distance(copy.points[0].position, tip(poses, 1)) < 1e-9,
        "child or control point ignored the flocked pose");
  flock.spacing = 0.1;
  check(std::abs(gap() - 0.4) < 1e-9, "separation ignored spacing");
  flock.spacing    = 1;
  flock.separation = 0;
  flock.cohesion   = 0.25;
  check(gap() < 0.4 - 1e-6, "cohesion did not bring tips together");
  flock.cohesion = 0;
  rotateBone(anim.tracks["Wing R"][0], 1, 0.25);
  const double diverging = gap();
  flock.alignment        = 0.5;
  check(gap() < diverging - 1e-6, "alignment did not reduce divergence");
}

void testSampling() {
  auto model             = rig();
  auto anim              = separation();
  auto &f                = anim.flock;
  anim.tracks["Root"][0] = {};
  rotateBone(anim.tracks["Root"][12], 2, 0.8);
  const auto keys = anim.tracks;
  f.keys          = {{2, 0}, {7, 1}};
  check(f.strength(0) == 0 && f.strength(4.5) == 0.5 && f.strength(8) == 1,
        "enforcement did not interpolate or hold");
  BoneAnimation base;
  base.tracks = keys;
  auto pose   = [&](const BoneAnimation &a, double frame) {
    return poseBones(model, &a, frame)[1].frame;
  };
  const auto expected = pose(anim, 9.5);
  check(pose(anim, 2) == pose(base, 2) && expected != pose(base, 9.5),
        "keyed enforcement ignored");
  pose(anim, 40);
  check(pose(anim, 9.5) == expected && anim.tracks == keys,
        "seeking changed the pose or the authored keys");
  // Same pose at this instant, different recent movement.
  auto still           = anim;
  still.tracks["Root"] = {{0, sampleBone(anim, "Root", 9.5)}};
  check(distance(transform(expected, model.bones[1].tip),
                 transform(pose(still, 9.5), model.bones[1].tip)) > 1e-6,
        "steering ignored recent motion");
  f.enabled = false;
  check(pose(anim, 9.5) == pose(base, 9.5), "disabled constraint moved bone");
  f.enabled = true;
  f.members = {"Wing L", "missing"};
  check(pose(anim, 9.5) == pose(base, 9.5), "missing bone changed pose");
  f.members          = {"Wing L", "Wing R"};
  model.bones[2].tip = {};
  check(pose(anim, 9.5) == pose(base, 9.5), "zero-length member steered peer");
}

void testTranslation() {
  auto model = rig();
  // The right pivot is close, but its tip is far away and the left bone
  // has no length. Only the pivots should matter for separation.
  model.bones[1].tip = {};
  model.bones[2].tip = {8, 0, 0};
  auto anim          = separation();
  auto &f            = anim.flock;
  f.mode             = FlockMode::Translate;
  f.maxAngle         = 0;
  f.maxTranslation   = 0.04;
  f.keys             = {{0, 0}, {5, 1}};
  const auto base    = poseBones(model, nullptr, 0);
  const auto poses   = poseBones(model, &anim, 2.5);
  const auto pivot   = [](const PosedBone &bone) {
    return transform(bone.frame, {});
  };
  for (int i : {1, 2, 3}) {
    const double dx     = i == 2 ? 0.02 : -0.02;
    const auto expected = multiply(base[i].frame, translation(dx, 0, 0));
    check(distance(pivot(poses[i]), transform(expected, {})) < 1e-9 &&
              distance(transform(poses[i].frame, model.bones[i].tip),
                       transform(expected, model.bones[i].tip)) < 1e-9,
          "translated pivot, orientation, limit or child inheritance changed");
  }
  check(poseBones(model, &anim, 0)[1].frame == base[1].frame,
        "zero enforcement moved a pivot");
  // The selected grandchild must get its own correction exactly once.
  f.members         = {"Root", "Child"};
  f.spacing         = 2;
  const auto nested = poseBones(model, &anim, 5);
  const double gap  = distance(pivot(base[0]), pivot(base[3]));
  check(std::abs(distance(pivot(nested[0]), pivot(nested[3])) - gap - 0.08) <
            1e-9,
        "selected ancestor's offset compounded on a selected descendant");
  f.maxTranslation = 0;
  check(poseBones(model, &anim, 5)[3].frame == base[3].frame,
        "zero translation limit moved a descendant");
}

void testPivotMotion() {
  auto model            = rig();
  auto anim             = separation();
  anim.flock.mode       = FlockMode::Translate;
  anim.flock.separation = 0;
  anim.flock.alignment  = 0.5;
  rotateBone(anim.tracks["Wing R"][0], 2, 0.9);
  auto left = [&](double frame) {
    return poseBones(model, &anim, frame)[1].frame;
  };
  const auto rest = poseBones(model, nullptr, 0)[1].frame;
  check(left(10) == rest,
        "static pivots drifted due to different bone headings");
  anim.tracks["Wing R"][12].translation = {0, 1, 0};
  const auto keys                       = anim.tracks;
  const auto moved                      = left(9.5);
  check(distance(transform(rest, {}), transform(moved, {})) > 1e-6,
        "alignment ignored moving pivot");
  left(30);
  check(left(9.5) == moved && anim.tracks == keys,
        "seeking changed translation or keys");
}

void testBoneMix() {
  auto model = rig();
  // Parent X is negative local Y. The rest offset must not enter the mix.
  model.bones[1].restLocal = multiply(translation(4, 5, 6), rotation(0, 0, 90));
  auto base                = separation();
  base.flock.keys          = {{0, .25}, {10, .9}};
  base.tracks["Child"][4].translation = {1, 2, 3};
  auto &left                          = base.tracks["Wing L"];
  left[0].translation                 = {2, -2, 4};
  left[10].translation                = {12, -12, 14};
  rotateBone(left[10], 0, 1);
  BoneAnimation clip;
  for (int row = 3; row <= 5; ++row)
    clip.tracks["Wing L"][row].translation = {99, -20, 100};
  const auto mix = [&](BoneMix mode, double ratio, unsigned mask = 1) {
    return mixBoneAction(base, clip, model, {{"Wing L", mask}}, mode, ratio);
  };
  const auto replaced = mix(BoneMix::Replace, 0);
  check(replaced.flock == base.flock &&
            replaced.tracks.at("Child") == base.tracks.at("Child") &&
            left.size() == 2 && replaced.tracks.at("Wing L").size() == 7,
        "mix changed the flock, the source or an unrelated track");
  for (int row = 0; row <= 10; ++row) {
    auto expected = sampleBone(base, "Wing L", row);
    if (row >= 3 && row <= 5) expected.translation[1] = -20;
    const auto actual = sampleBone(replaced, "Wing L", row);
    check(
        distance(actual.translation, expected.translation) < 1e-9 &&
            distance(transform(rotation(actual.rotation), {0, 1, 0}),
                     transform(rotation(expected.rotation), {0, 1, 0})) < 1e-9,
        "partial parent-axis replacement or guard key changed another channel");
  }
  check(
      distance(sampleBone(mix(BoneMix::Add, 2), "Wing L", 4).translation,
               {6, -46, 8}) < 1e-9 &&
          distance(sampleBone(mix(BoneMix::Blend, .5), "Wing L", 4).translation,
                   {6, -13, 8}) < 1e-9,
      "Add or Blend used a previous mixed key as the input");
  for (auto mode : {BoneMix::Add, BoneMix::Blend})
    check(mix(mode, 0).tracks == base.tracks, "zero ratio added keys");
  check(
      readBoneAnimation(writeBoneAnimation(replaced)).tracks == replaced.tracks,
      "mixed animation failed to round trip");
  const auto fresh =
      mixBoneAction({}, clip, model, {{"Wing L", 7}}, BoneMix::Replace, 1);
  check(
      sampleBone(fresh, "Wing L", 1) == BoneTransform{} &&
          sampleBone(fresh, "Wing L", 15) == clip.tracks.at("Wing L").at(5),
      "new track leaked before its first row or failed to hold the last pose");

  const double pi = std::acos(-1.);
  left.clear();
  left[0].translation = {5, 4, 3};
  rotateBone(left[0], 0, pi / 2);
  auto &turn = clip.tracks["Wing L"];
  turn.clear();
  rotateBone(turn[0], 1, pi / 2);
  auto expected = left[0];
  rotateBone(expected, 1, pi / 4);
  const auto added = sampleBone(mix(BoneMix::Add, .5, 8), "Wing L", 0);
  check(added.translation == left[0].translation &&
            distance(transform(rotation(added.rotation), {1, 0, 0}),
                     transform(rotation(expected.rotation), {1, 0, 0})) < 1e-9,
        "additive rotation was not composed in local axes");

  // Between 170 and -170 degrees the shorter arc passes through 180.
  left[0] = {};
  turn[0] = {};
  rotateBone(left[0], 2, 170 * pi / 180);
  rotateBone(turn[0], 2, -170 * pi / 180);
  for (int pass = 0; pass < 2; ++pass) {
    const auto blended = sampleBone(mix(BoneMix::Blend, .5, 8), "Wing L", 0);
    check(distance(transform(rotation(blended.rotation), {1, 0, 0}),
                   {-1, 0, 0}) < 1e-9,
          "quaternion blend took the long path");
    for (double &v : turn[0].rotation) v = -v;
  }
  left[0] = {};
  turn[0] = {};
  rotateBone(turn[0], 2, pi / 180);
  const auto extra = sampleBone(mix(BoneMix::Blend, 5, 8), "Wing L", 0);
  check(distance(transform(rotation(extra.rotation), {1, 0, 0}),
                 transform(rotation(0, 0, 5), {1, 0, 0})) < 1e-9,
        "500% blend did not extrapolate the rotation");
  const auto invalid = [&](double ratio, unsigned mask) {
    try {
      mix(BoneMix::Add, ratio, mask);
    } catch (const std::runtime_error &) {
      return true;
    }
    return false;
  };
  check(invalid(-.1, 1) && invalid(5.01, 1) &&
            invalid(std::numeric_limits<double>::quiet_NaN(), 1) &&
            invalid(1, 0) && invalid(1, 16),
        "invalid mix settings accepted");
  turn[0].translation = {1e9, 0, 0};
  check(invalid(5, 7), "out-of-range blended motion accepted");
  turn[2] = {};
  check(invalid(1, 1), "missing baked frame accepted");
}

void testStorage() {
  const std::string legacy = "1\n\"Root\" 5 1 2 3 0 0 0 1\n";
  const auto keys          = readBoneAnimation(legacy);
  check(writeBoneAnimation(keys) == legacy, "legacy bone keys changed");
  auto anim          = separation();
  anim.flock.keys    = {{0, 0.35}, {8, 1}};
  anim.flock.damping = 0.7;
  anim.flock.enabled = false;
  for (int i = 0; i < 2; ++i) {
    const auto copy = readBoneAnimation(writeBoneAnimation(anim));
    check(copy.flock == anim.flock && copy.tracks == anim.tracks,
          "flock or keys lost on reopen");
    anim.tracks        = keys.tracks;
    anim.flock.enabled = true;
  }
  const std::string header = "2\n1 1 0.5 0.5 0.25 0.75 0.25 1 30 ";
  const auto v2            = header + "2 0\n\"L\"\n\"R\"\n";
  const auto rotation      = readBoneAnimation(v2);
  check(rotation.flock.mode == FlockMode::Rotate &&
            writeBoneAnimation(rotation) == v2,
        "legacy rotation flock changed");
  anim.flock.mode           = FlockMode::Translate;
  anim.flock.maxTranslation = 2.5;
  const auto v3             = writeBoneAnimation(anim);
  const auto copy           = readBoneAnimation(v3);
  check(v3.rfind("3\n", 0) == 0 && copy.flock == anim.flock &&
            copy.tracks == anim.tracks,
        "translation flock lost on reopen");
  anim.flock.mode = FlockMode::Rotate;
  check(readBoneAnimation(writeBoneAnimation(anim)).flock == anim.flock,
        "switching to rotation lost the configured translation limit");
  for (const auto *bad : {"unknown 1", "translate -1", "translate 1000001",
                          "translate nan", "rotate inf"}) {
    try {
      readBoneAnimation(std::string("3\n") + bad + "\n" + v2.substr(2));
    } catch (const std::runtime_error &) {
      continue;
    }
    throw std::runtime_error("invalid translation settings accepted");
  }
  for (const auto *bad : {"1 0 \"L\"", "2 0 \"L\" \"L\"", "2 0 \"L\"",
                          "2 1 \"L\" \"R\" 0 1.1", "2 2 \"L\" \"R\" 0 1 0 0"}) {
    try {
      readBoneAnimation(header + bad);
    } catch (const std::exception &) {
      continue;
    }
    throw std::runtime_error("invalid flock data accepted");
  }
}
}  // namespace

int main() {
  try {
    testPointSolver();
    testSteering();
    testSampling();
    testTranslation();
    testPivotMotion();
    testBoneMix();
    testStorage();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
