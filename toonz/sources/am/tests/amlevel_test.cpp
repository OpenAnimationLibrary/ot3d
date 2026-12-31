// Native integration regression; synthetic fixtures, no A:M host or graphics
// context.
#include "amfixture.h"
#include "../../toonz/ampaintbrush.h"
#include "../../toonz/ampaintview.h"
#include "../../toonz/ampaintstroke.h"
#include "../../toonz/ampaintdelta.h"
#include "../../toonz/modelproxybake.h"
#include "amaction.h"
#include "ambones.h"
#include "amsculpt.h"
#include "ext/plasticskeletondeformation.h"
#include "../../glb/tests/glbfixture.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshamlevel.h"
#include "toonz/amlevelrender.h"
#include "toonz/toonzscene.h"
#include "toonz/levelset.h"
#include "toonz/sceneresources.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/stage.h"
#include "toonz/stageplayer.h"
#include "toonz/stagevisitor.h"
#include "toonz/onionskinmask.h"
#include "toonz/tcolumnfx.h"
#include "toonz/vectoraction.h"
#include "tregion.h"
#include "tstroke.h"
#include "tfiletype.h"
#include "toutputproperties.h"
#include "toonz/sceneproperties.h"
#include "toonzqt/gutil.h"
#include "tstream.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "ttile.h"
#include "traster.h"
#include "trenderer.h"
#include "tthread.h"
#include <QApplication>
#include <QUrl>
#include <QTemporaryDir>
#include <QFile>
#include <QImage>
#include <QDir>
#include <cmath>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
namespace {
void check(bool result, const char *message) {
  if (!result) throw std::runtime_error(message);
}
void nearlyEqual(double a, double b,
                 const char *message = "coordinate/parameter mismatch") {
  check(std::abs(a - b) < 1e-7, message);
}

void checkBakeModelProxy(const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *sheet                  = scene.getXsheet();
  TXshSimpleLevelP rasterLevel = new TXshSimpleLevel(L"TankProxy");
  rasterLevel->setType(OVL_XSHLEVEL);
  scene.getLevelSet()->insertLevel(rasterLevel.getPointer());

  // The test does not start the application-wide file format registry.
  TFileType::declare("png", TFileType::RASTER_IMAGE);
  TRaster32P pixels(3, 2);
  pixels->clear();
  pixels->pixels(0)[1] = TPixel32(128, 0, 0, 128);
  const TPointD dpi(72., 36.);
  QString saved, canceled, sibling;
  {
    ModelProxyBake::Sequence files(temp.path(), "Tank", *scene.getLevelSet());
    check(files.path().getWideName() == L"TankProxy2",
          "bake reused an existing cast name");
    files.write(2, pixels, dpi);
    saved = files.path().withFrame(3).getQString();
    files.keep();
  }
  {
    ModelProxyBake::Sequence files(temp.path(), "Tank", *scene.getLevelSet());
    canceled = files.path().withFrame(3).getQString();
    check(canceled != saved, "bake reused an existing folder");
    files.write(2, pixels, dpi);
    // A second column exposing the same model is staged before either
    // sequence enters the cast. Cancel must discard both pending sequences.
    ModelProxyBake::Sequence other(temp.path(), "Tank", *scene.getLevelSet());
    sibling = other.path().withFrame(3).getQString();
    check(sibling != canceled && sibling != saved,
          "batch reused a pending level");
    other.write(2, pixels, dpi);
    bool rejected = false;
    try {
      files.write(2, pixels, dpi);
    } catch (const std::runtime_error &) {
      rejected = true;
    }
    check(rejected, "bake overwrote an existing file");
  }
  QImage png(saved);
  check(!QFile::exists(canceled) && !QFile::exists(sibling) &&
            png.size() == QSize(3, 2) &&
            png.pixel(1, 1) == qRgba(255, 0, 0, 128) &&
            qAlpha(png.pixel(1, 0)) == 0 &&
            png.dotsPerMeterX() == qRound(dpi.x / 0.0254) &&
            png.dotsPerMeterY() == qRound(dpi.y / 0.0254),
        "bake cleanup, PNG orientation, alpha or DPI");

  const TXshCell model(new TXshAMLevel, TFrameId(1));
  const TXshCell neighbor(new TXshGlbLevel, TFrameId(1));
  check(sheet->setCell(2, 0, model) && sheet->setCell(4, 0, model) &&
            sheet->setCell(0, 1, neighbor),
        "expose bake fixtures");
  auto *source = sheet->getColumn(0)->getLevelColumn();
  source->setOpacity(123);
  source->setPreviewVisible(false);
  source->setCamstandVisible(true);
  const auto rows = ModelProxyBake::exposedRows(*source);
  check(
      rows == std::vector<int>({2, 4}) &&
          ModelProxyBake::exposedRows(*sheet->getColumn(1)->getLevelColumn()) ==
              std::vector<int>({0}),
      "bake lost model offsets or filled a gap");
  auto *original    = sheet->getStageObject(TStageObjectId::ColumnId(0));
  const auto parent = original->getParent();
  original->getParam(TStageObject::T_Z)->setValue(2, 300);
  original->getParam(TStageObject::T_Z)->setValue(4, -100);
  original->getParam(TStageObject::T_SO)->setValue(4, 10);
  auto *camera =
      sheet->getStageObject(sheet->getStageObjectTree()->getCurrentCameraId());
  camera->getParam(TStageObject::T_X)->setValue(4, 5);
  camera->getParam(TStageObject::T_Z)->setValue(4, 100);
  ModelProxyBake::Column bake(sheet, 0, rasterLevel.getPointer(), rows, dpi,
                              true);
  for (int pass = 0; pass < 2; ++pass) {
    bake.insert(sheet);
    auto *target = sheet->getStageObject(TStageObjectId::ColumnId(1));
    check(!source->isCamstandVisible() && !source->isPreviewVisible() &&
              sheet->getColumn(1)->isCamstandVisible() &&
              sheet->getColumn(1)->isPreviewVisible() &&
              sheet->getColumn(1)->getOpacity() == 123 &&
              sheet->getCell(3, 1).isEmpty() &&
              sheet->getCell(0, 2) == neighbor,
          "bake visibility, opacity, gap or column order");
    for (int row : rows) {
      check(sheet->getCell(row, 1) ==
                TXshCell(rasterLevel.getPointer(), TFrameId(row + 1)),
            "bake numbering");
      nearlyEqual(target->getZ(row), original->getZ(row));
      nearlyEqual(target->getSO(row), original->getSO(row));
      TAffine placed;
      check(TStageObject::perspective(
                placed, camera->getPlacement(row), camera->getZ(row),
                target->getPlacement(row), target->getZ(row),
                target->getGlobalNoScaleZ()),
            "baked level clipped");
      auto relative = sheet->getCameraAff(row).inv() * placed;
      nearlyEqual(relative.a11, 1.);
      nearlyEqual(relative.a22, 2.);
      nearlyEqual(relative.a13, 0.);
      nearlyEqual(relative.a23, 0.);
    }
    bake.remove(sheet);
    check(sheet->getCell(4, 0) == model && sheet->getCell(0, 1) == neighbor &&
              original->getParent() == parent && original->getZ(2) == 300 &&
              source->isCamstandVisible() && !source->isPreviewVisible(),
          "undo changed the source, visibility or neighboring column");
  }
  ModelProxyBake::Column hidden(sheet, 0, rasterLevel.getPointer(), rows, dpi,
                                false);
  hidden.insert(sheet);
  check(source->isCamstandVisible() && !source->isPreviewVisible() &&
            !sheet->getColumn(1)->isPreviewVisible() &&
            !sheet->getColumn(1)->isCamstandVisible(),
        "hidden bake changed model visibility or exposed both versions");
  hidden.remove(sheet);
}

void checkBatchModelProxies() {
  ToonzScene scene;
  auto *sheet       = scene.getXsheet();
  auto &cast        = *scene.getLevelSet();
  const auto raster = [](const std::wstring &name) {
    TXshSimpleLevelP level = new TXshSimpleLevel(name);
    level->setType(OVL_XSHLEVEL);
    return level;
  };
  // Three instances of one hangar asset and a separate ship.
  const TXshCell hangar(new TXshAMLevel(L"Hangar"), TFrameId(1));
  const TXshCell ship(new TXshGlbLevel(L"Ship"), TFrameId(1));
  const TXshCell drawing(raster(L"Ink").getPointer(), TFrameId(1));
  for (const auto &cell : {hangar, ship, drawing})
    cast.insertLevel(cell.m_level.getPointer());
  const int originalCount = cast.getLevelCount();
  check(sheet->setCell(0, 0, hangar) && sheet->setCell(2, 0, hangar) &&
            sheet->setCell(1, 1, ship) && sheet->setCell(0, 2, drawing) &&
            sheet->setCell(5, 4, hangar) && sheet->setCell(3, 5, hangar),
        "expose batch model fixtures");
  auto *first  = sheet->getColumn(0);
  auto *middle = sheet->getColumn(1);
  auto *last   = sheet->getColumn(4);
  first->setCamstandVisible(false);
  first->setPreviewVisible(false);
  middle->setCamstandVisible(true);
  middle->setPreviewVisible(false);
  last->setCamstandVisible(false);
  last->setPreviewVisible(true);

  const std::set<int> mixed{-1, 0, 2, 3, 4, 5, 99}, empty;
  const auto selected = ModelProxyBake::modelColumns(sheet, &mixed);
  const auto all      = ModelProxyBake::modelColumns(sheet);
  check(selected == std::vector<int>({0, 4, 5}) &&
            all == std::vector<int>({0, 1, 4, 5}) &&
            ModelProxyBake::modelColumns(sheet, &empty).empty(),
        "batch scope lost hidden or repeated models, or included non-model "
        "columns");

  const auto a = raster(L"HangarProxy"), b = raster(L"ShipProxy"),
             c = raster(L"HangarProxy2"), d = raster(L"HangarProxy3");
  for (bool bakeAll : {false, true}) {
    ModelProxyBake::Batch batch;
    for (int index : (bakeAll ? all : selected)) {
      const auto rows = ModelProxyBake::exposedRows(
          *sheet->getColumn(index)->getLevelColumn());
      auto *level = (index == 0   ? a
                     : index == 1 ? b
                     : index == 4 ? c
                                  : d)
                        .getPointer();
      batch.add(sheet, index, level, rows, TPointD(72, 72), true);
    }
    const int ink = bakeAll ? 4 : 3;
    const int end = bakeAll ? 6 : 5;
    if (bakeAll) {
      // Insertion starts at the right. A collision on the first model must
      // roll back all columns that were already inserted.
      const auto conflict = raster(a->getName());
      cast.insertLevel(conflict.getPointer());
      bool rejected = false;
      try {
        batch.insert(sheet, cast);
      } catch (const std::runtime_error &) {
        rejected = true;
      }
      check(rejected && cast.getLevelCount() == originalCount + 1 &&
                cast.getLevel(a->getName()) == conflict.getPointer() &&
                sheet->getColumn(1) == middle && sheet->getColumn(4) == last &&
                middle->isCamstandVisible() && last->isPreviewVisible(),
            "failed batch left earlier bakes in the scene");
      cast.removeLevel(conflict.getPointer());
    }
    for (int pass = 0; pass < 2; ++pass) {
      batch.insert(sheet, cast);
      check(sheet->getColumn(0) == first && sheet->getColumn(2) == middle &&
                sheet->getCell(0, ink) == drawing &&
                sheet->isColumnEmpty(ink + 1) &&
                sheet->getColumn(end) == last &&
                sheet->getCell(0, 1) == TXshCell(a.getPointer(), TFrameId(1)) &&
                sheet->getCell(1, 1).isEmpty() &&
                sheet->getCell(2, 1) == TXshCell(a.getPointer(), TFrameId(3)) &&
                sheet->getCell(5, end + 1) ==
                    TXshCell(c.getPointer(), TFrameId(6)) &&
                sheet->getCell(3, end + 2) == hangar &&
                sheet->getCell(3, end + 3) ==
                    TXshCell(d.getPointer(), TFrameId(4)),
            "batch misplaced or combined repeated model exposures");
      check(cast.getLevelCount() == originalCount + (bakeAll ? 4 : 3) &&
                cast.getLevel(a->getName()) == a.getPointer() &&
                cast.getLevel(c->getName()) == c.getPointer() &&
                cast.getLevel(d->getName()) == d.getPointer() &&
                (!bakeAll || sheet->getCell(1, 3) ==
                                 TXshCell(b.getPointer(), TFrameId(2))) &&
                middle->isCamstandVisible() == !bakeAll &&
                !last->isPreviewVisible(),
            "batch cast or visibility changed outside the requested scope");
      check(batch.remap(-1, true) == -1 && batch.remap(2, true) == ink &&
                batch.remap(4, true) == end && batch.remap(ink, false) == 2 &&
                batch.remap(end, false) == 4 &&
                batch.remap(end + 1, false) == 4 &&
                batch.remap(end + 3, false) == 5,
            "batch shifted the selected model or neighboring drawing");
      batch.remove(sheet, cast);
      check(cast.getLevelCount() == originalCount &&
                cast.getLevel(L"Hangar") == hangar.m_level.getPointer() &&
                cast.getLevel(L"Ship") == ship.m_level.getPointer() &&
                cast.getLevel(L"Ink") == drawing.m_level.getPointer() &&
                sheet->getCell(0, 2) == drawing &&
                sheet->getColumn(4) == last && !first->isCamstandVisible() &&
                !first->isPreviewVisible() && middle->isCamstandVisible() &&
                !middle->isPreviewVisible() && !last->isCamstandVisible() &&
                last->isPreviewVisible(),
            "batch undo lost original cast, visibility or column order");
    }
  }
}

void checkModelProxyVisit() {
  // Exercise the actual Viewer traversal without a GL context. A drawing in
  // the middle must remain editable and respect the model's stacking order.
  struct Recorder final : Stage::Visitor {
    std::vector<int> order;
    explicit Recorder(const ImagePainter::VisualSettings &vs) : Visitor(vs) {}
    void onImage(const Stage::Player &p) override {
      check(p.m_column == 1 && p.m_sl && p.m_isCurrentColumn,
            "proxy displaced the current drawing");
      order.push_back(p.m_column);
    }
    void onRasterImage(TRasterImage *image, const Stage::Player &p) override {
      check(image && !p.m_sl && p.m_frame == 0 && !p.m_isCurrentColumn &&
                p.m_onionSkinDistance == c_noOnionSkin,
            "proxy leaked into a ghost or drawing");
      if (p.m_column == 0)
        check(p.m_opacity == 137 && p.m_placement * p.m_dpiAff ==
                                        TTranslation(23, -15) * TScale(2),
              "proxy lost opacity or applied the column transform twice");
      order.push_back(p.m_column);
    }
    void beginMask() override {}
    void endMask() override {}
    void enableMask() override {}
    void disableMask() override {}
  };
  ToonzScene scene;
  auto *sheet              = scene.getXsheet();
  TXshSimpleLevelP drawing = new TXshSimpleLevel;
  drawing->setType(PLI_XSHLEVEL);
  const TXshCell model(new TXshAMLevel, TFrameId(1));
  check(sheet->setCell(0, 0, model) &&
            sheet->setCell(1, 0, TXshCell(new TXshAMLevel, TFrameId(1))) &&
            sheet->setCell(0, 1, TXshCell(drawing.getPointer(), TFrameId(1))) &&
            sheet->setCell(0, 2, TXshCell(new TXshGlbLevel, TFrameId(1))),
        "expose proxy fixtures");
  auto *column = sheet->getColumn(0);
  column->setOpacity(137);
  column->setPreviewVisible(false);
  auto *object = sheet->getStageObject(TStageObjectId::ColumnId(0));
  object->getParam(TStageObject::T_X)->setValue(0, 5);
  TRaster32P raster(4, 2);
  const TRasterImageP image(raster);
  // Include a stale entry for a column now containing a drawing.
  const Stage::ModelProxies proxies = {
      {0, {image, TTranslation(23, -15) * TScale(2)}},
      {1, {image, TAffine()}},
      {2, {image, TAffine()}}};
  ImagePainter::VisualSettings vs;
  OnionSkinMask mask;
  mask.clear();
  mask.setIsWholeScene(true);
  mask.setMos(1, true);
  mask.enable(true);
  Stage::VisitArgs args;
  args.m_scene = &scene;
  args.m_xsh   = sheet;
  args.m_col   = 1;
  args.m_osm   = &mask;
  auto visit   = [&]() {
    Recorder visitor(vs);
    Stage::visit(visitor, args);
    return visitor.order;
  };
  args.m_modelProxies = &proxies;
  check(visit() == std::vector<int>{0, 1, 2},
        "proxy column order or visibility");
  object->getParam(TStageObject::T_SO)->setValue(0, 1);
  check(visit() == std::vector<int>{1, 2, 0}, "proxy ignored stacking order");
  column->setCamstandVisible(false);
  check(visit() == std::vector<int>{1, 2}, "hidden proxy was drawn");
  column->setCamstandVisible(true);
  args.m_camera3d = true;
  check(visit() == std::vector<int>{1}, "proxy escaped into orbit view");
  args.m_camera3d     = false;
  args.m_modelProxies = nullptr;
  check(visit() == std::vector<int>{1} && sheet->getCell(0, 0) == model &&
            !column->isPreviewVisible() && sheet->getColumnCount() == 3,
        "proxy changed the scene or survived turning it off");
}

void checkBrushPresets() {
  AMPaintBrush brush;
  brush.refresh({});
  check(brush.preset.getCount() == 1 && !brush.rasterPressure(),
        "empty preset library changed the default model brush");
  brush.size.setValue({3, 24});
  brush.changed("Size");

  const std::wstring name    = L"Soft \u7b46";
  RasterBrushPresets presets = {
      {name, {{2, 32}, {10, 90}, 27.5, true, true, false}}};
  brush.refresh(presets);
  brush.preset.setValue(name);
  brush.changed("Preset:");
  const auto p   = brush.settings();
  const auto dab = amPaintDab(p.size, p.opacity, 2, p.pressure, true, .5,
                              brush.rasterPressure());
  nearlyEqual(dab.diameter, 16, "Raster pressure should use log radius");
  nearlyEqual(dab.opacity, .5, "Raster opacity should be linear");
  check(p.lockAlpha && p.hardness == 27.5 && !brush.changed("LockPatch") &&
            brush.preset.getValue() == name,
        "model-only controls cleared a brush preset");
  brush.preset.setValue(L"<custom>");
  brush.changed("Preset:");
  check(brush.size.getValue() == std::make_pair(3, 24) &&
            !brush.lockAlpha.getValue() && !brush.rasterPressure(),
        "custom settings lost on preset selection");

  brush.preset.setValue(name);
  brush.changed("Preset:");
  presets[name].size     = {8, 720};
  presets[name].pressure = false;
  presets[L"Another"]    = {{1, 2}, {50, 100}, 100, true, false, true};
  brush.refresh(presets);
  check(brush.preset.getValue() == name && !brush.pressure.getValue() &&
            brush.size.getValue().second == 720,
        "the current brush did not follow an updated Raster preset by name");
  brush.hardness.setValue(65);
  check(brush.changed("Hardness:") && brush.preset.getIndex() == 0 &&
            brush.rasterPressure() && presets[name].hardness == 27.5,
        "editing a preset should only change model brush settings");
  brush.preset.setValue(name);
  brush.changed("Preset:");
  presets.erase(name);
  brush.refresh(presets);
  check(
      brush.preset.getValue() == L"<custom>" && brush.hardness.getValue() == 65,
      "removing a preset did not restore the custom brush");
}
void checkPaletteOpacity(const QTemporaryDir &temp) {
  const auto path = temp.filePath("canopy.mdl");
  auto writeModel = [&](int transparency) {
    auto data = QByteArray::fromStdString(amtest::source);
    data.replace("Name=Red", "Name=Glass - canopy\nTransparency=" +
                                 QByteArray::number(transparency));
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(),
          "write canopy fixture");
  };
  writeModel(78);
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("canopy.tnz")));
  auto *loaded = scene.loadLevel(TFilePath(path));
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  check(level && level->sourceStyleColors().at(2).m == 56 &&
            level->getPalette()->getStyle(2)->getMainColor().m == 56,
        "78 percent transparency did not initialize palette alpha 56");
  const auto original = level->renderMesh();
  nearlyEqual(original->triangles.front().opacity, .22);
  auto *style = level->getPalette()->getStyle(2);
  style->setMainColor(TPixel32(255, 0, 0, 0));
  check(level->updatePaletteColors() &&
            level->renderMesh()->triangles.front().opacity == 0,
        "zero alpha left the canopy visible");
  style->setMainColor(level->sourceStyleColors().at(2));
  check(level->updatePaletteColors() && level->renderMesh() == original,
        "reset did not restore the original surface");

  // Save two alpha keys with identical RGB, then sample in reverse order.
  auto *palette = level->getPalette();
  palette->setKeyframe(2, 0);
  style->setMainColor(TPixel32::Red);
  palette->setKeyframe(2, 10);
  check(level->updatePaletteColors(), "opacity keys ignored");
  const TFilePath saved(temp.filePath("opacity-keys.tnz"));
  {
    TOStream out(saved);
    out << level;
  }
  TPersist *persist = nullptr;
  {
    TIStream in(saved);
    in >> persist;
  }
  std::unique_ptr<TPersist> owner(persist);
  auto *reopened = dynamic_cast<TXshAMLevel *>(persist);
  check(reopened, "could not reopen canopy level");
  reopened->setScene(&scene);
  writeModel(0);
  reopened->load();
  check(reopened->sourceStyleColors().at(2).m == 255 &&
            reopened->getPalette()->getKeyframeCount(2) == 2,
        "reloading the source discarded alpha keys");
  const auto opaque = reopened->renderMesh(10);
  const auto tween  = reopened->renderMesh(5);
  const auto glass  = reopened->renderMesh(0);
  nearlyEqual(glass->triangles.front().opacity, 56.0 / 255);
  nearlyEqual(opaque->triangles.front().opacity, 1);
  check(std::abs(tween->triangles.front().opacity - 155.5 / 255) < 1.0 / 255,
        "interpolated alpha lost on a held model");
}
void checkPointVisibility(const QTemporaryDir &temp) {
  const auto path  = temp.filePath("visibility.mdl");
  const auto write = [&](const std::string &data) {
    QFile file(path);
    check(
        file.open(QIODevice::WriteOnly) &&
            file.write(data.data(), qint64(data.size())) == qint64(data.size()),
        "write visibility fixture");
  };
  write(amtest::source);
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("visibility.tnz")));
  auto *loaded = scene.loadLevel(TFilePath(path));
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  auto *sheet  = scene.getTopXsheet();
  check(level && sheet->setCell(0, 0, TXshCell(level, TFrameId(1))) &&
            sheet->setCell(0, 1, TXshCell(level, TFrameId(1))),
        "expose visibility model");
  const auto revision = level->revision();
  const auto rest     = level->renderMesh();
  const auto key      = nativeModelProxyKey(sheet, 0, 0);
  const TRasterFxP original(makeNativeModelRenderFx(sheet, 0, 0, false));
  const auto alias = original->getAlias(0, TRenderSettings());
  const otam::PointVisibility hide{{1, 2, 4, 6}, {}, {}};
  const otam::PointVisibility isolate{{}, {1, 2}, {}};
  const otam::PointVisibility invisible{{}, {}, {1, 2, 4, 6}};
  check(!level->setPointVisibility(hide, "wrong source") &&
            !level->setPointVisibility({{3}, {}, {}}, revision) &&
            !level->visibilityMask(),
        "invalid visibility mutated the level");
  check(level->setPointVisibility(hide, revision) &&
            prepareNativeModelGeometry(sheet, 1, 0, false)->triangles.empty() &&
            prepareNativeModelGeometry(sheet, 0, 0, true)->triangles.empty() &&
            !prepareAMLevelGeometry(sheet, 1, 0, false)->triangles.empty() &&
            level->renderMesh() == rest &&
            key == nativeModelProxyKey(sheet, 0, 0),
        "hide changed output or failed to hide the shared model");
  check(level->setPointVisibility(isolate, revision) &&
            !level->visibilityMask()->hidden[1] &&
            level->visibilityMask()->hidden[3] &&
            level->setPointVisibility(hide, revision) &&
            level->setPointVisibility({}, revision) &&
            !level->visibilityMask() &&
            !prepareNativeModelGeometry(sheet, 0, 0, false)->triangles.empty(),
        "undo isolate or show all failed");
  check(level->setPointVisibility(invisible, revision) &&
            prepareAMLevelGeometry(sheet, 0, 0, false)->triangles.empty() &&
            level->renderMesh()->triangles.empty() &&
            !rest->triangles.empty() &&
            !(key == nativeModelProxyKey(sheet, 0, 0)),
        "invisible geometry remained in output or changed a prior snapshot");
  const TRasterFxP masked(makeNativeModelRenderFx(sheet, 0, 0, false));
  check(masked->getAlias(0, TRenderSettings()) != alias &&
            original->getAlias(0, TRenderSettings()) == alias,
        "visibility render cache identity");
  const auto saved = scene.getScenePath();
  scene.save(saved, nullptr, false);
  ToonzScene restored;
  restored.loadTnzFile(saved);
  auto *reopened = restored.getTopXsheet()->getCell(0, 0).m_level->getAMLevel();
  check(reopened, "visibility level did not reopen");
  reopened->load();
  check(reopened->pointVisibility() == invisible &&
            reopened->renderMesh()->triangles.empty() &&
            reopened->document()->source == amtest::source,
        "reopen lost visibility or changed source");
  write(amtest::source + "\n");
  reopened->load();
  check(!reopened->visibilityMask() &&
            !reopened->renderMesh()->triangles.empty() &&
            !reopened->setPointVisibility(hide, reopened->revision()),
        "a replacement source inherited or overwrote visibility");
  write(amtest::source);
  reopened->load();
  check(reopened->pointVisibility() == invisible &&
            reopened->setPointVisibility({}, revision) &&
            !reopened->renderMesh()->triangles.empty(),
        "source restoration or show all failed");
}

