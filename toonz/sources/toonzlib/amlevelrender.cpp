#include "toonz/amlevelrender.h"
#include "whiterender.h"
#include "ambones.h"
#include "amproxy.h"
#include "amrigidview.h"
#include "amsculpt.h"
#include "ext/plasticskeletondeformation.h"
#include "tools/viewer3drotation.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/t3drendersource.h"
#include "toonz/txshcell.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/stage.h"
#include "toonz/tcamera.h"
#include "tfxattributes.h"
#include "toutputproperties.h"
#include "ttile.h"
#include "traster.h"
#include "tpixel.h"
#include "tpixelutils.h"
#include <QCryptographicHash>
#include <QVector3D>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

namespace {
const double amStageUnits = Stage::inch / 2.54;
}

AMModelCamera amModelCamera(TXsheet *xsheet, double frame, bool preview) {
  const auto id =
      preview ? xsheet->getStageObjectTree()->getCurrentPreviewCameraId()
              : xsheet->getStageObjectTree()->getCurrentCameraId();
  auto *camera          = xsheet->getStageObject(id);
  const double distance = 1000.0 + camera->getZ(frame);
  if (!std::isfinite(distance) || distance <= 0)
    throw std::runtime_error(
        "Spatial camera must remain in front of its film plane");
  AMModelCamera result;
  result.pose  = camera->getAMPlacement(frame, TStageObject::CameraOrigin::Eye);
  const auto a = camera->getPlacement(frame) * TScale(distance / 1000.0);
  result.imageToStage = {
      {a.a11, a.a12, 0, a.a13, a.a21, a.a22, 0, a.a23, 0, 0, 1, 0, 0, 0, 0, 1}};
  return result;
}

AMModelCamera cameraFrom3DView(const TCamera &output, TDimension viewport,
                               TPointD pan, double zoom, double phi,
                               double theta, double roll) {
  const auto size = output.getSize();
  const auto res  = output.getRes();
  if (viewport.lx <= 0 || viewport.ly <= 0 || res.lx <= 0 || res.ly <= 0 ||
      !std::isfinite(size.lx) || !std::isfinite(size.ly) || size.lx <= 0 ||
      size.ly <= 0 || !std::isfinite(pan.x) || !std::isfinite(pan.y) ||
      !std::isfinite(zoom) || zoom <= 0 || !std::isfinite(phi) ||
      !std::isfinite(theta) || !std::isfinite(roll))
    throw std::runtime_error("Invalid 3D View or output dimensions");
  AMModelCamera result;
  result.orthographic = true;
  // OpenGL stores the world-to-view rotation in column-major order. Its
  // transpose is the camera-to-world rotation in our row-major convention.
  const auto rotation = viewer3DRotation(phi, theta, roll);
  std::copy_n(rotation.a, 16, result.pose.begin());
  // Keep the full viewport centered. Compensate the final camera DPI stage
  // so one Viewer pixel always maps to the same number of X and Y pixels.
  const double fit =
      std::min(double(res.lx) / viewport.lx, double(res.ly) / viewport.ly);
  const double sx = fit * Stage::inch * size.lx / res.lx;
  const double sy = fit * Stage::inch * size.ly / res.ly;
  result.imageToStage =
      otam::multiply(otam::translation(pan.x * sx, pan.y * sy, 0),
                     otam::scaling(sx * zoom, sy * zoom, 1));
  return result;
}

static otam::Matrix modelPlacement(TXsheet *xsheet, int column, double frame,
                                   double units) {
  auto *object       = xsheet->getStageObject(TStageObjectId::ColumnId(column));
  const double scale = units * (1.0 - object->getGlobalNoScaleZ() / 1000.0);
  return otam::multiply(object->getAMPlacement(frame),
                        otam::scaling(scale, scale, scale));
}

otam::Matrix amModelPlacement(TXsheet *xsheet, int column, double frame) {
  return modelPlacement(xsheet, column, frame, amStageUnits);
}

otam::Matrix amPlasticPlacement(TXsheet *xsheet, int column, double frame) {
  return modelPlacement(xsheet, column, frame, 1.0);
}

static double actionFrameRate(TXsheet *xsheet) {
  const auto *scene = xsheet ? xsheet->getScene() : nullptr;
  const double fps =
      scene ? scene->getProperties()->getOutputProperties()->getFrameRate()
            : 24.0;
  return std::isfinite(fps) && fps > 0 ? fps : 24.0;
}

double amActionTime(TXsheet *xsheet, int startRow, double frame) {
  return (frame - startRow) / actionFrameRate(xsheet);
}

double amPlaybackTime(TXsheet *xsheet, const AMActionBinding &binding,
                      double frame, bool editing) {
  if (!binding.action) return -1;
  return binding.playback.sourceTime(binding.action->duration,
                                     frame - binding.startRow,
                                     actionFrameRate(xsheet), editing);
}

namespace {
bool validModelFrame(double frame) {
  return frame >= 0 && frame < double(std::numeric_limits<int>::max()) + 1;
}

AMActionBinding matchingAction(TXsheet *xsheet, int column,
                               const TXshLevelP &level) {
  auto *xcolumn     = xsheet->getColumn(column);
  auto *levelColumn = xcolumn ? xcolumn->getLevelColumn() : nullptr;
  if (!levelColumn) return {};
  auto binding = levelColumn->getAMAction();
  if (binding.level != level) return {};
  return binding;
}

std::vector<otam::PlasticBone> amPlasticBones(TXsheet *xsheet, int column,
                                              double frame) {
  const auto *object = xsheet->getStageObject(TStageObjectId::ColumnId(column));
  const auto deformation = object->getPlasticSkeletonDeformation();
  if (!deformation) return {};
  const double time    = object->paramsTime(frame);
  const int skeletonId = deformation->skeletonId(time);
  const auto rest      = deformation->skeleton(skeletonId);
  if (!rest || rest->vertices().empty()) return {};

  const bool spatial = deformation->isSpatial();
  PlasticSkeleton posed;
  SkD::BoneFrames frames;
  if (spatial)
    deformation->storeSpatialSkeleton(skeletonId, time, posed, &frames);
  else
    deformation->storeDeformedSkeleton(skeletonId, time, posed);
  const auto vector = [](const T3DPointD &p) {
    return otam::Vec3{p.x, p.y, p.z};
  };
  const auto modelPoint = [&](const PlasticSkeletonVertex &v) {
    return vector(v.position3D() / amStageUnits);
  };
  std::vector<otam::PlasticBone> bones;
  bones.reserve(rest->vertices().size());
  bool moves = false;
  for (auto vertex = rest->vertices().begin(); vertex != rest->vertices().end();
       ++vertex) {
    const int parent = vertex->parent();
    if (parent < 0) continue;
    const auto from      = modelPoint(rest->vertex(parent));
    const auto to        = modelPoint(*vertex);
    const auto posedFrom = modelPoint(posed.vertex(parent));
    const auto posedTo   = modelPoint(posed.vertex(vertex.m_idx));
    otam::PlasticBone bone{from, to, posedFrom, posedTo, spatial};
    if (spatial) {
      const auto &basis = frames.at(vertex.m_idx);
      bone.restSide     = vector(basis.first.side);
      bone.posedSide    = vector(basis.second.side);
      bone.posedAxis    = vector(basis.second.axis);
    }
    moves |= rest->vertex(parent).position3D() !=
                 posed.vertex(parent).position3D() ||
             vertex->position3D() != posed.vertex(vertex.m_idx).position3D() ||
             bone.restSide != bone.posedSide;
    bones.push_back(bone);
  }
  // A spatial rig can translate the entire model even with only its root.
  if (spatial &&
      (bones.empty() || std::all_of(bones.begin(), bones.end(),
                                    [](const otam::PlasticBone &bone) {
                                      return bone.restStart == bone.restEnd;
                                    }))) {
    const auto root = rest->vertices().begin();
    if (root->position3D() == posed.vertex(root.m_idx).position3D()) return {};
    auto from      = modelPoint(*root),
         posedFrom = modelPoint(posed.vertex(root.m_idx));
    auto to = from, posedTo = posedFrom;
    to[0] += 1.0;
    posedTo[0] += 1.0;
    return {{from, to, posedFrom, posedTo, true}};
  }
  if (!moves) bones.clear();
  return bones;
}

otam::Matrix modelTransform(const otglb::ModelTransform &t) {
  for (double v : t.position)
    if (!std::isfinite(v)) throw std::runtime_error("Invalid 3D position");
  for (double v : t.rotation)
    if (!std::isfinite(v)) throw std::runtime_error("Invalid 3D rotation");
  for (double v : t.scale)
    if (!std::isfinite(v) || v <= 0)
      throw std::runtime_error("3D scale must be positive and finite");
  return otam::multiply(
      otam::translation(t.position[0], t.position[1], t.position[2]),
      otam::multiply(
          otam::rotation(t.rotation[0], t.rotation[1], t.rotation[2]),
          otam::scaling(t.scale[0], t.scale[1], t.scale[2])));
}
}  // namespace

std::shared_ptr<const otam::Model> amModelAt(TXsheet *xsheet, int column,
                                             double frame) {
  if (!xsheet || column < 0 || !validModelFrame(frame)) return {};
  const auto cell = xsheet->getCell(int(std::floor(frame)), column);
  auto *level     = cell.isEmpty() ? nullptr : cell.m_level->getAMLevel();
  if (!level) return {};
  const auto binding = matchingAction(xsheet, column, cell.m_level);
  if (!binding.action) return level->editableModel();
  return level->actionModel(binding.action,
                            amPlaybackTime(xsheet, binding, frame));
}

// Share one immutable sample between patch drawing and sculpt hit testing.
static std::shared_ptr<const otam::Mesh> sampleAMColumn(
    TXsheet *xsheet, int column, double frame, const TXshCell &cell,
    bool applyPlastic, bool applyNativeBones, AMLevelCagePose *cagePose,
    std::shared_ptr<const otam::Model> *posedModel = nullptr) {
  const auto binding = matchingAction(xsheet, column, cell.m_level);
  const auto bones   = applyPlastic ? amPlasticBones(xsheet, column, frame)
                                    : std::vector<otam::PlasticBone>();
  auto *xcol         = xsheet->getColumn(column);
  // The pre-rig editing view also bypasses post-rig corrections.
  auto *levelColumn =
      xcol && applyNativeBones ? xcol->getLevelColumn() : nullptr;
  const auto rig = levelColumn ? levelColumn->getAMBones() : AMBoneBinding{};
  const auto sculpt =
      levelColumn ? levelColumn->getAMSculpt() : AMSculptBinding{};
  return cell.m_level->getAMLevel()->renderMesh(
      int(std::floor(frame)), binding.action,
      amPlaybackTime(xsheet, binding, frame), bones,
      rig.level == cell.m_level ? rig.animation : nullptr, frame, cagePose,
      &sculpt, posedModel, cagePose != nullptr);
}

