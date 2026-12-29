#pragma once

#include "ambones.h"

namespace otam {

// Contiguous runs preserve triangle order, even when a bone owns several
// disjoint surfaces. Empty means the Viewer needs the general mesh path.
struct RigidPart {
  int bone;
  std::size_t begin, end;
  Vec3 low, high;
};
std::vector<RigidPart> rigidParts(const Mesh &mesh, const Model &model);

struct RigidView {
  std::vector<Matrix> transforms;
  double farDepth = 0, nearDepth = 0;
};

// Model to homogeneous image coordinates. The same reciprocal depth range
// is used by all native columns. Fall back to CPU clipping at the near plane.
RigidView rigidView(const std::vector<RigidPart> &parts, const Model &model,
                    const BoneAnimation *animation, double frame,
                    const Matrix &placement, const Matrix &camera,
                    const Matrix &imageToStage);
}  // namespace otam