void checkNativeBones(const QTemporaryDir &temp) {
  const QString path = temp.filePath("bone-model.mdl");
  {
    QFile file(path);
    const auto source = amtest::rigidBoneSource();
    check(file.open(QIODevice::WriteOnly) &&
              file.write(source.data(), qint64(source.size())) ==
                  qint64(source.size()),
          "write rigid bone fixture");
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("bone-scene.tnz")));
  auto *sheet  = scene.getTopXsheet();
  auto *loaded = scene.loadLevel(TFilePath(path));
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  check(level && level->editableModel() &&
            level->editableModel()->bones.size() == 2,
        "native level lost its imported rig");
  const TXshCell cell(level, TFrameId(1));
  for (int row : {0, 5, 10}) {
    check(sheet->setCell(row, 0, cell), "expose bone animation");
    check(sheet->setCell(row, 1, cell), "expose independent model instance");
  }

  auto animation = std::make_shared<otam::BoneAnimation>();
  auto &keys     = animation->tracks[level->editableModel()->bones[1].path];
  keys[0]        = {};
  otam::rotateBone(keys[10], 2, std::acos(-1.0) / 2);
  auto *column = sheet->getColumn(0)->getLevelColumn();
  column->setAMBones({TXshLevelP(level), animation});
  const auto rest  = prepareNativeModelGeometry(sheet, 0, 0, false);
  const auto mid   = prepareNativeModelGeometry(sheet, 0, 5, false);
  const auto posed = prepareNativeModelGeometry(sheet, 0, 10, false);
  const auto other = prepareNativeModelGeometry(sheet, 1, 10, false);
  const auto editing =
      prepareNativeModelGeometry(sheet, 0, 10, false, false, false);
  check(rest && mid && posed && other && editing,
        "native bone render snapshot missing");
  const auto curve = [](const otam::Mesh &mesh) -> const otam::InkCurve & {
    return mesh.splines.front().curves.front();
  };
  check(
      curve(*rest).points != curve(*mid).points &&
          curve(*mid).points != curve(*posed).points &&
          curve(*rest).points == curve(*other).points &&
          curve(*rest).points == curve(*editing).points,
      "bone animation leaked between instances or skipped spline deformation");

  const auto finalPose = prepareAMLevelGeometry(sheet, 0, 10, false);
  check(finalPose && curve(*finalPose).points == curve(*posed).points &&
            finalPose->triangles.front().vertices ==
                posed->triangles.front().vertices,
        "native bones differ between Viewer and render geometry");
  TRasterFxP restFx(makeNativeModelRenderFx(sheet, 0, 0, false));
  TRasterFxP posedFx(makeNativeModelRenderFx(sheet, 0, 10, false));
  check(restFx->getAlias(0, TRenderSettings()) !=
            posedFx->getAlias(10, TRenderSettings()),
        "native bone motion reused the rest render cache identity");

  // The child rotates CP 2 to (2, 2, 0). A post-pose X offset must stay
  // on X. CP 3 shares that position, but owns its own spline tangent.
  auto sculpt                 = std::make_shared<otam::SculptAction>();
  sculpt->keys[0]             = {};
  sculpt->keys[10].offsets[2] = {1.25, 0, 0};
  sculpt->keys[10].bias[3]    = {0, 0.25};
  const AMSculptBinding binding{TXshLevelP(level), level->revision(), sculpt};
  column->setAMSculpt(binding);
  const auto model = amSculptModelAt(sheet, 0, 10);
  check(model && model->points[2].head == 1, "sculpt lost the welded pose");
  nearlyEqual(model->points[1].position[0], 3.25);
  nearlyEqual(model->points[1].position[1], 2);
  nearlyEqual(model->points[1].bias[5], 1);
  nearlyEqual(model->points[2].bias[5], 1.25);
  const auto viewer  = prepareNativeModelGeometry(sheet, 0, 10, false);
  const auto render  = prepareAMLevelGeometry(sheet, 0, 10, false);
  const auto sibling = prepareNativeModelGeometry(sheet, 1, 10, false);
  check(viewer && render && sibling &&
            curve(*viewer).points != curve(*posed).points &&
            curve(*viewer).points == curve(*render).points &&
            viewer->triangles.front().vertices ==
                render->triangles.front().vertices &&
            curve(*sibling).points == curve(*rest).points,
        "sculpt did not reach both render paths or leaked to another column");
  TRasterFxP sculptFx(makeNativeModelRenderFx(sheet, 0, 10, false));
  check(sculptFx->getAlias(10, TRenderSettings()) !=
            posedFx->getAlias(10, TRenderSettings()),
        "same-frame sculpt edit reused the bone-only render cache identity");
  const TXshColumnP clone(column->clone());
  check(clone->getLevelColumn()->getAMSculpt().action == sculpt,
        "column clone lost its sculpt keys");
  clone->getLevelColumn()->setAMSculpt({});
  check(column->getAMSculpt().action == sculpt,
        "detaching a cloned sculpt changed the original column");

  // Without a rig, the per-level deformation cache still needs subframes.
  column->setAMBones({});
  const auto half = prepareNativeModelGeometry(sheet, 0, 5, false);
  const auto next = prepareNativeModelGeometry(sheet, 0, 5.5, false);
  check(half && next && curve(*half).points != curve(*next).points,
        "unrigged sculpt ignored fractional frame changes");
  const auto expected = otam::transform(amModelPlacement(sheet, 0, 5.5),
                                        {1 + 1.25 * 0.55, -1, 0});
  nearlyEqual(curve(*next).points[3][0], expected[0]);
  column->setAMBones({TXshLevelP(level), animation});

  auto stale        = binding;
  stale.revision[0] = stale.revision[0] == 'a' ? 'b' : 'a';
  column->setAMSculpt(stale);
  const auto suspended = prepareNativeModelGeometry(sheet, 0, 10, false);
  check(suspended && curve(*suspended).points == curve(*posed).points &&
            column->getAMSculpt().action == sculpt,
        "source mismatch applied or discarded sculpt keys");
  column->setAMSculpt(binding);

  // A third instance has a constrained parent and child but no bone keys.
  check(sheet->setCell(0, 2, cell), "expose flock instance");
  auto group = std::make_shared<otam::BoneAnimation>();
  for (const auto &bone : level->editableModel()->bones)
    group->flock.members.insert(bone.path);
  group->flock.keys = {{0, 1}, {10, 0}};
  auto *fan         = sheet->getColumn(2)->getLevelColumn();
  fan->setAMBones({TXshLevelP(level), group});
  const auto flockView   = prepareNativeModelGeometry(sheet, 2, 0, false);
  const auto flockRender = prepareAMLevelGeometry(sheet, 2, 0, false);
  check(flockView && flockRender &&
            curve(*flockView).points != curve(*rest).points &&
            curve(*flockView).points == curve(*flockRender).points &&
            !sheet->getColumn(1)->getLevelColumn()->getAMBones().animation,
        "flock without bone keys lost from Viewer, render or column");
  const TXshColumnP fanClone(fan->clone());
  check(fanClone->getLevelColumn()->getAMBones().animation == group,
        "cloned column lost flock");
  fanClone->getLevelColumn()->setAMBones({});

  // Share the model, but save one pivot-based flock alongside the tip flock.
  check(sheet->setCell(0, 3, cell), "expose translating flock");
  auto moving                  = std::make_shared<otam::BoneAnimation>(*group);
  moving->flock.mode           = otam::FlockMode::Translate;
  moving->flock.maxTranslation = 0.125;
  sheet->getColumn(3)->getLevelColumn()->setAMBones(
      {TXshLevelP(level), moving});
  const auto movedView   = prepareNativeModelGeometry(sheet, 3, 0, false);
  const auto movedRender = prepareAMLevelGeometry(sheet, 3, 0, false);
  check(movedView && movedRender &&
            curve(*movedView).points != curve(*rest).points &&
            curve(*movedView).points != curve(*flockView).points &&
            curve(*movedView).points == curve(*movedRender).points,
        "translation flock lost or rendered as rotation");

  const auto savedPath = scene.getScenePath();
  scene.save(savedPath, nullptr, false);
  ToonzScene restored;
  restored.loadTnzFile(savedPath);
  auto *reopened      = restored.getTopXsheet();
  auto *reopenedLevel = reopened->getCell(0, 0).m_level->getAMLevel();
  check(reopenedLevel, "native bone level did not reopen");
  reopenedLevel->load();
  const auto reopenedFan =
      reopened->getColumn(2)->getLevelColumn()->getAMBones();
  const auto flockMesh = prepareNativeModelGeometry(reopened, 2, 0, false);
  check(reopenedFan.animation && reopenedFan.animation->tracks.empty() &&
            reopenedFan.animation->flock == group->flock && flockMesh &&
            curve(*flockMesh).points == curve(*flockView).points,
        "scene did not round-trip the standalone flock");
  const auto reopenedMoving =
      reopened->getColumn(3)->getLevelColumn()->getAMBones();
  const auto movedMesh = prepareNativeModelGeometry(reopened, 3, 0, false);
  check(reopenedMoving.animation &&
            reopenedMoving.animation->flock == moving->flock && movedMesh &&
            curve(*movedMesh).points == curve(*movedView).points,
        "scene did not round-trip the translating flock");
  auto reopenedRig = reopened->getColumn(0)->getLevelColumn()->getAMBones();
  check(reopenedRig.level.getPointer() == reopenedLevel &&
            reopenedRig.animation &&
            reopenedRig.animation->tracks.begin()->second.size() == 2,
        "scene did not round-trip per-column bone keys");
  auto *reopenedColumn      = reopened->getColumn(0)->getLevelColumn();
  const auto restoredSculpt = reopenedColumn->getAMSculpt();
  const auto restoredMesh = prepareNativeModelGeometry(reopened, 0, 10, false);
  check(restoredSculpt.level.getPointer() == reopenedLevel &&
            restoredSculpt.revision == reopenedLevel->revision() &&
            restoredSculpt.action &&
            restoredSculpt.action->keys == sculpt->keys && restoredMesh &&
            curve(*restoredMesh).points == curve(*viewer).points &&
            !reopened->getColumn(1)->getLevelColumn()->getAMSculpt().action,
        "scene did not round-trip the independent sculpt layer");
  reopenedColumn->setAMSculpt({});
  const auto reopenedMesh = prepareNativeModelGeometry(reopened, 0, 10, false);
  check(reopenedMesh && curve(*reopenedMesh).points == curve(*posed).points &&
            !reopened->getColumn(1)->getLevelColumn()->getAMBones().animation,
        "native bone pose or instance isolation was lost on reopen");
}

