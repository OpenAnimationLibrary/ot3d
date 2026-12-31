// Spatial camera acceptance through native levels, FX, keys and persistence.
#include "../../stdfx/transform3dfx.cpp"
#include "../../stdfx/threepointlightfx.cpp"
#include "../../stdfx/pointlightfx.cpp"
#include "../../stdfx/merge3dfx.cpp"
#include "../../glb/tests/glbfixture.h"
#include "../../toonz/modelproxy.h"
#include "../../toonz/orbitstill.h"
#include "amaction.h"
#include "ambones.h"
#include "amfixture.h"
#include "amorientation.h"
#include "amsculpt.h"
#include "tools/viewer3drotation.h"
#include "tools/motionpathprojection.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/levelproperties.h"
#include "toonz/txshleveltypes.h"
#include "trasterimage.h"
#include "liverender.h"
#include "toonz/amlevelrender.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/tstageobjecttree.h"
#include "tstroke.h"
#include "toonz/stage.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "tparamcontainer.h"
#include "tstream.h"
#include "trenderer.h"
#include "tthread.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

namespace {
void check(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
void nearlyEqual(double a, double b) {
  if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a - b) > 1e-7) {
    std::cerr << "coordinates: " << a << " vs " << b << '\n';
    throw std::runtime_error("camera coordinate mismatch");
  }
}
void set(TStageObject *object, TStageObject::Channel channel, double value,
         int frame = 0) {
  object->getParam(channel)->setValue(frame, value);
}
void set(TFx &fx, const char *name, double value) {
  auto *param = dynamic_cast<TDoubleParam *>(fx.getParams()->getParam(name));
  check(param, "missing double FX parameter");
  param->setValue(0, value);
}
void equal(const otam::Mesh &a, const otam::Mesh &b) {
  check(a.triangles.size() == b.triangles.size(),
        "camera triangle count changed");
  for (std::size_t i = 0; i < a.triangles.size(); ++i)
    for (int v = 0; v < 3; ++v)
      for (int k = 0; k < 3; ++k)
        nearlyEqual(a.triangles[i].vertices[v][k],
                    b.triangles[i].vertices[v][k]);
}
void equal(const otam::Mesh &a, const otglb::RenderScene &b) {
  check(a.triangles.size() == b.triangles.size(),
        "camera FX triangle count changed");
  for (std::size_t i = 0; i < a.triangles.size(); ++i)
    for (int v = 0; v < 3; ++v) {
      nearlyEqual(a.triangles[i].vertices[v][0], b.triangles[i].vertices[v].x);
      nearlyEqual(a.triangles[i].vertices[v][1], b.triangles[i].vertices[v].y);
      nearlyEqual(a.triangles[i].vertices[v][2],
                  b.triangles[i].vertices[v].depth);
    }
}
class RenderSession {
  TRenderer m_renderer;
  unsigned long m_id;
  int m_frame;

public:
  explicit RenderSession(int frame = 0)
      : m_renderer(1), m_id(TRenderer::buildRenderId()), m_frame(frame) {
    m_renderer.enablePrecomputing(false);
    m_renderer.install(m_id);
    m_renderer.declareRenderStart(m_id);
    m_renderer.declareFrameStart(m_frame);
  }
  ~RenderSession() {
    m_renderer.declareFrameEnd(m_frame);
    m_renderer.declareRenderEnd(m_id);
    m_renderer.uninstall();
  }
};
void matrixEqual(const otam::Matrix &a, const otam::Matrix &b) {
  for (int i = 0; i < 16; ++i) nearlyEqual(a[i], b[i]);
}
void checkProxyCache(const NativeModelProxyKey &source) {
  // Room for one RGBA frame. Count captures without a graphics context.
  ModelProxyCache cache(3 * 1024 * 1024);
  TCamera camera;
  camera.setSize(TDimensionD(16, 9));
  camera.setRes(TDimension(1920, 1080));
  const auto aff   = TTranslation(73, -26) * TRotation(15);
  int captures     = 0;
  bool fail        = false;
  const auto frame = [&](int row, const NativeModelProxyKey &key) {
    return cache.frame(
        7, row, key, camera, aff, [&](QSize size, const TAffine &stageToPixel) {
          ++captures;
          check(size == QSize(1024, 576), "proxy lost camera aspect ratio");
          const auto center = stageToPixel * TPointD(73, -26);
          nearlyEqual(center.x, 0);
          nearlyEqual(center.y, 0);
          if (fail) return TRasterImageP();
          TRaster32P pixels(size.width(), size.height());
          return TRasterImageP(pixels);
        });
  };
  const auto first    = frame(0, source);
  const auto edge     = first.pixelToStage * TPointD(512, 288);
  const auto expected = aff * TPointD(8 * Stage::inch, 4.5 * Stage::inch);
  nearlyEqual(edge.x, expected.x);
  nearlyEqual(edge.y, expected.y);
  check(first.image && frame(0, source).image == first.image && captures == 1,
        "ordinary redraw recaptured a proxy");
  check(frame(1, source).image && frame(0, source).image && captures == 3,
        "proxy cache ignored frame identity or memory budget");
  auto edited = source;
  edited.placement[3] += 10;
  check(frame(0, edited).image && captures == 4,
        "proxy cache ignored a same-row model edit");
  cache.clear();
  fail = true;
  check(!frame(0, edited).image && captures == 5, "proxy clear or fallback");
  fail = false;
  check(frame(0, edited).image && captures == 6, "failed proxy was cached");
}
void checkOrbitProjection(ToonzScene &scene) {
  auto *sheet = scene.getXsheet();
  TCamera output;
  output.setSize(TDimensionD(320 / Stage::inch, 240 / Stage::inch));
  output.setRes(TDimension(320, 240));
  const auto rotation = viewer3DRotation(35, 17, -12);
  const auto view =
      cameraFrom3DView(output, {160, 100}, {7, -9}, .75, 35, 17, -12);
  // Native A:M and GLB columns share one ortho depth space, including
  // signed depths. Reproject light geometry through that same camera.
  std::vector<double> depthSpace;
  for (int col : {0, 1}) {
    const auto world = prepareNativeModelGeometry(sheet, col, 0, false);
    TRasterFxP fx    = makeNativeModelRenderFx(sheet, col, 0, view);
    auto *source     = dynamic_cast<T3DRenderSource *>(fx.getPointer());
    check(source && world && !world->triangles.empty(), "orbit source");
    const auto result = source->get3DRenderScene(0, nullptr);
    check(result && !result->surfacePerspective &&
              result->triangles.size() == world->triangles.size(),
          "orbit clipped a native model");
    if (!col) depthSpace = result->depthSpace;
    check(depthSpace == result->depthSpace, "different orbit depth spaces");
    const auto &face     = world->triangles.front();
    const auto projected = result->projectTriangle(face.vertices);
    check(projected.size() == 1, "orbit light projection lost a face");
    for (int k = 0; k < 3; ++k) {
      const auto &p      = face.vertices[k];
      const auto rotated = rotation * T4DPointD(p[0], p[1], p[2], 1);
      const auto &vertex = result->triangles.front().vertices[k];
      nearlyEqual(vertex.x, 2 * (7 + .75 * rotated.x));
      nearlyEqual(vertex.y, 2 * (-9 + .75 * rotated.y));
      nearlyEqual(vertex.depth, rotated.z);
      nearlyEqual(projected.front().vertices[k].x, vertex.x);
      nearlyEqual(projected.front().vertices[k].y, vertex.y);
      const auto original = result->unprojectPoint(vertex);
      for (int i = 0; i < 3; ++i) nearlyEqual(original[i], p[i]);
    }
  }
}

