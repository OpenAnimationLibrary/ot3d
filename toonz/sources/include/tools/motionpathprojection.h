#pragma once

#include "toonz/amlevelrender.h"
#include "toonz/stage.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "tstroke.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <vector>

// The overlay and Animate Tool must agree even in a side view. Points are
// in world space for orbit views, or projected to the stage for 2D views.
struct MotionPathProjection {
  using Point = std::optional<T3DPointD>;
  Point center;
  std::vector<Point> samples;
  std::vector<Point> labels;
};

inline MotionPathProjection projectMotionPath(TXsheet *sheet,
                                              TStageObject *object, int frame,
                                              bool orbit, double pixelSize,
                                              bool showLabels) {
  const auto *path    = object->getSpline();
  const auto *stroke  = path->getStroke();
  const double length = stroke->getLength();
  if (!std::isfinite(length) || length <= 0) return {};

  try {
    // Keep the follower's center and parent handle offsets. Only the path
    // displacement varies across the samples of this frame.
    const auto current = object->getPathPosition(frame);
    const double time  = object->paramsTime(frame);
    const auto center  = object->getCenter(time) * Stage::inch;
    const auto offset =
        object->getLocalPlacement(frame) * center - TPointD(current);
    const bool spatial =
        object->is3DTransformEnabled() || object->hasSpatialOrientation();
    auto parent = otam::identity();
    double z;
    if (spatial) {
      const auto id = object->getParent();
      if (id != TStageObjectId::NoneId)
        parent = sheet->getStageObject(id)->getAMPlacement(frame);
      z = object->getParam(TStageObject::T_Z, time);
    } else {
      const auto a = object->getParentPlacement(frame);
      parent = {{a.a11, a.a12, 0, a.a13, a.a21, a.a22, 0, a.a23, 0, 0, 1, 0, 0,
                 0, 0, 1}};
      z      = object->getZ(frame) - current.z;
    }

    otam::Matrix imageToStage;
    TAffine camera;
    double cameraZ = 0;
    if (!orbit && spatial) {
      const auto pose = amModelCamera(sheet, frame);
      parent          = otam::multiply(otam::inverse(pose.pose), parent);
      imageToStage    = pose.imageToStage;
    } else if (!orbit) {
      auto *cam = sheet->getStageObject(
          sheet->getStageObjectTree()->getCurrentCameraId());
      camera  = cam->getPlacement(frame);
      cameraZ = cam->getZ(frame);
    }

    auto project = [&](const T3DPointD &p) -> MotionPathProjection::Point {
      auto q =
          otam::transform(parent, {{p.x + offset.x, p.y + offset.y, p.z + z}});
      if (orbit) return T3DPointD(q[0], q[1], q[2]);
      if (spatial) {
        // Match the model renderer's optical pose and near plane.
        if (q[2] > -1) return {};
        const double scale = -1000.0 / q[2];
        q = otam::transform(imageToStage, {{q[0] * scale, q[1] * scale, 0}});
        return T3DPointD(q[0], q[1], 0);
      }
      TAffine aff;
      if (!TStageObject::perspective(aff, camera, cameraZ, TAffine(), q[2], 0))
        return {};
      return T3DPointD(aff * TPointD(q[0], q[1]), 0);
    };

    MotionPathProjection result;
    result.center = project(current);
    const int steps =
        int(std::clamp(length * 0.2 / std::max(0.1, pixelSize), 64.0, 2048.0));
    result.samples.reserve(steps + 1);
    for (int i = 0; i <= steps; ++i)
      result.samples.push_back(
          project(path->mapPoint(stroke->getPoint(double(i) / steps))));
    if (showLabels && stroke->getControlPointCount() <= 512) {
      for (int i = 0; i < stroke->getControlPointCount(); i += 4)
        result.labels.push_back(project(path->mapPoint(
            stroke->getPoint(stroke->getParameterAtControlPoint(i)))));
    }
    return result;
  } catch (const std::runtime_error &) {
    // A singular camera pose has no usable projection for this frame.
    return {};
  }
}
