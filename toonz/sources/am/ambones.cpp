#include "ambones.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace otam {
namespace {
constexpr double MaxTranslation = 2e9;

double norm(const Quaternion &q) {
  return std::hypot(std::hypot(q[0], q[1]), std::hypot(q[2], q[3]));
}

Quaternion normalized(Quaternion q) {
  const double length = norm(q);
  if (!(length > 1e-12) || !std::isfinite(length))
    throw std::runtime_error("A:M: invalid bone quaternion");
  for (double &n : q) n /= length;
  return q;
}

Quaternion compose(const Quaternion &a, const Quaternion &b) {
  const auto [x, y, z, w] = a;
  const auto [i, j, k, s] = b;
  return normalized(
      {x * s + w * i + y * k - z * j, y * s + w * j + z * i - x * k,
       z * s + w * k + x * j - y * i, w * s - x * i - y * j - z * k});
}

Quaternion interpolate(Quaternion a, Quaternion b, double t) {
  a          = normalized(a);
  b          = normalized(b);
  double dot = 0.0;
  for (int i = 0; i < 4; ++i) dot += a[i] * b[i];
  if (dot < 0) {
    for (double &v : b) v = -v;
    dot = -dot;
  }

  double from = 1 - t, to = t;
  if (dot < 0.9995) {
    const double angle = std::acos(dot);
    from               = std::sin((1 - t) * angle) / std::sin(angle);
    to                 = std::sin(t * angle) / std::sin(angle);
  }

  Quaternion q;
  for (int i = 0; i < 4; ++i) q[i] = from * a[i] + to * b[i];
  return normalized(q);
}

bool validKey(const BoneTransform &key) {
  if (!std::all_of(key.translation.begin(), key.translation.end(),
                   [](double v) {
                     return std::isfinite(v) && std::abs(v) <= MaxTranslation;
                   }))
    return false;
  return std::abs(norm(key.rotation) - 1) <= 1e-5;
}

}  // namespace

Matrix rotation(const Quaternion &quaternion) {
  const auto [x, y, z, w] = normalized(quaternion);
  return {{
      1 - 2 * (y * y + z * z),
      2 * (x * y - z * w),
      2 * (x * z + y * w),
      0,
      2 * (x * y + z * w),
      1 - 2 * (x * x + z * z),
      2 * (y * z - x * w),
      0,
      2 * (x * z - y * w),
      2 * (y * z + x * w),
      1 - 2 * (x * x + y * y),
      0,
      0,
      0,
      0,
      1,
  }};
}

BoneTransform sampleBone(const BoneAnimation &animation,
                         const std::string &path, double frame) {
  const auto found = animation.tracks.find(path);
  if (found == animation.tracks.end() || found->second.empty() ||
      !std::isfinite(frame))
    return {};
  const auto &keys = found->second;
  if (frame <= keys.begin()->first) return keys.begin()->second;
  if (frame >= keys.rbegin()->first) return keys.rbegin()->second;
  const auto next = keys.upper_bound(int(std::floor(frame)));
  const auto prev = std::prev(next);
  if (prev->first == frame) return prev->second;
  const double t = (frame - prev->first) / (next->first - prev->first);
  BoneTransform result;
  for (int i = 0; i < 3; ++i)
    result.translation[i] =
        (1 - t) * prev->second.translation[i] + t * next->second.translation[i];
  result.rotation =
      interpolate(prev->second.rotation, next->second.rotation, t);
  return result;
}

void rotateBone(BoneTransform &pose, int axis, double radians) {
  Vec3 v{};
  v.at(axis) = std::sin(radians / 2);
  pose.rotation =
      compose(pose.rotation, {v[0], v[1], v[2], std::cos(radians / 2)});
}

void translateBone(BoneTransform &pose, int axis, double distance) {
  const auto basis = rotation(pose.rotation);
  for (int i = 0; i < 3; ++i)
    pose.translation[i] =
        std::clamp(pose.translation[i] + basis[4 * i + axis] * distance,
                   -MaxTranslation, MaxTranslation);
}

bool canFlock(const NativeBone &bone, FlockMode mode) {
  return mode == FlockMode::Translate ||
         std::hypot(bone.tip[0], bone.tip[1], bone.tip[2]) > 1e-9;
}

bool BoneFlock::operator==(const BoneFlock &b) const {
  return mode == b.mode && maxTranslation == b.maxTranslation &&
         enabled == b.enabled && enforcement == b.enforcement &&
         separation == b.separation && alignment == b.alignment &&
         cohesion == b.cohesion && attraction == b.attraction &&
         damping == b.damping && spacing == b.spacing &&
         maxAngle == b.maxAngle && keys == b.keys && members == b.members;
}