void checkOrbitOutput(const TFilePath &path) {
  ToonzScene scene;
  scene.setScenePath(path.withType("tnz"));
  auto *sheet = scene.getXsheet();
  auto *level = scene.loadLevel(path);
  check(level && level->getAMLevel(), "load orbit fixture");
  for (int row : {0, 1})
    check(sheet->setCell(row, 0, TXshCell(level, TFrameId(1))),
          "orbit exposure");
  auto *camera =
      sheet->getStageObject(sheet->getStageObjectTree()->getCurrentCameraId());
  set(camera, TStageObject::T_X, 5);
  set(camera, TStageObject::T_X, -4, 1);
  auto *column = sheet->getStageObject(TStageObjectId::ColumnId(0));
  set(column, TStageObject::T_Z, -35);
  set(column, TStageObject::T_Z, 35, 1);
  auto *format = scene.getCurrentCamera();
  format->setSize(TDimensionD(192 / Stage::inch, 128 / Stage::inch));
  format->setRes(TDimension(192, 128));
  scene.getProperties()->setBgColor(TPixel32::Transparent);
  TFxP light  = new ThreePointLightFx;
  auto *model = sheet->getColumn(0)->getFx();
  light->getInputPort(0)->setFx(model);
  auto *dag = sheet->getFxDag();
  dag->getInternalFxs()->addFx(light.getPointer());
  dag->removeFromXsheet(model);
  dag->addToXsheet(light.getPointer());

  auto view = cameraFrom3DView(*format, {192, 128}, {0, 0}, 1, 45, 0, 0);
  TRenderSettings settings;
  settings.m_disableDefaultLighting = true;
  const auto build                  = [&](int row) {
    return buildSceneFxFrom3DView(&scene, row, view, settings);
  };
  const auto before = amModelCamera(sheet, 0);
  const auto after  = amModelCamera(sheet, 1);
  // Queue both frames, move the Viewer, then compute in reverse order.
  const auto first  = build(0);
  const auto second = build(1);
  matrixEqual(before.pose, amModelCamera(sheet, 0).pose);
  matrixEqual(after.pose, amModelCamera(sheet, 1).pose);
  view = cameraFrom3DView(*format, {192, 128}, {300, 0}, 1, 45, 0, 0);
  check(first->getAlias(0, settings) != build(0)->getAlias(0, settings),
        "render alias ignored Viewer pan");
  const auto center = [&](const TFxP &tree, int row) {
    auto *fx = dynamic_cast<TRasterFx *>(tree.getPointer());
    check(fx, "missing orbit render tree");
    TRaster32P image(192, 128);
    TTile tile(image, TPointD(-96, -64));
    RenderSession session(row);
    fx->compute(tile, row, settings);
    double sum = 0;
    int count  = 0;
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 192; ++x)
        if (image->pixels(y)[x].r) {
          sum += x - 95.5;
          ++count;
        }
    check(count > 0, "missing lit pixels in orbit output");
    return sum / count;
  };
  check(center(second, 1) > 10 && center(first, 0) < -10,
        "3D View did not carry animated Z through the lighting schematic");

  // A drawing at the same depth must land at the same horizontal position.
  // It stays a normal raster column and retains its own DPI.
  TXshSimpleLevelP artwork = new TXshSimpleLevel(L"Orbit drawing");
  artwork->setScene(&scene);
  artwork->setType(OVL_XSHLEVEL);
  artwork->setPath(path.getParentDir() + TFilePath("orbit..png"));
  artwork->getProperties()->setDpi(Stage::inch);
  TRaster32P raster(24, 12);
  raster->fill(TPixel32::Red);
  TRasterImageP image = new TRasterImage(raster);
  image->setDpi(Stage::inch, Stage::inch);
  artwork->setFrame(TFrameId(1), image);
  check(sheet->setCell(2, 1, TXshCell(artwork.getPointer(), TFrameId(1))),
        "orbit drawing exposure");
  set(sheet->getStageObject(TStageObjectId::ColumnId(1)), TStageObject::T_Z,
      35);
  view = cameraFrom3DView(*format, {192, 128}, {0, 0}, 1, 45, 0, 0);
  check(std::abs(center(build(2), 2) - center(second, 1)) < 2,
        "orbit drawing and model depths diverged");

  settings.m_useModelProxies = true;
  bool rejected              = false;
  try {
    build(0);
  } catch (const std::runtime_error &) {
    rejected = true;
  }
  check(rejected, "3D View accepted a camera-framed proxy");
}

void checkProxyOutput(ToonzScene &scene) {
  auto *sheet  = scene.getXsheet();
  auto *camera = sheet->getStageObjectTree()->getCurrentCamera();
  // One stage unit per pixel makes the reference capture directly comparable
  // to the final scene, including transparent pixels outside the model.
  const TDimension size(192, 128);
  camera->setSize(TDimensionD(size.lx / Stage::inch, size.ly / Stage::inch));
  camera->setRes(size);
  scene.getProperties()->setBgColor(TPixel32::Transparent);
  auto *model = sheet->getColumn(0);
  auto *glb   = sheet->getColumn(1);
  TFxP light  = new PointLightFx;
  light->getInputPort(0)->setFx(model->getFx());
  light->getInputPort(1)->setFx(model->getFx());
  auto *dag = sheet->getFxDag();
  dag->getInternalFxs()->addFx(light.getPointer());
  dag->removeFromXsheet(model->getFx());
  dag->removeFromXsheet(glb->getFx());
  dag->addToXsheet(light.getPointer());

  auto *output      = scene.getProperties()->getOutputProperties();
  auto settings     = output->getRenderSettings();
  const auto branch = [&](bool preview = false) {
    return buildSceneFx(&scene, 0, sheet, light, BSFX_NO_TR, preview);
  };
  const auto checkGeometry = [](const TFxP &tree) {
    auto *point = dynamic_cast<PointLightFx *>(tree.getPointer());
    check(point && point->getInputPort(1)->getFx() &&
              point->get3DRenderScene(0, nullptr),
          "live Point Light lost native source or target");
  };
  checkGeometry(branch());
  settings.m_useModelProxies = true;
  output->setRenderSettings(settings);
  checkGeometry(branch(true));
  checkGeometry(buildSceneGeometryFx(&scene, 0, sheet, light, BSFX_NO_TR));
  const auto alias = [&] {
    auto tree = branch();
    check(tree && !dynamic_cast<T3DRenderSource *>(tree.getPointer()),
          "model proxy was routed through a geometry-only port");
    return tree->getAlias(0, settings);
  };
  const auto original = alias();
  check(original.find("modelProxy[") == 0 && original == alias(),
        "rebuilding a proxy changed its cache identity");

  const auto render = [&](int row) {
    TFxP tree = buildSceneFx(&scene, sheet, double(row), 1, false);
    auto *fx  = dynamic_cast<TRasterFx *>(tree.getPointer());
    check(fx, "missing proxy output tree");
    TRaster32P image(size.lx, size.ly);
    TTile tile(image, TPointD(-size.lx / 2, -size.ly / 2));
    RenderSession session(row);
    fx->compute(tile, row, settings);
    return image;
  };
  const auto compare = [&](const TRaster32P &expected, int row = 0) {
    const auto image = render(row);
    int filled       = 0;
    for (int y = 0; y < size.ly; ++y)
      for (int x = 0; x < size.lx; ++x) {
        const auto pixel = image->pixels(y)[x];
        check(pixel ==
                  (expected ? expected->pixels(y)[x] : TPixel32::Transparent),
              "proxy scene pixels differ from the camera capture");
        if (pixel.m) ++filled;
      }
    if (expected)
      check(filled > 0 && filled < size.lx * size.ly, "proxy coverage");
  };
  const auto reference = [&](int column) {
    auto image = renderNativeModelProxy(sheet, column, 0, false, size);
    check(image, "missing model proxy capture");
    return image;
  };
  compare(reference(0));
  check(alias() == original, "computing a proxy invalidated its alias");
  set(sheet->getStageObject(TStageObjectId::ColumnId(0)), TStageObject::T_X,
      -.75);
  check(alias() != original, "proxy cache ignored a same-frame placement edit");
  compare(reference(0));
  model->setPreviewVisible(false);
  compare(TRaster32P());
  model->setPreviewVisible(true);
  compare(TRaster32P(), 1);

  // A light's target contributes no pixels of its own. Merge 3D must
  // composite both images in port order, including where they overlap.
  auto *object = sheet->getStageObject(TStageObjectId::ColumnId(1));
  set(object, TStageObject::T_X, -.5);
  set(object, TStageObject::T_Scale, .5);
  light->getInputPort(1)->setFx(glb->getFx());
  compare(reference(0));
  TFxP merge = new Merge3DFx;
  merge->getInputPort(0)->setFx(light.getPointer());
  merge->getInputPort(1)->setFx(glb->getFx());
  dag->getInternalFxs()->addFx(merge.getPointer());
  dag->removeFromXsheet(light.getPointer());
  dag->addToXsheet(merge.getPointer());
  const auto foreground = reference(0);
  const auto background = reference(1);
  const auto merged     = render(0);
  bool overlap = false, visibleGLB = false;
  for (int y = 0; y < size.ly; ++y)
    for (int x = 0; x < size.lx; ++x) {
      const auto front = foreground->pixels(y)[x];
      const auto back  = background->pixels(y)[x];
      overlap |= front.m && back.m;
      visibleGLB |= !front.m && back.m;
      check(merged->pixels(y)[x] == (front.m ? front : back),
            "Merge 3D dropped or reordered a model proxy");
    }
  check(overlap && visibleGLB, "missing proxy overlap in Merge 3D");
  settings.m_useModelProxies = false;
  output->setRenderSettings(settings);
  checkGeometry(branch());
  settings.m_useModelProxies = true;
  scene.getProperties()->getPreviewProperties()->setRenderSettings(settings);
  const auto preview = branch(true);
  check(preview && preview->getAlias(0, settings).find("modelProxy[") == 0,
        "Preview did not honor its independent model proxy setting");
}
void modelProxyKeys(const QTemporaryDir &temp) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("proxy.tnz")));
  auto *sheet     = scene.getXsheet();
  const auto load = [&](const QString &name, const auto &bytes, int col) {
    QFile f(temp.filePath(name));
    check(f.open(QIODevice::WriteOnly) &&
              f.write(reinterpret_cast<const char *>(bytes.data()),
                      qint64(bytes.size())) == qint64(bytes.size()),
          "write proxy fixture");
    f.close();
    auto *level = scene.loadLevel(TFilePath(f.fileName()));
    check(level && sheet->setCell(0, col, TXshCell(level, TFrameId(1))),
          "expose proxy fixture");
    return level;
  };
  auto *level = load("rig.mdl", amtest::rigidBoneSource(), 0)->getAMLevel();
  check(
      level && level->editableModel() && !level->editableModel()->bones.empty(),
      "missing proxy rig");
  const auto key  = [&] { return nativeModelProxyKey(sheet, 0, 0); };
  const auto base = key();
  check(!base.geometry.expired() && base == key() &&
            nativeModelProxyKey(sheet, 0, 1).geometry.expired(),
        "proxy identity or blank exposure");
  checkProxyCache(base);

  load("triangle.glb", triangleGlb(), 1);
  const auto glb = nativeModelProxyKey(sheet, 1, 0);
  set(sheet->getStageObject(TStageObjectId::ColumnId(1)),
      TStageObject::T_RotationY, 35);
  check(!glb.geometry.expired() && !(glb == nativeModelProxyKey(sheet, 1, 0)) &&
            base == key(),
        "model placement invalidated the wrong proxy");

  auto *column = sheet->getColumn(0)->getLevelColumn();
  auto rig     = std::make_shared<otam::BoneAnimation>();
  rig->tracks[level->editableModel()->bones.front().path][0].translation[0] = 1;
  column->setAMBones({TXshLevelP(level), rig});
  check(!(base == key()), "rig edit kept a stale proxy");
  column->setAMBones({});
  auto action                 = std::make_shared<otam::Action>();
  action->duration            = 1;
  action->channels[1].keys[0] = {{1, 0, 0}};
  column->setAMAction({TXshLevelP(level), TFilePath(), 0, action});
  const auto started = key();
  auto cropped            = column->getAMAction();
  cropped.playback.cropIn = otam::ActionTicksPerSecond / 2;
  column->setAMAction(cropped);
  check(!(started == key()), "crop change kept a stale proxy");
  column->setAMAction({TXshLevelP(level), TFilePath(), 1, action});
  check(!(base == started) && !(started == key()), "Action timing ignored");
  column->setAMAction({});
  const auto revision        = level->revision();
  auto sculpt                = std::make_shared<otam::SculptAction>();
  sculpt->keys[0].offsets[1] = {1, 0, 0};
  column->setAMSculpt({TXshLevelP(level), revision, sculpt});
  check(!(base == key()), "sculpt edit kept a stale proxy");
  column->setAMSculpt({});

  check(level->createPaintSurface(1024, revision), "proxy paint surface");
  QImage pixels = level->paintSurface()->pixels;
  pixels.setPixel(5, 6, qRgb(20, 40, 60));
  check(level->setPaintPixels(pixels, revision), "proxy paint edit");
  const auto painted = key();
  check(!(base == painted) && level->removePaintSurface(revision) &&
            painted.paint.expired() && !(painted == key()) && base == key(),
        "proxy retained an erased paint layer");
  auto *style = level->getPalette()->getStyle(2);
  check(style && style->getMainColor() == TPixel32::Red, "missing red patch");
  style->setMainColor(TPixel32::Blue);
  check(level->updatePaletteColors() && !(base == key()),
        "recolored patch kept a stale proxy");
  style->setMainColor(TPixel32::Red);
  check(level->updatePaletteColors() && base == key(),
        "restoring the palette changed rest geometry");
  auto *camera =
      sheet->getStageObject(sheet->getStageObjectTree()->getCurrentCameraId());
  set(camera, TStageObject::T_RotationY, 5);
  check(!(base == key()), "optical camera edit kept a stale proxy");
  set(camera, TStageObject::T_RotationY, 0);
  checkOrbitProjection(scene);
  checkProxyOutput(scene);
}