void checkVectorAction(const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *sheet = scene.getTopXsheet();
  scene.getProperties()->getOutputProperties()->setFrameRate(24);
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Vector Action Drawing");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("drawing.pli")));
  level->setPalette(new TPalette);

  TVectorImageP source(new TVectorImage);
  source->setPalette(level->getPalette());
  auto *stroke = new TStroke({{0, 0, 1},
                              {5, 0, 1},
                              {10, 0, 1},
                              {10, 5, 1},
                              {10, 10, 1},
                              {5, 10, 1},
                              {0, 10, 1},
                              {0, 5, 1},
                              {0, 0, 1}});
  stroke->setSelfLoop();
  source->addStroke(stroke, false);
  source->findRegions();
  source->fill(TPointD(5, 5), 1);
  const TFrameId fid(1), otherFid(2);
  level->setFrame(fid, source);
  level->setFrame(otherFid, source->clone());

  const TXshCell cell(level.getPointer(), fid);
  for (int row : {0, 1, 13, 25})
    check(sheet->setCell(row, 0, cell), "expose Action drawing");
  check(sheet->setCell(13, 1, cell), "expose shared source in another column");
  check(sheet->setCell(26, 0, TXshCell(level.getPointer(), otherFid)),
        "expose another drawing in the same column");

  auto action = VectorAction::forDrawing(source);
  VectorAction::Offsets offsets;
  for (int i = 0; i < 8; ++i) offsets[{0, i}] = TPointD(40, 20);
  action.setKeys(1, offsets);
  auto decoded =
      std::make_shared<const VectorAction>(VectorAction::read(action.write()));
  check(decoded->matches(source) && decoded->channels == action.channels,
        "vector Action file round-trip lost topology or keys");
  bool rejected = false;
  try {
    VectorAction::read(QByteArray("<ACTIONFILE>"));
  } catch (const TException &) {
    rejected = true;
  }
  check(rejected, "the vector Action reader accepted an A:M Action");

  auto *column = sheet->getColumn(0)->getLevelColumn();
  const TFilePath file(temp.filePath("drawing.vact"));
  column->setVectorAction({level.getPointer(), fid, file, 1, decoded});
  check(column->vectorActionPose(cell, source, 0) == TImageP(source),
        "vector Action changed the pose before its start");
  const TVectorImageP halfway(column->vectorActionPose(cell, source, 13));
  const auto *posedStroke = halfway->getStroke(0);
  check(halfway != source && posedStroke->isSelfLoop() &&
            posedStroke->getControlPoint(0) == TThickPoint(20, 10, 1) &&
            posedStroke->getControlPoint(8) == TThickPoint(20, 10, 1) &&
            source->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1),
        "vector interpolation modified the source, opened the loop or lost "
        "thickness");
  const auto *region = halfway->getRegion(TPointD(25, 15));
  check(region && region->getStyle() == 1, "vector Action lost the fill");
  check(!column->getVectorAction().matches(sheet->getCell(26, 0)),
        "vector Action applied to another drawing of the same level");

  Stage::Player player;
  player.m_sl     = level.getPointer();
  player.m_xsh    = sheet;
  player.m_fid    = fid;
  player.m_column = 0;
  player.m_frame  = 13;
  check(player.image()->getBBox() == halfway->getBBox(),
        "Viewer and vector Action pose disagreed");
  player.m_column = 1;
  check(player.image() == TImageP(source),
        "vector Action leaked to another column");

  auto *fx = column->getLevelColumnFx();
  TRectD bbox;
  check(fx->doGetBBox(13, bbox, TRenderSettings()) &&
            bbox == halfway->getBBox() &&
            fx->getAlias(13, TRenderSettings()) !=
                fx->getAlias(25, TRenderSettings()),
        "vector Action pose was clipped or shared a render cache entry");
  TXshColumnP cloned(column->clone());
  check(cloned->getLevelColumn()->getVectorAction().action == decoded,
        "cloned vector column lost its Action");

  const TFilePath scenePath(temp.filePath("vector-action-sheet.xml"));
  {
    TOStream out(scenePath);
    out << sheet;
  }
  TPersist *persist = nullptr;
  {
    TIStream in(scenePath);
    in >> persist;
  }
  const std::unique_ptr<TPersist> owner(persist);
  auto *restored = dynamic_cast<TXsheet *>(persist);
  check(restored, "vector Action sheet failed to reopen");
  const auto reopened =
      restored->getColumn(0)->getLevelColumn()->getVectorAction();
  check(reopened.matches(restored->getCell(1, 0)) && reopened.path == file &&
            reopened.startRow == 1 &&
            reopened.action->channels == action.channels,
        "vector Action scene snapshot did not restore its drawing, keys or "
        "timing");
}