std::shared_ptr<const otam::Model> amSculptModelAt(TXsheet *xsheet, int column,
                                                   double frame) {
  if (!xsheet || column < 0 || !validModelFrame(frame)) return {};
  const auto cell = xsheet->getCell(int(std::floor(frame)), column);
  if (cell.isEmpty() || !cell.m_level->getAMLevel()) return {};
  std::shared_ptr<const otam::Model> model;
  sampleAMColumn(xsheet, column, frame, cell, true, true, nullptr, &model);
  return model;
}

// The render queue owns a tree per output frame. Retain the immutable
// model-space source and the small per-instance state, even for moving columns.
struct NativeModelSample {
  std::shared_ptr<const otam::Mesh> mesh;
  std::shared_ptr<const otglb::ViewerGeometry> glb;
  std::optional<otam::Matrix> placement;
  std::shared_ptr<const otam::PaintTexture> paint;
  AMLevelCagePose cage;
  std::shared_ptr<const otam::VisibilityMask> viewerMask;

  explicit operator bool() const { return mesh || glb; }
};

static NativeModelSample sampleNativeModel(TXsheet *xsheet, int column,
                                           double frame, bool allowGlb,
                                           bool queued,
                                           bool applyPlastic     = true,
                                           bool applyNativeBones = true) {
  if (!xsheet || column < 0 || !validModelFrame(frame)) return {};
  const auto cell = xsheet->getCell(int(std::floor(frame)), column);
  if (cell.isEmpty()) return {};
  NativeModelSample sample;
  if (auto *am = cell.m_level->getAMLevel()) {
    sample.mesh =
        sampleAMColumn(xsheet, column, frame, cell, applyPlastic,
                       applyNativeBones, queued ? &sample.cage : nullptr);
    if (!sample.mesh)
      throw std::runtime_error(
          am->error().empty() ? "A:M model source is not loaded" : am->error());
    sample.placement = amModelPlacement(xsheet, column, frame);
    sample.paint     = am->paintedSurface();
    if (!queued) sample.viewerMask = am->visibilityMask();
  } else if (auto *glb = allowGlb ? cell.m_level->getGlbLevel() : nullptr) {
    sample.glb = glb->geometry();
    if (!sample.glb)
      throw std::runtime_error(glb->error().empty()
                                   ? "GLB model source is not loaded"
                                   : glb->error());
    sample.placement = modelPlacement(xsheet, column, frame,
                                      sample.glb->stageUnitsPerModelUnit);
  }
  return sample;
}

// Expand the compact GLB triangles only into the active working mesh. The
// Viewer and render workers apply the same placement without a second copy.
static otam::Mesh placedGlb(const otglb::ViewerGeometry &geometry,
                            const otam::Matrix &placement) {
  otam::Mesh result;
  result.warnings    = geometry.warnings;
  result.amMaterials = false;
  result.triangles.reserve(geometry.triangles.size());
  for (const auto &t : geometry.triangles) {
    result.triangles.push_back({t.vertices, t.color});
    for (auto &p : result.triangles.back().vertices)
      p = otam::transform(placement, p);
  }
  return result;
}

static std::shared_ptr<const otam::Mesh> prepareModelGeometryImpl(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool previewCamera, bool viewer, bool applyPlastic = true,
    bool applyNativeBones = true) {
  // The Hybrid Viewer accepts both model types. The A:M output path
  // is native-only and ignores editing-only visibility.
  auto sample = sampleNativeModel(xsheet, column, frame, viewer, false,
                                  applyPlastic, applyNativeBones);
  if (!sample) return {};
  auto result = std::make_shared<otam::Mesh>(
      sample.glb ? placedGlb(*sample.glb, *sample.placement)
                 : otam::transformed(*sample.mesh, *sample.placement));
  if (viewer && sample.viewerMask && sample.viewerMask->hasEditMask)
    sample.viewerMask->filterPatches(*result, true);
  result->paint = std::move(sample.paint);
  if (projectToCamera) {
    const auto camera = amModelCamera(xsheet, frame, previewCamera);
    *result = otam::projected(*result, camera.pose, camera.imageToStage);
  }
  return result;
}

std::shared_ptr<const otam::Mesh> prepareAMLevelGeometry(TXsheet *xsheet,
                                                         int column,
                                                         double frame,
                                                         bool projectToCamera,
                                                         bool previewCamera) {
  return prepareModelGeometryImpl(xsheet, column, frame, projectToCamera,
                                  previewCamera, false);
}

std::shared_ptr<const otam::Mesh> prepareNativeModelGeometry(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool applyPlastic, bool applyNativeBones) {
  return prepareModelGeometryImpl(xsheet, column, frame, projectToCamera, false,
                                  true, applyPlastic, applyNativeBones);
}

bool NativeModelProxyKey::operator==(const NativeModelProxyKey &other) const {
  // An expired binding still differs from a detached one. Comparing lock()
  // results would mistake both for null after the last owner goes away.
  const auto same = [](const auto &a, const auto &b) {
    return !a.owner_before(b) && !b.owner_before(a);
  };
  return same(geometry, other.geometry) && same(paint, other.paint) &&
         same(action, other.action) && same(animation, other.animation) &&
         same(sculpt, other.sculpt) && actionTime == other.actionTime &&
         poseFrame == other.poseFrame && placement == other.placement &&
         camera.orthographic == other.camera.orthographic &&
         camera.pose == other.camera.pose &&
         camera.imageToStage == other.camera.imageToStage &&
         plasticBones == other.plasticBones;
}

NativeModelProxyKey nativeModelProxyKey(TXsheet *sheet, int column,
                                        double frame, bool previewCamera) {
  if (!sheet || column < 0 || !validModelFrame(frame)) return {};
  const int row    = int(std::floor(frame));
  const auto &cell = sheet->getCell(row, column);
  if (cell.isEmpty()) return {};
  NativeModelProxyKey key;
  if (auto *am = cell.m_level->getAMLevel()) {
    // Sample palette animation on the rest mesh. Posing, tessellation and
    // projection are only needed when the Viewer has to fill the cache.
    key.geometry = am->renderMesh(row);
    if (key.geometry.expired()) return {};
    key.placement      = amModelPlacement(sheet, column, frame);
    key.paint          = am->paintedSurface();
    key.plasticBones   = amPlasticBones(sheet, column, frame);
    const auto binding = matchingAction(sheet, column, cell.m_level);
    if (binding.action) {
      key.action     = binding.action;
      key.actionTime = amPlaybackTime(sheet, binding, frame);
    }
    if (auto *track = sheet->getColumn(column)->getLevelColumn()) {
      const auto rig = track->getAMBones();
      if (rig.level == cell.m_level) key.animation = rig.animation;
      const auto sculpt = track->getAMSculpt();
      if (sculpt.level == cell.m_level && sculpt.revision == am->revision())
        key.sculpt = sculpt.action;
      if (!key.animation.expired() || !key.sculpt.expired())
        key.poseFrame = frame;
    }
  } else if (auto *glb = cell.m_level->getGlbLevel()) {
    const auto geometry = glb->geometry();
    if (!geometry) return {};
    key.geometry = geometry;
    key.placement =
        modelPlacement(sheet, column, frame, geometry->stageUnitsPerModelUnit);
  } else {
    return {};
  }
  key.camera = amModelCamera(sheet, frame, previewCamera);
  return key;
}

namespace {
void applyPalette(otam::Triangle &face, const std::map<int, TPixel32> &colors) {
  const auto it = colors.find(face.colorGroup);
  if (it == colors.end()) return;
  const auto &p = it->second;
  face.color    = {{p.r / 255.f, p.g / 255.f, p.b / 255.f}};
  face.opacity  = p.m / 255.f;
}

// Immutable geometry and transforms only. The render queue can keep a number
// of these pending, so defer even the projection until the first tile runs.
struct ProxySource {
  TDimension size;
  otam::Matrix placement, camera, filmToPixel;
  std::shared_ptr<const otam::Mesh> mesh;
  std::shared_ptr<const otglb::ViewerGeometry> glb;
  std::shared_ptr<const otam::PaintTexture> paint;
  std::map<int, TPixel32> paletteColors;
  std::vector<otam::RigidPart> parts;
  otam::RigidView view;

  void draw(otam::ProxyRasterizer &raster) const {
    if (!view.transforms.empty()) {
      for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto &m = view.transforms[i];
        for (auto j = parts[i].begin; j < parts[i].end; ++j) {
          auto face = mesh->triangles[j];
          if (!paletteColors.empty()) applyPalette(face, paletteColors);
          for (auto &p : face.vertices) {
            const double w = m[12] * p[0] + m[13] * p[1] + m[14] * p[2] + m[15];
            p              = otam::transform(m, p);
            for (auto &v : p) v /= w;
          }
          raster.add(face);
        }
      }
      return;
    }

    // Use the same near-plane clipping and UV interpolation as the Viewer,
    // in small batches to avoid two additional copies of a dense model.
    otam::Mesh batch;
    batch.triangles.reserve(1024);
    const auto count = glb ? glb->triangles.size() : mesh->triangles.size();
    for (std::size_t i = 0; i < count; ++i) {
      if (glb) {
        const auto &t = glb->triangles[i];
        batch.triangles.push_back({t.vertices, t.color});
      } else
        batch.triangles.push_back(mesh->triangles[i]);
      auto &face      = batch.triangles.back();
      if (!paletteColors.empty()) applyPalette(face, paletteColors);
      face.hasNormals = false;
      for (auto &p : face.vertices) p = otam::transform(placement, p);
      if (batch.triangles.size() == 1024 || i + 1 == count) {
        const auto projected = otam::projected(batch, camera, filmToPixel);
        for (const auto &t : projected.triangles) raster.add(t);
        batch.triangles.clear();
      }
    }
  }

