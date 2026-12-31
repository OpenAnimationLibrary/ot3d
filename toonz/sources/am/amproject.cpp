#include "amproject.h"
#include "amaction.h"
#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <limits>

namespace otam {
namespace {
using Node = SourceNode;
std::string text(const Document &d, const Node &n) {
  std::string result;
  auto pos = n.contentBegin;
  for (auto i : n.children) {
    result.append(d.source, pos, d.nodes[i].begin - pos);
    result += '\n';
    pos = d.nodes[i].end;
  }
  return result.append(d.source, pos, n.contentEnd - pos);
}
std::string field(const Document &d, const Node &n, std::string key) {
  std::istringstream in(text(d, n));
  key += '=';
  for (std::string line; std::getline(in, line);) {
    line.erase(0, line.find_first_not_of(" \t"));
    if (line.compare(0, key.size(), key) == 0) {
      line.erase(line.find_last_not_of(" \r\t") + 1);
      return line.substr(key.size());
    }
  }
  return {};
}
std::vector<const Node *> children(const Document &d, const Node &n,
                                   const char *tag) {
  std::vector<const Node *> v;
  for (auto i : n.children)
    if (d.nodes[i].name == tag) v.push_back(&d.nodes[i]);
  return v;
}
using Rig = std::map<std::string, NativeBone>;
using Curve = std::map<int, double>;
struct BoneCurves {
  const NativeBone *bone;
  std::array<Curve, 3> translate, euler;
  bool hasEuler = false;
};

// Source axes can have different key times. Hold an axis at its endpoints
// and keep angles unwrapped until the destination row has been sampled.
double sampleCurve(const Curve &keys, double tick) {
  if (keys.empty()) return 0;
  const auto next = keys.upper_bound(int(std::floor(tick)));
  if (next == keys.begin()) return next->second;
  const auto prev = std::prev(next);
  if (next == keys.end() || tick == prev->first) return prev->second;
  const auto t = (tick - prev->first) / (next->first - prev->first);
  return (1 - t) * prev->second + t * next->second;
}

void checkRotationFrame(const Document &d, const Node &driver,
                        const NativeBone &bone) {
  const auto parent = field(d, driver, "ParentToBone");
  if (parent.empty()) return;
  std::istringstream in(parent);
  in.imbue(std::locale::classic());
  Quaternion q;
  for (auto &component : q)
    if (!(in >> component) || !std::isfinite(component))
      throw std::runtime_error("invalid rotation parent orientation");
  std::string extra;
  if (in >> extra)
    throw std::runtime_error("invalid rotation parent orientation");
  const auto basis = rotation(q);
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      if (std::abs(basis[4 * i + j] - bone.restLocal[4 * i + j]) > 1e-5)
        throw std::runtime_error("Rotation parent orientation differs for " +
                                 bone.name);
}

// Return whether sampling can be affected by interpolation flags.
bool bindBoneAction(const Document &d, const Node &action, const Rig &rig,
                    ProjectModel &model, double fps, int first,
                    size_t &budget) {
  if (!model.animation.tracks.empty())
    throw std::runtime_error("additional Action saved separately");
  // A:M Technical Reference pp. 11, 214. Keep source times in native
  // ticks until sampling the destination scene. The existing 1000 second
  // limit keeps every tick index within the integer track key range.
  BoneAnimation quaternions;
  std::map<std::string, BoneCurves> curves;
  bool interpolated = false;
  int last = 0;
  for (auto group : children(d, action, "OBJECTSHORTCUT")) {
    if (field(d, *group, "MatchName") != "Bones") continue;
    for (auto target : children(d, *group, "OBJECTSHORTCUT")) {
      auto name = field(d, *target, "MatchName");
      auto b    = rig.find(name);
      if (b == rig.end() || b->second.path.empty())
        throw std::runtime_error("missing or ambiguous bone " + name);
      const auto &bone = b->second;
      const auto inserted = curves.emplace(bone.path, BoneCurves{&bone});
      if (!inserted.second) throw std::runtime_error("duplicate bone");
      auto &motion = inserted.first->second;
      auto &track  = quaternions.tracks[bone.path];
      std::map<int, unsigned> masks;
      bool hasTranslation = false, hasRotation = false;
      for (auto transform : children(d, *target, "EMPTYDRIVER")) {
        if (field(d, *transform, "MatchName") != "Transform") continue;
        for (auto i : transform->children) {
          const auto &driver    = d.nodes[i];
          const bool quaternion = driver.name == "QUATERNIONROTATEDRIVER";
          const bool euler      = driver.name == "EULERROTATEDRIVER";
          const bool rot        = quaternion || euler;
          const auto match      = field(d, driver, "MatchName");
          if (rot) {
            if (hasRotation || (!match.empty() && match != "Rotate"))
              throw std::runtime_error(
                  "duplicate or unsupported rotation driver");
            hasRotation     = true;
            motion.hasEuler = euler;
            checkRotationFrame(d, driver, bone);
          } else if (driver.name == "EMPTYDRIVER" && match == "Translate" &&
                     !hasTranslation) {
            hasTranslation = true;
          } else {
            throw std::runtime_error("unsupported or duplicate transform");
          }
          const auto channels = children(
              d, driver, rot ? "CHANNELDRIVER" : "TRANSLATECHANNELDRIVER");
          if (channels.empty() || channels.size() != driver.children.size())
            throw std::runtime_error(
                "missing or unsupported transform channels");
          unsigned axes = 0;
          for (auto channel : channels) {
            const auto axis = field(d, *channel, "MatchName");
            const auto k = std::string(quaternion ? "XYZW" : "XYZ").find(axis);
            auto splines = children(d, *channel, "SPLINE");
            if (axis.size() != 1 || k == std::string::npos ||
                splines.size() != 1 || (axes & (1u << k)))
              throw std::runtime_error("invalid or duplicate channel");
            axes |= 1u << k;
            std::size_t count = 0;
            std::istringstream lines(text(d, *splines.front()));
            for (std::string line; std::getline(lines, line);) {
              if (line.find_first_not_of(" \t\r") == std::string::npos)
                continue;
              std::istringstream in(line);
              in.imbue(std::locale::classic());
              int flag;
              std::string time;
              double value;
              if (!(in >> flag >> time >> value) || !std::isfinite(value) ||
                  std::abs(value) > 1e6)
                throw std::runtime_error("invalid key");
              const auto ticks =
                  readActionTicks(time, ActionTimeFormat::Project);
              if (ticks > 1000 * ActionTicksPerSecond)
                throw std::runtime_error("Action exceeds duration limit");
              const int t  = int(ticks);
              if (quaternion) {
                const unsigned bit = 1u << k;
                if (masks[t] & bit) throw std::runtime_error("duplicate key");
                masks[t] |= bit;
                track[t].rotation[k] = value / 100;
              } else {
                auto &keys = (euler ? motion.euler : motion.translate)[k];
                if (!keys.emplace(t, value).second)
                  throw std::runtime_error("duplicate key");
              }
              ++count;
              last = std::max(t, last);
            }
            if (!count) throw std::runtime_error("empty channel");
            if (count > 1) interpolated = true;
          }
        }
      }
      if (!hasTranslation && !hasRotation)
        throw std::runtime_error("no supported keys");
      for (auto &[t, key] : track) {
        if (masks[t] != 15)
          throw std::runtime_error("requires synchronized quaternion keys");
        double norm = 0;
        for (double v : key.rotation) norm += v * v;
        if (norm < 1e-10) throw std::runtime_error("zero quaternion");
        for (double &v : key.rotation) v /= std::sqrt(norm);
      }
    }
  }
  if (curves.empty()) throw std::runtime_error("no supported bone tracks");
  // Include the first scene row on or after the end. Snapping an off-grid
  // endpoint to the preceding row changes that row (possibly even row 0).
  const int end = int(std::ceil(last * fps / ActionTicksPerSecond));
  if (end > 100000 || curves.size() > budget / (end + 1) ||
      first > std::numeric_limits<int>::max() - end - 1)
    throw std::runtime_error("Action exceeds key budget");
  budget -= curves.size() * (end + 1);
  model.frames = end + 1;
  for (const auto &[path, motion] : curves) {
    auto &dest = model.animation.tracks[path];
    for (int i = 0; i <= end; ++i) {
      const double tick =
          i == end ? last : double(i) * ActionTicksPerSecond / fps;
      auto key = sampleBone(quaternions, path, tick);
      if (motion.hasEuler) {
        // Technical Reference p. 139. rotateBone post-multiplies, so
        // Y * X * Z applies Z first. A 720-degree spin keeps both turns.
        for (int axis : {1, 0, 2})
          rotateBone(key, axis,
                     sampleCurve(motion.euler[axis], tick) *
                         (std::acos(-1.0) / 180.0));
      }
      // Translate in parent axes before changing to the rest-local basis.
      Vec3 v;
      for (int axis = 0; axis < 3; ++axis)
        v[axis] = sampleCurve(motion.translate[axis], tick);
      const auto &m = motion.bone->restLocal;
      for (int j = 0; j < 3; ++j)
        key.translation[j] = m[j] * v[0] + m[4 + j] * v[1] + m[8 + j] * v[2];
      dest.emplace(first + i, key);
    }
  }
  return interpolated;
}
}  // namespace
Project parseProject(std::string source, double fps, int first) {
  if (!std::isfinite(fps) || fps <= 0 || fps > 1000 || first < 0)
    throw std::runtime_error("Invalid scene timing");
  auto d           = parseSource(std::move(source), "PROJECT");
  const auto &root = d.nodes.front();
  if (d.version.size() > 64)
    throw std::runtime_error("Invalid project version");
  Project result;
  std::map<std::string, size_t> index;
  std::vector<Rig> rigs;
  // Keep only CPs and spline references for compact Action validation.
  const bool hasMuscle = std::any_of(
      d.nodes.begin(), d.nodes.end(),
      [](const Node &n) { return n.name == "COMPACTMUSCLECHANNELS"; });
  std::vector<Model> targets;
  std::map<std::string, std::string> hints;
  for (auto windows : children(d, root, "WINDOWPLACEMENTS"))
    for (auto w : children(d, *windows, "ACTIONWINDOW"))
      hints[field(d, *w, "Name")] = field(d, *w, "ModelName");
  for (auto objects : children(d, root, "OBJECTS"))
    for (auto n : children(d, *objects, "MODEL")) {
      if (result.models.size() >= 256)
        throw std::runtime_error("Too many project models");
      auto name = field(d, *n, "Name");
      if (name.empty() || name.size() > 256 ||
          !index.emplace(name, result.models.size()).second)
        throw std::runtime_error("Invalid or duplicate model name");
      auto src = "<MODELFILE>\nProductVersion=" + d.version + "\n" +
                 d.source.substr(n->begin, n->end - n->begin) +
                 "\n</MODELFILE>\n";
      auto doc = parse(src);
      if (doc.models.size() != 1)
        throw std::runtime_error("Expected one embedded model");
      rigs.emplace_back();
      for (auto &b : doc.models.front().bones)
        if (!rigs.back().emplace(b.name, b).second)
          rigs.back()[b.name].path.clear();
      if (hasMuscle) {
        auto &target   = targets.emplace_back();
        target.points  = std::move(doc.models.front().points);
        target.splines = std::move(doc.models.front().splines);
      }
      result.models.push_back({name, std::move(src), {}});
    }
  if (result.models.empty())
    throw std::runtime_error("No embedded A:M models found");
  bool interpolated = false;
  size_t budget = 500000;  // Bound expanded keys across the entire project.
  for (auto actions : children(d, root, "ACTIONS"))
    for (auto n : children(d, *actions, "ACTION")) {
      if (result.actions.size() >= 256)
        throw std::runtime_error("Too many project Actions");
      auto name = field(d, *n, "Name");
      result.actions.push_back("<ACTIONFILE>\nProductVersion=" + d.version +
                               "\n<ACTIONS>\n" +
                               d.source.substr(n->begin, n->end - n->begin) +
                               "\n</ACTIONS>\n</ACTIONFILE>\n");
      auto target = index.find(hints[name]);
      if (target == index.end())
        target = index.find(field(d, *n, "DefaultModel"));
      try {
        if (target == index.end())
          throw std::runtime_error("no matching model");
        const auto i = target->second;
        auto &model  = result.models[i];
        // One muscle and one skeletal Action can share a column. A single
        // mixed Action must pass the complete reader or stay unbound.
        if (!children(d, *n, "SPLINECONTAINERSHORTCUT").empty()) {
          if (model.muscle)
            throw std::runtime_error(
                "additional muscle Action saved separately");
          auto muscle = parseAction(result.actions.back());
          if (muscle.channels.empty())
            throw std::runtime_error("no compact position keys");
          validateAction(muscle, targets.at(i));
          const auto ticks =
              std::llround(muscle.duration * ActionTicksPerSecond);
          const double end = std::ceil(ticks * fps / ActionTicksPerSecond);
          size_t count     = 0;
          for (const auto &entry : muscle.channels)
            count += entry.second.keys.size();
          if (muscle.duration > 1000 || end > 100000 || count > budget ||
              first > std::numeric_limits<int>::max() - end - 1)
            throw std::runtime_error("muscle Action exceeds key budget");
          budget -= count;
          model.frames      = std::max(model.frames, int(end) + 1);
          model.muscle      = std::make_shared<const Action>(std::move(muscle));
          model.muscleIndex = result.actions.size() - 1;
          continue;
        }
        const int held = model.frames;
        if (bindBoneAction(d, *n, rigs[i], model, fps, first, budget))
          interpolated = true;
        model.frames = std::max(held, model.frames);
      } catch (const std::runtime_error &e) {
        result.warnings.push_back(name + ": " + e.what());
      }
    }
  // Technical Reference pp. 212–213. The text flag mapping still needs
  // authored samples for each mode. Keep the flags in the extracted Action.
  if (interpolated)
    result.warnings.emplace_back(
        "Bone Action interpolation modes were not imported. OT3D uses linear "
        "translation and Euler channels, and spherical quaternion "
        "interpolation.");
  return result;
}

BoneAction readBoneAction(std::string source, const Model &model, double fps,
                          int firstRow) {
  if (!std::isfinite(fps) || fps <= 0 || fps > 1000 || firstRow < 0)
    throw std::runtime_error("Invalid scene timing");
  const auto d        = parseSource(std::move(source), "ACTIONFILE");
  const auto sections = children(d, d.nodes.front(), "ACTIONS");
  if (sections.size() != 1 || sections.front()->children.size() != 1)
    throw std::runtime_error("Choose a file with exactly one A:M Action.");
  const auto &action = d.nodes[sections.front()->children.front()];
  if (action.name != "ACTION") throw std::runtime_error("Missing A:M Action.");
  Rig rig;
  for (const auto &bone : model.bones)
    if (!rig.emplace(bone.name, bone).second) rig[bone.name].path.clear();

  // Require a complete, named skeletal Action. Never silently import only
  // part of a mixed muscle, model, pose or constraint Action.
  BoneAction result;
  result.defaultModel = field(d, action, "DefaultModel");
  for (const auto i : action.children) {
    const auto &group = d.nodes[i];
    if (group.name == "FileInfo") continue;
    if (group.name == "HasStride" && field(d, group, "Value") == "FALSE" &&
        group.children.empty())
      continue;
    if (group.name != "OBJECTSHORTCUT" ||
        field(d, group, "MatchName") != "Bones")
      throw std::runtime_error(
          "Expected a bone-only Action. Unsupported section: " + group.name);
    for (const auto j : group.children) {
      const auto &target = d.nodes[j];
      const auto name    = field(d, target, "MatchName");
      const auto found   = rig.find(name);
      if (target.name != "OBJECTSHORTCUT" || found == rig.end() ||
          found->second.path.empty())
        throw std::runtime_error("Missing or ambiguous A:M bone: " + name);
      if (target.children.size() != 1)
        throw std::runtime_error("Expected one transform for bone " + name);
      const auto &transform = d.nodes[target.children.front()];
      if (transform.name != "EMPTYDRIVER" ||
          field(d, transform, "MatchName") != "Transform")
        throw std::runtime_error("Unsupported bone driver for " + name);
      auto &mask = result.channels[found->second.path];
      for (const auto k : transform.children) {
        const auto &driver = d.nodes[k];
        if (driver.name == "QUATERNIONROTATEDRIVER" ||
            driver.name == "EULERROTATEDRIVER") {
          if (mask & 8u) throw std::runtime_error("Duplicate bone rotation.");
          if (driver.children.empty() ||
              children(d, driver, "CHANNELDRIVER").size() !=
                  driver.children.size())
            throw std::runtime_error(
                "Missing or unsupported rotation channels.");
          mask |= 8u;
        } else if (driver.name == "EMPTYDRIVER" &&
                   field(d, driver, "MatchName") == "Translate") {
          if (driver.children.empty())
            throw std::runtime_error("Empty bone translation.");
          for (const auto c : driver.children) {
            const auto &channel = d.nodes[c];
            const auto axis     = field(d, channel, "MatchName");
            const auto index    = std::string("XYZ").find(axis);
            if (channel.name != "TRANSLATECHANNELDRIVER" || axis.size() != 1 ||
                index == std::string::npos || (mask & (1u << index)))
              throw std::runtime_error(
                  "Invalid or duplicate bone translation.");
            mask |= 1u << index;
          }
        } else
          throw std::runtime_error("Unsupported transform on bone " + name);
      }
    }
  }
  std::size_t budget = 500000;
  ProjectModel baked;
  result.interpolated =
      bindBoneAction(d, action, rig, baked, fps, firstRow, budget);
  result.frames    = baked.frames;
  result.animation = std::move(baked.animation);
  return result;
}
}  // namespace otam