void checkCurveTransfer() {
  TDoubleParam source(10.0), target(3.0);
  source.enableCycle(true);
  TDoubleKeyframe first(1, 20), last(11, 40);
  first.m_type = last.m_type = TDoubleKeyframe::Linear;
  source.setKeyframe(first);
  source.setKeyframe(last);
  target.setName("Destination");
  target.setValueRange(-50, 50);

  target.copyCurve(source);
  check(target.getName() == "Destination" && target.getDefaultValue() == 3.0 &&
            target.isCycleEnabled() && target.getKeyframeCount() == 2,
        "curve transfer changed destination identity or lost curve data");
  double min, max, step;
  check(target.getValueRange(min, max, step) && min == -50 && max == 50,
        "curve transfer replaced the destination value range");
  nearlyEqual(target.getValue(6), 30);
  source.deleteKeyframe(1);
  check(target.isKeyframe(1), "curve transfer shared mutable keys");
}

void checkPaletteKeyEdits(TPalette *source) {
  TPaletteP palette(source->clone());
  constexpr int style = 2;
  auto keys           = palette->getStyleAnimation(style);
  check(keys.count(0) && keys.count(14), "fixture palette lacks its keys");
  palette->setFrame(7);
  const auto visible = palette->getStyle(style)->getMainColor();
  auto sampled       = palette->sampleStyle(style, 14);
  check(sampled->getMainColor() == keys.at(14)->getMainColor() &&
            palette->getStyle(style)->getMainColor() == visible &&
            palette->getFrame() == 7,
        "reading an exact palette key changed the live palette");

  auto retimed   = keys;
  auto moved     = retimed.extract(14);
  moved.key()    = 7;
  moved.mapped() = moved.mapped()->clone();
  auto color     = moved.mapped()->getMainColor();
  color.m        = 128;
  moved.mapped()->setMainColor(color);
  retimed.insert(std::move(moved));
  palette->replaceStyleAnimation(style, retimed, *sampled);
  check(palette->isKeyframe(style, 7) && !palette->isKeyframe(style, 14) &&
            palette->getStyle(style)->getMainColor() == color &&
            palette->getFrame() == 7,
        "retime and alpha edit did not refresh the current palette frame");
  palette->replaceStyleAnimation(style, keys, *sampled);
  check(palette->isKeyframe(style, 14) && !palette->isKeyframe(style, 7) &&
            palette->getStyle(style)->getMainColor() == visible,
        "restoring the palette snapshots did not restore the earlier blend");
}