void queuedModelSnapshots(const TFilePath &path) {
  ToonzScene scene;
  scene.setScenePath(path.withType("tnz"));
  auto *sheet  = scene.getXsheet();
  auto *loaded = scene.loadLevel(path);
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  check(level, "load queued A:M fixture");
  const auto revision = level->revision();
  check(level->createPaintSurface(1024, revision), "create queued paint");
  auto pixels = level->paintSurface()->pixels;
  pixels.setPixel(5, 6, qRgb(0, 0, 255));
  check(level->setPaintPixels(pixels, revision), "paint queued model");
  const auto paint = level->paintedSurface();

  const auto glbPath  = path.getParentDir() + TFilePath("queued.glb");
  const auto writeGlb = [&](float offset) {
    QFile file(glbPath.getQString());
    const auto bytes = triangleGlb(offset, true);
    check(file.open(QIODevice::WriteOnly) &&
              file.write(reinterpret_cast<const char *>(bytes.data()),
                         qint64(bytes.size())) == qint64(bytes.size()),
          "write queued GLB fixture");
  };
  writeGlb(0);
  auto *glbLevel = scene.loadLevel(glbPath);
  auto *glb      = glbLevel ? glbLevel->getGlbLevel() : nullptr;
  check(glb && glb->geometry(), "load queued GLB fixture");
  const std::weak_ptr<const otglb::ViewerGeometry> compact = glb->geometry();

  // MovieRenderer queues the whole range before evaluating any frame.
  // Vary placement on every column so a cache of static poses cannot hide
  // a full transformed mesh retained per frame.
  constexpr int amColumns = 3, columns = amColumns + 2, last = 239;
  for (int col = 0; col < columns; ++col) {
    const TXshCell cell(col < amColumns ? loaded : glbLevel, TFrameId(1));
    for (int row = 0; row <= last; ++row)
      check(sheet->setCell(row, col, cell), "expose queued model");
    auto *object = sheet->getStageObject(TStageObjectId::ColumnId(col));
    set(object, TStageObject::T_X, col - 1.);
    set(object, TStageObject::T_X, col - 0.25, last / 2);
    set(object, TStageObject::T_X, col + 0.5, last);
    set(object, TStageObject::T_RotationY, 15. * col);
    set(object, TStageObject::T_Z, -120. * col);
  }
  const auto build = [&](int row, int col) {
    return buildSceneFx(&scene, row, sheet, sheet->getColumn(col)->getFx(),
                        BSFX_NO_TR);
  };
  const auto local = level->renderMesh(0);
  check(local && !local->triangles.empty() && paint, "queued source mesh");
  const auto owners    = local.use_count();
  const auto glbOwners = compact.use_count();
  std::vector<TFxP> queue;
  for (int row = 0; row <= last; ++row)
    for (int col = 0; col < columns; ++col) queue.push_back(build(row, col));
  check(local.use_count() >= owners + (last + 1) * amColumns &&
            level->renderMesh(last) == local,
        "queued frames did not share the immutable local mesh");
  check(compact.use_count() >= glbOwners + (last + 1) * (columns - amColumns),
        "queued GLB instances did not share compact Viewer geometry");
  const auto render = [](const TFxP &fx, int row) {
    auto *source = dynamic_cast<T3DRenderSource *>(fx.getPointer());
    check(source, "queued model lost its 3D source");
    auto result = source->get3DRenderScene(row, nullptr);
    check(result && result->worldBounds, "queued model lost world bounds");
    return result;
  };
  for (int row : {last, 0, last / 2})
    for (int col = 0; col < columns; ++col) {
      const auto result = render(queue[row * columns + col], row);
      equal(*prepareNativeModelGeometry(sheet, col, row, true), *result);
      const auto world = prepareNativeModelGeometry(sheet, col, row, false);
      for (int axis = 0; axis < 3; ++axis) {
        double lo = world->triangles.front().vertices[0][axis], hi = lo;
        for (const auto &face : world->triangles)
          for (const auto &p : face.vertices) {
            lo = std::min(lo, p[axis]);
            hi = std::max(hi, p[axis]);
          }
        nearlyEqual((*result->worldBounds)[axis], lo);
        nearlyEqual((*result->worldBounds)[axis + 3], hi);
      }
      check(result->paint == (col < amColumns ? paint : nullptr),
            "queued model lost or inherited patch paint");
    }

  const TRenderSettings settings;
  {
    auto face = std::make_shared<otam::Mesh>();
    face->triangles.push_back(local->triangles.front());
    auto other = std::make_shared<otam::Mesh>(*face);
    ++other->triangles.front().colorGroup;
    TRasterFxP first  = makeAMLevelRenderFx(face);
    TRasterFxP second = makeAMLevelRenderFx(other);
    check(first->getAlias(0, settings) != second->getAlias(0, settings),
          "model alias ignored the palette group of a face");
  }
  constexpr int middle = last / 2, index = middle * columns + 1;
  const auto alias = queue[index]->getAlias(middle, settings);
  check(alias == build(middle, 1)->getAlias(middle, settings) &&
            alias != queue[index - 1]->getAlias(middle, settings) &&
            alias != queue[1]->getAlias(0, settings),
        "queued model alias ignored placement or changed on rebuild");
  TFxP clone          = queue[index]->clone(false);
  const auto expected = prepareAMLevelGeometry(sheet, 1, middle, true);
  {
    const int i    = middle * columns + amColumns;
    const auto key = queue[i]->getAlias(middle, settings);
    check(key == build(middle, amColumns)->getAlias(middle, settings) &&
              key != queue[i + 1]->getAlias(middle, settings) &&
              key != queue[amColumns]->getAlias(0, settings),
          "GLB alias ignored placement or changed on rebuild");
    TFxP saved = queue[i]->clone(false);
    const auto before =
        prepareNativeModelGeometry(sheet, amColumns, middle, true);
    queue.clear();
    writeGlb(2);
    glb->load();
    check(!compact.expired() &&
              key != build(middle, amColumns)->getAlias(middle, settings),
          "GLB reload lost queued geometry or reused its alias");
    set(sheet->getStageObject(TStageObjectId::ColumnId(amColumns)),
        TStageObject::T_X, 8., middle);
    const auto result = render(saved, middle);
    equal(*before, *result);
    check(!result->triangles.empty() &&
              result->triangles[0].color == before->triangles[0].color &&
              saved->getAlias(middle, settings) == key,
          "GLB clone changed after source reload and placement edit");
  }
  check(compact.expired(), "released GLB snapshots retained old geometry");
  check(level->removePaintSurface(revision) &&
            build(middle, 1)->getAlias(middle, settings) != alias,
        "queued model alias ignored paint removal");

  // Color-only animation must not hold a fully recolored triangle array
  // per frame. The Viewer still needs its ordinary colored mesh on demand.
  const auto unkeyed = build(last, 1)->getAlias(last, settings);
  auto *palette      = level->getPalette();
  palette->setKeyframe(2, 0);
  palette->getStyle(2)->setMainColor(TPixel32(0, 0, 255, 128));
  palette->setKeyframe(2, last);
  check(level->updatePaletteColors(), "set queued palette keys");
  for (int row = 0; row <= last; ++row) queue.push_back(build(row, 1));
  check(local.use_count() >= last + 1 &&
            queue.back()->getAlias(last, settings) != unkeyed,
        "queued palette keys duplicated geometry or lost cache identity");
  const otam::Color blue{{0, 0, 1}};
  check(level->renderMesh(last)->triangles.front().color == blue,
        "same-frame Viewer lost the deferred palette");
  auto proxy =
      prepareNativeModelProxy(sheet, 1, last, false, TDimension(256, 144));
  check(level->renderMesh(0) == local, "palette keys changed rest geometry");
  const auto colorful = render(queue.back(), last);
  check(colorful->triangles.front().color == blue && colorful->sampleShader &&
            render(queue.front(), 0)->triangles.front().color ==
                local->triangles.front().color,
        "out-of-order queued palette mismatch");
  nearlyEqual(colorful->sampleShader(0, {{1, 0, 0}}).alpha, 128. / 255);
  check(bool(proxy), "missing queued proxy");
  const auto image = proxy();
  bool bluePixel   = false;
  for (int y = 0; y < image->getLy(); ++y)
    for (int x = 0; x < image->getLx(); ++x) {
      const auto &pixel = image->pixels(y)[x];
      bluePixel |= pixel.m == 128 && pixel.b == 128 && !pixel.r && !pixel.g;
    }
  check(bluePixel, "proxy lost queued palette or opacity");
  queue.clear();
  set(sheet->getStageObject(TStageObjectId::ColumnId(1)), TStageObject::T_X, 6.,
      middle);
  set(sheet->getStageObject(sheet->getStageObjectTree()->getCurrentCameraId()),
      TStageObject::T_RotationY, 3.);
  const auto saved = render(clone, middle);
  equal(*expected, *saved);
  check(saved->paint == paint && clone->getAlias(middle, settings) == alias &&
            !local->paint,
        "editing the scene changed a queued clone or the shared local mesh");
}