double BoneFlock::strength(double frame) const {
  if (keys.empty() || !std::isfinite(frame)) return enforcement;
  if (frame <= keys.begin()->first) return keys.begin()->second;
  if (frame >= keys.rbegin()->first) return keys.rbegin()->second;
  const auto next = keys.upper_bound(int(std::floor(frame)));
  const auto prev = std::prev(next);
  const double t  = (frame - prev->first) / (next->first - prev->first);
  return (1 - t) * prev->second + t * next->second;
}

namespace {
double length(const Vec3 &v) { return std::hypot(v[0], v[1], v[2]); }

// Invert only the rigid basis. A displacement has no translation.
Vec3 addLocalOffset(Vec3 result, const Matrix &base, const Vec3 &offset) {
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) result[i] += base[4 * j + i] * offset[j];
  return result;
}

// A:M Action ratios can exceed 100%. Scale the shortest local turn by
// angle, so even small offsets extrapolate at the same angular speed.
Quaternion mixRotation(const Quaternion &base, Quaternion clip, BoneMix mode,
                       double ratio) {
  if (mode == BoneMix::Replace) return clip;
  if (mode == BoneMix::Blend)
    clip = compose({-base[0], -base[1], -base[2], base[3]}, clip);
  // q and -q represent the same orientation. Break the exact half-turn tie
  // consistently by the vector part.
  if (clip[3] < 0 || (clip[3] == 0 && clip < Quaternion{}))
    for (double &v : clip) v = -v;
  const double sine = std::hypot(clip[0], clip[1], clip[2]);
  if (sine < 1e-15) return base;
  const double angle = ratio * std::atan2(sine, clip[3]);
  const double scale = std::sin(angle) / sine;
  return compose(base, {clip[0] * scale, clip[1] * scale, clip[2] * scale,
                        std::cos(angle)});
}

// A swing about the pivot, with no twist. The imported tip need not be +Z.
Quaternion swing(const Vec3 &tip, const Matrix &base, const Vec3 &offset,
                 double limit, double strength) {
  const auto target = addLocalOffset(tip, base, offset);
  const Vec3 axis{tip[1] * target[2] - tip[2] * target[1],
                  tip[2] * target[0] - tip[0] * target[2],
                  tip[0] * target[1] - tip[1] * target[0]};
  const double sine = length(axis);
  if (sine <= 1e-12 * length(tip) * length(target)) return {0, 0, 0, 1};
  const double cosine =
      tip[0] * target[0] + tip[1] * target[1] + tip[2] * target[2];
  const double half =
      0.5 * strength * std::min(limit, std::atan2(sine, cosine));
  const double factor = std::sin(half) / sine;
  return {axis[0] * factor, axis[1] * factor, axis[2] * factor, std::cos(half)};
}

PosedBone localPose(const NativeBone &bone, const BoneAnimation *animation,
                    double frame) {
  const auto key =
      animation ? sampleBone(*animation, bone.path, frame) : BoneTransform{};
  if (key == BoneTransform{}) return {bone.restLocal, false};
  const auto &t = key.translation;
  return {multiply(bone.restLocal, multiply(translation(t[0], t[1], t[2]),
                                            rotation(key.rotation))),
          true};
}

// Each selected pivot owns its model-space displacement. Subtract any
// displacement it will inherit from the closest selected ancestor, then
// convert the residual vector to parent space. Unselected children follow
// their parent through normal forward kinematics.
void translateFlock(const Model &model, const std::vector<int> &members,
                    const std::map<int, Matrix> &hierarchy,
                    const std::vector<otflock::Agent> &agents, double limit,
                    double strength, std::vector<PosedBone> &poses) {
  std::map<int, Vec3> shifts;
  for (std::size_t j = 0; j < members.size(); ++j) {
    const int i            = members[j];
    auto delta             = agents[j].offset;
    const double magnitude = length(delta);
    const double gain = strength * (magnitude > limit ? limit / magnitude : 1);
    for (auto &component : delta) component *= gain;
    shifts.emplace(i, delta);

    const int parent = model.bones[i].parent;
    for (int p = parent; p >= 0; p = model.bones[p].parent) {
      const auto ancestor = shifts.find(p);
      if (ancestor == shifts.end()) continue;
      for (int k = 0; k < 3; ++k) delta[k] -= ancestor->second[k];
      break;
    }
    if (delta == Vec3{}) continue;
    if (parent >= 0) delta = addLocalOffset({}, hierarchy.at(parent), delta);
    for (int k = 0; k < 3; ++k) poses[i].frame[4 * k + 3] += delta[k];
    poses[i].animated = true;
  }
}

