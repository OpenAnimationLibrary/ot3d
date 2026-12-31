#include "amrigidview.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace otam {
std::vector<RigidPart> rigidParts(const Mesh &mesh, const Model &model) {
  if (!model.splineHooks.empty() || !model.boneWeights.empty() ||
      model.boneByHead.size() != model.points.size())
    return {};
  std::unordered_map<Id, int> owners;
  for (const auto &point : model.points) {
    // Angled bias on a straight spline can depend on the world-space
    // fallback axis. A change of magnitude alone commutes with rotation.
    const auto &b = point.bias;
    if (b[0] || b[1] || b[3] || b[4]) return {};
    owners.emplace(point.id, model.boneByHead.at(point.head));
  }
  // A tangent depends on the adjacent CPs, not just the patch corners.
  for (const auto &s : model.splines) {
    if (s.points.empty()) continue;
    const auto owner = [&](std::size_t i) {
      return model.boneByHead.at(model.points.at(i).head);
    };
    const int bone = owner(s.points.front());
    for (auto i : s.points)
      if (owner(i) != bone) return {};
  }
  std::vector<int> bones;
  bones.reserve(model.patches.size());
  for (const auto &p : model.patches) {
    if (p.points.empty()) return {};
    const int bone = owners.at(p.points.front());
    for (auto id : p.points)
      if (owners.at(id) != bone) return {};
    bones.push_back(bone);
  }
  std::vector<RigidPart> parts;
  for (std::size_t i = 0; i < mesh.triangles.size(); ++i) {
    const auto &t = mesh.triangles[i];
    if (t.opacity != 1) return {};
    const int bone = bones.at(t.patch);
    if (parts.empty() || parts.back().bone != bone) {
      // Extremely fragmented rigs are cheaper on the ordinary mesh path.
      if (parts.size() == 1024) return {};
      parts.push_back({bone, i, i, t.vertices[0], t.vertices[0]});
    }
    auto &part = parts.back();
    part.end   = i + 1;
    for (const auto &v : t.vertices)
      for (int k = 0; k < 3; ++k) {
        part.low[k]  = std::min(part.low[k], v[k]);
        part.high[k] = std::max(part.high[k], v[k]);
      }
  }
  return parts;
}

RigidView rigidView(const std::vector<RigidPart> &parts, const Model &model,
                    const BoneAnimation *animation, double frame,
                    const Matrix &placement, const Matrix &camera,
                    const Matrix &imageToStage) {
  RigidView result;
  if (parts.empty()) return result;
  const auto bones      = poseBones(model, animation, frame);
  const auto worldToEye = multiply(inverse(camera), placement);
  // For eye-space (x,y,z), division by w=-z gives the exact projected()
  // coordinates and reciprocal depth. GL interpolates the atlas UVs with w.
  constexpr double focus   = 1000;
  const Matrix perspective = {
      {focus, 0, 0, 0, 0, focus, 0, 0, 0, 0, 0, focus, 0, 0, -1, 0}};
  const auto projection = multiply(imageToStage, perspective);
  result.transforms.reserve(parts.size());
  result.farDepth = std::numeric_limits<double>::infinity();
  for (const auto &part : parts) {
    auto eye = worldToEye;
    if (part.bone >= 0 && bones.at(part.bone).animated)
      eye = multiply(eye, multiply(bones[part.bone].frame,
                                   model.bones[part.bone].inverseBind));
    for (int i = 0; i < 8; ++i) {
      const Vec3 corner = {{(i & 1) ? part.high[0] : part.low[0],
                            (i & 2) ? part.high[1] : part.low[1],
                            (i & 4) ? part.high[2] : part.low[2]}};

      const double distance = -transform(eye, corner)[2];
      if (!(distance > 1) || !std::isfinite(distance)) return {};
      result.farDepth  = std::min(result.farDepth, focus / distance);
      result.nearDepth = std::max(result.nearDepth, focus / distance);
    }
    result.transforms.push_back(multiply(projection, eye));
  }
  return result;
}
}  // namespace otam