void orbitStill(const QTemporaryDir &temp) {
  // Paired landscape and portrait outputs must keep both axes at one scale.
  check(OrbitStill::extent({800, 600}, {1600, 1200}) == QSizeF(800, 600),
        "resolution changed 3D framing");
  check(OrbitStill::extent({800, 600}, {1920, 1080}) ==
            QSizeF(600.0 * 1920 / 1080, 600),
        "wide image cropped the 3D view");
  check(OrbitStill::extent({800, 600}, {400, 800}) == QSizeF(800, 1600),
        "portrait image stretched the 3D view");
  check(OrbitStill::extent({800, 600}, {0, 40}).isEmpty(),
        "empty PNG size accepted");

  const auto file = OrbitStill::pngPath(temp.filePath("orbit"));
  check(file == temp.filePath("orbit.png") &&
            OrbitStill::pngPath(temp.filePath("orbit.PNG")) ==
                temp.filePath("orbit.PNG") &&
            OrbitStill::pngPath(temp.filePath("scene.tnz")).isEmpty() &&
            OrbitStill::pngPath({}).isEmpty(),
        "unsafe PNG name");
  QImage image(3, 2, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  check(!OrbitStill::hasArtwork(image), "blank 3D view accepted");
  image.setPixelColor(2, 1, QColor(0, 255, 0, 128));
  check(OrbitStill::hasArtwork(image), "translucent drawing lost");
  check(OrbitStill::save(file, image, Qt::transparent), "save 3D PNG");
  QImage png(file);
  check(png.size() == image.size() && png.pixelColor(0, 0).alpha() == 0 &&
            png.pixelColor(2, 1) == QColor(0, 255, 0, 128),
        "premultiplied color was not converted to straight alpha");
  check(OrbitStill::save(file, image, Qt::white) &&
            !OrbitStill::save(file, {}, Qt::black) && png.load(file) &&
            png.pixelColor(0, 0) == Qt::white &&
            png.pixelColor(2, 1) == QColor(127, 255, 127) &&
            image.pixelColor(0, 0).alpha() == 0,
        "white backdrop or failed replacement damaged the image");
}

void viewerRoll() {
  for (double phi : {-90., -35., 0., 70., 90.})
    for (double theta : {0., 20., 90.}) {
      const T4DPointD point(3, 5, 7, 1);
      const auto original = viewer3DRotation(phi, theta, 0) * point;
      for (double roll : {-180., -90., 0., 37., 90., 180.}) {
        const auto projected = viewer3DRotation(phi, theta, roll) * point;
        const auto recovered = viewer3DUnroll({projected.x, projected.y}, roll);
        nearlyEqual(recovered.x, original.x);
        nearlyEqual(recovered.y, original.y);
        nearlyEqual(projected.z, original.z);
        nearlyEqual(projected.w, 1);
      }
    }
  const auto rolled = viewer3DRotation(0, 0, 90) * T4DPointD(1, 0, 0, 1);
  nearlyEqual(rolled.x, 0);
  nearlyEqual(rolled.y, 1);
  nearlyEqual(viewer3DRoll(1081), 1);
  nearlyEqual(viewer3DRoll(-1081), -1);
}
void motionPaths(const QString &directory) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(directory + "/paths.tnz"));
  auto *sheet  = scene.getXsheet();
  auto *tree   = sheet->getStageObjectTree();
  auto *peg    = sheet->getStageObject(TStageObjectId::PegbarId(0));
  auto *model  = sheet->getStageObject(TStageObjectId::ColumnId(0));
  auto *camera = sheet->getStageObject(tree->getCurrentCameraId());
  auto *path   = tree->createSpline();
  path->setStroke(
      new TStroke(std::vector<TThickPoint>{{7, -3}, {22, 17}, {37, 37}}));
  peg->setSpline(path);
  set(peg, TStageObject::T_Z, 12);
  set(peg, TStageObject::T_Path, 50);
  check(!path->isSpatial(), "new motion path changed default plane");
  matrixEqual(peg->getAMPlacement(0), otam::translation(22, 17, 12));

  // Rotate about the first point. The original Y displacement becomes Z,
  // leaving a horizontal tangent for autorotation on both placement paths.
  path->setPlane(90, 0, -5);
  tree->invalidateSpline(path);
  nearlyEqual(peg->getPlacement(0).a23, -3);
  model->enableAMTransform(true);
  model->setSpline(path);
  set(model, TStageObject::T_Z, 12);
  set(model, TStageObject::T_Path, 50);
  for (auto *object : {peg, model}) {
    object->enableAim(true);
    set(object, TStageObject::T_Path, 100, 10);
    nearlyEqual(object->getPlacement(0).a23, -3);
    nearlyEqual(object->getPathZ(0), 15);
    nearlyEqual(object->getZ(0), 27);
    matrixEqual(object->getAMPlacement(0), otam::translation(22, -3, 27));
    matrixEqual(object->getAMPlacement(10), otam::translation(37, -3, 47));
    // Off-frame sampling must leave the current guide and placement in sync.
    nearlyEqual(object->getLocalPlacement(0).a13, 22);
    nearlyEqual(object->getPlacement(0).a13, 22);
    nearlyEqual(object->getParam(TStageObject::T_Z)->getValue(10), 12);
    const auto orbit = projectMotionPath(sheet, object, 0, true, 1, true);
    check(orbit.center && !orbit.samples.empty() && orbit.samples.back(),
          "missing orbit guide");
    nearlyEqual(orbit.center->z, 27);
    nearlyEqual(orbit.samples.back()->z, 47);
    const auto projected = projectMotionPath(sheet, object, 0, false, 1, false);
    check(projected.center.has_value(), "missing projected guide");
    nearlyEqual(projected.center->x, 22 * 1000.0 / 973);
  }
  TStageObjectSplineP copy = path->clone();
  nearlyEqual(copy->mapPoint(TPointD(7, -3)).z, -5);
  nearlyEqual(copy->mapPoint(TPointD(37, 37)).z, 35);

  const TFilePath file(directory + "/test.mpath");
  for (bool spatial : {true, false}) {
    if (!spatial) copy->setPlane(0, 0, 0);
    {
      TOStream output(file);
      copy->saveMotionPath(output);
    }
    copy->setPlane(45, 45, 123);
    TIStream input(file);
    copy->loadData(input);
    check(copy->isSpatial() == spatial, "wrong .mpath plane");
    nearlyEqual(copy->sample(50).z, spatial ? 15 : 0);
  }

  // Capturing a placed vector curve preserves every control point in 3D.
  const TStroke source(std::vector<TThickPoint>{{3, 7}, {-5, 11}, {15, 13}});
  auto stretch = otam::scaling(2, .75, 1);
  stretch[1]   = .25;
  const auto placement =
      otam::multiply(otam::translation(8, -10, 21),
                     otam::multiply(otam::rotation(30, -40, 15), stretch));
  check(copy->setFromStroke(source, placement), "capture placed curve");
  check(copy->getStroke()->getControlPointCount() ==
            source.getControlPointCount(),
        "capture changed curve topology");
  for (int i = 0; i < source.getControlPointCount(); ++i) {
    const auto p        = source.getControlPoint(i);
    const auto expected = otam::transform(placement, {{p.x, p.y, 0}});
    const auto actual   = copy->mapPoint(copy->getStroke()->getControlPoint(i));
    nearlyEqual(actual.x, expected[0]);
    nearlyEqual(actual.y, expected[1]);
    nearlyEqual(actual.z, expected[2]);
  }

  // A camera follows the same path at a different percentage. Count the
  // parent and the camera's local path each once, then add the optical offset.
  camera->setParent(peg->getId());
  camera->setSpline(path);
  set(camera, TStageObject::T_Path, 0);
  nearlyEqual(camera->getZ(0), 22);
  nearlyEqual(amModelCamera(sheet, 0).pose[11], 1022);
  const TFilePath saved(directory + "/paths.xml");
  {
    TOStream out(saved);
    out << sheet;
  }
  TPersist *data = nullptr;
  {
    TIStream in(saved);
    in.setVersion(VersionNumber(71, 1));
    in >> data;
  }
  std::unique_ptr<TPersist> owner(data);
  auto *restored = dynamic_cast<TXsheet *>(data);
  check(restored, "motion path scene reopen");
  auto *reopened = restored->getStageObject(camera->getId());
  check(reopened->getSpline() && reopened->getSpline()->isSpatial() &&
            reopened->getSpline() ==
                restored->getStageObject(peg->getId())->getSpline(),
        "shared path or plane lost on reopen");
  matrixEqual(reopened->getAMPlacement(10), camera->getAMPlacement(10));

  // A horizontal line rotated edge-on has no projected tangent.
  auto *edge = tree->createSpline();
  edge->setPlane(0, 90, 0);
  model->setSpline(edge);
  for (double v : model->getAMPlacement(0))
    check(std::isfinite(v), "edge-on path produced invalid orientation");
  nearlyEqual(model->getPathZ(0), -edge->getStroke()->getLength() / 2);
}
void checkCameraAim(TXsheet *sheet, const otam::Vec3 &target, int frame = 0) {
  const auto camera = amModelCamera(sheet, frame);
  const auto view   = otam::transform(otam::inverse(camera.pose), target);
  nearlyEqual(view[0], 0);
  nearlyEqual(view[1], 0);
  check(view[2] < 0, "target behind aimed camera");
  otam::inverse(camera.imageToStage);
}
void cameraAndTableAim(const QString &directory) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(directory + "/aim.tnz"));
  auto *sheet  = scene.getXsheet();
  auto *tree   = sheet->getStageObjectTree();
  auto *camera = sheet->getStageObject(tree->getCurrentCameraId());
  auto *table  = sheet->getStageObject(TStageObjectId::TableId);
  auto *peg    = sheet->getStageObject(TStageObjectId::PegbarId(0));
  TStageObject::Constraint at;
  at.target = peg->getId();
  check(!table->addConstraint(at), "Table aimed at its own descendant");
  set(peg, TStageObject::T_X, 2);
  set(peg, TStageObject::T_Z, 1000);
  const auto film = camera->getPlacement(0);
  check(camera->addConstraint(at), "camera Aim At pegbar");
  checkCameraAim(sheet, {{2 * Stage::inch, 0, 1000}});
  check(camera->getPlacement(0) == film, "sideways aim changed film affine");
  set(peg, TStageObject::T_Z, 0);
  set(peg, TStageObject::T_Y, 1, 10);
  checkCameraAim(sheet, {{2 * Stage::inch, Stage::inch, 0}}, 10);
  nearlyEqual(camera->getParam(TStageObject::T_RotationY)->getValue(0), 0);
  camera->clearConstraints();
  at.target = table->getId();
  check(peg->addConstraint(at), "pegbar Aim At Table");
  nearlyEqual(peg->getAMPlacement(10)[0], -2 / std::sqrt(5.0));
  check(camera->addConstraint(at), "camera Aim At Table");
  set(table, TStageObject::T_X, 1);
  checkCameraAim(sheet, {{Stage::inch, 0, 0}});
  at.target = camera->getId();
  check(!camera->addConstraint(at), "camera self-aim");
  check(!table->addConstraint(at), "reciprocal camera/Table aim");

  // A second, independent camera can drive the Table. Its stage Z is zero,
  // but the eye is 1000 units above it. Reparenting suspends a cyclic link.
  auto *other = sheet->getStageObject(TStageObjectId::CameraId(1));
  tree->setCurrentPreviewCameraId(other->getId());
  set(other, TStageObject::T_X, 1);
  at.target = other->getId();
  check(table->addConstraint(at), "Table Aim At camera");
  nearlyEqual(table->getAMPlacement(0)[8], 1);
  other->setParent(table->getId());
  nearlyEqual(table->getAMPlacement(0)[0], 1);
  other->setParent(TStageObjectId::NoneId);
  set(other, TStageObject::T_X, 2);
  const double length = std::hypot(Stage::inch, 1000.0);
  nearlyEqual(table->getAMPlacement(0)[0], Stage::inch / length);
  nearlyEqual(table->getAMPlacement(0)[8], 1000.0 / length);
  checkCameraAim(sheet, {{Stage::inch, 0, 0}});
  matrixEqual(amModelCamera(sheet, 0, true).pose,
              otam::translation(2 * Stage::inch, 0, 1000));

  const TFilePath saved(directory + "/aim.xml");
  {
    TOStream out(saved);
    out << sheet;
  }
  TPersist *data = nullptr;
  {
    TIStream in(saved);
    in.setVersion(VersionNumber(71, 1));
    in >> data;
  }
  std::unique_ptr<TPersist> owner(data);
  auto *restored = dynamic_cast<TXsheet *>(data);
  check(restored, "camera/Table scene reopen");
  for (auto *source : {camera, table, peg}) {
    auto *copy        = restored->getStageObject(source->getId());
    const auto &links = copy->getConstraints();
    check(links.size() == 1 && !links[0].targetIdentity.empty() &&
              copy->getConstraintTargetId(links[0]) ==
                  source->getConstraints()[0].target,
          "camera/Table target lost on reopen");
    matrixEqual(copy->getAMPlacement(0), source->getAMPlacement(0));
  }
}
void orientationConstraints(const QString &directory) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(directory + "/orientation.tnz"));
  auto *sheet = scene.getXsheet();
  // Xsheet persistence omits trailing empty columns, including their stage
  // objects. Expose real levels so this round-trip exercises an occupied rig.
  const QString modelPath = directory + "/orientation-model.mdl";
  {
    QFile file(modelPath);
    check(file.open(QIODevice::WriteOnly) &&
              file.write(amtest::source.data(), amtest::source.size()) ==
                  qint64(amtest::source.size()),
          "write constraint model fixture");
  }
  auto *modelLevel = scene.loadLevel(TFilePath(modelPath));
  check(modelLevel && modelLevel->getAMLevel(), "load constraint model");
  check(sheet->setCell(0, 0, TXshCell(modelLevel, TFrameId(1))),
        "expose constraint model");
  TXshSimpleLevelP drawingLevel = new TXshSimpleLevel(L"Constraint drawing");
  drawingLevel->setScene(&scene);
  drawingLevel->setType(OVL_XSHLEVEL);
  drawingLevel->setPath(TFilePath(directory + "/constraint-drawing..png"));
  TRaster32P raster(8, 8);
  raster->fill(TPixel32::Red);
  drawingLevel->setFrame(TFrameId(1), TRasterImageP(new TRasterImage(raster)));
  for (int column = 1; column <= 3; ++column)
    check(sheet->setCell(0, column,
                         TXshCell(drawingLevel.getPointer(), TFrameId(1))),
          "expose constrained drawing");
  check(sheet->getFirstFreeColumnIndex() == 4, "constraint rig is empty");
  auto *tree    = sheet->getStageObjectTree();
  auto *model   = sheet->getStageObject(TStageObjectId::ColumnId(0));
  auto *drawing = sheet->getStageObject(TStageObjectId::ColumnId(1));
  model->enableAMTransform(true);
  drawing->setParent(model->getId());
  set(model, TStageObject::T_RotationX, 25);
  set(model, TStageObject::T_RotationY, 60);
  set(model, TStageObject::T_Angle, 13);
  set(drawing, TStageObject::T_X, .2);
  using Link = TStageObject::Constraint;
  Link orient;
  orient.type   = Link::OrientLike;
  orient.target = model->getId();
  check(drawing->addConstraint(orient), "attach Orient Like to parent");
  check(drawing->hasSpatialOrientation(),
        "drawing did not opt into spatial rendering");
  matrixEqual(*otam::orientation(drawing->getAMPlacement(0)),
              *otam::orientation(model->getAMPlacement(0)));
  const auto before = drawing->getAMPlacement(0);
  set(model, TStageObject::T_RotationY, 75);
  const auto after = drawing->getAMPlacement(0);
  check(std::abs(before[0] - after[0]) > .01,
        "same-frame target edit stayed cached");
  check(std::abs(drawing->getPlacement(0).a11 - after[0]) < 1e-7,
        "editing view lost spatial orientation");
  nearlyEqual(drawing->getParam(TStageObject::T_RotationY)->getValue(0), 0);
  // Parent rotation is already present: Orient Like must not apply it twice.
  matrixEqual(*otam::orientation(after),
              *otam::orientation(model->getAMPlacement(0)));
  auto *peer = sheet->getStageObject(TStageObjectId::ColumnId(2));
  set(peer, TStageObject::T_Angle, 37);
  Link keep = orient;
  check(peer->captureConstraintOffset(keep, 0) && peer->addConstraint(keep),
        "capture orientation offset");
  matrixEqual(*otam::orientation(peer->getAMPlacement(0)),
              otam::rotation(0, 0, 37));
  // A different parent must not add its rotation to the matched world frame.
  auto *peg = sheet->getStageObject(TStageObjectId::PegbarId(0));
  set(peg, TStageObject::T_Angle, -22);
  set(peg, TStageObject::T_ScaleX, 2);
  peer->clearConstraints();
  peer->setParent(peg->getId());
  check(peer->addConstraint(orient), "separate-parent orientation");
  matrixEqual(*otam::orientation(peer->getAMPlacement(0)),
              *otam::orientation(model->getAMPlacement(0)));
  Link cycle   = orient;
  cycle.target = drawing->getId();
  check(!model->addConstraint(cycle), "parent/constraint cycle accepted");
  cycle.target = peer->getId();
  check(!model->addConstraint(cycle), "constraint-link cycle accepted");
  // Snapshot restoration is the path used by constraint Undo/Redo.
  const auto snapshot = drawing->getConstraints();
  drawing->clearConstraints();
  check(!drawing->hasSpatialOrientation(),
        "clear did not disable drawing projection");
  drawing->setConstraints(snapshot);
  matrixEqual(drawing->getAMPlacement(0), after);
  std::unique_ptr<TStageObjectParams> params(drawing->getParams());
  auto *copy = sheet->getStageObject(TStageObjectId::ColumnId(3));
  copy->assignParams(params.get());
  check(copy->getConstraints().size() == 1,
        "constraint snapshot copy lost links");
  // Planar Aim At remains live and handles coincident positions safely.
  auto *aim    = sheet->getStageObject(TStageObjectId::PegbarId(1));
  auto *target = sheet->getStageObject(TStageObjectId::PegbarId(2));
  set(target, TStageObject::T_Y, 2);
  Link at;
  at.target = target->getId();
  check(aim->addConstraint(at), "planar Aim At assignment");
  nearlyEqual(aim->getPlacement(0).a21, 1);
  set(target, TStageObject::T_Y, 0);
  set(target, TStageObject::T_X, 2);
  nearlyEqual(aim->getPlacement(0).a11, 1);
  set(target, TStageObject::T_X, 0);
  nearlyEqual(aim->getPlacement(0).a11, 1);
  // Save/reopen retains both the link and target identity.
  const TFilePath saved(directory + "/orientation.xml");
  {
    TOStream out(saved);
    out << sheet;
  }
  TPersist *data = nullptr;
  {
    TIStream in(saved);
    // Raw Xsheet fixtures have no TNZ header to select modern scene units.
    in.setVersion(VersionNumber(71, 1));
    in >> data;
  }
  std::unique_ptr<TPersist> owner(data);
  auto *restored = dynamic_cast<TXsheet *>(data);
  check(restored, "constraint scene reopen");
  check(restored->getFirstFreeColumnIndex() == 4,
        "saved constraint rig lost occupied columns");
  auto *restoredDrawing = restored->getStageObject(drawing->getId());
  check(restoredDrawing->getConstraints().size() == 1,
        "saved constraint missing");
  matrixEqual(restoredDrawing->getAMPlacement(0), after);
  // A target keeps its identity across insert/swap/delete and delete Undo.
  std::unique_ptr<TStageObjectParams> modelParams(model->getParams());
  tree->insertColumn(0);
  check(drawing->getConstraints()[0].target == TStageObjectId::ColumnId(1),
        "insert retargeted drawing");
  tree->swapColumns(0, 1);
  check(drawing->getConstraints()[0].target == TStageObjectId::ColumnId(0),
        "swap retargeted drawing");
  tree->removeColumn(0);
  for (double v : drawing->getAMPlacement(0))
    check(std::isfinite(v), "missing target is not safe");
  tree->insertColumn(0);
  auto *replacement = tree->getStageObject(TStageObjectId::ColumnId(0));
  set(replacement, TStageObject::T_Angle, 123);
  check(!drawing->hasSpatialOrientation(),
        "missing target rebound to an unrelated column");
  replacement->assignParams(modelParams.get());
  check(drawing->hasSpatialOrientation(),
        "restored target identity did not reconnect");

  // Evaluate a real drawing column through the expanded production FX tree.
  ToonzScene artworkScene;
  artworkScene.setScenePath(TFilePath(directory + "/artwork.tnz"));
  auto *artSheet         = artworkScene.getXsheet();
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Attached artwork");
  level->setScene(&artworkScene);
  level->setType(OVL_XSHLEVEL);
  level->setPath(TFilePath(directory + "/artwork..png"));
  level->getProperties()->setDpi(Stage::inch);
  for (int f = 1; f <= 2; ++f) {
    TRaster32P raster(80, 40);
    raster->fill(f == 1 ? TPixel32::Red : TPixel32::Blue);
    TRasterImageP image = new TRasterImage(raster);
    image->setDpi(Stage::inch, Stage::inch);
    level->setFrame(TFrameId(f), image);
    check(
        artSheet->setCell(f - 1, 1, TXshCell(level.getPointer(), TFrameId(f))),
        "expose drawing");
  }
  auto *artModel = artSheet->getStageObject(TStageObjectId::ColumnId(0));
  artModel->enableAMTransform(true);
  set(artModel, TStageObject::T_RotationY, 60);
  auto *artObject = artSheet->getStageObject(TStageObjectId::ColumnId(1));
  artObject->setParent(artModel->getId());
  orient.target = artModel->getId();
  orient.targetIdentity.clear();
  check(artObject->addConstraint(orient), "drawing attachment assignment");
  auto *column = artSheet->getColumn(1)->getFx();
  TRenderSettings settings;
  TRasterFxP first =
      buildSceneFx(&artworkScene, 0, artSheet, column, BSFX_NO_TR);
  auto *spatial = dynamic_cast<T3DRenderSource *>(first.getPointer());
  check(spatial, "expanded drawing lost spatial source");
  auto bounds = spatial->get3DRenderGeometry(0, nullptr, nullptr, &settings);
  check(bounds && !bounds->empty(), "spatial drawing geometry missing");
  check(bounds->bounds[2] - bounds->bounds[0] < 60,
        "depth rotation did not foreshorten artwork");
  RenderSession session;
  auto red = spatial->get3DRenderScene(0, nullptr, nullptr, nullptr, &settings);
  check(
      red && red->texturePerspective && red->texture && !red->texture->empty(),
      "drawing texture missing");
  check((*red->texture)[red->texture->size() / 2].r > 0,
        "first exposure lost red artwork");
  TRasterFxP second =
      buildSceneFx(&artworkScene, 1, artSheet, column, BSFX_NO_TR);
  auto *blueSpatial = dynamic_cast<T3DRenderSource *>(second.getPointer());
  check(blueSpatial, "animated drawing lost spatial source");
  auto blue =
      blueSpatial->get3DRenderScene(1, nullptr, nullptr, nullptr, &settings);
  check(blue && blue->texture &&
            (*blue->texture)[blue->texture->size() / 2].b > 0,
        "animated exposure did not update artwork");
  std::unique_ptr<TFx> cloned(first->clone(true));
  auto *clonedSpatial = dynamic_cast<T3DRenderSource *>(cloned.get());
  check(clonedSpatial && clonedSpatial->get3DRenderGeometry(0, nullptr),
        "spatial drawing clone lost placement");
}
}  // namespace
int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  TThread::init();
  TRenderer::initialize();
  try {
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    modelProxyKeys(temp);
    viewerRoll();
    orbitStill(temp);
    motionPaths(temp.path());
    cameraAndTableAim(temp.path());
    orientationConstraints(temp.path());
    const auto path = temp.filePath("model.mdl");
    {
      QFile f(path);
      check(f.open(QIODevice::WriteOnly), "open fixture");
      check(f.write(amtest::source.data(), amtest::source.size()) ==
                qint64(amtest::source.size()),
            "write fixture");
    }
    checkOrbitOutput(TFilePath(path));
    queuedModelSnapshots(TFilePath(path));
    ToonzScene scene;
    scene.setScenePath(TFilePath(temp.filePath("scene.tnz")));
    auto *level = scene.loadLevel(TFilePath(path));
    auto *sheet = scene.getXsheet();
    check(level && level->getAMLevel(), "native load");
    check(sheet->setCell(0, 0, TXshCell(level, TFrameId(1))), "expose model");
    const auto original = level->getAMLevel()->mesh();
    auto *tree          = sheet->getStageObjectTree();
    const auto cameraId = tree->getCurrentCameraId();
    auto *camera        = sheet->getStageObject(cameraId);
    check(camera->is3DTransformEnabled() && !camera->isAMTransformEnabled(),
          "camera is not a distinct spatial object");
    check(!sheet->getStageObject(TStageObjectId::ColumnId(2))
               ->is3DTransformEnabled(),
          "ordinary 2D object acquired spatial capability");

    // Legacy cameras preserve framing, including pan, roll, scale, shear and
    // a transformed parent; global scale must not implicitly scale optical Z.
    auto *parent = sheet->getStageObject(TStageObjectId::PegbarId(0));
    set(parent, TStageObject::T_X, 0.25);
    set(parent, TStageObject::T_Angle, -9);
    set(parent, TStageObject::T_Z, 25);
    camera->setParent(parent->getId());
    set(camera, TStageObject::T_X, 0.5);
    set(camera, TStageObject::T_Y, -0.4);
    set(camera, TStageObject::T_Z, 100);
    set(camera, TStageObject::T_Angle, 17);
    set(camera, TStageObject::T_Scale, 1.3);
    set(camera, TStageObject::T_ScaleX, 0.9);
    set(camera, TStageObject::T_ScaleY, 1.2);
    set(camera, TStageObject::T_ShearX, 0.2);
    const auto placed = prepareAMLevelGeometry(sheet, 0, 0, false);
    const auto affine = camera->getPlacement(0);
    const auto legacy =
        otam::projected(*placed, affine.a13, affine.a23, camera->getZ(0));
    equal(*prepareAMLevelGeometry(sheet, 0, 0, true), legacy);
    camera->setParent(TStageObjectId::NoneId);
    for (auto c : {TStageObject::T_X, TStageObject::T_Y, TStageObject::T_Z,
                   TStageObject::T_Angle, TStageObject::T_ShearX})
      set(camera, c, 0);
    for (auto c : {TStageObject::T_Scale, TStageObject::T_ScaleX,
                   TStageObject::T_ScaleY})
      set(camera, c, 1);
    const auto baseline = prepareAMLevelGeometry(sheet, 0, 0, true);

    // A model drop keeps the cursor position on empty stage space. Snapping
    // uses the closest visible surface and leaves room for the new model.
    constexpr double halfExtent = 50;
    auto stageDrop =
        nativeModelDropPosition(sheet, 0, {24, -36}, false, halfExtent);
    nearlyEqual(stageDrop[0], 24);
    nearlyEqual(stageDrop[1], -36);
    nearlyEqual(stageDrop[2], 0);
    check(sheet->setCell(0, 1, TXshCell(level, TFrameId(1))),
          "expose foreground snap target");
    auto *foreground = sheet->getStageObject(TStageObjectId::ColumnId(1));
    set(foreground, TStageObject::T_Z, 100);
    auto snapped = nativeModelDropPosition(sheet, 0, {2, -3}, true, halfExtent);
    check(std::abs(snapped[2] - 150) < 1e-3, "closest model snap");
    sheet->getColumn(1)->setCamstandVisible(false);
    snapped = nativeModelDropPosition(sheet, 0, {2, -3}, true, halfExtent);
    check(std::abs(snapped[2] - 50) < 1e-3, "hidden model snap exclusion");
    sheet->removeColumn(1);

    // Legacy camera roll/zoom must not silently change existing native shading.
    auto *modelObject = sheet->getStageObject(TStageObjectId::ColumnId(0));
    set(modelObject, TStageObject::T_RotationX, 25);
    set(modelObject, TStageObject::T_RotationY, -12);
    otglb::LightingRig rig;
    rig.ambient = 0.2;
    otglb::DiffuseLight keyLight;
    keyLight.direction = {{1, 2, 3}};
    rig.lights.push_back(keyLight);
    auto shaded = [&]() {
      TRasterFxP source = makeAMLevelRenderFx(sheet, 0, 0);
      return dynamic_cast<T3DRenderSource *>(source.getPointer())
          ->get3DRenderScene(0, nullptr, &rig);
    };
    auto oldShading = shaded();
    set(camera, TStageObject::T_Angle, 23);
    set(camera, TStageObject::T_ScaleX, 1.5);
    auto rolledShading = shaded();
    check(oldShading->triangles.size() == rolledShading->triangles.size(),
          "legacy roll changed shading topology");
    for (std::size_t i = 0; i < oldShading->triangles.size(); ++i)
      for (int k = 0; k < 3; ++k)
        nearlyEqual(oldShading->triangles[i].color[k],
                    rolledShading->triangles[i].color[k]);
    set(camera, TStageObject::T_Angle, 0);
    set(camera, TStageObject::T_ScaleX, 1);
    // A camera rigged to a spatial model follows the parent's optical eye.
    // With the model and camera moving together their relative view is stable.
    camera->setParent(modelObject->getId());
    equal(*baseline, *prepareAMLevelGeometry(sheet, 0, 0, true));
    TStageObject::Constraint aimParent;
    aimParent.target  = modelObject->getId();
    const auto rigged = amModelCamera(sheet, 0).pose;
    check(camera->addConstraint(aimParent), "camera Aim At parent model");
    checkCameraAim(sheet, {{0, 0, 0}});
    const auto aimed = amModelCamera(sheet, 0).pose;
    for (int k = 0; k < 3; ++k)
      nearlyEqual(aimed[4 * k + 3], rigged[4 * k + 3]);
    camera->clearConstraints();
    camera->setParent(TStageObjectId::NoneId);
    set(modelObject, TStageObject::T_RotationX, 0);
    set(modelObject, TStageObject::T_RotationY, 0);

    // Scene camera and FX camera must agree, while raw model geometry and the
    // camera's ordinary planar transform remain independent of its pitch/yaw.
    TFxP owner = new Transform3DFx;
    auto &fx   = *static_cast<Transform3DFx *>(owner.getPointer());
    fx.getInputPort(0)->setFx(sheet->getColumn(0)->getFx());
    auto *target =
        dynamic_cast<TIntEnumParam *>(fx.getParams()->getParam("target"));
    check(target && target->getValue() == 0, "legacy FX target default");
    target->setValue(1);
    const auto originalAffine = camera->getPlacement(0);
    set(camera, TStageObject::T_RotationX, 1);
    set(camera, TStageObject::T_RotationY, 2);
    auto rotated = prepareAMLevelGeometry(sheet, 0, 0, true);
    check(std::abs(rotated->triangles[0].vertices[0][0] -
                   baseline->triangles[0].vertices[0][0]) > 1,
          "camera yaw did not change the view");
    check(camera->getPlacement(0) == originalAffine,
          "camera tilt changed the legacy 2D affine");
    equal(*placed, *prepareAMLevelGeometry(sheet, 0, 0, false));
    TRasterFxP snapshot = makeAMLevelRenderFx(sheet, 0, 0);
    const auto oldAlias = snapshot->getAlias(0, TRenderSettings());
    set(camera, TStageObject::T_RotationX, 0);
    set(camera, TStageObject::T_RotationY, 0);
    set(fx, "rotationX", 1);
    set(fx, "rotationY", 2);
    equal(*rotated, *fx.get3DRenderScene(0, nullptr));
    nearlyEqual(camera->getParam(TStageObject::T_RotationY)->getValue(0), 0);
    auto *snapshotSource =
        dynamic_cast<T3DRenderSource *>(snapshot.getPointer());
    check(snapshotSource, "snapshot source interface");
    equal(*rotated, *snapshotSource->get3DRenderScene(0, nullptr));
    TRasterFxP current = makeAMLevelRenderFx(sheet, 0, 0);
    check(current->getAlias(0, TRenderSettings()) != oldAlias,
          "camera pose missing from cache key");

    // Transform translation is camera-local; geometry/camera deltas are
    // independent even when the node order interleaves their targets.
    set(fx, "rotationX", 0);
    set(fx, "rotationY", 0);
    set(fx, "positionX", 10);
    const auto shifted = fx.get3DRenderScene(0, nullptr);
    nearlyEqual(shifted->triangles[0].vertices[0].x,
                baseline->triangles[0].vertices[0][0] - 10);
    TFxP geometryOwner = new Transform3DFx;
    auto &geometry = *static_cast<Transform3DFx *>(geometryOwner.getPointer());
    geometry.getInputPort(0)->setFx(&fx);
    set(geometry, "positionX", 10);
    equal(*baseline, *geometry.get3DRenderScene(0, nullptr));
    TFxP clone    = fx.clone(true);
    auto *cloneFx = dynamic_cast<Transform3DFx *>(clone.getPointer());
    check(cloneFx && dynamic_cast<TIntEnumParam *>(
                         cloneFx->getParams()->getParam("target"))
                             ->getValue() == 1,
          "camera target lost on clone");
    set(fx, "positionX", 0);

    // Separate preview/render cameras choose independent, keyed views.
    const auto previewId = TStageObjectId::CameraId(cameraId.getIndex() + 1);
    auto *preview        = sheet->getStageObject(previewId);
    tree->setCurrentPreviewCameraId(previewId);
    set(preview, TStageObject::T_RotationY, 2);
    auto previewMesh = prepareAMLevelGeometry(sheet, 0, 0, true, true);
    check(std::abs(previewMesh->triangles[0].vertices[0][0] -
                   baseline->triangles[0].vertices[0][0]) > 1,
          "preview camera not selected");
    TRasterFxP previewFx = makeAMLevelRenderFx(sheet, 0, 0, true);
    equal(*previewMesh, *dynamic_cast<T3DRenderSource *>(previewFx.getPointer())
                             ->get3DRenderScene(0, nullptr));
    equal(*baseline, *prepareAMLevelGeometry(sheet, 0, 0, true, false));
    tree->setCurrentPreviewCameraId(cameraId);

    set(camera, TStageObject::T_RotationX, 1, 0);
    set(camera, TStageObject::T_RotationX, 3, 10);
    camera->setKeyframeWithoutUndo(0);
    check(camera->isFullKeyframe(0), "global camera key incomplete");
    check(camera->getParam(TStageObject::T_CenterZ)->isKeyframe(0),
          "camera pivot omitted from global key");
    check(camera->getParam(TStageObject::T_ScaleZ)->isKeyframe(0),
          "camera scale Z omitted from global key");
    const auto key = camera->getKeyframe(0);
    camera->removeKeyframeWithoutUndo(0);
    check(!camera->getParam(TStageObject::T_RotationX)->isKeyframe(0),
          "camera key deletion omitted Rx");
    camera->setKeyframeWithoutUndo(0, key);
    nearlyEqual(camera->getParam(TStageObject::T_RotationX)->getValue(0), 1);

    // Keep a real camera-target FX in the persisted graph.
    sheet->getFxDag()->getInternalFxs()->addFx(&fx);
    const TFilePath saved(temp.filePath("sheet.xml"));
    {
      TOStream out(saved);
      out << sheet;
    }
    TPersist *data = nullptr;
    {
      TIStream in(saved);
      // Raw Xsheet fixtures have no TNZ header to select modern scene units.
      in.setVersion(VersionNumber(71, 1));
      in >> data;
    }
    std::unique_ptr<TPersist> restoredOwner(data);
    auto *restored = dynamic_cast<TXsheet *>(data);
    check(restored, "xsheet persistence");
    auto *restoredCamera = restored->getStageObject(cameraId);
    check(restoredCamera->is3DTransformEnabled(),
          "camera capability lost on reopen");
    nearlyEqual(
        restoredCamera->getParam(TStageObject::T_RotationX)->getValue(0), 1);
    nearlyEqual(
        restoredCamera->getParam(TStageObject::T_RotationX)->getValue(10), 3);
    check(restoredCamera->isFullKeyframe(0), "camera keys lost on reopen");
    bool restoredCameraTarget = false;
    auto *restoredFxs         = restored->getFxDag()->getInternalFxs();
    for (int i = 0; i < restoredFxs->getFxCount(); ++i) {
      auto *restoredFx = dynamic_cast<Transform3DFx *>(restoredFxs->getFx(i));
      if (!restoredFx) continue;
      auto *savedTarget = dynamic_cast<TIntEnumParam *>(
          restoredFx->getParams()->getParam("target"));
      check(savedTarget && savedTarget->getValue() == 1,
            "camera FX target lost on reopen");
      check(restoredFx->getInputPort(0)->getFx(),
            "camera FX source connection lost on reopen");
      restoredCameraTarget = true;
    }
    check(restoredCameraTarget, "camera FX missing from reopened scene");

    // Public compute on the built render tree, not only a geometry call.
    set(camera, TStageObject::T_RotationX, 0);
    set(fx, "rotationY", 0.5);
    TFxP lightOwner = new ThreePointLightFx;
    auto &light = *static_cast<ThreePointLightFx *>(lightOwner.getPointer());
    light.getInputPort(0)->setFx(&fx);
    sheet->getFxDag()->getInternalFxs()->addFx(&light);
    TFxP renderTree =
        buildSceneFx(&scene, 0, sheet, lightOwner, BSFX_CAMERA_TR);
    auto *rasterFx = dynamic_cast<TRasterFx *>(renderTree.getPointer());
    check(rasterFx, "camera render tree");
    TRaster32P raster(128, 128);
    TTile tile(raster, TPointD(-64, -64));
    TRenderSettings settings;
    {
      RenderSession session;
      rasterFx->compute(tile, 0, settings);
    }
    bool visible = false;
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 128; ++x) visible |= raster->pixels(y)[x].m != 0;
    check(visible, "camera/lighting render tree produced no pixels");
    check(level->getAMLevel()->mesh() == original, "camera changed model data");
    int canceled = 1;
    check(!fx.get3DRenderScene(0, &canceled), "camera cancellation ignored");
    set(fx, "rotationY", 180);
    check(fx.get3DRenderScene(0, nullptr)->triangles.empty(),
          "camera near clipping failed");
    std::cout << "Spatial camera channels, legacy framing, FX, keys, preview "
                 "camera, persistence and render passed\n";
    return 0;
  } catch (const TException &e) {
    std::wcerr << e.getMessage() << '\n';
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
  }
  return 1;
}