// Rebuild a short history from authored poses, never from the last rendered
// frame. Seeking, subframes and parallel render requests then agree. Only
// the selected bones and their ancestors need historical transforms.
void applyFlock(const Model &model, const BoneAnimation &animation,
                double frame, std::vector<PosedBone> &poses) {
  const auto &flock     = animation.flock;
  const double strength = flock.strength(frame);
  const bool translate  = flock.mode == FlockMode::Translate;
  if (!flock.enabled || flock.members.size() < 2 ||
      flock.members.size() > MaxFlockMembers || !std::isfinite(frame) ||
      strength <= 0 || (translate ? flock.maxTranslation : flock.maxAngle) <= 0)
    return;
  std::vector<int> members;
  // Native bones are ordered parent first. Keep history separate from the
  // current local poses so that a parent and child can both be members.
  std::map<int, Matrix> hierarchy;
  for (int i = 0; i < int(model.bones.size()); ++i) {
    const auto &bone = model.bones[i];
    if (!flock.members.count(bone.path)) continue;
    if (!canFlock(bone, flock.mode)) return;
    members.push_back(i);
    for (int j = i; j >= 0; j = model.bones[j].parent)
      if (!hierarchy.try_emplace(j).second) break;
  }
  // A replacement model may no longer contain the entire group.
  if (members.size() != flock.members.size()) return;

  std::vector<otflock::Agent> agents(members.size());
  constexpr int history = 8;
  for (int back = history - 1; back >= 0; --back) {
    for (auto &[i, basis] : hierarchy) {
      const auto &bone = model.bones[i];
      basis            = back ? localPose(bone, &animation, frame - back).frame
                              : poses[i].frame;
      if (bone.parent >= 0) basis = multiply(hierarchy.at(bone.parent), basis);
    }
    for (std::size_t j = 0; j < members.size(); ++j) {
      const int i       = members[j];
      auto &agent       = agents[j];
      const auto &basis = hierarchy.at(i);
      if (translate) {
        agent.sampleMotion(transform(basis, {}), flock.spacing,
                           back == history - 1);
        continue;
      }
      const auto &tip   = model.bones[i].tip;
      agent.anchor      = transform(basis, tip);
      agent.scale       = length(tip);
      for (int k = 0; k < 3; ++k)
        agent.heading[k] = (agent.anchor[k] - basis[4 * k + 3]) / agent.scale;
    }
    otflock::step(agents, flock);
  }

  if (translate)
    return translateFlock(model, members, hierarchy, agents,
                          flock.maxTranslation, strength, poses);

  const double limit = flock.maxAngle * std::acos(-1.) / 180;
  for (std::size_t j = 0; j < members.size(); ++j) {
    const int i      = members[j];
    const auto &bone = model.bones[i];
    const auto q =
        swing(bone.tip, hierarchy.at(i), agents[j].offset, limit, strength);
    if (q != Quaternion{0, 0, 0, 1}) {
      poses[i].frame    = multiply(poses[i].frame, rotation(q));
      poses[i].animated = true;
    }
  }
}
}  // namespace

