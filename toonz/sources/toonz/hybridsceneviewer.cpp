#include "toonz/amlevelrender.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshleveltypes.h"
#include "hybridsceneviewer.h"

#include "tapp.h"
#include "tools/toolcommandids.h"
#include "tools/toolhandle.h"
#include "liverendercontroller.h"
#include "livegpu.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"
#include "toonz/scenefx.h"
#include "toonz/fxdag.h"
#include "toonz/tscenehandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshlevel.h"
#include "toonz/childstack.h"
#include "toonz/palettecontroller.h"
#include "toonz/tpalettehandle.h"
#include "menubarcommandids.h"
#include <QLabel>
#include <QAction>
#include "texception.h"

#include "../stdfx/t3dsource.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheethandle.h"
#include "toonz/txsheet.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/tcamera.h"
#include "toonz/stage.h"
#include "tundo.h"
#include "amframing.h"
#include "amrigidview.h"
#include "modelproxy.h"
#include "viewertarget.h"
#include "toonz/onionskinmask.h"
#include "toonz/txshsimplelevel.h"
#include <QScopedValueRollback>
#include <QtCore/qscopeguard.h>

#include <QDebug>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLTexture>

#include <algorithm>
#include <exception>
#include <limits>
#include <vector>
#include <set>
#include <functional>
#include <cmath>

namespace {
// Compatibility-profile state is required by the inherited Viewer too. Keep
// the incoming shader program, matrix mode, model-view stack and attributes.
class ModelDrawScope {
  GLint m_matrixMode            = GL_MODELVIEW;
  GLint m_program               = 0;
  QOpenGLFunctions *m_functions = nullptr;

public:
  ModelDrawScope() {
    glGetIntegerv(GL_MATRIX_MODE, &m_matrixMode);
    glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
    m_functions = QOpenGLContext::currentContext()->functions();
    m_functions->glUseProgram(0);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    m_functions->glActiveTexture(GL_TEXTURE0);
    glMatrixMode(GL_TEXTURE);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_FOG);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthRange(0.0, 1.0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LEQUAL);
    glClearDepth(1.0);
    // Initial mesh-to-mesh depth only. The existing 2D painter does not yet
    // supply compatible depth. Shared 2D/3D occlusion is a separate gate.
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_BLEND);
    m_functions->glBlendEquation(GL_FUNC_ADD);
    m_functions->glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                     GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }
  ~ModelDrawScope() {
    glMatrixMode(GL_TEXTURE);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(m_matrixMode);
    glPopAttrib();
    m_functions->glUseProgram(m_program);
  }
};
template <class Mesh>
std::shared_ptr<otglb::ViewerGeometry> viewerBounds(const Mesh &mesh,
                                                    double units = 1) {
  auto result                    = std::make_shared<otglb::ViewerGeometry>();
  result->stageUnitsPerModelUnit = units;
  result->wireframe              = true;
  if (mesh.triangles.empty()) return result;
  std::array<double, 6> b;
  const auto &first = mesh.triangles.front().vertices[0];
  b = {{first[0], first[1], first[2], first[0], first[1], first[2]}};
  for (const auto &t : mesh.triangles)
    for (const auto &p : t.vertices)
      for (int k = 0; k < 3; ++k) {
        b[k]     = std::min(b[k], p[k]);
        b[k + 3] = std::max(b[k + 3], p[k]);
      }
  const otam::Vec3 corners[] = {{{b[0], b[1], b[2]}}, {{b[3], b[1], b[2]}},
                                {{b[3], b[4], b[2]}}, {{b[0], b[4], b[2]}},
                                {{b[0], b[1], b[5]}}, {{b[3], b[1], b[5]}},
                                {{b[3], b[4], b[5]}}, {{b[0], b[4], b[5]}}};
  const int faces[][3]       = {{0, 1, 2}, {0, 2, 3}, {4, 5, 6}, {4, 6, 7},
                                {0, 1, 5}, {0, 5, 4}, {2, 3, 7}, {2, 7, 6},
                                {0, 3, 7}, {0, 7, 4}, {1, 2, 6}, {1, 6, 5}};
  for (const auto &f : faces)
    result->triangles.push_back(
        {{{corners[f[0]], corners[f[1]], corners[f[2]]}},
         mesh.triangles[0].color});
  return result;
}
}  // namespace

// Compile the same opaque faces once per visible instance. Only the bone and
// camera matrices change during playback. A 2D stroke does not touch this data.
struct HybridSceneViewer::RigidDraw {
  std::weak_ptr<const otam::Mesh> source;
  std::shared_ptr<const otam::PaintTexture> paint;
  std::vector<otam::RigidPart> parts;
  GLuint first = 0;

  ~RigidDraw() {
    if (first) glDeleteLists(first, GLsizei(parts.size()));
  }

  void compile(const otam::Mesh &mesh) {
    if (parts.empty()) return;
    // The 2D pass shares this context. Its pending errors must not disable
    // the cache for the lifetime of the model. Bound the drain in case the
    // context itself has failed.
    for (int i = 0; ::glGetError() != GL_NO_ERROR; ++i)
      if (i >= 7) return;
    first = glGenLists(GLsizei(parts.size()));
    if (!first) return;
    for (std::size_t i = 0; i < parts.size(); ++i) {
      glNewList(first + GLuint(i), GL_COMPILE);
      glBegin(GL_TRIANGLES);
      for (auto j = parts[i].begin; j < parts[i].end; ++j) {
        const auto &face = mesh.triangles[j];
        glColor3f(face.color[0], face.color[1], face.color[2]);
        std::array<std::array<double, 2>, 3> uv;
        if (paint) uv = otam::atlasUV(paint->layout, face);
        for (int k = 0; k < 3; ++k) {
          if (paint) glTexCoord2d(uv[k][0], uv[k][1]);
          glVertex3dv(face.vertices[k].data());
        }
      }
      glEnd();
      glEndList();
      if (::glGetError() != GL_NO_ERROR || !glIsList(first + GLuint(i))) {
        glDeleteLists(first, GLsizei(parts.size()));
        first = 0;
        return;
      }
    }
  }

  void draw(const otam::RigidView &view, double center, double scale) const {
    for (std::size_t i = 0; i < parts.size(); ++i) {
      auto m = view.transforms[i];
      // Spread reciprocal depth before converting to GL's column-major
      // matrix. Keep the perspective divide for hardware UV interpolation.
      for (int k = 0; k < 4; ++k)
        m[8 + k] = (m[8 + k] - center * m[12 + k]) * scale;
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < r; ++c) std::swap(m[4 * r + c], m[4 * c + r]);
      glPushMatrix();
      glMultMatrixd(m.data());
      glCallList(first + GLuint(i));
      glPopMatrix();
    }
  }
};