  TRaster32P operator()() const {
    TRaster32P result(size.lx, size.ly);
    result->clear();
    const auto write = [&](int x, int y, const otam::Color &color,
                           float opacity, std::array<double, 2> uv) {
      const auto channel = [](float v) {
        return otglb::displayChannel<UCHAR>(v, 255);
      };
      TPixel32 pixel(channel(color[0]), channel(color[1]), channel(color[2]),
                     255);
      if (paint) {
        const int n   = paint->layout.resolution;
        const auto at = [n](double v) {
          return std::clamp(int(v * n), 0, n - 1);
        };
        const QRgb p = paint->pixels.pixel(at(uv[0]), at(uv[1]));
        pixel =
            overPix(pixel, TPixel32(qRed(p), qGreen(p), qBlue(p), qAlpha(p)));
      }
      auto &out = result->pixels(y)[x];
      if (opacity >= 1)
        out = pixel;
      else {
        pixel.m = channel(opacity);
        out     = overPix(out, premultiply(pixel));
      }
    };
    otam::ProxyRasterizer raster(size.lx, size.ly,
                                 paint ? &paint->layout : nullptr, write);
    result->lock();
    try {
      draw(raster);
      raster.finish();
    } catch (...) {
      result->unlock();
      throw;
    }
    result->unlock();
    return result;
  }
};
}  // namespace

std::function<TRaster32P()> prepareNativeModelProxy(
    TXsheet *sheet, int column, double frame, bool previewCamera,
    const TDimension &resolution) {
  if (!sheet || column < 0 || !validModelFrame(frame)) return {};
  const int row   = int(std::floor(frame));
  const auto cell = sheet->getCell(row, column);
  if (cell.isEmpty()) return {};
  auto *am  = cell.m_level->getAMLevel();
  auto *glb = cell.m_level->getGlbLevel();
  if (!am && !glb) return {};
  if (resolution.lx <= 0 || resolution.ly <= 0 ||
      resolution.lx > NativeModelProxyMaxSide ||
      resolution.ly > NativeModelProxyMaxSide ||
      resolution.lx * resolution.ly > NativeModelProxyMaxPixels)
    throw std::runtime_error("Invalid model proxy resolution");
  auto *tree       = sheet->getStageObjectTree();
  auto *camera     = previewCamera ? tree->getCurrentPreviewCamera()
                                   : tree->getCurrentCamera();
  const auto field = camera->getSize();
  if (!std::isfinite(field.lx) || !std::isfinite(field.ly) || field.lx <= 0 ||
      field.ly <= 0)
    throw std::runtime_error("Invalid model proxy camera size");
  ProxySource source;
  source.size        = resolution;
  source.camera      = amModelCamera(sheet, frame, previewCamera).pose;
  source.filmToPixel = otam::multiply(
      otam::translation(.5 * resolution.lx, .5 * resolution.ly, 0),
      otam::scaling(resolution.lx / (field.lx * Stage::inch),
                    resolution.ly / (field.ly * Stage::inch), 1));
  if (am) {
    source.placement = amModelPlacement(sheet, column, frame);
    source.paint     = am->paintedSurface();
    AMLevelCagePose pose;
    auto *track      = sheet->getColumn(column)->getLevelColumn();
    const auto rig   = track ? track->getAMBones() : AMBoneBinding{};
    if (rig.animation && rig.level == cell.m_level &&
        !track->getAMAction().action && !track->getAMSculpt().action &&
        !sheet->getStageObject(TStageObjectId::ColumnId(column))
             ->getPlasticSkeletonDeformation()) {
      // As in the Viewer, share one tessellation for a rigidly animated
      // model. Cache the validated runs without retaining a closed scene.
      const auto model = am->editableModel();
      const auto mesh  = am->renderMesh(row);
      if (model && mesh) {
        struct LastRig {
          std::weak_ptr<const otam::Mesh> mesh;
          std::weak_ptr<const otam::Model> model;
          std::vector<otam::RigidPart> parts;
        };
        static thread_local LastRig last;
        if (last.mesh.lock() != mesh || last.model.lock() != model)
          last = {mesh, model, otam::rigidParts(*mesh, *model)};
        source.view = otam::rigidView(last.parts, *model, rig.animation.get(),
                                      frame, source.placement, source.camera,
                                      source.filmToPixel);
        if (!source.view.transforms.empty()) {
          source.parts = last.parts;
          // Check eligibility on the colored mesh, but queue the shared
          // source and compact colors for the individual rigid faces.
          source.mesh =
              sampleAMColumn(sheet, column, frame, cell, false, false, &pose);
        }
      }
    }
    if (!source.mesh)
      source.mesh =
          sampleAMColumn(sheet, column, frame, cell, true, true, &pose);
    source.paletteColors = std::move(pose.paletteColors);
    if (!source.mesh)
      throw std::runtime_error(
          am->error().empty() ? "A:M model source is not loaded" : am->error());
  } else {
    source.glb = glb->geometry();
    if (!source.glb)
      throw std::runtime_error(glb->error().empty()
                                   ? "GLB model source is not loaded"
                                   : glb->error());
    source.placement = modelPlacement(sheet, column, frame,
                                      source.glb->stageUnitsPerModelUnit);
  }
  return source;
}

TRaster32P renderNativeModelProxy(TXsheet *sheet, int column, double frame,
                                  bool previewCamera,
                                  const TDimension &resolution) {
  auto render =
      prepareNativeModelProxy(sheet, column, frame, previewCamera, resolution);
  return render ? render() : TRaster32P();
}

namespace {
QVector3D toVector(const otam::Vec3 &point) {
  return {float(point[0]), float(point[1]), float(point[2])};
}

void updateClosestModelHit(const QVector3D &origin, const QVector3D &ray,
                           const otam::Triangle &triangle, double &distance,
                           QVector3D &normal) {
  const QVector3D a        = toVector(triangle.vertices[0]);
  const QVector3D u        = toVector(triangle.vertices[1]) - a;
  const QVector3D v        = toVector(triangle.vertices[2]) - a;
  const QVector3D cross    = QVector3D::crossProduct(ray, v);
  const double determinant = QVector3D::dotProduct(u, cross);
  if (std::abs(determinant) < 1e-8) return;
  const QVector3D offset = origin - a;
  const double s         = QVector3D::dotProduct(offset, cross) / determinant;
  if (s < 0 || s > 1) return;
  const QVector3D q = QVector3D::crossProduct(offset, u);
  const double t    = QVector3D::dotProduct(ray, q) / determinant;
  if (t < 0 || s + t > 1) return;
  const double hit = QVector3D::dotProduct(v, q) / determinant;
  // The ray spans 1000 optical units. Match the renderer's near plane.
  if (!std::isfinite(hit) || hit <= 0.001 || hit >= distance) return;
  distance = hit;
  normal   = QVector3D::crossProduct(u, v).normalized();
  if (QVector3D::dotProduct(normal, ray) > 0) normal = -normal;
}
}  // namespace

otam::Vec3 nativeModelDropPosition(TXsheet *xsheet, int frame,
                                   const TPointD &imagePoint, bool snap,
                                   double halfExtent) {
  const auto camera      = amModelCamera(xsheet, frame, false);
  const auto film   = otam::transform(otam::inverse(camera.imageToStage),
                                      {imagePoint.x, imagePoint.y, 0});
  const auto eye    = otam::transform(camera.pose, {0, 0, 0});
  const auto focus  = otam::transform(camera.pose, {film[0], film[1], -1000});
  const QVector3D origin = toVector(eye);
  const QVector3D ray    = toVector(focus) - origin;
  const auto table =
      xsheet->getStageObject(TStageObjectId::TableId)->getAMPlacement(frame);
  const auto worldToTable = otam::inverse(table);

  if (snap) {
    double distance = std::numeric_limits<double>::infinity();
    QVector3D normal;
    for (int col = 0; col < xsheet->getColumnCount(); ++col) {
      auto *column = xsheet->getColumn(col);
      if (!column || !column->isCamstandVisible() || column->getOpacity() == 0)
        continue;
      const auto cell = xsheet->getCell(frame, col);
      if (cell.isEmpty() || !isNativeModelLevel(cell.m_level->getType()))
        continue;
      try {
        const auto mesh = prepareNativeModelGeometry(xsheet, col, frame, false);
        if (!mesh) continue;
        for (const auto &triangle : mesh->triangles)
          updateClosestModelHit(origin, ray, triangle, distance, normal);
      } catch (const std::runtime_error &) {
        // Broken or missing models cannot supply a snap surface.
      }
    }
    if (std::isfinite(distance)) {
      const auto base  = toVector(otam::transform(table, {0, 0, 0}));
      double clearance = 0;
      for (int axis = 0; axis < 3; ++axis) {
        otam::Vec3 edge{};
        edge[axis]           = halfExtent;
        const auto direction = toVector(otam::transform(table, edge)) - base;
        clearance += std::abs(QVector3D::dotProduct(normal, direction));
      }
      const QVector3D center =
          origin + float(distance) * ray + float(clearance) * normal;
      return otam::transform(worldToTable,
                             {center.x(), center.y(), center.z()});
    }
  }

  const auto localEye   = otam::transform(worldToTable, eye);
  const auto localFocus = otam::transform(worldToTable, focus);
  const double dz       = localFocus[2] - localEye[2];
  const double t        = std::abs(dz) > 1e-8 ? -localEye[2] / dz : 0;
  if (t <= 0.001) return localFocus;
  return {localEye[0] + t * (localFocus[0] - localEye[0]),
          localEye[1] + t * (localFocus[1] - localEye[1]), 0};
}

static std::array<double, 3> diffuseEnergy(const otam::Vec3 &normal,
                                           const otam::Vec3 &position,
                                           const otglb::LightingRig &rig,
                                           double defaultEnergy) {
  const double baseline = rig.ambient + defaultEnergy;
  std::array<double, 3> energy{baseline, baseline, baseline};
  for (const auto &light : rig.lights) {
    const double diffuse = light.diffuse(normal, position);
    for (int k = 0; k < 3; ++k)
      energy[k] += diffuse * otglb::srgbToLinear(light.color[k]);
  }
  for (double &value : energy) value = std::max(0.0, value);
  return energy;
}

static otam::Color litPaletteColor(const otam::Color &color,
                                   const otam::Vec3 &normal,
                                   const otam::Vec3 &position,
                                   const otglb::LightingRig &rig,
                                   float &illumination, double defaultEnergy) {
  const auto energy = diffuseEnergy(normal, position, rig, defaultEnergy);
  if (!rig.lights.empty() || rig.ambient > 0 || defaultEnergy > 0)
    illumination =
        otglb::lightLuminance(energy[0], energy[1], energy[2]) * rig.master;
  otam::Color result;
  for (int k = 0; k < 3; ++k)
    result[k] = otglb::linearToSrgb(
        float(otglb::srgbToLinear(color[k]) * energy[k] * rig.master));
  return result;
}

TWhiteRenderData::TWhiteRenderData(const otglb::WhiteRender &style)
    : m_style(style) {}

TWhiteRenderData::~TWhiteRenderData() = default;

