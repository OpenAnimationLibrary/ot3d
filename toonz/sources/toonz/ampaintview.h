#pragma once

#include "ammodel.h"
#include <QRegion>
#include <algorithm>

class TXshAMLevel;

// Retain the exact posed, clipped mesh and matrix that the artist saw in
// this Viewer. Don't rebuild a pose or query a GL context from tablet events.
struct AMPaintView {
  const TXshAMLevel *level = nullptr;
  int row = -1, column = -1;
  bool perspective = false;
  otam::Matrix toScreen{};
  std::shared_ptr<const otam::Mesh> mesh;
  std::weak_ptr<otam::PaintTexture> preview;
  std::string previewRevision;
  QRegion dirty;

  otam::Mesh screenMesh() const {
    otam::Mesh result;
    result.triangles.reserve(mesh->triangles.size());
    for (const auto &triangle : mesh->triangles) {
      if (triangle.opacity <= 0) continue;
      auto face = triangle;
      for (auto &p : face.vertices) {
        const double z = p[2];
        p              = otam::transform(toScreen, p);
        // In the camera view the mesh has already been divided by depth.
        // Orbit uses the Viewer's orthographic projection and eye-space Z.
        if (perspective) p[2] = z;
      }
      result.triangles.push_back(face);
    }
    return result;
  }
};

struct AMPaintDab {
  double diameter, opacity;
};

// The diameter controls are in logical pixels. Pointer positions already
// arrive in device pixels, so only the diameter needs this conversion.
inline AMPaintDab amPaintDab(std::pair<int, int> size,
                             std::pair<double, double> opacity, double dpi,
                             bool pressure, bool tablet, double force) {
  const double t = pressure && tablet ? std::clamp(force, 0., 1.) : 1.;
  return {std::clamp(dpi * (size.first + t * (size.second - size.first)), 1.,
                     1024.),
          (opacity.first + t * (opacity.second - opacity.first)) / 100.};
}