HybridSceneViewer::HybridSceneViewer(ImageUtils::FullScreenWidget *parent)
    : SceneViewer(parent), m_proxyCache(std::make_unique<ModelProxyCache>()) {
  setProperty("ot3dHybridViewer", true);
  m_liveStatus = new QLabel(this);
  m_liveStatus->setAttribute(Qt::WA_TransparentForMouseEvents);
  m_liveStatus->setStyleSheet(
      "QLabel { background: rgba(25,25,25,200); color: #eee; padding: 4px; }");
  m_liveStatus->move(8, 8);
  m_liveStatus->hide();
  m_liveGpu.reset(new otglb::LiveGpu);
  m_liveController.reset(new LiveRenderController(this));
  m_liveController->completed =
      [this](std::shared_ptr<const otglb::LiveFrame> frame,
             const QString &error) {
        if (!m_liveRender) return;
        if (frame) {
          for (const auto &warning : frame->warnings)
            reportDiagnostic(QString::fromStdString(warning));
          m_liveFrame  = std::move(frame);
          m_liveFailed = false;
        }
        if (!error.isEmpty()) {
          m_liveFrame.reset();
          m_liveFailed = true;
          reportDiagnostic(error);
        }
        if (!error.isEmpty()) setLiveStatus(error);
        update();
      };
  auto *app  = TApp::instance();
  auto dirty = [this] { invalidateLive(); };
  connect(app->getCurrentScene(), &TSceneHandle::sceneChanged, this, dirty);
  connect(app->getCurrentScene(), &TSceneHandle::sceneSwitched, this, [this] {
    m_proxyCache->clear();
    m_liveFrame.reset();
    invalidateLive();
  });
  connect(app->getCurrentFrame(), &TFrameHandle::frameSwitched, this, dirty);
  connect(app->getCurrentFx(), &TFxHandle::fxChanged, this, dirty);
  connect(app->getCurrentFx(), &TFxHandle::fxSwitched, this, dirty);
  connect(app->getCurrentObject(), &TObjectHandle::objectChanged, this,
          [this](bool dragging) {
            // Show intermediate transforms during a drag. Superseding every
            // in-flight snapshot can leave the displayed model stationary.
            invalidateLive(!dragging);
          });
  connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetChanged, this, dirty);
  connect(app->getCurrentXsheet(), &TXsheetHandle::xsheetSwitched, this,
          [this] {
            m_liveFrame.reset();
            invalidateLive();
          });
  connect(app->getCurrentLevel(), &TXshLevelHandle::xshLevelChanged, this,
          dirty);
  connect(app->getPaletteController()->getCurrentLevelPalette(),
          &TPaletteHandle::colorStyleChanged, this, dirty);
  connect(app->getPaletteController()->getCurrentLevelPalette(),
          &TPaletteHandle::paletteChanged, this, dirty);
}
void HybridSceneViewer::initializeGL() {
  SceneViewer::initializeGL();
  disconnect(m_liveContextConnection);
  m_liveContextConnection = connect(
      context(), &QOpenGLContext::aboutToBeDestroyed, this,
      [this] { releaseLiveGpu(); }, Qt::DirectConnection);
}
HybridSceneViewer::~HybridSceneViewer() {
  auto *app = TApp::instance();
  if (app->getActiveViewer() == this) app->setActiveViewer(nullptr);
  disconnect(m_liveContextConnection);
  releaseLiveGpu();
}
void HybridSceneViewer::releaseLiveGpu() {
  if (!context()) return;
  makeCurrent();
  m_rigidDraws.clear();
  m_paintTextures.clear();
  m_liveGpu->release();
  doneCurrent();
}
void HybridSceneViewer::bindPaint(
    const std::shared_ptr<const otam::PaintTexture> &paint) {
  if (!paint) {
    glDisable(GL_TEXTURE_2D);
    return;
  }
  // Only the active stroke is mutable. Upload its changed tiles between
  // events, leaving other viewers and render snapshots untouched.
  const bool preview = paint == m_paintView.preview.lock();
  auto &texture = m_paintTextures[paint];
  if (!texture) {
    texture = std::make_unique<QOpenGLTexture>(
        paint->pixels, QOpenGLTexture::DontGenerateMipMaps);
    texture->setMinMagFilters(QOpenGLTexture::Nearest, QOpenGLTexture::Nearest);
    texture->setWrapMode(QOpenGLTexture::ClampToEdge);
  } else if (preview && texture->isStorageAllocated()) {
    for (const auto &rect : m_paintView.dirty) {
      const auto rgba =
          paint->pixels.copy(rect).convertToFormat(QImage::Format_RGBA8888);
      if (!rgba.isNull())
        texture->setData(rect.x(), rect.y(), 0, rect.width(), rect.height(), 1,
                         QOpenGLTexture::RGBA, QOpenGLTexture::UInt8,
                         rgba.constBits());
    }
  }
  if (preview) m_paintView.dirty = QRegion();
  if (!texture->isStorageAllocated()) {
    glDisable(GL_TEXTURE_2D);
    reportDiagnostic(tr("Unable to upload patch paint. Use Preview."));
    return;
  }
  texture->bind();
  glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_DECAL);
  glEnable(GL_TEXTURE_2D);
}
void HybridSceneViewer::invalidateLive(bool cancelPreparation) {
  m_editGeometry.reset();
  m_editRoot   = nullptr;
  m_liveDirty  = true;
  m_liveFailed = false;
  if (cancelPreparation) m_liveController->invalidate();
  update();
}
void HybridSceneViewer::setLiveStatus(const QString &message) {
  if (m_liveStatus->text() == message) return;
  m_liveStatus->setText(message);
  m_liveStatus->adjustSize();
}
void HybridSceneViewer::setLiveRenderEnabled(bool enabled) {
  if (m_liveRender == enabled) return;
  m_liveRender = enabled;
  if (!enabled) m_liveStatus->hide();
  if (!enabled) {
    m_liveController->invalidate();
    m_liveFrame.reset();
  } else {
    enablePreview(NO_PREVIEW);
    invalidateLive();
  }
  emit liveRenderToggled(enabled);
  update();
}
void HybridSceneViewer::setLiveSsaoEnabled(bool enabled) {
  if (m_liveSsao == enabled) return;
  m_liveSsao = enabled;
  m_liveFrame.reset();
  invalidateLive();
}
bool HybridSceneViewer::drawLive() {
  m_liveStatus->show();
  auto *app = TApp::instance();
  if (isPreviewEnabled() || is3DView() || m_drawEditingLevel ||
      m_drawCameraTest ||
      app->getCurrentScene()->getScene()->getChildStack()->getAncestorCount() >
          0) {
    if (!m_livePaused) {
      m_livePaused = true;
      invalidateLive();
    }
    setLiveStatus(isPreviewEnabled()
                      ? tr("Live Render paused — Preview is on")
                      : tr("Live Render paused — return to scene camera view"));
    return false;
  }
  m_livePaused = false;
  if (m_liveDirty || m_liveController->busy())
    setLiveStatus(tr("Live Render — updating"));
  if (m_liveDirty && !m_liveController->busy()) {
    m_liveDirty = false;
    try {
      auto *scene     = app->getCurrentScene()->getScene();
      auto *xsheet    = app->getCurrentXsheet()->getXsheet();
      const int frame = app->getCurrentFrame()->getFrame();
      auto *output    = xsheet->getFxDag()->getOutputFx(0);
      TFxP root       = output && output->getInputPortCount()
                            ? output->getInputPort(0)->getFx()
                            : nullptr;
      if (!root) root = xsheet->getFxDag()->getXsheetFx();
      // Stage-image coordinates match the ordinary camera-view transform.
      auto snapshot =
          buildSceneGeometryFx(scene, frame, xsheet, root, BSFX_COLUMN_TR);
      TRenderSettings settings =
          scene->getProperties()->getPreviewProperties()->getRenderSettings();
      settings.m_bpp              = 128;
      settings.m_linearColorSpace = true;
      m_liveController->prepare(snapshot ? snapshot->clone(true) : TFxP(),
                                frame, settings, m_liveSsao);
    } catch (const TException &e) {
      m_liveFailed = true;
      setLiveStatus(QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      m_liveFrame.reset();
      m_liveFailed = true;
      setLiveStatus(QString::fromUtf8(e.what()));
    }
  }
  if (!m_liveFrame || m_liveFailed) return false;
  QMatrix4x4 matrix;
  const auto a = getViewMatrix();
  matrix(0, 0) = float(2 * a.a11 / width());
  matrix(0, 1) = float(2 * a.a12 / width());
  matrix(0, 3) = float(2 * a.a13 / width());
  matrix(1, 0) = float(2 * a.a21 / height());
  matrix(1, 1) = float(2 * a.a22 / height());
  matrix(1, 3) = float(2 * a.a23 / height());
  QString error;
  ModelDrawScope scope;
  if (m_liveGpu->draw(m_liveFrame, matrix, width(), height(), error)) {
    if (!m_liveDirty && !m_liveController->busy())
      setLiveStatus(tr("Live Render — GPU"));
    return true;
  }
  m_liveFailed = true;
  setLiveStatus(error);
  reportDiagnostic(error);
  return false;
}

void HybridSceneViewer::reportDiagnostic(const QString &message) {
  if (m_reportedDiagnostics.contains(message)) return;
  if (m_reportedDiagnostics.size() < 64) {
    m_reportedDiagnostics.insert(message);
    qWarning().noquote() << "OT3D Viewer:" << message;
  }
  setToolTip(message);
}

struct HybridSceneViewer::ModelPass {
  TAffine view;
  int proxyColumn   = -1;
  int editingPoints = -1;
  bool painting = false, sculpting = false;
  bool orbitStill = false, stillWireframe = false;
};

TRasterImageP HybridSceneViewer::captureModelProxy(int column,
                                                   const QSize &size,
                                                   const TAffine &view) {
  ViewerTarget::Scope scope;
  const int w = size.width(), h = size.height();
  for (int i = 0; glGetError() != GL_NO_ERROR; ++i)
    if (i >= 7) return {};
  QOpenGLFramebufferObject target(
      size, QOpenGLFramebufferObject::CombinedDepthStencil);
  if (!ViewerTarget::bind(target, size)) return {};
  if (!drawModels({view, column}, {})) return {};

  // ModelDrawScope blends into transparent black with separate alpha.
  // OT rasters and GL pixels both start at the bottom left.
  TRaster32P raster(w, h);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glPixelStorei(GL_PACK_ROW_LENGTH, raster->getWrap());
  glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_PACK_SKIP_ROWS, 0);
  raster->lock();
  glReadPixels(0, 0, w, h, TGL_FMT, TGL_TYPE, raster->getRawData());
  raster->unlock();
  if (glGetError() != GL_NO_ERROR) return {};
  return TRasterImageP(raster);
}