std::optional<otglb::WhiteRender> TWhiteRenderData::find(
    const TRenderSettings *settings) {
  if (settings && !settings->m_flatRender)
    for (const auto &item : settings->m_data)
      if (const auto *data =
              dynamic_cast<const TWhiteRenderData *>(item.getPointer()))
        return data->m_style;
  return std::nullopt;
}

bool TWhiteRenderData::operator==(const TRasterFxRenderData &other) const {
  const auto *data = dynamic_cast<const TWhiteRenderData *>(&other);
  return data && m_style == data->m_style;
}

std::string TWhiteRenderData::toString() const {
  // Round-trip precision keeps animated swatches and strength cache-safe.
  auto key = QString("whiteRender[%1").arg(int(m_style.lighting));
  for (const float value : m_style.tint)
    key += "," + QString::number(value, 'g', 9);
  return (key + "," + QString::number(m_style.strength, 'g', 9) + "]")
      .toStdString();
}

// Render-tree snapshots own immutable geometry and the camera state.
// Neither downstream FX nor worker threads retain mutable A:M
// documents, GLB assets or columns.
TAMCageRenderData::TAMCageRenderData(const std::string &source, double frame,
                                     double strength)
    : m_cage(otam::readCage(source)), m_frame(frame), m_strength(strength) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(source.data(), int(source.size()));
  hash.addData(reinterpret_cast<const char *>(&m_frame), sizeof(m_frame));
  hash.addData(reinterpret_cast<const char *>(&m_strength), sizeof(m_strength));
  m_alias = "amCage[" + hash.result().toHex().toStdString() + "]";
}

TAMCageRenderData::~TAMCageRenderData() = default;

bool TAMCageRenderData::operator==(const TRasterFxRenderData &other) const {
  const auto *cage = dynamic_cast<const TAMCageRenderData *>(&other);
  return cage && cage->m_alias == m_alias;
}

bool TAMCageRenderData::apply(const otam::Model &rest,
                              otam::Model &pose) const {
  return otam::applyCage(m_cage, rest, pose, m_frame, m_strength);
}

class NativeModelRenderFx final : public TRasterFx, public T3DRenderSource {
  FX_DECLARATION(NativeModelRenderFx)
  std::shared_ptr<const otam::Mesh> m_geometry;
  std::shared_ptr<const otglb::ViewerGeometry> m_glb;
  std::optional<otam::Matrix> m_placement;
  std::shared_ptr<const otam::PaintTexture> m_paint;
  AMModelCamera m_camera;
  bool m_project         = false;
  TPixel32 m_colorFilter = TPixel32::Black;
  std::string m_key;
  mutable std::mutex m_normalMutex;
  mutable otam::NormalSmoothingStack m_normalSettings;
  mutable std::shared_ptr<const otam::Mesh> m_smoothed, m_smoothedSource;

  // This is the working copy used for lighting, transforms and projection.
  // Apply placement exactly once, after deformation and before smoothing.
  otam::Mesh workingMesh(
      const std::shared_ptr<const otam::Mesh> &source) const {
    if (m_glb) return placedGlb(*m_glb, *m_placement);
    if (!m_placement) return *source;
    auto result  = otam::transformed(*source, *m_placement);
    result.paint = m_paint;
    if (m_cageSource && !m_cageSource->pose.paletteColors.empty()) {
      const auto &colors = m_cageSource->pose.paletteColors;
      for (auto &t : result.triangles) applyPalette(t, colors);
      for (const auto &[group, p] : colors)
        if (group >= 0 && std::size_t(group) < result.splineStyles.size())
          result.splineStyles[group] = {
              {{p.r / 255.f, p.g / 255.f, p.b / 255.f}}, p.m / 255.f, true};
    }
    return result;
  }

  std::shared_ptr<const otam::Mesh> smoothedGeometry(
      const std::shared_ptr<const otam::Mesh> &source,
      const otam::NormalSmoothingStack &options, const int *canceled) const {
    std::lock_guard<std::mutex> lock(m_normalMutex);
    if (canceled && *canceled) return {};
    if (m_smoothed && m_smoothedSource == source && m_normalSettings == options)
      return m_smoothed;
    auto result = std::make_shared<otam::Mesh>(workingMesh(source));
    for (const auto &option : options)
      if (!otam::smoothNormals(*result, option, canceled)) return {};
    m_normalSettings = options;
    m_smoothedSource = source;
    m_smoothed       = result;
    return result;
  }

  struct CageSource {
    AMLevelCagePose pose;
    mutable std::mutex mutex;
    mutable std::string lastKey;
    mutable std::shared_ptr<const otam::Mesh> lastMesh;
  };
  std::shared_ptr<CageSource> m_cageSource;

  std::shared_ptr<const otam::Mesh> cageGeometry(
      const TRenderSettings *settings, const int *canceled) const {
    if (!settings || !m_cageSource || settings->m_data.empty())
      return m_geometry;
    std::vector<const TAMCageRenderData *> cages;
    std::string key;
    for (auto it = settings->m_data.rbegin(); it != settings->m_data.rend();
         ++it)
      if (auto *cage =
              dynamic_cast<const TAMCageRenderData *>(it->getPointer())) {
        cages.push_back(cage);
        key += cage->toString();
      }
    if (cages.empty()) return m_geometry;

    auto &source = *m_cageSource;
    std::lock_guard<std::mutex> lock(source.mutex);
    if (canceled && *canceled) return {};
    if (source.lastKey == key) return source.lastMesh;
    const auto &input = source.pose;
    auto posed        = *input.actionPose;
    bool moved        = false;
    for (const auto *cage : cages) {
      if (canceled && *canceled) return {};
      moved |= cage->apply(*input.rest, posed);
    }
    auto result = m_geometry;
    if (moved) {
      if (input.animation)
        otam::applyBoneAnimation(posed, *input.animation, input.boneFrame);
      otam::applyPlasticBones(*input.rest, posed, input.plasticBones);
      if (input.sculpt) otam::applySculpt(posed, *input.sculpt);
      auto mesh     = otam::previewMesh(posed, {});
      if (input.visibility) input.visibility->applyOutput(posed, mesh);
      mesh.warnings = m_geometry->warnings;
      result = std::make_shared<otam::Mesh>(std::move(mesh));
    }
    if (canceled && *canceled) return {};
    source.lastMesh = result;
    source.lastKey  = std::move(key);
    return result;
  }

  QByteArray meshDigest() const {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (m_glb) {
      hash.addData("GLB-local:");
      for (const auto &triangle : m_glb->triangles) {
        for (const auto &vertex : triangle.vertices)
          hash.addData(reinterpret_cast<const char *>(vertex.data()),
                       int(3 * sizeof(double)));
        hash.addData(reinterpret_cast<const char *>(triangle.color.data()),
                     int(3 * sizeof(float)));
      }
      return hash.result();
    }
    if (m_geometry)
      for (const auto &triangle : m_geometry->triangles) {
        for (const auto &vertex : triangle.vertices)
          hash.addData(reinterpret_cast<const char *>(vertex.data()),
                       int(3 * sizeof(double)));
        hash.addData(reinterpret_cast<const char *>(triangle.color.data()),
                     int(3 * sizeof(float)));
        hash.addData(reinterpret_cast<const char *>(&triangle.opacity),
                     sizeof(triangle.opacity));
        hash.addData(reinterpret_cast<const char *>(&triangle.colorGroup),
                     sizeof(triangle.colorGroup));
        hash.addData(triangle.hasNormals ? "smooth" : "flat");
        if (triangle.hasNormals)
          for (const auto &n : triangle.normals)
            hash.addData(reinterpret_cast<const char *>(n.data()),
                         int(3 * sizeof(double)));
      }
    if (m_geometry) {
      if (m_paint) {
        hash.addData("patchPaint:");
        hash.addData(m_paint->digest);
        for (const auto &t : m_geometry->triangles) {
          const auto uv = otam::atlasUV(m_paint->layout, t);
          hash.addData(reinterpret_cast<const char *>(uv.data()), sizeof(uv));
        }
      }
      for (const auto &groups : m_geometry->patchGroups) {
        hash.addData("patch:");
        for (const auto &name : groups) {
          hash.addData(QByteArray::number(qulonglong(name.size())));
          hash.addData(":");
          hash.addData(name.data(), int(name.size()));
        }
      }
      for (const auto &opacity : m_geometry->patchOpacity) {
        hash.addData(reinterpret_cast<const char *>(&opacity.group),
                     sizeof(opacity.group));
        hash.addData(reinterpret_cast<const char *>(&opacity.value),
                     sizeof(opacity.value));
      }
      // Hash the values once per shared set, then the patch-to-set mapping.
      std::map<otam::GroupShadingPtr, int> shadingIDs;
      for (const auto &group : m_geometry->patchShading) {
        const auto [it, inserted] =
            shadingIDs.emplace(group, int(shadingIDs.size()));
        hash.addData("group-shading:");
        hash.addData(reinterpret_cast<const char *>(&it->second), sizeof(int));
        if (!group || !inserted) continue;
        for (const auto &rgb : {group->ambianceColor, group->specularColor}) {
          hash.addData(rgb ? "rgb" : "unset");
          if (rgb)
            hash.addData(reinterpret_cast<const char *>(rgb->data()),
                         3 * sizeof(float));
        }
        for (const auto &[key, value] : group->numbers) {
          hash.addData(key.data(), int(key.size()));
          hash.addData(reinterpret_cast<const char *>(&value), sizeof(value));
        }
      }
      hash.addData(m_geometry->amMaterials ? "AM" : "GLB");
      for (const auto &[a, b] : m_geometry->adjoiningPatches)
        hash.addData(QByteArray::number(qulonglong(a)) + "," +
                     QByteArray::number(qulonglong(b)) + ";");
      for (const auto &t : m_geometry->triangles)
        hash.addData(QByteArray::number(qulonglong(t.patch)) + ":");
      hash.addData("splines:");
      for (const auto &group : m_geometry->splineGroups) {
        hash.addData(QByteArray::number(qulonglong(group.size())) + ":");
        hash.addData(group.data(), int(group.size()));
      }
      for (const auto &style : m_geometry->splineStyles) {
        hash.addData(style.hasColor ? "rgb" : "unset");
        if (style.hasColor)
          hash.addData(reinterpret_cast<const char *>(style.color.data()),
                       3 * sizeof(float));
        hash.addData(reinterpret_cast<const char *>(&style.opacity),
                     sizeof(style.opacity));
      }
      for (const auto &spline : m_geometry->splines) {
        hash.addData(spline.closed ? "closed" : "open");
        for (const auto &curve : spline.curves) {
          if (curve.invisible) hash.addData("invisible");
          hash.addData(curve.patchEdge ? "patchEdge" : "freeEdge");
          for (const auto &point : curve.points)
            hash.addData(reinterpret_cast<const char *>(point.data()),
                         int(3 * sizeof(double)));
          for (const auto group : curve.groups)
            hash.addData(QByteArray::number(qulonglong(group)) + ":");
        }
      }
    }
    return hash.result();
  }