BoneAnimation mixBoneAction(const BoneAnimation &base,
                            const BoneAnimation &clip, const Model &model,
                            const std::map<std::string, unsigned> &channels,
                            BoneMix mode, double ratio) {
  // A:M Technical Reference pp. 123–126. Replace ignores the ratio.
  if (mode == BoneMix::Replace) ratio = 1;
  if (!(ratio >= 0 && ratio <= 5))
    throw std::runtime_error("A:M: Action ratio must be between 0% and 500%");
  if (ratio == 0) return base;
  if (channels.empty() || channels.size() != clip.tracks.size())
    throw std::runtime_error("A:M: missing bone Action channels");

  BoneAnimation result = base;
  std::size_t matched  = 0;
  for (const auto &bone : model.bones) {
    const auto &path = bone.path;
    const auto track = clip.tracks.find(path);
    if (track == clip.tracks.end()) continue;
    const auto mask  = channels.find(path);
    const auto &keys = track->second;
    if (path.empty() || keys.empty() || mask == channels.end() ||
        !mask->second || mask->second > 15)
      throw std::runtime_error("A:M: invalid bone Action channels");
    const int first = keys.begin()->first, last = keys.rbegin()->first;
    if (first < 0 || std::size_t(last - first) + 1 != keys.size())
      throw std::runtime_error("A:M: expected a baked bone Action");
    ++matched;
    auto &out = result.tracks[path];
    // Without guard keys the first or last inserted value can overwrite
    // unrelated motion by interpolation, even before the first authored key.
    if (first > 0)
      out.try_emplace(first - 1, sampleBone(base, path, first - 1));
    if (!out.empty() && last < out.rbegin()->first)
      out.try_emplace(last + 1, sampleBone(base, path, last + 1));
    for (const auto &[row, key] : keys) {
      if (!validKey(key)) throw std::runtime_error("A:M: invalid Action pose");
      // Always sample the original base, never the result being baked.
      auto pose = sampleBone(base, path, row);
      if ((mask->second & 7) == 7 && mode == BoneMix::Replace)
        pose.translation = key.translation;
      else if (mask->second & 7) {
        // Only project the displacement onto authored parent axes. Rest
        // translations do not belong in a direction transformation.
        Vec3 delta = key.translation;
        if (mode != BoneMix::Add)
          for (int j = 0; j < 3; ++j) delta[j] -= pose.translation[j];
        Vec3 parent{};
        for (int i = 0; i < 3; ++i)
          if (mask->second & (1u << i))
            for (int j = 0; j < 3; ++j)
              parent[i] += bone.restLocal[4 * i + j] * delta[j] * ratio;
        pose.translation =
            addLocalOffset(pose.translation, bone.restLocal, parent);
      }
      if (mask->second & 8)
        pose.rotation = mixRotation(pose.rotation, key.rotation, mode, ratio);
      if (!validKey(pose))
        throw std::runtime_error("A:M: mixed Action pose exceeds bone limits");
      out[row] = pose;
    }
  }
  if (matched != clip.tracks.size())
    throw std::runtime_error("A:M: missing target for bone Action");

  // Repeated bone paths can dominate the scene payload. Bound their total
  // size before serializing and check the actual column size before commit.
  auto records = Limits{}.records, bytes = Limits{}.bytes;
  for (const auto &[path, keys] : result.tracks) {
    if (keys.empty()) continue;
    if (keys.size() > records || path.size() > bytes / keys.size())
      throw std::runtime_error("A:M: mixed Action exceeds scene limits");
    records -= keys.size();
    bytes -= path.size() * keys.size();
  }
  if (writeBoneAnimation(result).size() > Limits{}.bytes)
    throw std::runtime_error("A:M: mixed Action exceeds scene size limit");
  return result;
}

std::vector<PosedBone> poseBones(const Model &model,
                                 const BoneAnimation *animation, double frame) {
  std::vector<PosedBone> result;
  result.reserve(model.bones.size());
  for (const auto &bone : model.bones)
    result.push_back(localPose(bone, animation, frame));
  if (animation && !animation->flock.members.empty())
    applyFlock(model, *animation, frame, result);
  for (std::size_t i = 0; i < result.size(); ++i) {
    const int parent = model.bones[i].parent;
    if (parent < 0) continue;
    result[i].frame = multiply(result[parent].frame, result[i].frame);
    result[i].animated |= result[parent].animated;
  }
  return result;
}

bool applyBoneAnimation(Model &model, const BoneAnimation &animation,
                        double frame) {
  if (model.bones.empty() || animation.empty()) return false;
  const auto bones = poseBones(model, &animation, frame);
  std::vector<Matrix> skin;
  skin.reserve(bones.size());
  for (std::size_t i = 0; i < bones.size(); ++i)
    skin.push_back(bones[i].animated
                       ? multiply(bones[i].frame, model.bones[i].inverseBind)
                       : identity());

  bool moved = false;
  auto influence = model.boneWeights.begin();
  for (std::size_t i = 0; i < model.points.size(); ++i) {
    auto &point    = model.points[i];
    if (influence != model.boneWeights.end() && influence->head == i) {
      // Linear blend (A:M Technical Reference p. 207). Apply each skin
      // transform to the same post-Action point. Rest bones add zero delta.
      const auto original = point.position;
      do {
        const int bone = influence->bone;
        if (bones[bone].animated) {
          const auto posed = transform(skin[bone], original);
          for (int k = 0; k < 3; ++k)
            point.position[k] += influence->weight * (posed[k] - original[k]);
          moved = true;
        }
        ++influence;
      } while (influence != model.boneWeights.end() && influence->head == i);
      continue;
    }
    const int bone = model.boneByHead[i];
    if (point.head != i || bone < 0 || !bones[bone].animated) continue;
    point.position = transform(skin[bone], point.position);
    moved          = true;
  }
  return moved;
}