QImage HybridSceneViewer::capture3DView(const QSize &size, bool drawings,
                                        bool wireframe) {
  if (!canSave3DView() || !isValid() || size.isEmpty() ||
      size.width() > NativeModelProxyMaxSide ||
      size.height() > NativeModelProxyMaxSide ||
      qint64(size.width()) * size.height() > NativeModelProxyMaxPixels)
    return {};
  auto *previous = QOpenGLContext::currentContext();
  auto *surface  = previous ? previous->surface() : nullptr;
  if (previous != context()) makeCurrent();
  const auto release = qScopeGuard([&] {
    if (previous == context()) return;
    if (QOpenGLContext::currentContext() == context()) doneCurrent();
    if (previous && surface) previous->makeCurrent(surface);
  });
  if (!context() || QOpenGLContext::currentContext() != context()) return {};

  return ViewerTarget::orbit({width(), height()}, size, [&] {
    mult3DMatrix();
    // Visit only the current exposure, with no onion skins, tools, guides
    // or display checks. Models get their own shared depth pass afterwards.
    if (drawings) {
      QScopedValueRollback<bool> fill(TXshSimpleLevel::m_fillFullColorRaster,
                                      false);
      QScopedValueRollback<bool> rasterize(TXshSimpleLevel::m_rasterizePli,
                                           false);
      auto *app = TApp::instance();
      OnionSkinMask mask;
      mask.clear();
      mask.setShowShiftOrigin(false);
      Stage::VisitArgs args;
      args.m_scene    = app->getCurrentScene()->getScene();
      args.m_xsh      = app->getCurrentXsheet()->getXsheet();
      args.m_row      = app->getCurrentFrame()->getFrame();
      args.m_col      = -1;
      args.m_osm      = &mask;
      args.m_camera3d = true;
      ImagePainter::VisualSettings settings;
      settings.m_plasticVisualSettings.m_drawMeshesWireframe = false;
      settings.m_useChecks                                   = false;
      Stage::OpenGlPainter painter(
          TAffine(), TRect(0, 0, size.width() - 1, size.height() - 1), settings,
          false, true);
      painter.enableCamera3D(true);
      Stage::visit(painter, args);
    }
    ModelPass pass;
    pass.orbitStill     = true;
    pass.stillWireframe = wireframe;
    drawModels(pass, {});
  });
}

