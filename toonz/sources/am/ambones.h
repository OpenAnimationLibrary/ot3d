#pragma once

#include "ammodel.h"
#include "flocking.h"

#include <map>
#include <set>

namespace otam {

struct BoneTransform {
  Vec3 translation{};
  Quaternion rotation{0, 0, 0, 1};

  bool operator==(const BoneTransform &other) const {
    return translation == other.translation && rotation == other.rotation;
  }
};

// Pairwise steering is intended for a small, explicitly chosen group.
constexpr std::size_t MaxFlockMembers = 128;
enum class FlockMode { Rotate, Translate };
bool canFlock(const NativeBone &bone, FlockMode mode = FlockMode::Rotate);

struct BoneFlock : otflock::Settings {
  std::set<std::string> members;  // Stable bone paths in this column.
  FlockMode mode     = FlockMode::Rotate;
  bool enabled       = true;
  double enforcement = 1, maxAngle = 30;  // Fraction and degrees.
  double maxTranslation = 1;   // Model units from the authored pivot.
  std::map<int, double> keys;  // Enforcement by zero-based scene row.

  double strength(double frame) const;
  bool operator==(const BoneFlock &other) const;
};

// Keys use zero-based scene rows and are owned by a column instance.
struct BoneAnimation {
  std::map<std::string, std::map<int, BoneTransform>> tracks;
  BoneFlock flock;

  bool empty() const { return tracks.empty() && flock.members.empty(); }
};

struct PosedBone {
  Matrix frame;
  bool animated;
};

BoneTransform sampleBone(const BoneAnimation &animation,
                         const std::string &path, double frame);
void rotateBone(BoneTransform &pose, int axis, double radians);
void translateBone(BoneTransform &pose, int axis, double distance);
std::vector<PosedBone> poseBones(const Model &model,
                                 const BoneAnimation *animation, double frame);
bool applyBoneAnimation(Model &model, const BoneAnimation &animation,
                        double frame);
BoneAnimation readBoneAnimation(const std::string &source);
std::string writeBoneAnimation(const BoneAnimation &animation);

}  // namespace otam