namespace {
bool fraction(double v) { return v >= 0 && v <= 1; }

void checkFlock(const BoneFlock &f, std::size_t count, std::size_t keys) {
  if (count < 2 || count > MaxFlockMembers || keys > Limits{}.records ||
      !fraction(f.enforcement) || !fraction(f.separation) ||
      !fraction(f.alignment) || !fraction(f.cohesion) ||
      !fraction(f.attraction) || !fraction(f.damping) ||
      !(f.spacing >= 0.0001 && f.spacing <= 1e6) ||
      !(f.maxAngle >= 0 && f.maxAngle <= 180) ||
      !(f.maxTranslation >= 0 && f.maxTranslation <= 1e6))
    throw std::runtime_error("A:M: invalid bone flock settings");
}

void readFlock(std::istream &in, BoneFlock &f) {
  std::size_t count, keys;
  if (!(in >> f.enabled >> f.enforcement >> f.separation >> f.alignment >>
        f.cohesion >> f.attraction >> f.damping >> f.spacing >> f.maxAngle >>
        count >> keys))
    throw std::runtime_error("A:M: invalid bone flock header");
  checkFlock(f, count, keys);
  for (std::size_t i = 0; i < count; ++i) {
    std::string path;
    if (!(in >> std::quoted(path)) || path.empty() ||
        !f.members.insert(path).second)
      throw std::runtime_error("A:M: invalid or duplicate bone flock member");
  }
  for (std::size_t i = 0; i < keys; ++i) {
    int row;
    double value;
    if (!(in >> row >> value) || row < 0 || !fraction(value) ||
        !f.keys.emplace(row, value).second)
      throw std::runtime_error("A:M: invalid or duplicate bone flock key");
  }
}
}  // namespace

BoneAnimation readBoneAnimation(const std::string &source) {
  if (source.size() > Limits().bytes)
    throw std::runtime_error("A:M: bone animation exceeds size limit");
  std::istringstream in(source);
  in.imbue(std::locale::classic());

  int version;
  if (!(in >> version) || version < 1 || version > 3)
    throw std::runtime_error("A:M: unsupported bone animation version");

  BoneAnimation result;
  if (version == 3) {
    std::string mode;
    if (!(in >> mode >> result.flock.maxTranslation) ||
        (mode != "translate" && mode != "rotate"))
      throw std::runtime_error("A:M: invalid bone flock mode or limit");
    if (mode == "translate") result.flock.mode = FlockMode::Translate;
  }
  if (version >= 2) readFlock(in, result.flock);
  std::size_t entries = 0;
  while (in >> std::ws && in.peek() != std::char_traits<char>::eof()) {
    std::string path;
    int row;
    BoneTransform key;
    if (!(in >> std::quoted(path) >> row) || path.empty() || row < 0 ||
        ++entries > Limits().records)
      throw std::runtime_error("A:M: invalid bone animation track");
    for (double &v : key.translation) in >> v;
    for (double &v : key.rotation) in >> v;
    if (!in || !validKey(key))
      throw std::runtime_error("A:M: invalid bone animation key");
    if (!result.tracks[path].emplace(row, key).second)
      throw std::runtime_error("A:M: duplicate bone animation key");
  }
  if (result.empty()) throw std::runtime_error("A:M: empty bone animation");
  return result;
}

std::string writeBoneAnimation(const BoneAnimation &animation) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(std::numeric_limits<double>::max_digits10);
  const auto &f = animation.flock;
  if (f.members.empty()) {
    out << "1\n";
  } else {
    checkFlock(f, f.members.size(), f.keys.size());
    // Keep rotation-only scenes compatible with the original constraint.
    if (f.mode == FlockMode::Rotate &&
        f.maxTranslation == BoneFlock{}.maxTranslation)
      out << "2\n";
    else
      out << "3\n"
          << (f.mode == FlockMode::Translate ? "translate" : "rotate") << ' '
          << f.maxTranslation << '\n';
    out << f.enabled << ' ' << f.enforcement << ' ' << f.separation << ' '
        << f.alignment << ' ' << f.cohesion << ' ' << f.attraction << ' '
        << f.damping << ' ' << f.spacing << ' ' << f.maxAngle << ' '
        << f.members.size() << ' ' << f.keys.size() << '\n';
    for (const auto &path : f.members) out << std::quoted(path) << '\n';
    for (const auto &[row, value] : f.keys) out << row << ' ' << value << '\n';
  }
  for (const auto &[path, keys] : animation.tracks)
    for (const auto &[row, key] : keys) {
      out << std::quoted(path) << ' ' << row;
      for (double v : key.translation) out << ' ' << v;
      for (double v : key.rotation) out << ' ' << v;
      out << '\n';
    }
  return out.str();
}

}  // namespace otam
