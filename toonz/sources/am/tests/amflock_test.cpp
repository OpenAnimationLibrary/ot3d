#include "ambones.h"

#include <cmath>
#include <iostream>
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
    testStorage();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