  QByteArray sourceDigest() const {
    // Only level-owned samples promise immutable geometry. A caller of
    // makeAMLevelRenderFx(mesh) may reuse its mesh after a previous call.
    if (!m_placement) return meshDigest();
    std::shared_ptr<const void> source = m_geometry;
    if (m_glb) source = m_glb;
    struct Entry {
      std::weak_ptr<const void> mesh;
      std::weak_ptr<const otam::PaintTexture> paint;
      QByteArray digest;
    };
    static thread_local std::array<Entry, 16> recent;
    static thread_local std::size_t next = 0;
    for (const auto &entry : recent) {
      // Compare ownership to distinguish a removed (now expired) paint
      // texture from a sample which never had paint.
      if (entry.mesh.lock() == source && !entry.paint.owner_before(m_paint) &&
          !m_paint.owner_before(entry.paint))
        return entry.digest;
    }
    auto &entry = recent[next++ % recent.size()];
    entry       = {source, m_paint, meshDigest()};
    return entry.digest;
  }

public:
  NativeModelRenderFx() { enableComputeInFloat(true); }
  void setGeometry(NativeModelSample sample, bool project = false,
                   AMModelCamera camera = AMModelCamera()) {
    m_geometry = std::move(sample.mesh);
    m_glb      = std::move(sample.glb);
    m_smoothed.reset();
    m_project   = project;
    m_camera    = camera;
    m_placement = sample.placement;
    m_paint     = m_placement ? std::move(sample.paint)
                              : (m_geometry ? m_geometry->paint : nullptr);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(sourceDigest());
    if (m_placement)
      hash.addData(reinterpret_cast<const char *>(m_placement->data()),
                   int(16 * sizeof(double)));
    hash.addData(reinterpret_cast<const char *>(m_camera.pose.data()),
                 int(16 * sizeof(double)));
    hash.addData(reinterpret_cast<const char *>(m_camera.imageToStage.data()),
                 int(16 * sizeof(double)));
    hash.addData(m_project ? "world" : "projected");
    if (m_camera.orthographic) hash.addData("orthographic");
    m_key = hash.result().toHex().toStdString();
    if (sample.cage.rest) setCageSource(std::move(sample.cage));
  }
  void setCageSource(AMLevelCagePose pose) {
    m_cageSource       = std::make_shared<CageSource>();
    m_cageSource->pose = std::move(pose);

    // Two visually identical base poses may have different rest bounds,
    // skinning, or bone assignments. Include these in the render alias.
    const auto &input = m_cageSource->pose;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&](const auto &value) {
      hash.addData(reinterpret_cast<const char *>(&value), sizeof(value));
    };
    add(input.rest->points.size());
    for (const auto &point : input.rest->points) {
      add(point.head);
      add(point.position);
    }
    for (const auto &point : input.actionPose->points) add(point.position);
    if (input.sculpt) {
      add(input.sculpt->offsets.size());
      for (const auto &[id, delta] : input.sculpt->offsets) {
        add(id);
        add(delta);
      }
      add(input.sculpt->bias.size());
      for (const auto &[id, delta] : input.sculpt->bias) {
        add(id);
        add(delta);
      }
    }
    for (int bone : input.rest->boneByHead) add(bone);
    add(input.rest->boneWeights.size());
    for (const auto &weight : input.rest->boneWeights) {
      add(weight.head);
      add(weight.bone);
      add(weight.weight);
    }
    for (const auto &bone : input.rest->bones) {
      add(bone.path.size());
      hash.addData(bone.path.data(), int(bone.path.size()));
      add(bone.parent);
      add(bone.inverseBind);
    }
    if (input.animation)
      for (const auto &bone : otam::poseBones(
               *input.rest, input.animation.get(), input.boneFrame)) {
        add(bone.frame);
        add(bone.animated);
      }
    for (const auto &[group, color] : input.paletteColors) {
      add(group);
      add(color);
    }
    for (const auto &bone : input.plasticBones) {
      add(bone.restStart);
      add(bone.restEnd);
      add(bone.posedStart);
      add(bone.posedEnd);
      add(bone.spatial);
      add(bone.restSide);
      add(bone.posedSide);
      add(bone.posedAxis);
    }
    m_key += hash.result().toHex().toStdString();
  }
  void setColorFilter(const TPixel32 &color) { m_colorFilter = color; }
  TFx *clone(bool recursive = true) const override {
    auto *fx       = static_cast<NativeModelRenderFx *>(TFx::clone(recursive));
    fx->m_geometry = m_geometry;
    fx->m_glb         = m_glb;
    fx->m_placement   = m_placement;
    fx->m_paint       = m_paint;
    fx->m_camera   = m_camera;
    fx->m_cageSource  = m_cageSource;
    fx->m_project  = m_project;
    fx->m_colorFilter = m_colorFilter;
    fx->m_key         = m_key;
    return fx;
  }
  std::string getPluginId() const override { return {}; }
  std::string getAlias(double, const TRenderSettings &info) const override {
    return "amModelSnapshot[" + m_key + "," + std::to_string(m_colorFilter.r) +
           "," + std::to_string(m_colorFilter.g) + "," +
           std::to_string(m_colorFilter.b) + "," +
           std::to_string(m_colorFilter.m) + "," + info.toString() + "]";
  }
  std::shared_ptr<const otglb::RenderScene> get3DRenderScene(
      double, const int *canceled, const otglb::LightingRig *lighting = nullptr,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::MaterialBindings *materials              = nullptr,
      const otam::InkBindings *ink                         = nullptr,
      const otam::NormalSmoothingStack *smoothing = nullptr) const override {
    const auto white = TWhiteRenderData::find(settings);
    if (white) otglb::validateWhiteRender(*white);
    auto geometry = cageGeometry(settings, canceled);
    if ((!geometry && !m_glb) || (canceled && *canceled)) return {};
    const otglb::LightingRig dark;
    otglb::LightingRig noDefault;
    if (settings && settings->m_disableDefaultLighting && lighting) {
      noDefault                         = *lighting;
      noDefault.preserveDefaultLighting = false;
      noDefault.includeDefaultLighting  = false;
      lighting                          = &noDefault;
    }
    if (settings && settings->m_flatRender)
      lighting = nullptr;
    else if (settings && settings->m_disableDefaultLighting && !lighting)
      lighting = &dark;
    if (materials && !materials->empty() &&
        (!geometry || !geometry->amMaterials))
      throw std::runtime_error(
          "A:M Material requires a native A:M model source");
    // Resolve assignments against all patch memberships, including groups with
    // no diffuse color. Cache one composition per distinct upstream surface.
    using otam::ResolvedSurface;
    std::vector<ResolvedSurface> surfaces;
    using Combination =
        std::tuple<std::size_t, std::size_t, otam::GroupShadingPtr>;
    std::map<Combination, std::size_t> combinations;
    std::map<std::size_t, std::size_t> assigned;
    if (materials && geometry)
      for (const auto i : otam::materialOrder(*materials)) {
        const auto &binding = (*materials)[i];
        const auto unsupported = binding.unsupportedBeforeComposition();
        if (!binding.previewUnsupported && !unsupported.empty())
          throw std::runtime_error("A:M Material cannot render " +
                                   unsupported.front() +
                                   "; use Supported Attributes Preview to "
                                   "inspect the supported subset");
        const std::size_t base = surfaces.size();
        surfaces.push_back(otam::resolveMaterial(binding));
        bool matched = false;
        std::set<std::size_t> visited;
        for (const auto &triangle : geometry->triangles) {
          const auto p = triangle.patch;
          if (!visited.insert(p).second) continue;
          const auto &groups = geometry->patchGroups;
          if (binding.group.empty() ||
              (p < groups.size() &&
               std::find(groups[p].begin(), groups[p].end(), binding.group) !=
                   groups[p].end())) {
            auto previous        = assigned.find(p);
            std::size_t selected = base;
            const auto group = binding.inheritUnset && !binding.specularOnly &&
                                       p < geometry->patchShading.size()
                                   ? geometry->patchShading[p]
                                   : nullptr;
            // A fileless request for native shading leaves plain and
            // ungrouped patches on their existing lighting path.
            if (binding.nativeGroupsOnly && !group &&
                (p >= geometry->patchOpacity.size() ||
                 geometry->patchOpacity[p].group < 0)) {
              matched = true;
              continue;
            }
            const bool hasInput = previous != assigned.end();
            if (group ||
                ((binding.specularOnly || binding.inheritUnset) && hasInput)) {
              const Combination key{i, hasInput ? previous->second + 1 : 0,
                                    group};
              auto merged = combinations.find(key);
              if (merged == combinations.end()) {
                const auto *prior =
                    hasInput ? &surfaces[previous->second] : nullptr;
                auto combined =
                    binding.specularOnly
                        ? *prior
                        : otam::resolveMaterial(binding, prior, group.get());
                if (binding.specularOnly) {
                  combined.surface.specularSize =
                      binding.material.surface.specularSize;
                  combined.surface.specularIntensity =
                      binding.material.surface.specularIntensity;
                  combined.surface.specularColor =
                      binding.material.surface.specularColor;
                }
                const auto index = surfaces.size();
                surfaces.push_back(combined);
                surfaces.back().surface.phong = binding.material.surface.phong;
                merged = combinations.emplace(key, index).first;
              }
              selected = merged->second;
            }
            assigned[p] = selected;
            matched     = true;
          }
        }
        // An entire material group can be intentionally invisible. Keep
        // validating unknown group names against the retained patch metadata.
        if (!matched && !geometry->triangles.empty() &&
            std::none_of(geometry->patchGroups.begin(),
                         geometry->patchGroups.end(), [&](const auto &names) {
                           return std::find(names.begin(), names.end(),
                                            binding.group) != names.end();
                         }))
          throw std::runtime_error(
              "A:M Material group has no renderable patches: " + binding.group);
      }
    const bool smoothLighting = smoothing && !smoothing->empty() &&
                                (m_glb || !geometry->triangles.empty()) &&
                                !(settings && settings->m_flatRender);
    otam::Mesh mesh;
    if (smoothLighting) {
      geometry = smoothedGeometry(geometry, *smoothing, canceled);
      if (!geometry) return {};
      mesh = *geometry;
    } else {
      mesh = workingMesh(geometry);
    }
    auto cameraPose = m_camera.pose;
    if (transforms)
      for (const auto &t : *transforms) {
        if (canceled && *canceled) return {};
        const auto matrix = modelTransform(t);
        if (t.camera) {
          if (!m_project)
            throw std::runtime_error(
                "Camera transforms require unprojected model geometry");
          // Camera-local deltas compose in source-to-output order. Their
          // inverse is applied to geometry, never a negated model transform.
          cameraPose = otam::multiply(cameraPose, matrix);
        } else {
          otam::transformInPlace(mesh, matrix);
        }
      }
    const bool orbit       = m_camera.orthographic;
    const bool perspective = m_project && !orbit;
    // A parallel camera has one direction toward the viewer for all points.
    // Evaluate it after any explicit Camera-target Transform 3D nodes.
    const otam::Vec3 towardViewer{
        {cameraPose[2], cameraPose[6], cameraPose[10]}};
    const bool hasEnvironment = lighting && !lighting->environments.empty();
    const bool hasPointLights =
        lighting &&
        std::any_of(
            lighting->lights.begin(), lighting->lights.end(),
            [](const otglb::DiffuseLight &l) { return l.point.has_value(); });
    const bool sampleLights =
        hasPointLights ||
        (mesh.paint && lighting && !lighting->preserveDefaultLighting);
    std::optional<std::array<double, 6>> worldBounds;
    for (const auto &triangle : mesh.triangles)
      for (const auto &v : triangle.vertices) {
        if (!worldBounds) worldBounds = {{v[0], v[1], v[2], v[0], v[1], v[2]}};
        for (int k = 0; k < 3; ++k) {
          (*worldBounds)[k]     = std::min((*worldBounds)[k], v[k]);
          (*worldBounds)[k + 3] = std::max((*worldBounds)[k + 3], v[k]);
        }
      }
    // Per-pixel lights need the original RGB, not a second projected mesh.
    // Near-plane clipping can drop a face or emit two from the same source.
    std::vector<otam::Color> unlitColors;
    std::vector<std::size_t> sourceFaces;
    const bool retainFill =
        lighting && !lighting->preserveDefaultLighting && !smoothLighting &&
        !hasEnvironment &&
        (lighting->ambient > 0 || lighting->includeDefaultLighting);
    if (sampleLights || retainFill) {
      unlitColors.reserve(mesh.triangles.size());
      for (const auto &t : mesh.triangles) unlitColors.push_back(t.color);
    }
    if (lighting) {
      if (!std::isfinite(lighting->ambient) || lighting->ambient < 0 ||
          !std::isfinite(lighting->master) || lighting->master < 0)
        throw std::runtime_error("Invalid A:M preview lighting");
      for (const auto &light : lighting->lights) light.validate();
      for (auto &triangle : mesh.triangles) {
        if (white || smoothLighting || assigned.count(triangle.patch) ||
            hasEnvironment || lighting->preserveDefaultLighting)
          continue;
        if (canceled && *canceled) return {};
        // Preserve the native preview's world-space light directions. Camera
        // motion changes the eye/facing, not the authored lighting rig.
        const auto &a = triangle.vertices[0];
        const auto &b = triangle.vertices[1];
        const auto &c = triangle.vertices[2];
        otam::Vec3 n{
            {(b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]),
             (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
             (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])}};
        const double length =
            std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (length < 1e-15) continue;
        const otam::Vec3 center{{(a[0] + b[0] + c[0]) / 3,
                                 (a[1] + b[1] + c[1]) / 3,
                                 (a[2] + b[2] + c[2]) / 3}};
        const auto view     = orbit ? towardViewer
                                    : otam::Vec3{{cameraPose[3] - center[0],
                                                  cameraPose[7] - center[1],
                                                  cameraPose[11] - center[2]}};
        const double facing = n[0] * view[0] + n[1] * view[1] + n[2] * view[2];
        for (double &v : n) v /= facing < 0 ? -length : length;
        triangle.color = litPaletteColor(
            triangle.color, n, center, *lighting, triangle.illumination,
            lighting->includeDefaultLighting ? 1.0 : 0.0);
      }
    }
    std::vector<otam::InkTriangle> strokes;
    if (ink && !mesh.splines.empty()) {
      const auto view =
          m_project ? otam::inverse(cameraPose) : otam::identity();
      if (orbit)
        for (auto &spline : mesh.splines)
          for (auto &curve : spline.curves)
            for (auto &p : curve.points) p = otam::transform(view, p);
      strokes = otam::strokeSplines(mesh, *ink, perspective ? &view : nullptr,
                                    m_camera.imageToStage, canceled);
    }
    // Orthographic positions are affine and retain eye-space Z. Leave the
    // working mesh in world space for shading, paint and point lighting.
    const auto orbitProjection =
        orbit ? otam::multiply(m_camera.imageToStage, otam::inverse(cameraPose))
              : otam::identity();
    if (perspective)
      mesh = otam::projected(
          mesh, cameraPose, m_camera.imageToStage, 1000, 1,
          (sampleLights || retainFill) ? &sourceFaces : nullptr);
    auto scene        = std::make_shared<otglb::RenderScene>();
    scene->paint      = mesh.paint;
    scene->warnings   = mesh.warnings;
    scene->depthSpace = {3, orbit ? 2.0 : double(m_project)};
    scene->depthSpace.insert(scene->depthSpace.end(), cameraPose.begin(),
                             cameraPose.end());
    scene->depthSpace.insert(scene->depthSpace.end(),
                             m_camera.imageToStage.begin(),
                             m_camera.imageToStage.end());
    const auto filmInverse = otam::inverse(m_camera.imageToStage);
    scene->unprojectPoint  = [project = m_project, cameraPose, orbit,
                             filmInverse](const otglb::ProjectedVertex &v) {
      if (!project) return otam::Vec3{{v.x, v.y, v.depth}};
      const auto p = otam::transform(filmInverse, {{v.x, v.y, v.depth}});
      if (orbit) return otam::transform(cameraPose, p);
      if (!(p[2] > 0)) throw std::runtime_error("Invalid native model depth");
      return otam::transform(cameraPose,
                              {{p[0] / p[2], p[1] / p[2], -1000 / p[2]}});
    };
    if (worldBounds) {
      scene->worldBounds = worldBounds;
      std::array<double, 3> center{};
      for (int k = 0; k < 3; ++k)
        center[k] = ((*worldBounds)[k] + (*worldBounds)[k + 3]) / 2;
      scene->worldCenter = center;
    }
    const bool project      = m_project;
    const auto imageToStage = m_camera.imageToStage;
    scene->projectTriangle =
        [perspective, cameraPose, orbit, orbitProjection,
         imageToStage](const otglb::RenderScene::WorldTriangle &vertices) {
          otam::Mesh mesh;
          otam::Triangle triangle{};
          triangle.vertices = vertices;
          mesh.triangles.push_back(triangle);
          if (orbit) otam::transformInPlace(mesh, orbitProjection);
          if (perspective)
            mesh = otam::projected(mesh, cameraPose, imageToStage);
          std::vector<otglb::RenderTriangle> result;
          for (const auto &t : mesh.triangles) {
            otglb::RenderTriangle r{};
            r.edges = {{true, true, true}};
            for (int i = 0; i < 3; ++i)
              r.vertices[i] = {t.vertices[i][0], t.vertices[i][1],
                               t.vertices[i][2]};
            result.push_back(r);
          }
          return result;
        };
    scene->placeWorldPoint = [project, perspective, cameraPose, imageToStage](
                                 const otam::Vec3 &p,
                                 const std::array<double, 6> &a) {
      auto v = project ? otam::transform(otam::inverse(cameraPose), p) : p;
      if (perspective && std::abs(v[2]) < 1e-9) return p;
      const double k = perspective ? 1000.0 / -v[2] : 1;
      otam::Vec3 screen{{v[0] * k, v[1] * k, perspective ? k : v[2]}};
      if (project) screen = otam::transform(imageToStage, screen);
      const double x = screen[0], y = screen[1];
      screen[0] = a[0] * x + a[1] * y + a[2];
      screen[1] = a[3] * x + a[4] * y + a[5];
      if (!project) return screen;
      screen = otam::transform(otam::inverse(imageToStage), screen);
      return otam::transform(cameraPose,
                             {{screen[0] / k, screen[1] / k, v[2]}});
    };
    scene->linearSampling = hasEnvironment || white.has_value();
    std::set<std::string> groups;
    for (const auto &patch : mesh.patchGroups)
      groups.insert(patch.begin(), patch.end());
    groups.erase("");
    scene->materialGroups.assign(groups.begin(), groups.end());
    groups.clear();
    if (geometry)
      groups.insert(geometry->splineGroups.begin(),
                    geometry->splineGroups.end());
    groups.erase("");
    scene->splineGroups.assign(groups.begin(), groups.end());
    scene->colorScale = {{m_colorFilter.r / 255.f, m_colorFilter.g / 255.f,
                          m_colorFilter.b / 255.f, m_colorFilter.m / 255.f}};
    scene->triangles.reserve(mesh.triangles.size() + strokes.size());
    const auto appendTriangle = [&](const std::array<otam::Vec3, 3> &points,
                                    const otam::Color &color) {
      otglb::RenderTriangle triangle{};
      triangle.color = color;
      triangle.edges = {{true, true, true}};
      for (int i = 0; i < 3; ++i) {
        const auto &v        = points[i];
        triangle.vertices[i] = {v[0], v[1], v[2]};
        if (scene->triangles.empty() && i == 0)
          scene->bounds = {{v[0], v[1], v[0], v[1]}};
        scene->bounds[0] = std::min(scene->bounds[0], v[0]);
        scene->bounds[1] = std::min(scene->bounds[1], v[1]);
        scene->bounds[2] = std::max(scene->bounds[2], v[0]);
        scene->bounds[3] = std::max(scene->bounds[3], v[1]);
      }
      scene->triangles.push_back(triangle);
    };
    bool translucent = false;
    for (const auto &t : mesh.triangles) {
      if (canceled && *canceled) return {};
      translucent |= t.opacity < 1;
      if (orbit) {
        auto projected = t.vertices;
        for (auto &p : projected) p = otam::transform(orbitProjection, p);
        appendTriangle(projected, t.color);
      } else
        appendTriangle(t.vertices, t.color);
      if (mesh.paint)
        scene->triangles.back().uv = otam::atlasUV(mesh.paint->layout, t);
      scene->triangles.back().toonSurface  = true;
      scene->triangles.back().illumination = t.illumination;
      if (lighting && !lighting->preserveDefaultLighting) {
        auto &ambient = scene->triangles.back().ambient;
        ambient       = {};
        if (retainFill) {
          const auto i = scene->triangles.size() - 1;
          const auto &color =
              unlitColors.at(perspective ? sourceFaces.at(i) : i);
          const double fill =
              lighting->ambient + (lighting->includeDefaultLighting ? 1. : 0.);
          for (int k = 0; k < 3; ++k)
            ambient[k] =
                float(otglb::srgbToLinear(color[k]) * fill * lighting->master);
        }
      }
    }
    if (mesh.paint || translucent || !assigned.empty() || smoothLighting ||
        hasEnvironment || sampleLights || white) {
      struct MaterialSample {
        std::array<otam::Vec3, 3> positions, normals;
        bool hasNormals = false;
        otam::Color color;
        float opacity;
        int binding = -1;
      };
      std::vector<MaterialSample> samples;
      std::vector<std::array<std::array<double, 2>, 3>> paintUV;
      if (mesh.paint) {
        paintUV.reserve(scene->triangles.size());
        for (const auto &t : scene->triangles) paintUV.push_back(t.uv);
      }
      samples.reserve(mesh.triangles.size());
      std::set<std::string_view> omitted;
      const auto imageInverse = otam::inverse(m_camera.imageToStage);
      for (const auto &triangle : mesh.triangles) {
        MaterialSample sample;
        sample.positions  = triangle.vertices;
        sample.normals    = triangle.normals;
        // Sampling painted diffuse color per pixel must not switch a flat
        // directional light to smooth shading on the rest of the model.
        sample.hasNormals = triangle.hasNormals &&
                            (hasPointLights || smoothLighting ||
                             hasEnvironment || assigned.count(triangle.patch));
        sample.color = triangle.color;
        if (sampleLights) {
          const auto face =
              perspective ? sourceFaces.at(samples.size()) : samples.size();
          sample.color = unlitColors.at(face);
        }
        sample.opacity    = triangle.opacity;
        auto found        = assigned.find(triangle.patch);
        if (found != assigned.end()) {
          sample.binding = int(found->second);
          const auto &resolved = surfaces[found->second];
          resolved.apply(mesh, triangle, sample.color, sample.opacity);
          resolved.checkTransparentEffects(sample.opacity, omitted);
        }
        if (perspective)
          for (auto &p : sample.positions) {
            p                     = otam::transform(imageInverse, p);
            const double distance = 1000.0 / p[2];
            p                     = otam::transform(cameraPose,
                                                    {{p[0] * distance / 1000.0,
                                                      p[1] * distance / 1000.0, -distance}});
          }
        samples.push_back(sample);
      }
      for (auto effect : omitted)
        scene->warnings.push_back("Supported Attributes Preview omits " +
                                  std::string(effect));
      const auto bindings = materials ? *materials : otam::MaterialBindings();
      const bool useRig      = lighting && !lighting->preserveDefaultLighting;
      const auto rig         = lighting ? *lighting : otglb::LightingRig();
      const otam::Vec3 eye{{cameraPose[3], cameraPose[7], cameraPose[11]}};
      if (!white) scene->environments = rig.environments;
      scene->surfaceCount       = scene->triangles.size();
      scene->surfacePerspective = perspective;
      std::vector<std::array<double, 3>> depths;
      if (perspective) {
        depths.reserve(scene->triangles.size());
        for (const auto &t : scene->triangles)
          depths.push_back({{t.vertices[0].depth, t.vertices[1].depth,
                             t.vertices[2].depth}});
      }
      bool finiteFalloff = false, reflective = false;
      for (const auto &entry : assigned) {
        const auto &surface = surfaces[entry.second].surface;
        if (surface.reflectivity > 0) {
          reflective = true;
          finiteFalloff |= surface.reflectivityFalloff > 0;
        }
      }
      auto shade = [samples  = std::move(samples),
                    surfaces = std::move(surfaces), perspective, useRig, rig,
                    eye, orbit, towardViewer, sampleLights, smoothLighting,
                    white, cameraPose, hasLighting = bool(lighting),
                    paint = mesh.paint, paintUV = std::move(paintUV),
                    depths = std::move(depths)](
                       std::size_t index, const std::array<double, 3> &bary) {
        const auto &sample = samples.at(index);
        auto weights        = bary;
        if (perspective) {
          double sum = 0;
          for (int j = 0; j < 3; ++j) {
            weights[j] *= depths[index][j];
            sum += weights[j];
          }
          for (double &w : weights) w /= sum;
        }
        // Paint is premultiplied color over the resolved diffuse source.
        // Its coverage does not change the opacity of glass or other surfaces.
        const ResolvedSurface fallback{otam::Surface(), true, true};
        const auto &binding =
            sample.binding < 0 ? fallback : surfaces.at(sample.binding);
        const auto &surface = binding.surface;
        auto diffuse        = sample.color;
        if (paint && (!white || white->strength < 1)) {
          const auto &uv  = paintUV[index];
          auto coordinate = [&](int axis) {
            double n = 0;
            for (int j = 0; j < 3; ++j) n += weights[j] * uv[j][axis];
            const int size = paint->layout.resolution;
            return std::clamp(int(n * size), 0, size - 1);
          };
          const QRgb px = paint->pixels.pixel(coordinate(0), coordinate(1));
          const float remain = 1 - qAlpha(px) / 255.f;
          diffuse            = {{qRed(px) / 255.f + remain * diffuse[0],
                                 qGreen(px) / 255.f + remain * diffuse[1],
                                 qBlue(px) / 255.f + remain * diffuse[2]}};
        }
        if (!white && sample.binding < 0 && rig.environments.empty() &&
            !sampleLights && !smoothLighting) {
          otglb::SurfaceSample result;
          result.local = {{otglb::srgbToLinear(diffuse[0]),
                           otglb::srgbToLinear(diffuse[1]),
                           otglb::srgbToLinear(diffuse[2])}};
          result.alpha = sample.opacity;
          return result;
        }
        otam::Vec3 position{}, a{}, b{}, view{}, normal{};
        for (int k = 0; k < 3; ++k) {
          for (int j = 0; j < 3; ++j)
            position[k] += weights[j] * sample.positions[j][k];
          a[k]    = sample.positions[1][k] - sample.positions[0][k];
          b[k]    = sample.positions[2][k] - sample.positions[0][k];
          view[k] = orbit ? towardViewer[k] : eye[k] - position[k];
        }
        const auto dot = [](const otam::Vec3 &a, const otam::Vec3 &b) {
          return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        };
        normal = {{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                   a[0] * b[1] - a[1] * b[0]}};
        if (sample.hasNormals) {
          otam::Vec3 smooth{};
          for (int k = 0; k < 3; ++k)
            for (int j = 0; j < 3; ++j)
              smooth[k] += weights[j] * sample.normals[j][k];
          if (dot(smooth, smooth) > 1e-20) normal = smooth;
        }
        const double nl = std::sqrt(dot(normal, normal));
        const double vl = std::sqrt(dot(view, view));
        if (nl < 1e-15 || vl < 1e-15) {
          otglb::SurfaceSample empty;
          empty.alpha = 0;
          return empty;
        }
        const double facing = dot(normal, view) < 0 ? -1 : 1;
        for (int k = 0; k < 3; ++k) {
          normal[k] *= facing / nl;
          view[k] /= vl;
        }
        // The neutral headlight makes smoothing visible without explicit
        // lighting. Reflections preserve the source's local shading.
        const double facingLight = std::max(0.0, dot(normal, view));
        const double headlight   = 0.2 + 0.8 * facingLight;
        const double defaultEnergy =
            rig.includeDefaultLighting
                ? (sample.binding >= 0 ? facingLight
                                       : (smoothLighting ? headlight : 1.0))
                : 0.0;
        // Resolve the override before the ink and visible-light passes. The
        // camera pose maps camera to world, so its transpose maps a world
        // normal to camera space, including nonuniform scale.
        const auto finish = [&](otglb::SurfaceSample result) {
          if (white) {
            otam::Vec3 cn{};
            for (int i = 0; i < 3; ++i)
              for (int j = 0; j < 3; ++j)
                cn[i] += cameraPose[4 * j + i] * normal[j];
            const double length = std::sqrt(dot(cn, cn));
            if (length > 0)
              for (double &v : cn) v /= length;
            result.normal = normal;
            result.view   = view;
            for (auto &v : result.view) v *= vl;
            result.alpha = sample.opacity;
            otglb::applyWhiteRender(result, *white, cn,
                                    hasLighting ? &rig : nullptr, position,
                                    smoothLighting ? headlight : 1.,
                                    smoothLighting ? .2 : 1., false);
          }
          return result;
        };
        if (white && white->strength >= 1) return finish({});
        if (sample.binding < 0 && rig.environments.empty()) {
          auto color         = diffuse;
          float illumination = -1;
          if (useRig) {
            color = litPaletteColor(color, normal, position, rig, illumination,
                                    defaultEnergy);
          } else if (!white || smoothLighting) {
            for (float &channel : color)
              channel = otglb::linearToSrgb(
                   float(otglb::srgbToLinear(channel) * headlight));
          }
          otglb::SurfaceSample result;
          result.local        = {{otglb::srgbToLinear(color[0]),
                                  otglb::srgbToLinear(color[1]),
                                  otglb::srgbToLinear(color[2])}};
          const double fill =
              useRig ? (rig.ambient + (rig.includeDefaultLighting
                                           ? (smoothLighting ? .2 : 1.)
                                           : 0.)) *
                           rig.master
                     : .2;
          for (int k = 0; k < 3; ++k)
            result.ambient[k] = float(otglb::srgbToLinear(diffuse[k]) * fill);
          result.illumination = illumination;
          result.alpha        = sample.opacity;
          return finish(result);
        }
        std::vector<otam::SurfaceLight> lights;
        if (!useRig || (rig.includeDefaultLighting && sample.binding >= 0))
          lights.push_back({view, {{1, 1, 1}}, 1});
        for (const auto &light : rig.lights) {
          otam::SurfaceLight l;
          l.direction = light.direction;
          if (light.point)
            for (int k = 0; k < 3; ++k)
              l.direction[k] = light.point->position[k] - position[k];
          const double length = std::sqrt(dot(l.direction, l.direction));
          if (length < 1e-15) continue;
          for (int k = 0; k < 3; ++k) {
            l.direction[k] /= length;
            l.color[k] = otglb::srgbToLinear(light.color[k]);
          }
          l.intensity = light.diffuse(l.direction, position);
          lights.push_back(l);
        }
        const double ambient =
            rig.ambient + (sample.binding < 0 ? defaultEnergy : 0.0);
        auto color = otam::shadeSurface(surface, diffuse, normal, view, lights,
                                        ambient, rig.master);
        if (sample.binding < 0 && !useRig) {
          const double energy = smoothLighting ? headlight : 1.0;
          for (int k = 0; k < 3; ++k)
            color[k] = float(otglb::srgbToLinear(diffuse[k]) * energy);
        }
        otglb::EnvironmentColor albedo;
        for (int k = 0; k < 3; ++k)
          albedo[k] = float(otglb::srgbToLinear(diffuse[k]) *
                            (1 - surface.ambiance * surface.ambianceBlend));
        otglb::SurfaceSample result;
        result.local   = color;
        result.diffuse = albedo;
        // Ambiance is self illumination. Only the scene fill and diffuse IBL
        // respond to ambient visibility, independent of the specular lobe.
        const double fill =
            sample.binding < 0 && !useRig
                ? (smoothLighting ? .2 : 1.)
                : (rig.ambient +
                   (sample.binding < 0 && rig.includeDefaultLighting
                        ? (smoothLighting ? .2 : 1.)
                        : 0.)) *
                      rig.master;
        for (int k = 0; k < 3; ++k) result.ambient[k] = float(albedo[k] * fill);
        result.normal  = normal;
        result.view    = view;
        for (auto &component : result.view) component *= vl;
        result.reflectivity    = surface.reflectivity;
        result.blend           = surface.reflectiveBlend;
        result.distanceFalloff = surface.reflectivityFalloff;
        result.diffuseFalloff  = surface.diffuseFalloff;
        result.alpha           = sample.opacity;
        if (useRig &&
            (!rig.lights.empty() || rig.ambient > 0 || defaultEnergy > 0)) {
          const auto energy =
              diffuseEnergy(normal, position, rig, defaultEnergy);
          result.illumination =
              otglb::lightLuminance(energy[0], energy[1], energy[2]) *
              rig.master;
        }
        return finish(result);
      };
      scene->setSurfaceShader(std::move(shade));
      if (reflective && rig.environments.empty())
        scene->warnings.push_back(
            "Deferred A:M scene reflections (Reflectivity/Falloff/Blend)");
      if (hasEnvironment && finiteFalloff)
        scene->warnings.push_back(
            "Finite A:M reflection distance falloff excludes the infinite "
            "environment; use Override Material to bypass it");
      for (const auto &binding : bindings)
        for (const auto &attribute : binding.unsupportedBeforeComposition())
          scene->warnings.push_back("Supported Attributes Preview omits " +
                                    attribute);
      if (!assigned.empty())
        scene->warnings.push_back(
            "A:M specular width uses a preview approximation. Hash renderer "
            "parity "
            "is unvalidated.");
    }
    if (!strokes.empty()) {
      const auto first = scene->triangles.size();
      std::vector<std::array<std::array<float, 4>, 3>> colors;
      colors.reserve(strokes.size());
      for (const auto &stroke : strokes) {
        if (canceled && *canceled) return {};
        appendTriangle(stroke.vertices, {});
        colors.push_back(stroke.colors);
      }
      auto surface = std::move(scene->sampleShader);
      std::vector<otam::Color> baseColors;
      if (!surface) {
        baseColors.reserve(first);
        for (std::size_t i = 0; i < first; ++i)
          baseColors.push_back(scene->triangles[i].color);
      }
      scene->sampleShader = [first, surface = std::move(surface),
                             baseColors = std::move(baseColors),
                             colors     = std::move(colors)](
                                std::size_t index,
                                const std::array<double, 3> &bary) {
        if (index < first) {
          if (surface) return surface(index, bary);
          const auto &c = baseColors[index];
          return otglb::ColorPixel{c[0], c[1], c[2], 1};
        }
        const auto &c          = colors[index - first];
        const auto interpolate = [&](int channel) {
          return float(bary[0] * c[0][channel] + bary[1] * c[1][channel] +
                       bary[2] * c[2][channel]);
        };
        return otglb::ColorPixel{interpolate(0), interpolate(1), interpolate(2),
                                 std::clamp(interpolate(3), 0.f, 1.f)};
      };
    }
    return scene;
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool tileIsLinear) const override {
    return tileIsLinear;
  }
  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &info) override {
    bbox = TRectD();
    const auto scene =
        get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
    if (!scene || scene->triangles.empty()) return false;
    const auto &b = scene->bounds;
    bbox          = TRectD(b[0], b[1], b[2], b[3]);
    return !bbox.isEmpty();
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    auto raster = tile.getRaster();
    raster->clear();
    const auto scene =
        get3DRenderScene(frame, info.m_isCanceled, nullptr, nullptr, &info);
    if (!scene || !raster->getLx() || !raster->getLy()) return;
    TRaster32P r32 = raster;
    TRaster64P r64 = raster;
    TRasterFP rf   = raster;
    if (!r32 && !r64 && !rf)
      throw TException("3D model: unsupported output raster");
    const auto &a = info.m_affine;
    otglb::RenderTile request;
    request.width  = raster->getLx();
    request.x      = tile.m_pos.x;
    request.affine = {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}};
    const int band =
        std::max(1, std::min(128, 2 * 1024 * 1024 / request.width));
    for (int y0 = 0; y0 < raster->getLy(); y0 += band) {
      request.y         = tile.m_pos.y + y0;
      request.height    = std::min(band, raster->getLy() - y0);
      const auto pixels = otglb::renderTile(*scene, request, info.m_isCanceled);
      if (pixels.empty()) {
        raster->clear();
        return;
      }
      raster->lock();
      for (int y = 0; y < request.height; ++y)
        for (int x = 0; x < request.width; ++x) {
          const auto p = otglb::outputPixel(
              pixels[std::size_t(y) * request.width + x], raster->isLinear());
          if (r32)
            r32->pixels(y + y0)[x] =
                TPixel32(otglb::displayChannel<UCHAR>(p.r, 255),
                         otglb::displayChannel<UCHAR>(p.g, 255),
                         otglb::displayChannel<UCHAR>(p.b, 255),
                         otglb::displayChannel<UCHAR>(p.alpha, 255));
          else if (r64)
            r64->pixels(y + y0)[x] =
                TPixel64(otglb::displayChannel<USHORT>(p.r, 65535),
                         otglb::displayChannel<USHORT>(p.g, 65535),
                         otglb::displayChannel<USHORT>(p.b, 65535),
                         otglb::displayChannel<USHORT>(p.alpha, 65535));
          else
            rf->pixels(y + y0)[x] = TPixelF(p.r, p.g, p.b, p.alpha);
        }
      raster->unlock();
    }
  }
};
FX_IDENTIFIER_IS_HIDDEN(NativeModelRenderFx, "amModelSnapshot")