Stage::ModelProxies HybridSceneViewer::modelProxies(TXsheet *sheet, int row,
                                                    int editingColumn) {
  Stage::ModelProxies result;
  const auto &plastic = visualSettings().m_plasticVisualSettings;
  for (int i = 0; i < sheet->getColumnCount(); ++i) {
    auto *column = sheet->getColumn(i);
    auto *track  = column ? column->getLevelColumn() : nullptr;
    if (!track || !track->modelProxyId() || i == editingColumn ||
        !column->isCamstandVisible() || column->getOpacity() == 0 ||
        plastic.m_showOriginalColumn == column)
      continue;
    const auto cell = sheet->getCell(row, i);
    if (cell.isEmpty() || !isNativeModelLevel(cell.m_level->getType()))
      continue;
    try {
      // A camera proxy is an output snapshot. Never reuse it for an
      // editing-only hide or isolation.
      if (auto *level = cell.m_level->getAMLevel()) {
        const auto mask = level->visibilityMask();
        if (mask && mask->hasEditMask) continue;
      }
      // Plastic editing and native point tools need the original geometry.
      if (!plastic.m_applyPlasticDeformation &&
          sheet->getStageObject(TStageObjectId::ColumnId(i))
              ->getPlasticSkeletonDeformation())
        continue;
      auto *camera = sheet->getStageObjectTree()->getCurrentCamera();
      if (!camera) continue;
      auto proxy = m_proxyCache->frame(
          track->modelProxyId(), row, nativeModelProxyKey(sheet, i, row),
          *camera, sheet->getCameraAff(row),
          [this, i](const QSize &size, const TAffine &view) {
            return captureModelProxy(i, size, view);
          });
      if (proxy.image)
        result.emplace(i, std::move(proxy));
      else
        reportDiagnostic(
            tr("Model proxy unavailable. Showing the live model."));
    } catch (const TException &e) {
      reportDiagnostic(QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      reportDiagnostic(QString::fromUtf8(e.what()));
    }
  }
  return result;
}

void HybridSceneViewer::drawScene() {
  if (!isScenePicking()) m_paintView.mesh.reset();
  auto *app        = TApp::instance();
  const auto *tool = app->getCurrentTool()->getTool();
  // A live FX snapshot can lag the stroke, or transform the mesh away
  // from the native CP overlay. Sculpt on the posed column directly.
  const bool sculpting = tool && tool->isEnabled() &&
                         tool->getName() == T_AMSculpt && !isPreviewEnabled() &&
                         !app->getCurrentFrame()->isPlaying();
  const bool painting =
      tool && tool->isEnabled() && !isPreviewEnabled() &&
      !app->getCurrentFrame()->isPlaying() &&
      tool->getTargetType() == TTool::AMModel &&
      (tool->getName() == T_Brush || tool->getName() == T_Eraser ||
       tool->getName() == T_Fill);
  const bool editing = sculpting || painting;
  TXsheet *xsheet    = app->getCurrentXsheet()->getXsheet();
  const int frame    = app->getCurrentFrame()->getFrame();
  // Both A:M point tools author model and muscle Action coordinates before
  // rigging. The Sculpt Tool instead edits the full post-rig pose.
  const int editingPoints = tool && tool->isEnabled() &&
                                    !app->getCurrentFrame()->isPlaying() &&
                                    (tool->getName() == T_ControlPointEditor ||
                                     (tool->getName() == T_Selection &&
                                      tool->getTargetType() == TTool::AMModel))
                                ? app->getCurrentColumn()->getColumnIndex()
                                : -1;

  Stage::ModelProxies proxies;
  if (xsheet && !m_liveRender && !isScenePicking() && !m_drawEditingLevel &&
      !m_drawCameraTest && !isPreviewEnabled() && !is3DView() &&
      !app->getCurrentFrame()->isEditingLevel() &&
      !app->getCurrentScene()
           ->getScene()
           ->getChildStack()
           ->getAncestorCount() &&
      !dynamic_cast<T3DRenderSource *>(app->getCurrentFx()->getFx())) {
    const int editingColumn =
        editing ? app->getCurrentColumn()->getColumnIndex() : editingPoints;
    proxies = modelProxies(xsheet, frame, editingColumn);
  }
  drawSceneWithProxies(proxies);
  if (m_liveRender && !editing && !isScenePicking() && drawLive()) return;
  if (editing && m_liveRender) {
    if (!m_livePaused) {
      m_livePaused = true;
      invalidateLive();
    }
    setLiveStatus(painting ? tr("Live Render paused — Patch Painter")
                           : tr("Live Render paused — A:M Sculpt Tool"));
    m_liveStatus->show();
  } else if (editing) {
    m_liveStatus->hide();
  }
  // Preview already evaluates the final FX tree. Avoid double drawing and
  // leave level editing, picking and the camera-test path with the base class.
  if (isPreviewEnabled() && !m_liveRender) m_liveStatus->hide();
  if (m_drawEditingLevel || m_drawCameraTest || isPreviewEnabled() ||
      isScenePicking())
    return;

  if (xsheet)
    drawModels({getViewMatrix(), -1, editingPoints, painting, sculpting},
               proxies);
}

bool HybridSceneViewer::drawModels(const ModelPass &pass,
                                   const Stage::ModelProxies &proxies) {
  auto *app               = TApp::instance();
  auto *xsheet            = app->getCurrentXsheet()->getXsheet();
  const int frame = app->getCurrentFrame()->getFrame();
  const bool view3D = is3DView();
  const bool capturing    = pass.proxyColumn >= 0;
  const bool wireframe =
      pass.orbitStill ? pass.stillWireframe : !capturing && m_modelWireframe;
  const auto checkBounds = [&] {
    if (pass.orbitStill)
      throw TException(
          tr("This view exceeds the one-million-triangle Viewer limit. "
             "Hide some models before saving.")
              .toStdWString());
  };
  const int editingPoints = pass.editingPoints;
  const bool painting = pass.painting, sculpting = pass.sculpting;
  const bool editing  = painting || sculpting;
  const auto &plastic = visualSettings().m_plasticVisualSettings;
  struct Item {
    std::shared_ptr<const otglb::ViewerGeometry> geometry;
    TAffine placement;
    double z       = 0;
    double opacity = 1;
    const otglb::RenderScene *source = nullptr;
    std::array<float, 4> colorScale{{0, 0, 0, 1}};
    std::size_t sourceStride = 1;
    std::shared_ptr<const otam::Mesh> native;
    const RigidDraw *rigid = nullptr;
    otam::RigidView view;
  };
  struct Translucent {
    const otam::Triangle *face;
    const otam::Mesh *mesh;
    float alpha;
    double depth = 0;
  };
  std::vector<Translucent> translucent;
  std::vector<Item> items;
  std::size_t triangles = 0;
  double farDepth       = std::numeric_limits<double>::infinity();
  double nearDepth      = -farDepth;
  bool hasUnprojectedFx = false;
  // Selecting a merge (or its downstream 3D controller) displays the FX
  // group's geometry, replacing its original columns rather than overdrawing
  // their base poses. Geometry queries never evaluate raster inputs.
  std::set<int> groupedColumns;
  if (editingPoints >= 0 && !m_liveRender) m_liveStatus->hide();
  if (!capturing && editingPoints < 0 && !editing) {
    auto *root = app->getCurrentFx()->getFx();
    std::set<TFx *> visited;
    bool hasGroup                      = false;
    std::function<void(TFx *)> inspect = [&](TFx *fx) {
      if (!fx || !visited.insert(fx).second) return;
      if (visited.size() > 10000)
        throw std::runtime_error("3D group exceeds 10000 FX nodes");
      hasGroup |= dynamic_cast<T3DRenderGroup *>(fx) != nullptr;
      if (auto *level = dynamic_cast<TLevelColumnFx *>(fx))
        if (level->getColumn())
          groupedColumns.insert(level->getColumn()->getIndex());
      const int inputs = dynamic_cast<T3DRenderGroup *>(fx)
                             ? fx->getInputPortCount()
                         : dynamic_cast<T3DRenderSource *>(fx)
                             ? std::min(1, fx->getInputPortCount())
                             : fx->getInputPortCount();
      for (int i = 0; i < inputs; ++i) inspect(fx->getInputPort(i)->getFx());
    };
    try {
      inspect(root);
      if (hasGroup && dynamic_cast<T3DRenderSource *>(root)) {
        if (m_editRoot != root || !m_editGeometry) {
          auto tree =
              buildSceneGeometryFx(app->getCurrentScene()->getScene(), frame,
                                   xsheet, TFxP(root), BSFX_NO_TR);
          const auto *source =
              dynamic_cast<T3DRenderSource *>(tree.getPointer());
          m_editGeometry =
              source ? source->get3DRenderGeometry(frame, nullptr) : nullptr;
          m_editRoot = root;
        }
        if (m_editGeometry) {
          const auto sources = otglb::depthSources(*m_editGeometry);
          std::size_t count  = 0;
          for (const auto &source : sources)
            count += source.scene->triangles.size();
          const bool boxes = count > 1000000;
          if (boxes) checkBounds();
          if (pass.orbitStill) triangles = count;
          for (const auto &view : sources) {
            const auto &source    = *view.scene;
            const auto &placement = view.affine;
            const double determinant =
                placement[0] * placement[4] - placement[1] * placement[3];
            if (!std::isfinite(determinant))
              throw std::runtime_error("Invalid 3D group placement");
            if (std::abs(determinant) < 1e-12) continue;
            if (view3D && !source.unprojectPoint)
              throw std::runtime_error(
                  "This 3D source cannot provide editing geometry");
            auto filter = view.colorScale;
            for (int k = 0; k < 3; ++k)
              filter[k] =
                  1 - (1 - filter[k]) * (1 - m_editGeometry->colorScale[k]);
            filter[3] *= m_editGeometry->colorScale[3];
            if (boxes && source.worldBounds && source.projectTriangle) {
              // Large scenes keep every model visible as a placed bounding box.
              // Full geometry remains available to Preview/final rendering.
              auto geometry = std::make_shared<otglb::ViewerGeometry>();
              geometry->stageUnitsPerModelUnit = 1;
              geometry->wireframe              = true;
              const auto &b                    = *source.worldBounds;
              const otam::Vec3 corners[]       = {
                        {{b[0], b[1], b[2]}}, {{b[3], b[1], b[2]}},
                        {{b[3], b[4], b[2]}}, {{b[0], b[4], b[2]}},
                        {{b[0], b[1], b[5]}}, {{b[3], b[1], b[5]}},
                        {{b[3], b[4], b[5]}}, {{b[0], b[4], b[5]}}};
              const int faces[][3] = {{0, 1, 2}, {0, 2, 3}, {4, 5, 6},
                                      {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                                      {2, 3, 7}, {2, 7, 6}, {0, 3, 7},
                                      {0, 7, 4}, {1, 2, 6}, {1, 6, 5}};
              for (const auto &f : faces) {
                otglb::RenderScene::WorldTriangle triangle{
                    {corners[f[0]], corners[f[1]], corners[f[2]]}};
                if (view3D) {
                  for (auto &p : triangle)
                    if (source.placeWorldPoint)
                      p = source.placeWorldPoint(p, view.affine);
                  geometry->triangles.push_back(
                      {triangle, source.triangles.front().color});
                } else {
                  for (const auto &projected : source.projectTriangle(triangle))
                    geometry->triangles.push_back(
                        {{{{{projected.vertices[0].x, projected.vertices[0].y,
                             projected.vertices[0].depth}},
                           {{projected.vertices[1].x, projected.vertices[1].y,
                             projected.vertices[1].depth}},
                           {{projected.vertices[2].x, projected.vertices[2].y,
                             projected.vertices[2].depth}}}},
                         source.triangles.front().color});
                }
              }
              const auto &a = view.affine;
              items.push_back(
                  {geometry,
                   view3D ? TAffine()
                          : TAffine(a[0], a[1], a[2], a[3], a[4], a[5]),
                   0, filter[3]});
            } else {
              Item item;
              item.source     = &source;
              item.opacity    = filter[3];
              item.colorScale = filter;
              item.sourceStride =
                  boxes ? (source.triangles.size() + 9999) / 10000 : 1;
              const auto &a  = view.affine;
              item.placement = TAffine(a[0], a[1], a[2], a[3], a[4], a[5]);
              items.push_back(std::move(item));
            }
            if (!view3D) {
              if (boxes && items.back().geometry) {
                for (const auto &t : items.back().geometry->triangles)
                  for (const auto &p : t.vertices) {
                    farDepth  = std::min(farDepth, p[2]);
                    nearDepth = std::max(nearDepth, p[2]);
                  }
              } else
                for (const auto &t : source.triangles)
                  for (const auto &p : t.vertices) {
                    farDepth  = std::min(farDepth, p.depth);
                    nearDepth = std::max(nearDepth, p.depth);
                  }
            }
          }
          if (!pass.orbitStill && !m_liveRender) {
            setLiveStatus(
                tr("3D group: %1 models%2")
                    .arg(sources.size())
                    .arg(boxes ? tr(" — bounding boxes") : QString()));
            m_liveStatus->show();
          }
        } else
          groupedColumns.clear();
      } else {
        groupedColumns.clear();
        if (!pass.orbitStill && !m_liveRender) m_liveStatus->hide();
      }
    } catch (const std::exception &error) {
      if (pass.orbitStill) throw;
      groupedColumns.clear();
      items.clear();
      reportDiagnostic(QString::fromUtf8(error.what()));
    }
  }
  // Only this draw's visible columns retain display lists. Discard hidden
  // and replaced instances here, while the Viewer's context is current.
  std::set<int> rigidColumns;
  for (int i = 0; i < xsheet->getColumnCount(); ++i) {
    if ((capturing && i != pass.proxyColumn) || groupedColumns.count(i) ||
        proxies.count(i))
      continue;
    auto *column = xsheet->getColumn(i);
    if (!column || !column->isCamstandVisible() ||
        xsheet->getCell(frame, i).isEmpty() || column->getOpacity() == 0)
      continue;
    const auto cell = xsheet->getCell(frame, i);
    if (isNativeModelLevel(cell.m_level->getType())) {
      try {
        const bool sculptColumn =
            sculpting && i == app->getCurrentColumn()->getColumnIndex();
        const bool applyPlastic =
            pass.orbitStill || sculptColumn ||
            (plastic.m_applyPlasticDeformation &&
             plastic.m_showOriginalColumn != column && i != editingPoints);
        const bool applyNativeBones =
            pass.orbitStill || sculptColumn ||
            (i != editingPoints && plastic.m_showOriginalColumn != column);
        auto *level = cell.m_level->getAMLevel();
        auto *track = column->getLevelColumn();
        const auto mask = level ? level->visibilityMask() : nullptr;
        // Keep the exact clipped mesh for paint hit tests and deformers.
        // Orbit, semi-transparent surfaces and near-plane crossings also use
        // the original path, including its sorted second pass.
        if (level && track && !(mask && mask->hasEditMask) && !view3D &&
            !editing && editingPoints != i &&
            (capturing || column->getOpacity() == 255) &&
            !track->getAMAction().action && !track->getAMSculpt().action &&
            !xsheet->getStageObject(TStageObjectId::ColumnId(i))
                 ->getPlasticSkeletonDeformation()) {
          const auto model = level->editableModel();
          const auto mesh  = level->renderMesh(frame);
          if (model && mesh && triangles < 1000000 &&
              mesh->triangles.size() >= 4096 &&
              mesh->triangles.size() <= 1000000 - triangles) {
            const auto paint = level->paintedSurface();
            auto &batch      = m_rigidDraws[i];
            rigidColumns.insert(i);
            if (!batch || batch->source.lock() != mesh ||
                batch->paint != paint) {
              batch         = std::make_unique<RigidDraw>();
              batch->source = mesh;
              batch->paint  = paint;
              batch->parts  = otam::rigidParts(*mesh, *model);
              batch->compile(*mesh);
            }
            if (batch->first) {
              const auto rig    = track->getAMBones();
              const auto camera = amModelCamera(xsheet, frame);
              auto view =
                  otam::rigidView(batch->parts, *model,
                                  applyNativeBones && rig.level == cell.m_level
                                      ? rig.animation.get()
                                      : nullptr,
                                  frame, amModelPlacement(xsheet, i, frame),
                                  camera.pose, camera.imageToStage);
              if (!view.transforms.empty()) {
                for (const auto &warning : mesh->warnings)
                  reportDiagnostic(QString::fromStdString(warning));
                triangles += mesh->triangles.size();
                farDepth   = std::min(farDepth, view.farDepth);
                nearDepth  = std::max(nearDepth, view.nearDepth);
                auto &item = items.emplace_back();
                item.rigid = batch.get();
                item.view  = std::move(view);
                continue;
              }
            }
          }
        }
        auto snapshot = prepareNativeModelGeometry(
            xsheet, i, frame, !view3D, applyPlastic, applyNativeBones);
        if (!snapshot) continue;
        for (const auto &warning : snapshot->warnings)
          reportDiagnostic(QString::fromStdString(warning));
        // Native vertices are already placed. Keep the snapshot alive for
        // the second pass instead of discarding surface alpha in a GLB copy.
        const auto includeDepth = [&](const auto &triangle) {
          if (view3D) return;
          for (const auto &p : triangle.vertices) {
            farDepth  = std::min(farDepth, p[2]);
            nearDepth = std::max(nearDepth, p[2]);
          }
        };
        const double opacity = capturing ? 1.0 : column->getOpacity() / 255.0;
        if (triangles >= 1000000 ||
            snapshot->triangles.size() > 1000000 - triangles) {
          checkBounds();
          if (capturing) return false;
          auto box = viewerBounds(*snapshot);
          triangles += box->triangles.size();
          for (const auto &t : box->triangles) includeDepth(t);
          items.push_back({box, TAffine(), 0, opacity});
          reportDiagnostic(
              tr("Large 3D scene: extra models use wireframe bounds."));
        } else {
          items.push_back({nullptr, TAffine(), 0, opacity});
          items.back().native = snapshot;
          if (painting && i == app->getCurrentColumn()->getColumnIndex() &&
              cell.m_level->getAMLevel()) {
            if (!m_paintView.preview.expired() &&
                (m_paintView.level != cell.m_level->getAMLevel() ||
                 m_paintView.column != i || m_paintView.row != frame ||
                 m_paintView.previewRevision !=
                     cell.m_level->getAMLevel()->revision())) {
              m_paintView.preview.reset();
              m_paintView.dirty = QRegion();
            }
            m_paintView.level       = cell.m_level->getAMLevel();
            m_paintView.column      = i;
            m_paintView.row         = frame;
            m_paintView.perspective = !view3D;
            m_paintView.mesh        = snapshot;
          }
          triangles += snapshot->triangles.size();
          for (const auto &t : snapshot->triangles) {
            if (t.opacity <= 0) continue;
            if (t.opacity < 1)
              translucent.push_back(
                  {&t, snapshot.get(), float(t.opacity * opacity)});
            includeDepth(t);
          }
        }
      } catch (const std::exception &error) {
        if (pass.orbitStill) throw;
        reportDiagnostic(QString::fromUtf8(error.what()));
      }
      continue;
    }
    auto *zerary = column->getZeraryFxColumn();
    if (!zerary) continue;
    auto *source = dynamic_cast<T3DViewerSource *>(
        zerary->getZeraryColumnFx()->getZeraryFx());
    if (!source) continue;
    try {
      auto geometry = source->get3DViewerGeometry(frame);
      if (!geometry) continue;
      for (const auto &warning : geometry->warnings)
        reportDiagnostic(QString::fromStdString(warning));
      if (geometry->triangles.empty()) continue;
      if (triangles >= 1000000 ||
          geometry->triangles.size() > 1000000 - triangles) {
        checkBounds();
        geometry = viewerBounds(*geometry, geometry->stageUnitsPerModelUnit);
        reportDiagnostic(
            tr("Large 3D scene: extra models use wireframe bounds."));
      }
      auto *object      = xsheet->getStageObject(TStageObjectId::ColumnId(i));
      TAffine placement = object->getPlacement(frame);
      if (!view3D) {
        auto *camera = xsheet->getStageObject(
            xsheet->getStageObjectTree()->getCurrentCameraId());
        if (!TStageObject::perspective(
                placement, camera->getPlacement(frame), camera->getZ(frame),
                object->getPlacement(frame), object->getZ(frame),
                object->getGlobalNoScaleZ()))
          continue;
      }
      triangles += geometry->triangles.size();
      hasUnprojectedFx = true;
      items.push_back({geometry, placement, object->getZ(frame),
                       column->getOpacity() / 255.0});
    } catch (const std::exception &error) {
      if (pass.orbitStill) throw;
      reportDiagnostic(QString::fromUtf8(error.what()));
    }
  }
  if (!capturing && !pass.orbitStill) {
    for (auto it = m_rigidDraws.begin(); it != m_rigidDraws.end();) {
      if (!rigidColumns.count(it->first) && !proxies.count(it->first))
        it = m_rigidDraws.erase(it);
      else
        ++it;
    }
  }
  for (auto it = m_paintTextures.begin(); it != m_paintTextures.end();) {
    if (it->first.expired())
      it = m_paintTextures.erase(it);
    else
      ++it;
  }
  if (items.empty()) return false;

  // Camera-projected native meshes store reciprocal depth, which can span
  // a tiny fraction of the Viewer depth buffer. Spread those values out with
  // one affine map so thin layers keep their order and interpolate correctly.
  const double depthSpan   = nearDepth - farDepth;
  const bool spreadDepth   = !view3D && !hasUnprojectedFx && depthSpan > 0;
  const double depthCenter = spreadDepth ? (farDepth + nearDepth) * 0.5 : 0;
  const double depthScale =
      spreadDepth ? 2000.0 / std::max(depthSpan, 1e-6) : 1;

  ModelDrawScope scope;
  const std::shared_ptr<const otam::PaintTexture> preview =
      pass.orbitStill ? nullptr : m_paintView.preview.lock();
  const auto paintFor = [&](const otam::Mesh &mesh)
      -> const std::shared_ptr<const otam::PaintTexture> & {
    return preview && &mesh == m_paintView.mesh.get() ? preview : mesh.paint;
  };
  // The camera path has already divided by depth. Supply reciprocal depth
  // as Q so the texture stays fixed under perspective and near clipping.
  const auto texCoord = [](const std::array<double, 2> &uv, double q) {
    glTexCoord4d(uv[0] * q, uv[1] * q, 0, q);
  };
  const auto drawNative = [&](const otam::Triangle &t, const otam::Mesh &mesh,
                              float alpha) {
    glColor4f(t.color[0], t.color[1], t.color[2], alpha);
    std::array<std::array<double, 2>, 3> uv;
    const auto &paint = paintFor(mesh);
    if (paint) uv = otam::atlasUV(paint->layout, t);
    for (int i = 0; i < 3; ++i) {
      const auto &p = t.vertices[i];
      if (paint) texCoord(uv[i], view3D ? 1.0 : p[2]);
      glVertex3d(p[0], p[1], (p[2] - depthCenter) * depthScale);
    }
  };
  for (const auto &item : items) {
    glPushMatrix();
    if (!view3D) tglMultMatrix(pass.view);
    if (view3D) glTranslated(0, 0, item.z);
    tglMultMatrix(item.placement);
    if (item.rigid) {
      glPolygonMode(GL_FRONT_AND_BACK, wireframe ? GL_LINE : GL_FILL);
      bindPaint(item.rigid->paint);
      item.rigid->draw(item.view, depthCenter, depthScale);
      glPopMatrix();
      continue;
    }
    if (item.source) {
      const auto &source = *item.source;
      // Group placement is a screen affine; apply it at the original depth
      // before drawing unprojected geometry in the orbiting 3D Viewer.
      if (view3D) {
        // The common draw setup already multiplied the screen affine; undo it.
        tglMultMatrix(item.placement.inv());
      }
      glPolygonMode(GL_FRONT_AND_BACK,
                    (wireframe || source.wireframe) ? GL_LINE : GL_FILL);
      bindPaint(source.paint);
      glBegin(GL_TRIANGLES);
      for (std::size_t i = 0; i < source.triangles.size();
           i += item.sourceStride) {
        const auto &triangle = source.triangles[i];
        const auto &f        = item.colorScale;
        glColor4f((1 - f[0]) * triangle.color[0] + f[0],
                  (1 - f[1]) * triangle.color[1] + f[1],
                  (1 - f[2]) * triangle.color[2] + f[2], float(item.opacity));
        for (int k = 0; k < 3; ++k) {
          const auto &v = triangle.vertices[k];
          if (source.paint)
            texCoord(triangle.uv[k],
                     !view3D && source.surfacePerspective ? v.depth : 1.);
          if (view3D) {
            auto point    = source.unprojectPoint(v);
            const auto &a = item.placement;
            if (source.placeWorldPoint)
              point = source.placeWorldPoint(
                  point, {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}});
            glVertex3d(point[0] * source.viewerUnitsPerWorldUnit,
                       point[1] * source.viewerUnitsPerWorldUnit,
                       point[2] * source.viewerUnitsPerWorldUnit);
          } else
            glVertex3d(
                v.x, v.y,
                spreadDepth ? (v.depth - depthCenter) * depthScale : v.depth);
        }
      }
      glEnd();
      glPopMatrix();
      continue;
    }
    const bool target =
        !pass.orbitStill && item.native && item.native == m_paintView.mesh;
    if (target) {
      GLdouble matrix[16];
      glGetDoublev(GL_MODELVIEW_MATRIX, matrix);
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          m_paintView.toScreen[4 * r + c] = matrix[4 * c + r];
    }
    const bool lines =
        (!target && wireframe) || (item.geometry && item.geometry->wireframe);
    glPolygonMode(GL_FRONT_AND_BACK, lines ? GL_LINE : GL_FILL);
    if (item.geometry) {
      const double units = item.geometry->stageUnitsPerModelUnit;
      glScaled(units, units, units);
    }
    const auto drawFace = [&](const auto &triangle) {
      glColor4f(triangle.color[0], triangle.color[1], triangle.color[2],
                float(item.opacity));
      for (const auto &p : triangle.vertices) {
        if (spreadDepth)
          glVertex3d(p[0], p[1], (p[2] - depthCenter) * depthScale);
        else
          glVertex3dv(p.data());
      }
    };
    bindPaint(item.native ? paintFor(*item.native) : nullptr);
    glBegin(GL_TRIANGLES);
    if (item.native) {
      for (const auto &t : item.native->triangles)
        if (t.opacity >= 1) drawNative(t, *item.native, float(item.opacity));
    } else {
      for (const auto &t : item.geometry->triangles) drawFace(t);
    }
    glEnd();
    glPopMatrix();
  }
  if (translucent.empty()) return true;

  // Camera meshes already use reciprocal distance. In the orbiting Viewer
  // use eye-space Z instead. Larger values are nearer in either case.
  if (!view3D) tglMultMatrix(pass.view);
  GLdouble view[16];
  glGetDoublev(GL_MODELVIEW_MATRIX, view);
  for (auto &entry : translucent)
    for (const auto &p : entry.face->vertices)
      entry.depth += view[2] * p[0] + view[6] * p[1] + view[10] * p[2];
  std::stable_sort(translucent.begin(), translucent.end(),
                   [](const Translucent &a, const Translucent &b) {
                     return a.depth < b.depth;
                   });
  // Test against the complete opaque scene. ModelDrawScope restores the
  // depth mask, blending and matrices before any subsequent 2D drawing.
  glDepthMask(GL_FALSE);
  const otam::Mesh *bound = nullptr;
  for (const auto &entry : translucent) {
    if (!bound || paintFor(*bound) != paintFor(*entry.mesh) ||
        (bound == m_paintView.mesh.get()) !=
            (entry.mesh == m_paintView.mesh.get())) {
      if (bound) glEnd();
      bound = entry.mesh;
      glPolygonMode(
          GL_FRONT_AND_BACK,
          wireframe && bound != m_paintView.mesh.get() ? GL_LINE : GL_FILL);
      bindPaint(paintFor(*bound));
      glBegin(GL_TRIANGLES);
    }
    drawNative(*entry.face, *entry.mesh, entry.alpha);
  }
  glEnd();
  return true;
}

namespace {
class Frame3DCameraUndo final : public TUndo {
  std::array<TDoubleParamP, 3> m_params, m_before, m_after;
  void restore(const std::array<TDoubleParamP, 3> &values) const {
    for (int k = 0; k < 3; ++k) m_params[k]->copy(values[k].getPointer());
    auto *app = TApp::instance();
    app->getCurrentObject()->notifyObjectIdChanged(false);
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->setDirtyFlag(true);
  }

public:
  Frame3DCameraUndo(TStageObject *camera, double frame,
                    const otam::Vec3 &delta) {
    const TStageObject::Channel channels[] = {
        TStageObject::T_X, TStageObject::T_Y, TStageObject::T_Z};
    for (int k = 0; k < 3; ++k) {
      m_params[k] = camera->getParam(channels[k]);
      m_before[k] = static_cast<TDoubleParam *>(m_params[k]->clone());
      m_after[k]  = static_cast<TDoubleParam *>(m_params[k]->clone());
      m_after[k]->setValue(frame, m_params[k]->getValue(frame) + delta[k]);
    }
  }
  void undo() const override { restore(m_before); }
  void redo() const override { restore(m_after); }
  int getSize() const override { return sizeof(*this); }
  QString getHistoryString() override {
    return QObject::tr("Frame 3D Group with Camera");
  }
};
}  // namespace

void HybridSceneViewer::frame3DGroupWithCamera() {
  auto *app   = TApp::instance();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (!sheet || app->getCurrentFrame()->isEditingLevel()) return;
  try {
    const int frame = app->getCurrentFrame()->getFrame();
    std::optional<std::array<double, 6>> bounds;
    auto *root = app->getCurrentFx()->getFx();
    if (m_editRoot == root && m_editGeometry)
      bounds = m_editGeometry->worldBounds;
    if (!bounds && root && dynamic_cast<T3DRenderSource *>(root)) {
      auto tree = buildSceneGeometryFx(app->getCurrentScene()->getScene(),
                                       frame, sheet, TFxP(root), BSFX_NO_TR);
      const auto *source = dynamic_cast<T3DRenderSource *>(tree.getPointer());
      const auto scene =
          source ? source->get3DRenderGeometry(frame, nullptr) : nullptr;
      if (scene) bounds = scene->worldBounds;
    }
    if (!bounds) {
      for (int i = 0; i < sheet->getColumnCount(); ++i) {
        auto *column    = sheet->getColumn(i);
        const auto cell = sheet->getCell(frame, i);
        if (!column || !column->isCamstandVisible() || cell.isEmpty() ||
            !isNativeModelLevel(cell.m_level->getType()))
          continue;
        const auto mesh = prepareNativeModelGeometry(sheet, i, frame, false);
        if (!mesh) continue;
        for (const auto &triangle : mesh->triangles)
          for (const auto &p : triangle.vertices) {
            if (!bounds) bounds = {{p[0], p[1], p[2], p[0], p[1], p[2]}};
            for (int k = 0; k < 3; ++k) {
              (*bounds)[k]     = std::min((*bounds)[k], p[k]);
              (*bounds)[k + 3] = std::max((*bounds)[k + 3], p[k]);
            }
          }
      }
    }
    if (!bounds) throw std::runtime_error("No native 3D model bounds to frame");
    auto *tree        = sheet->getStageObjectTree();
    auto *camera      = sheet->getStageObject(tree->getCurrentCameraId());
    const auto size   = tree->getCurrentCamera()->getSize();
    const auto pose   = amModelCamera(sheet, frame).pose;
    const auto offset = otam::cameraFrameOffset(
        *bounds, pose, size.lx * Stage::inch, size.ly * Stage::inch);
    const auto next = otam::transform(pose, offset);
    const otam::Vec3 current{{pose[3], pose[7], pose[11]}};
    const auto parentId = camera->getParent();
    const auto parent =
        parentId == TStageObjectId::NoneId
            ? otam::identity()
            : sheet->getStageObject(parentId)->getAMPlacement(frame);
    const auto inverse = otam::inverse(parent);
    const auto a       = otam::transform(inverse, next),
               b       = otam::transform(inverse, current);
    const otam::Vec3 delta{{(a[0] - b[0]) / Stage::inch,
                            (a[1] - b[1]) / Stage::inch, a[2] - b[2]}};
    if (1000 + camera->getZ(frame) + delta[2] <= 0)
      throw std::runtime_error(
          "This camera rig cannot frame the group while remaining in front of "
          "the table plane");
    auto undo = std::make_unique<Frame3DCameraUndo>(camera, frame, delta);
    undo->redo();
    TUndoManager::manager()->add(undo.release());
    fitToCamera();
  } catch (const TException &e) {
    reportDiagnostic(QString::fromStdWString(e.getMessage()));
  } catch (const std::exception &e) {
    reportDiagnostic(QString::fromUtf8(e.what()));
  }
}

namespace {
class Frame3DGroupCommand final : public MenuItemHandler {
public:
  Frame3DGroupCommand() : MenuItemHandler(MI_Frame3DGroupCamera) {}
  void execute() override {
    if (auto *viewer = dynamic_cast<HybridSceneViewer *>(
            TApp::instance()->getActiveViewer()))
      viewer->frame3DGroupWithCamera();
  }
} frame3DGroupCommand;
class Wireframe3DCommand final : public MenuItemHandler {
public:
  Wireframe3DCommand() : MenuItemHandler(MI_3DWireframe) {}
  void execute() override {
    if (auto *viewer = dynamic_cast<HybridSceneViewer *>(
            TApp::instance()->getActiveViewer()))
      viewer->set3DWireframeEnabled(!viewer->is3DWireframeEnabled());
  }
} wireframe3DCommand;
class LiveRenderCommand final : public MenuItemHandler {
public:
  LiveRenderCommand() : MenuItemHandler(MI_LiveRender) {}
  void execute() override {
    auto *viewer =
        dynamic_cast<HybridSceneViewer *>(TApp::instance()->getActiveViewer());
    if (viewer) viewer->setLiveRenderEnabled(!viewer->isLiveRenderEnabled());
  }
} liveRenderCommand;
}  // namespace