QByteArray readFile(const QString &path) {
  QFile f(path);
  check(f.open(QIODevice::ReadOnly), "read fixture");
  return f.readAll();
}
// TRasterFx::compute requires a renderer installed on the calling thread,
// including its resource-cache and frame lifetime. Match the swatch renderer.
class NativeRenderSession {
  TRenderer m_renderer;
  unsigned long m_id;
  double m_frame;

public:
  explicit NativeRenderSession(double frame = 0)
      : m_renderer(1), m_id(TRenderer::buildRenderId()), m_frame(frame) {
    m_renderer.enablePrecomputing(false);
    m_renderer.install(m_id);
    m_renderer.declareRenderStart(m_id);
    m_renderer.declareFrameStart(m_frame);
  }
  ~NativeRenderSession() {
    m_renderer.declareFrameEnd(m_frame);
    m_renderer.declareRenderEnd(m_id);
    m_renderer.uninstall();
  }
  NativeRenderSession(const NativeRenderSession &)            = delete;
  NativeRenderSession &operator=(const NativeRenderSession &) = delete;
};
}  // namespace
void checkPaintDialog();
void checkViewerPaintStroke();

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  TThread::init();
  TRenderer::initialize();
  try {
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    checkPaintDialog();
    checkViewerPaintStroke();
    checkBrushPresets();
    checkModelProxyVisit();
    checkBakeModelProxy(temp);
    checkBatchModelProxies();
    checkPaletteOpacity(temp);
    checkPointVisibility(temp);
    checkNativeBones(temp);
    const QString source =
        temp.path() + QString::fromUtf8("/model-\xc3\xa9.001.MDL");
    {
      QFile f(source);
      check(f.open(QIODevice::WriteOnly), "write fixture");
      check(f.write(amtest::source.data(), qint64(amtest::source.size())) ==
                qint64(amtest::source.size()),
            "write complete fixture");
    }
    check(TFileType::getInfo(TFilePath(source)) == TFileType::AM_MODEL_LEVEL,
          "MDL is not a native model resource");
    check(!TFileType::isViewable(TFileType::getInfo(TFilePath(source))),
          "model incorrectly routed to an image reader");
    check(TFilePath(source).getLevelNameW() ==
              TFilePath(source).withoutParentDir().getWideString(),
          "numbered model filename collapsed into an image sequence");
    const QList<QUrl> modelDrop{QUrl::fromLocalFile(source)};
    check(isResource(source) && acceptResourceDrop(modelDrop) &&
              acceptResourceOrFolderDrop(modelDrop),
          "native model rejected by drag-and-drop resource checks");
    const QList<QUrl> mixedDrop{
        QUrl::fromLocalFile(source),
        QUrl::fromLocalFile(temp.path() + "/scene.tnz")};
    check(acceptResourceDrop(mixedDrop), "mixed resource drop rejected");
    check(!acceptResourceDrop({QUrl::fromLocalFile(temp.path() + "/bad.xyz")}),
          "unsupported file accepted as a model resource");
    ToonzScene scene;
    scene.setScenePath(TFilePath(temp.path() + "/scene.tnz"));
    TXshLevel *loaded = scene.loadLevel(TFilePath(source));
    check(loaded, "scene loader did not recognize the model");
    auto *level = loaded->getAMLevel();
    check(level && !level->getSimpleLevel(),
          "model masquerades as an image level");
    check(level->getType() == AM_XSHLEVEL && level->getFrameCount() == 1,
          "model level type/exposure");
    check(level->document() && level->document()->source == amtest::source,
          "source not retained");
    check(scene.decodeFilePath(level->getPath()) == TFilePath(source),
          "scene loader changed the physical model path");
    auto *palette = level->getPalette();
    check(palette->getStyleCount() == 3 &&
              palette->getStyle(2)->getName() == L"Red" &&
              palette->getStyle(2)->getMainColor() == TPixel32::Red,
          "A:M group did not initialize a named surface style");
    const auto originalMesh = level->mesh();
    palette->getStyle(2)->setMainColor(TPixel32::Blue);
    check(
        level->updatePaletteColors() &&
            level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}} &&
            level->mesh() == originalMesh &&
            originalMesh->triangles[0].color == otam::Color{{1, 0, 0}},
        "palette edit did not produce an independent colored snapshot");
    const int castCount   = scene.getLevelSet()->getLevelCount();
    const QString invalid = temp.path() + "/invalid.mdl";
    {
      QFile f(invalid);
      check(f.open(QIODevice::WriteOnly), "write invalid fixture");
      f.write("not an Animation:Master model");
    }
    for (const auto &path : {invalid, temp.path() + "/missing.mdl"}) {
      bool failed = false;
      try {
        scene.loadLevel(TFilePath(path));
      } catch (const TException &) {
        failed = true;
      }
      check(failed, "invalid or missing model load did not report an error");
      check(scene.getLevelSet()->getLevelCount() == castCount,
            "failed model load left a phantom Scene Cast resource");
    }
    {
      auto mixed = QByteArray::fromStdString(amtest::source);
      mixed.replace("262145 1 3 2 . .", "262145 1 3 2 . 0 0 1.02");
      QFile original(temp.filePath("mixed.MDL"));
      check(original.open(QIODevice::WriteOnly) &&
                original.write(mixed) == mixed.size(),
            "write mixed tangent fixture");
      original.close();

      bool offered = false;
      QFile repaired(temp.filePath("mixed_repaired.mdl"));
      try {
        scene.loadLevel(TFilePath(original.fileName()));
      } catch (const AMModelRepairNeeded &e) {
        offered = true;
        check(e.repair.count == 1 && e.repair.firstPoint == 3 &&
                  scene.getLevelSet()->getLevelCount() == castCount,
              "repairable model was added to the cast or misdiagnosed");
        check(original.open(QIODevice::ReadOnly) && original.readAll() == mixed,
              "checking the model changed the original source");
        const auto size = qint64(e.repair.source.size());
        check(repaired.open(QIODevice::WriteOnly) &&
                  repaired.write(e.repair.source.data(), size) == size,
              "write repaired fixture");
        repaired.close();
      }
      check(offered, "scene loader did not expose the repair proposal");
      ToonzScene repairScene;
      repairScene.setScenePath(scene.getScenePath());
      auto *copy = repairScene.loadLevel(TFilePath(repaired.fileName()));
      check(copy && copy->getAMLevel() && copy->getAMLevel()->mesh() &&
                repairScene.decodeFilePath(copy->getPath()) ==
                    TFilePath(repaired.fileName()),
            "repaired copy did not load as a separate model source");
    }
    auto sourceMesh = level->mesh();
    auto *xsheet    = scene.getXsheet();
    check(xsheet->setCell(0, 0, TXshCell(level, TFrameId(1))), "expose model");
    check(xsheet->setCell(0, 1, TXshCell(level, TFrameId(1))),
          "expose second model instance");
    auto *first  = xsheet->getStageObject(TStageObjectId::ColumnId(0));
    auto *second = xsheet->getStageObject(TStageObjectId::ColumnId(1));
    check(first->isAMTransformEnabled() && second->isAMTransformEnabled(),
          "model capability not enabled");
    first->getParam(TStageObject::T_RotationX)->setValue(0, 90);
    first->getParam(TStageObject::T_RotationX)->setValue(10, 180);
    first->getParam(TStageObject::T_ScaleZ)->setValue(0, 2);
    first->setKeyframeWithoutUndo(0);
    check(first->isFullKeyframe(0), "AM global key omitted a channel");
    check(first->getParam(TStageObject::T_CenterZ)->isKeyframe(0),
          "pivot missing from global key");
    nearlyEqual(second->getParam(TStageObject::T_RotationX)->getValue(0), 0);
    const auto a = prepareAMLevelGeometry(xsheet, 0, 0, false);
    const auto b = prepareAMLevelGeometry(xsheet, 1, 0, false);
    check(a && b && a->triangles.size() == b->triangles.size(),
          "native viewer geometry missing");
    const double units  = Stage::inch / 2.54;
    const auto original = sourceMesh->triangles[0].vertices[0];
    const auto rotated  = a->triangles[0].vertices[0];
    nearlyEqual(rotated[0], original[0] * units);
    nearlyEqual(rotated[1], 0);
    nearlyEqual(rotated[2], original[1] * units);
    check(level->mesh() == sourceMesh,
          "instance animation modified shared geometry");
    const auto savedKey = first->getKeyframe(0);
    first->removeKeyframeWithoutUndo(0);
    check(!first->getParam(TStageObject::T_RotationX)->isKeyframe(0),
          "key deletion omitted Rx");
    first->setKeyframeWithoutUndo(0, savedKey);
    nearlyEqual(first->getParam(TStageObject::T_RotationX)->getValue(0), 90);
    // Existing 2D levels retain their planar behavior and global key contents.
    TXshSimpleLevelP drawing = new TXshSimpleLevel;
    drawing->setType(PLI_XSHLEVEL);
    check(xsheet->setCell(0, 2, TXshCell(drawing.getPointer(), TFrameId(1))),
          "expose drawing");
    check(!xsheet->setCell(1, 2, TXshCell(level, TFrameId(1))),
          "mixed 2D/model column accepted");
    auto *legacy = xsheet->getStageObject(TStageObjectId::ColumnId(2));
    check(!legacy->isAMTransformEnabled(),
          "ordinary drawing gained spatial transforms");
    const TPointD old = legacy->getPlacement(0) * TPointD(1, 2);
    legacy->getParam(TStageObject::T_RotationX)->setValue(0, 67);
    const TPointD unchanged = legacy->getPlacement(0) * TPointD(1, 2);
    nearlyEqual(old.x, unchanged.x);
    nearlyEqual(old.y, unchanged.y);
    legacy->getParam(TStageObject::T_RotationX)->deleteKeyframe(0);
    legacy->setKeyframeWithoutUndo(0);
    check(!legacy->getParam(TStageObject::T_RotationX)->isKeyframe(0),
          "ordinary global key added AM channels");
    const auto glbPath = temp.filePath("model.001.GLB");
    {
      QFile file(glbPath);
      const auto bytes = triangleGlb();
      check(file.open(QIODevice::WriteOnly), "write GLB fixture");
      check(file.write(reinterpret_cast<const char *>(bytes.data()),
                       qint64(bytes.size())) == qint64(bytes.size()),
            "write complete GLB fixture");
    }
    check(
        TFileType::getInfo(TFilePath(glbPath)) == TFileType::GLB_MODEL_LEVEL &&
            isResource(glbPath),
        "GLB is not recognized as a native resource");
    auto *loadedGlb = scene.loadLevel(TFilePath(glbPath));
    auto *glb       = loadedGlb ? loadedGlb->getGlbLevel() : nullptr;
    check(glb && glb->asset() && glb->getType() == GLB_XSHLEVEL &&
              !glb->getAMLevel() && !glb->getSimpleLevel() &&
              glb->getFrameCount() == 1,
          "GLB did not load as a distinct native level");
    check(
        xsheet->setCell(0, 3, TXshCell(glb, TFrameId(1))) &&
            !xsheet->setCell(1, 3, TXshCell(level, TFrameId(1))) &&
            !xsheet->setCell(1, 3, TXshCell(drawing.getPointer(), TFrameId(1))),
        "GLB column exposure or type isolation failed");
    auto *glbObject = xsheet->getStageObject(TStageObjectId::ColumnId(3));
    check(glbObject->is3DTransformEnabled(), "GLB spatial channels missing");
    const auto glbBase = prepareNativeModelGeometry(xsheet, 3, 0, false);
    check(glbBase && !glbBase->triangles.empty() &&
              !prepareAMLevelGeometry(xsheet, 3, 0, false),
          "GLB render geometry failed or was classified as A:M");
    glbObject->getParam(TStageObject::T_RotationY)->setValue(0, 35);
    glbObject->setKeyframeWithoutUndo(0);
    const auto glbMoved = prepareNativeModelGeometry(xsheet, 3, 0, false);
    check(glbMoved &&
              glbMoved->triangles[0].vertices != glbBase->triangles[0].vertices,
          "GLB stage rotation did not reach render geometry");
    const auto editable = level->editableModel();
    check(bool(editable), "model has no editable snapshot");
    const auto &head     = editable->points[1];
    const auto &attached = editable->points[2];
    const auto revision  = level->revision();
    check(!level->hasPaintSurface() && !level->paintSurface() &&
              !level->createPaintSurface(1024, "wrong source"),
          "unpainted level created a surface implicitly or on a stale source");
    check(level->createPaintSurface(1024, revision) &&
              !level->createPaintSurface(2048, revision) &&
              !level->removePaintSurface("wrong source"),
          "paint surface was replaced or removed unexpectedly");
    const auto paint = level->paintSurface();
    check(paint && paint->digest.isEmpty() && !level->paintedSurface() &&
              paint->layout.islands.size() == 1 &&
              paint->layout.islands.front().points ==
                  editable->patches.front().points &&
              paint->pixels.size() == QSize(1024, 1024) &&
              paint->pixels.pixel(0, 0) == 0 &&
              paint->pixels.pixel(512, 512) == 0 &&
              paint->pixels.pixel(1023, 1023) == 0,
          "paint surface has incorrect topology or non-transparent pixels");
    check(level->removePaintSurface(revision) && !level->hasPaintSurface() &&
              !level->paintSurface() &&
              level->createPaintSurface(1024, revision),
          "blank surface undo/redo failed");
    const TXshAMLevel::PointGroups selectionGroups{
        {L"Face \u03b1", {head.id, editable->points[0].id}}};
    const auto groupMesh = level->mesh();
    check(level->setPointGroups(selectionGroups, revision) &&
              level->pointGroups() == selectionGroups &&
              level->mesh() == groupMesh,
          "point groups changed geometry or lost membership");
    check(
        !level->setPointGroups(selectionGroups, "wrong source") &&
            !level->setPointGroups({{L"Bad", {attached.id}}}, revision) &&
            !level->setPointGroups({{L"Bad", {head.id, head.id}}}, revision) &&
            !level->setPointGroups({{L"Bad", {-1}}}, revision) &&
            level->pointGroups() == selectionGroups,
        "invalid point group update was not atomic");
    check(level->setPointGroups({}, revision) && level->pointGroups().empty() &&
              level->setPointGroups(selectionGroups, revision),
          "point group snapshot restoration failed");
    const TXshAMLevel::PointValue before{head.position, head.bias};
    auto moved        = before;
    moved.position[2] = 0.1234567891234567;
    const TXshAMLevel::PointValue shaped{attached.position,
                                         {{0, 0, 1, 15, 25, 2}}};
    const auto &otherHead = editable->points[0];
    const TXshAMLevel::PointValue otherBefore{otherHead.position,
                                              otherHead.bias};
    auto otherMoved        = otherBefore;
    otherMoved.position[2] = moved.position[2];
    auto invalidAttached   = shaped;
    invalidAttached.position[0] += 1;
    const TXshAMLevel::PointValues moves{{head.id, moved},
                                         {otherHead.id, otherMoved}};
    check(
        !level->setControlPoints(moves, "different source") &&
            !level->setControlPoints({{head.id, moved}, {head.id, before}},
                                     revision) &&
            !level->setControlPoints({{head.id, moved}, {-1, otherMoved}},
                                     revision) &&
            !level->setControlPoints(
                {{head.id, moved}, {attached.id, invalidAttached}}, revision) &&
            level->editableModel() == editable && level->mesh() == sourceMesh,
        "a rejected point batch changed the published model or mesh");
    check(level->setControlPoints(moves, revision),
          "batch movement of two position owners failed");
    const auto batchModel = level->editableModel();
    const auto batchMesh  = level->mesh();
    check(batchModel->points[0].position == otherMoved.position &&
              batchModel->points[1].position == moved.position &&
              batchMesh != sourceMesh &&
              level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}},
          "point batch did not publish both moves with the model palette");
    check(!level->setControlPoints(moves, revision) &&
              level->editableModel() == batchModel &&
              level->mesh() == batchMesh,
          "point batch rebuilt the model or mesh on a no-op");
    check(level->setControlPoints(
              {{head.id, before}, {otherHead.id, otherBefore}}, revision) &&
              level->editableModel()->points[0].position ==
                  otherBefore.position &&
              level->editableModel()->points[1].position == before.position,
          "restoring both points in a batch failed");
    check(!level->setControlPoint(head.id, moved, "different source"),
          "point edit accepted the wrong source revision");
    check(level->setControlPoint(head.id, moved, revision) &&
              level->setControlPoint(attached.id, shaped, revision),
          "point move or occurrence bias was rejected");
    check(
        level->mesh() != sourceMesh &&
            level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}} &&
            level->document()->models.front().points[1].position ==
                before.position,
        "point edit lost the palette or mutated the immutable source");
    check(level->setControlPoint(head.id, before, revision) &&
              level->editableModel()->points[1].position == before.position &&
              level->setControlPoint(head.id, moved, revision),
          "restoring and replaying a point move did not rebuild the mesh");

    // An action belongs to an instance column, while its offsets compose
    // with the shared, edited model. Fractional renders use scene time.
    scene.getProperties()->getOutputProperties()->setFrameRate(20);
    constexpr int actionColumn = 4;
    for (int row = 0; row <= 25; ++row)
      check(xsheet->setCell(row, actionColumn, TXshCell(level, TFrameId(1))),
            "hold action model exposure");
    auto *animatedColumn = xsheet->getColumn(actionColumn)->getLevelColumn();
    auto action          = std::make_shared<otam::Action>();
    action->defaultModel = "Regression";
    otam::setPositionKey(*action, *level->editableModel(), head.id, 0,
                         {{0, 0, 0}});
    otam::setPositionKey(*action, *level->editableModel(), head.id, 1,
                         {{2, 0, 0}});
    const TFilePath actPath(temp.filePath("missing-action.act"));
    const AMActionBinding binding{TXshLevelP(level), actPath, 1, action};
    animatedColumn->setAMAction(binding);
    const double sample   = 13.5;
    const auto actionPose = amModelAt(xsheet, actionColumn, sample);
    check(actionPose && actionPose != level->editableModel(),
          "action pose did not evaluate");
    nearlyEqual(actionPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 2 / 20);
    nearlyEqual(actionPose->points[1].position[2], moved.position[2]);
    check(amModelAt(xsheet, actionColumn, 0) == level->editableModel() &&
              amModelAt(xsheet, 1, 0) == level->editableModel() &&
              !amModelAt(xsheet, actionColumn, 26),
          "action leaked before its start, to another instance, or to an empty "
          "cell");
    const auto actionMesh =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    check(
        actionMesh && actionMesh->triangles[0].color == otam::Color{{0, 0, 1}},
        "action mesh lost the model palette");
    const TRasterFxP startFx(
        makeNativeModelRenderFx(xsheet, actionColumn, 1, false));
    const TRasterFxP sampleFx(
        makeNativeModelRenderFx(xsheet, actionColumn, sample, false));
    check(startFx->getAlias(1, TRenderSettings()) !=
              sampleFx->getAlias(sample, TRenderSettings()),
          "different action poses share a render cache identity");
    constexpr int clipColumn = 5;
    for (int row = 0; row <= 25; ++row)
      check(xsheet->setCell(row, clipColumn, TXshCell(level, TFrameId(1))),
            "hold playback model exposure");
    auto *clipTrack = xsheet->getColumn(clipColumn)->getLevelColumn();
    auto clip       = binding;
    clip.playback   = {33750, 101250, 20, 2, false};
    clipTrack->setAMAction(clip);
    const auto clipPose = amModelAt(xsheet, clipColumn, sample);
    check(clipPose && clipPose != actionPose, "clip reused the wrong pose");
    nearlyEqual(clipPose->points[1].position[0], moved.position[0] + .75);
    check(amModelAt(xsheet, clipColumn, 0) == level->editableModel() &&
              amModelAt(xsheet, clipColumn, 22) == level->editableModel(),
          "clip leaked outside the scene range");
    const auto clipEnd = amModelAt(xsheet, clipColumn, 21);
    check(bool(clipEnd), "clip end frame missing");
    nearlyEqual(clipEnd->points[1].position[0], moved.position[0] + 1.5);
    const TXshColumnP clipClone(clipTrack->clone());
    check(
        clipClone->getLevelColumn()->getAMAction().playback == clip.playback &&
            animatedColumn->getAMAction().playback == otam::ActionPlayback{},
        "clip timing lost on clone or leaked across instances");
    const TRasterFxP clipFx(
        makeNativeModelRenderFx(xsheet, clipColumn, sample, false));
    check(clipFx->getAlias(sample, TRenderSettings()) !=
              sampleFx->getAlias(sample, TRenderSettings()),
          "clip timing missing from render tree");

    auto editedAction = std::make_shared<otam::Action>(*action);
    otam::setPositionKey(*editedAction, *level->editableModel(), head.id, 1,
                         {{4, 0, 0}});
    auto editedBinding   = binding;
    editedBinding.action = editedAction;
    animatedColumn->setAMAction(editedBinding);
    const auto editedPose = amModelAt(xsheet, actionColumn, sample);
    check(editedPose && editedPose != actionPose,
          "same-frame key edit did not refresh the evaluated pose");
    nearlyEqual(editedPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 4 / 20);
    nearlyEqual(actionPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 2 / 20);
    animatedColumn->setAMAction(binding);
    const TXshColumnP duplicate(animatedColumn->clone());
    auto *duplicateLevelColumn = duplicate->getLevelColumn();
    check(duplicateLevelColumn->getAMAction().action == action,
          "column clone lost the action");
    duplicateLevelColumn->setAMAction({});
    check(animatedColumn->getAMAction().action == action,
          "detaching a cloned action changed the original column");
    const TXshAMLevelP differentLevel(new TXshAMLevel(L"Other model"));
    auto wrongBinding  = binding;
    wrongBinding.level = differentLevel.getPointer();
    animatedColumn->setAMAction(wrongBinding);
    check(amModelAt(xsheet, actionColumn, sample) == level->editableModel(),
          "action was applied to an unbound model level");
    auto incompatible = std::make_shared<otam::Action>(*action);
    incompatible->channels.at(head.id).reference = 99999;
    auto staleBinding                            = binding;
    staleBinding.action                          = incompatible;
    animatedColumn->setAMAction(staleBinding);
    check(amModelAt(xsheet, actionColumn, sample) == level->editableModel() &&
              prepareNativeModelGeometry(xsheet, actionColumn, sample, false)
                      ->warnings.back()
                      .find("A:M action skipped") != std::string::npos,
          "incompatible action did not safely restore the base pose");
    animatedColumn->setAMAction(binding);

    // The A:M column hosts an ordinary Plastic skeleton. Its Action offsets
    // are evaluated first and the resulting native splines and patches are
    // posed.
    auto *rigObject =
        xsheet->getStageObject(TStageObjectId::ColumnId(actionColumn));
    const auto beforeRig =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    const PlasticSkeletonP skeleton(new PlasticSkeleton);
    const int root = skeleton->addVertex(PlasticSkeletonVertex(TPointD()), -1);
    const int bone =
        skeleton->addVertex(PlasticSkeletonVertex(TPointD(100, 0)), root);
    const PlasticSkeletonDeformationP rig(new PlasticSkeletonDeformation);
    rig->attach(1, skeleton.getPointer());
    rig->skeletonIdsParam()->setDefaultValue(1);
    const auto angle = rig->vertexDeformation(1, bone)->m_params[SkVD::ANGLE];
    angle->setKeyframe(TDoubleKeyframe(0, 0));
    angle->setKeyframe(TDoubleKeyframe(sample, 60));
    rigObject->setPlasticSkeletonDeformation(rig);
    const auto rigged =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    const auto rigRest =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false, false);
    check(rigged && rigRest &&
              rigged->triangles.front().vertices !=
                  beforeRig->triangles.front().vertices &&
              rigged->triangles.front().color ==
                  beforeRig->triangles.front().color &&
              rigged->splines.front().curves.front().points !=
                  beforeRig->splines.front().curves.front().points &&
              rigRest->triangles.front().vertices ==
                  beforeRig->triangles.front().vertices &&
              amModelAt(xsheet, actionColumn, sample)->points[1].position ==
                  actionPose->points[1].position,
          "Plastic did not pose native geometry without altering the Action");
    TRasterFxP riggedFx(
        makeNativeModelRenderFx(xsheet, actionColumn, sample, false));
    check(riggedFx->getAlias(sample, TRenderSettings()) !=
              sampleFx->getAlias(sample, TRenderSettings()),
          "Plastic pose shared the unrigged render cache identity");

    // Project the posed geometry from this exposure into a simulated Viewer.
    // A pressure tap must stay on the model after switching to another pose.
    {
      AMPaintView view;
      view.mesh         = rigged;
      view.toScreen     = otam::multiply(otam::translation(320, 240, 0),
                                         otam::scaling(4, 4, 1));
      const auto screen = view.screenMesh();
      check(!screen.triangles.empty(), "missing paint pose");
      const auto &v = screen.triangles.front().vertices;
      const QPointF point((v[0][0] + v[1][0] + v[2][0]) / 3,
                          (v[0][1] + v[1][1] + v[2][1]) / 3);
      const auto start = level->paintSurface();
      QImage buffer    = start->pixels;
      AMPaintStroke brush(screen, start->layout, false,
                          AMPaintStroke::Tool::Brush, Qt::blue, false);
      const auto dab = amPaintDab({2, 18}, {20, 100}, 2, true, true, .25);
      check(dab.diameter == 12 && std::abs(dab.opacity - .4) < 1e-8 &&
                amPaintDab({2, 18}, {20, 100}, 2, true, false, .1).diameter ==
                    36 &&
                amPaintDab({2, 18}, {20, 100}, 1, false, true, .1).opacity == 1,
            "Viewer pressure range or device scale");
      check(brush.add(buffer, point, dab.diameter, dab.opacity),
            "Viewer missed posed model");
      const auto dirty = brush.takeDirty();
      const AMPaintDelta delta(start->pixels, buffer, dirty);
      check(delta.toggle(buffer) == start->pixels &&
                delta.toggle(start->pixels) == buffer &&
                AMPaintDelta({}, buffer, dirty).toggle({}) == buffer,
            "Viewer paint undo and redo");
      check(level->setPaintPixels(buffer, revision) &&
                prepareAMLevelGeometry(xsheet, 0, 0, false)->paint ==
                    level->paintedSurface() &&
                level->setPaintPixels(delta.toggle(buffer), revision) &&
                !level->paintedSurface(),
            "Viewer paint did not follow the level across exposures");
    }
    // A stroke replaces the immutable snapshot. Keep the original and check
    // that an undo and a later mutation of the brush buffer cannot change it.
    const auto blank       = level->paintSurface();
    QImage applied         = blank->pixels;
    const auto translucent = qRgba(70, 0, 100, 127);
    applied.setPixel(512, 513, translucent);
    applied.setPixel(1023, 0, qRgb(210, 67, 19));
    check(!level->setPaintPixels(applied, "wrong source") &&
              !level->setPaintPixels(applied.copy(0, 0, 16, 16), revision) &&
              !level->setPaintPixels(
                  applied.convertToFormat(QImage::Format_ARGB32), revision) &&
              level->paintSurface() == blank && !level->paintedSurface(),
          "an invalid paint edit changed the layer");
    check(level->setPaintPixels(applied, revision) &&
              !level->setPaintPixels(applied, revision),
          "paint update failed or an unchanged layer counted as an edit");
    const auto marked = level->paintedSurface();
    applied.fill(Qt::transparent);
    check(marked && marked == level->paintSurface() &&
              marked->digest.size() == 32 &&
              marked->pixels.pixel(512, 513) == translucent &&
              blank->pixels.pixel(512, 513) == 0,
          "painting mutated a shared snapshot");

    // The scene header supplies the version used by the Plastic rig reader.
    const TFilePath serialized = scene.getScenePath();
    scene.save(serialized, nullptr, false);
    check(level->setPaintPixels(blank->pixels, revision) &&
              !level->paintedSurface() &&
              level->paintSurface()->digest.isEmpty() &&
              marked->pixels.pixel(512, 513) == translucent,
          "erasing the layer lost a saved stroke or retained a render texture");
    ToonzScene restoredScene;
    restoredScene.loadTnzFile(serialized);
    auto *restored      = restoredScene.getXsheet();
    auto *restoredLevel = restored->getCell(0, 0).m_level->getAMLevel();
    check(restoredLevel, "native level persistence registration failed");
    check(restored->getCell(0, 1).m_level.getPointer() == restoredLevel,
          "shared level identity lost");
    restoredLevel->load();
    const auto restoredPaint = restoredLevel->paintedSurface();
    check(restoredPaint && restoredPaint == restoredLevel->paintSurface() &&
              restoredPaint->layout.resolution == 1024 &&
              restoredPaint->layout.islands.front().uv ==
                  paint->layout.islands.front().uv &&
              restoredPaint->digest == marked->digest &&
              restoredPaint->pixels == marked->pixels,
          "paint surface lost its mapping or pixels on scene reopen");
    check(restoredLevel->pointGroups() == selectionGroups,
          "scene lost named point selection groups");
    check(restoredLevel->getPalette()->getStyle(2)->getName() == L"Red" &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{0, 0, 1}},
          "A:M palette override was lost on reopen");
    const auto reopened = restoredLevel->editableModel();
    check(reopened && reopened->points[1].position == moved.position &&
              reopened->points[2].bias == shaped.bias,
          "control point edits lost precision or were omitted on reopen");
    const auto reopenedAction =
        restored->getColumn(actionColumn)->getLevelColumn()->getAMAction();
    const auto reopenedPose = amModelAt(restored, actionColumn, sample);
    const auto restoredClip =
        restored->getColumn(clipColumn)->getLevelColumn()->getAMAction();
    const auto restoredClipPose = amModelAt(restored, clipColumn, sample);
    check(restoredClip.playback == clip.playback && restoredClipPose &&
              restoredClipPose->points[1].position ==
                  clipPose->points[1].position &&
              reopenedAction.playback == otam::ActionPlayback{},
          "clip settings or legacy timing lost on scene reload");
    check(
        reopenedAction.level.getPointer() == restoredLevel &&
            reopenedAction.path == actPath && reopenedAction.startRow == 1 &&
            reopenedPose &&
            reopenedPose->points[1].position == actionPose->points[1].position,
        "action attachment or working copy was lost on scene reopen");
    const auto reopenedRig =
        prepareNativeModelGeometry(restored, actionColumn, sample, false);
    check(reopenedRig && reopenedRig->triangles.front().vertices ==
                             rigged->triangles.front().vertices,
          "native Plastic pose was lost on reopen");
    check(!restored->getStageObject(TStageObjectId::ColumnId(actionColumn))
               ->getPlasticSkeletonDeformation()
               ->isSpatial(),
          "a saved planar rig was unexpectedly upgraded on load");

    // Upgrade the same rig and verify that its existing planar pose survives
    // before adding depth or twist.
    rig->enableSpatial();
    const auto upgraded =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    for (int corner = 0; corner < 3; ++corner)
      for (int axis = 0; axis < 3; ++axis)
        nearlyEqual(upgraded->triangles.front().vertices[corner][axis],
                    rigged->triangles.front().vertices[corner][axis]);

    PlasticSkeletonVertex tip(TPointD(200, 0));
    tip.m_depth            = 50;
    const int child        = skeleton->addVertex(tip, bone);
    const auto rootDeform  = rig->vertexDeformation(1, root);
    const auto jointDeform = rig->vertexDeformation(1, bone);
    const auto set = [&](SkVD *vertex, SkVD::Params channel, double value) {
      vertex->m_params[channel]->setKeyframe(TDoubleKeyframe(0, 0));
      vertex->m_params[channel]->setKeyframe(TDoubleKeyframe(sample, value));
    };
    set(rootDeform, SkVD::ROOT_X, 10);
    set(rootDeform, SkVD::ROOT_Z, 30);
    set(jointDeform, SkVD::ANGLE, 0);
    // Preserve the earlier length when the stretch edit adds a later key.
    set(jointDeform, SkVD::DISTANCE, 0);
    set(jointDeform, SkVD::ELEVATION, 90);
    set(jointDeform, SkVD::TWIST, 90);

    PlasticSkeleton pose;
    rig->storeSpatialSkeleton(1, sample, pose);
    const auto childPosition = pose.vertex(child).position3D();
    nearlyEqual(childPosition.x, 10);
    nearlyEqual(childPosition.y, -50);
    nearlyEqual(childPosition.z, 230);
    rig->storeSpatialSkeleton(1, sample / 2, pose);
    nearlyEqual(pose.vertex(root).m_depth, 15);
    rig->updateSpatialPosition(1, sample + 1, bone, {10, 150, 30}, true);
    rig->storeSpatialSkeleton(1, sample + 1, pose);
    nearlyEqual(pose.vertex(bone).P().y, 100);
    nearlyEqual(pose.vertex(bone).m_depth, 30);
    rig->updateSpatialPosition(1, sample + 2, bone, {30, 40, 80}, false);
    rig->storeSpatialSkeleton(1, sample + 2, pose);
    nearlyEqual(pose.vertex(bone).P().x, 30);
    nearlyEqual(pose.vertex(bone).P().y, 40);
    nearlyEqual(pose.vertex(bone).m_depth, 80);

    const auto spatial =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    check(spatial->splines.front().curves.front().points !=
              beforeRig->splines.front().curves.front().points,
          "spatial Plastic failed to pose the native spline render path");
    scene.save(serialized, nullptr, false);
    ToonzScene spatialScene;
    spatialScene.loadTnzFile(serialized);
    auto *spatialSheet = spatialScene.getXsheet();
    auto *spatialLevel =
        spatialSheet->getCell(0, actionColumn).m_level->getAMLevel();
    spatialLevel->load();
    check(!spatialLevel->paintedSurface() && spatialLevel->paintSurface() &&
              spatialLevel->paintSurface()->pixels == blank->pixels,
          "the erased paint layer did not reopen as a blank surface");
    const auto reloaded =
        spatialSheet->getStageObject(TStageObjectId::ColumnId(actionColumn))
            ->getPlasticSkeletonDeformation();
    check(reloaded->isSpatial() &&
              reloaded->skeleton(1)->vertex(child).m_depth == 50,
          "spatial rig or rest depth was lost on scene reopen");
    reloaded->storeSpatialSkeleton(1, sample, pose);
    const auto reopenedChild = pose.vertex(child).position3D();
    nearlyEqual(reopenedChild.x, childPosition.x, "reopened child X changed");
    nearlyEqual(reopenedChild.y, childPosition.y, "reopened child Y changed");
    nearlyEqual(reopenedChild.z, childPosition.z, "reopened child Z changed");
    reloaded->storeSpatialSkeleton(1, sample + 2, pose);
    // The scene stream rounds non-integral keys to six significant digits.
    check(tdistance2(pose.vertex(bone).position3D(), T3DPointD(30, 40, 80)) <
              1e-7,
          "the later stretch pose changed on scene reopen");
    const auto reopenedSpatial =
        prepareNativeModelGeometry(spatialSheet, actionColumn, sample, false);
    check(bool(reopenedSpatial), "reopened spatial rig has no render geometry");
    for (int corner = 0; corner < 3; ++corner)
      for (int axis = 0; axis < 3; ++axis)
        nearlyEqual(reopenedSpatial->triangles.front().vertices[corner][axis],
                    spatial->triangles.front().vertices[corner][axis],
                    "reopened spatial rig changed rendered geometry");

    rigObject->setPlasticSkeletonDeformation(PlasticSkeletonDeformationP());
    check(
        prepareAMLevelGeometry(restored, 0, 0, false)->triangles[0].vertices ==
            prepareAMLevelGeometry(xsheet, 0, 0, false)->triangles[0].vertices,
        "reopened point edits produced different placed geometry");
    auto unsaved = restoredPaint->pixels;
    unsaved.setPixel(23, 42, qRgb(12, 34, 56));
    check(restoredLevel->setPaintPixels(unsaved, revision),
          "unsaved Viewer stroke");
    auto renamed = amtest::source;
    renamed.replace(renamed.find("Name=Red"), 8, "Name=Coat");
    {
      QFile file(source);
      check(file.open(QIODevice::WriteOnly), "write renamed group fixture");
      check(file.write(renamed.data(), qint64(renamed.size())) ==
                qint64(renamed.size()),
            "write complete renamed fixture");
    }
    restoredLevel->load();
    check(
        restoredLevel->hasPaintSurface() && !restoredLevel->paintSurface() &&
            !restoredLevel->paintedSurface() &&
            !restoredLevel->setPaintPixels(blank->pixels,
                                           restoredLevel->revision()) &&
            !restoredLevel->createPaintSurface(2048, restoredLevel->revision()),
        "a source change dropped or rebound the saved paint surface");
    check(restoredLevel->pointGroups().empty(),
          "stale point groups rebound to a changed source");
    check(!restoredLevel->editableModel() && restoredLevel->mesh(),
          "edits were applied to an externally modified source");
    check(restoredLevel->getPalette()->getStyle(2)->getName() == L"Coat" &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{0, 0, 1}},
          "refresh did not update group name or preserve color edit");
    restoredLevel->getPalette()->getStyle(2)->setMainColor(
        restoredLevel->sourceStyleColors().at(2));
    check(restoredLevel->updatePaletteColors() &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{1, 0, 0}},
          "source color was not restored");
    {
      QFile file(source);
      check(file.open(QIODevice::WriteOnly), "restore original fixture");
      check(file.write(amtest::source.data(), qint64(amtest::source.size())) ==
                qint64(amtest::source.size()),
            "restore complete original fixture");
    }
    auto *restoredObject =
        restored->getStageObject(TStageObjectId::ColumnId(0));
    check(restoredObject->isAMTransformEnabled(),
          "spatial capability lost on reopen");
    nearlyEqual(
        restoredObject->getParam(TStageObject::T_RotationX)->getValue(0), 90);
    nearlyEqual(
        restoredObject->getParam(TStageObject::T_RotationX)->getValue(10), 180);
    check(!restored->getStageObject(TStageObjectId::ColumnId(2))
               ->isAMTransformEnabled(),
          "2D level changed on reopen");
    auto *restoredGlb = restored->getCell(0, 3).m_level->getGlbLevel();
    check(restoredGlb && !restoredGlb->getAMLevel(), "GLB type lost on reopen");
    restoredGlb->load();
    check(bool(restoredGlb->asset()), "GLB source did not reload");
    nearlyEqual(restored->getStageObject(TStageObjectId::ColumnId(3))
                    ->getParam(TStageObject::T_RotationY)
                    ->getValue(0),
                35);
    // The same evaluated mesh drives the final raster adapter (opaque static
    // subset).
    auto projected = prepareAMLevelGeometry(xsheet, 1, 0, true);
    TRasterFxP fx(makeAMLevelRenderFx(projected));
    TRaster32P raster(128, 128);
    TTile tile(raster, TPointD(-64, -64));
    TRenderSettings settings;
    {
      NativeRenderSession renderSession;
      fx->compute(tile, 0, settings);
    }
    check(raster->pixels(64)[64] == TPixel32::Blue,
          "model final-render adapter did not use the palette color");
    TRasterFxP glbFx(makeNativeModelRenderFx(xsheet, 3, 0, false));
    raster->clear();
    {
      NativeRenderSession renderSession;
      glbFx->compute(tile, 0, settings);
    }
    check(raster->pixels(64)[64].m > 0, "GLB render snapshot did not draw");
    // Hold drawing 1 while palette style 2 changes on Xsheet rows.
    const TPixel32 orange(255, 154, 31, 255);
    for (const auto &[row, color] : {std::pair<int, TPixel32>{0, TPixel32::Red},
                                     {14, orange},
                                     {35, TPixel32::Red}}) {
      palette->getStyle(2)->setMainColor(color);
      palette->setKeyframe(2, row);
    }
    checkCurveTransfer();
    checkPaletteKeyEdits(palette);
    palette->setFrame(14);
    check(level->updatePaletteColors(),
          "palette keys did not refresh the model");
    for (int row = 1; row <= 35; ++row)
      check(xsheet->setCell(row, 1, TXshCell(level, TFrameId(1))),
            "hold native model exposure");

    const auto orangeGeometry =
        prepareNativeModelGeometry(xsheet, 1, 14, false);
    const auto orangeActionGeometry =
        prepareNativeModelGeometry(xsheet, actionColumn, 14, false);
    const auto redGeometry   = prepareNativeModelGeometry(xsheet, 1, 0, false);
    const auto tweenGeometry = prepareNativeModelGeometry(xsheet, 1, 7, false);
    const auto endGeometry   = prepareNativeModelGeometry(xsheet, 1, 35, false);
    palette->setFrame(7);
    const auto tween = palette->getStyle(2)->getMainColor();
    check(orangeGeometry->triangles[0].color ==
                  otam::Color{{1, orange.g / 255.f, orange.b / 255.f}} &&
              orangeActionGeometry->triangles[0].color ==
                  orangeGeometry->triangles[0].color &&
              redGeometry->triangles[0].color == otam::Color{{1, 0, 0}} &&
              tweenGeometry->triangles[0].color ==
                  otam::Color{{1, tween.g / 255.f, tween.b / 255.f}} &&
              endGeometry->triangles[0].color == otam::Color{{1, 0, 0}},
          "held model did not use the keyed and interpolated palette colors");

    TRasterFxP orangeFx(makeNativeModelRenderFx(xsheet, 1, 14, false));
    TRasterFxP redFx(makeNativeModelRenderFx(xsheet, 1, 0, false));
    check(orangeFx->getAlias(14, settings) != redFx->getAlias(0, settings),
          "keyed palette colors share a render cache identity");
    check(palette->getFrame() == 7 &&
              palette->getStyle(2)->getMainColor() == tween,
          "out-of-order render requests changed the editable palette");
    raster->clear();
    settings.m_flatRender = true;
    {
      NativeRenderSession renderSession(14);
      orangeFx->compute(tile, 14, settings);
    }
    check(raster->pixels(64)[64] == orange,
          "final render lost the keyed A:M palette color");

    const TFilePath animatedPath(temp.path() + "/animated-palette.tnz");
    {
      TOStream out(animatedPath);
      out << level;
    }
    TPersist *animated = nullptr;
    {
      TIStream in(animatedPath);
      in >> animated;
    }
    std::unique_ptr<TPersist> animatedOwner(animated);
    auto *animatedLevel = dynamic_cast<TXshAMLevel *>(animated);
    check(animatedLevel, "animated A:M level did not reopen");
    animatedLevel->setScene(&scene);
    animatedLevel->load();
    check(animatedLevel->getPalette()->getKeyframeCount(2) == 3 &&
              animatedLevel->renderMesh(14)->triangles[0].color ==
                  orangeGeometry->triangles[0].color,
          "A:M palette keys were lost on reopen");

    level->save();
    check(readFile(source).toStdString() == amtest::source,
          "source rewritten by save");
    restoredLevel->load();
    check(restoredLevel->editableModel() &&
              restoredLevel->editableModel()->points[1].position ==
                  moved.position,
          "restoring the source did not recover suspended edits");
    check(restoredLevel->pointGroups() == selectionGroups,
          "restoring source did not recover point groups");
    check(restoredLevel->paintedSurface() &&
              restoredLevel->paintedSurface()->pixels == unsaved,
          "restoring source did not recover the paint surface");
    const auto meshBeforeSaveAs = level->mesh();
    // Preserve physical references and loaded snapshots during Save As.
    level->setPath(
        TFilePath("$scenefolder") + TFilePath(source).withoutParentDir(), true);
    const auto originalPath = scene.decodeFilePath(level->getPath());
    {
      SceneResources resources(&scene, nullptr);
      QDir().mkpath(temp.path() + "/other");
      scene.setScenePath(TFilePath(temp.path() + "/other/new.tnz"));
      resources.updatePaths();
      resources.commit();
    }
    check(scene.decodeFilePath(level->getPath()) == originalPath,
          "Save As changed physical source");
    check(level->mesh() == meshBeforeSaveAs,
          "path recoding discarded cached mesh");
    // Failed reload must not silently retain the last valid displayed model.
    level->setPath(TFilePath(temp.path() + "/absent.mdl"));
    try {
      level->load();
    } catch (...) {
    }
    check(!level->mesh() && !level->error().empty(),
          "missing model appears successfully loaded");
    checkVectorAction(temp);
    std::cout << "A:M native level, exposure, per-instance transforms, keys, "
                 "persistence, 2D isolation, raster and Save As passed\n";
    return 0;
  } catch (const TException &e) {
    std::wcerr << e.getMessage() << '\n';
    return 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