TRasterFx *makeAMLevelRenderFx(std::shared_ptr<const otam::Mesh> geometry) {
  auto *fx = new NativeModelRenderFx;
  NativeModelSample sample;
  sample.mesh = std::move(geometry);
  fx->setGeometry(std::move(sample));
  return fx;
}
static TRasterFx *makeModelSnapshot(TXsheet *xsheet, int column, double frame,
                                    bool previewCamera, bool allowGlb,
                                    const AMModelCamera *view = nullptr) {
  auto sample = sampleNativeModel(xsheet, column, frame, allowGlb, true);
  if (!sample) return nullptr;
  auto fx = std::make_unique<NativeModelRenderFx>();
  fx->setGeometry(std::move(sample), true,
                  view ? *view : amModelCamera(xsheet, frame, previewCamera));
  return fx.release();
}
TRasterFx *makeAMLevelRenderFx(TXsheet *xsheet, int column, double frame,
                               bool previewCamera) {
  return makeModelSnapshot(xsheet, column, frame, previewCamera, false);
}
TRasterFx *makeNativeModelRenderFx(TXsheet *xsheet, int column, double frame,
                                   bool previewCamera) {
  return makeModelSnapshot(xsheet, column, frame, previewCamera, true);
}
TRasterFx *makeNativeModelRenderFx(TXsheet *xsheet, int column, double frame,
                                   const AMModelCamera &view) {
  return makeModelSnapshot(xsheet, column, frame, false, true, &view);
}
bool setAMLevelColorFilter(TRasterFx *fx, const TPixel32 &color) {
  auto *model = dynamic_cast<NativeModelRenderFx *>(fx);
  if (!model) return false;
  model->setColorFilter(color);
  return true;
}
static TXshLevel *firstColumnLevel(TFx *fx) {
  auto *levelFx = dynamic_cast<TLevelColumnFx *>(fx);
  auto *column  = levelFx ? levelFx->getColumn() : nullptr;
  int first = 0, last = -1;
  if (!column || column->getRange(first, last) <= 0) return nullptr;
  return column->getCell(first).m_level.getPointer();
}
std::shared_ptr<const otam::Model> amCageSourceModel(TFx *fx, int row) {
  while (fx && fx->getFxType() == "STD_amDistortionCageFx")
    fx = fx->getInputPort(0)->getFx();
  auto *levelFx = dynamic_cast<TLevelColumnFx *>(fx);
  auto *column  = levelFx ? levelFx->getColumn() : nullptr;
  if (!column) return {};
  const auto cell = column->getCell(row);
  auto *level =
      cell.isEmpty() ? firstColumnLevel(fx) : cell.m_level.getPointer();
  const auto *am = level ? level->getAMLevel() : nullptr;
  return am ? am->editableModel() : nullptr;
}

bool isAMModelColumn(TFx *fx) {
  auto *level = firstColumnLevel(fx);
  return level && level->getAMLevel();
}
bool isNativeModelColumn(TFx *fx) {
  auto *level = firstColumnLevel(fx);
  return level && isNativeModelLevel(level->getType());
}
std::shared_ptr<const otglb::RenderScene> prepareNativeModelColumnRenderScene(
    TLevelColumnFx *column, double frame, const int *canceled,
    const otglb::LightingRig *lighting,
    const std::vector<otglb::ModelTransform> *transforms,
    const TRenderSettings *settings, const otam::MaterialBindings *materials,
    const otam::InkBindings *ink, const otam::NormalSmoothingStack *smoothing) {
  if (!column || !column->getColumn() || (canceled && *canceled)) return {};
  auto *source        = column->getColumn();
  TRasterFxP snapshot = makeNativeModelRenderFx(
      source->getXsheet(), source->getIndex(), frame, false);
  const auto *model =
      dynamic_cast<const T3DRenderSource *>(snapshot.getPointer());
  return model ? model->get3DRenderScene(frame, canceled, lighting, transforms,
                                         settings, materials, ink, smoothing)
               : nullptr;
}
