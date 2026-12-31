// Synthetic, scene-thread source reads. No viewport or model fixture needed.
#include "../../toonz/decalpreview.h"
#include "toonz/decalsource.h"
#include "toonz/imagemanager.h"
#include "toonz/sceneproperties.h"
#include "toonz/stageplayer.h"
#include "toonz/svglevelloader.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txshamlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshexrlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsvglevel.h"
#include "toonz/vectoraction.h"
#include "tfiletype.h"
#include "tlevel_io.h"
#include "tnzimage.h"
#include "toutputproperties.h"
#include "trasterfx.h"
#include "trasterimage.h"
#include "trenderer.h"
#include "tstream.h"
#include "tstroke.h"
#include "tthread.h"
#include "ttoonzimage.h"

#include <QApplication>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <iostream>
#include <memory>
#include <stdexcept>

void checkDecalManager();
void checkVectorActions(const QTemporaryDir &temp);

namespace {
void check(bool result, const char *message) {
  if (!result) throw std::runtime_error(message);
}

// Round-trip column attachments without opening the model on disk.
std::unique_ptr<TXsheet> reopenSheet(TXsheet *sheet, const TFilePath &path) {
  {
    TOStream out(path);
    out << sheet;
  }
  TPersist *persist = nullptr;
  {
    TIStream in(path);
    in >> persist;
  }
  std::unique_ptr<TPersist> owner(persist);
  auto *restored = dynamic_cast<TXsheet *>(persist);
  check(restored, "Xsheet failed to reopen");
  owner.release();
  return std::unique_ptr<TXsheet>(restored);
}

QRgb centerPixel(const TXsheet &sheet, const DecalLayers &layers,
                 double frame) {
  const auto image = DecalPreview::compose(sheet, layers, frame, QSize(32, 32));
  check(image.size() == QSize(32, 32), "missing artwork preview");
  return image.pixel(16, 16);
}

void checkDecalSources(const QTemporaryDir &temp) {
  using State = DecalExposure::State;
  ToonzScene scene;
  auto &sheet            = *scene.getTopXsheet();
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Number");
  level->setScene(&scene);
  level->setType(OVL_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("number..png")), true);
  const TFrameId fid(7, 'b');
  level->initializeResolutionAndDpi(TDimension(2, 1), 72);
  TRaster32P pixels(2, 1);
  pixels->clear();
  pixels->pixels(0)[1] = TPixel32(64, 0, 0, 64);
  level->setFrame(fid, TRasterImageP(pixels));
  const TXshCell number(level.getPointer(), fid);
  check(sheet.setCell(0, 0, number) &&
            sheet.setCell(2, 0, TXshCell(level.getPointer(), TFrameId(7))) &&
            sheet.setCell(0, 1, number),
        "set up decal exposures");
  auto *track = sheet.getColumn(0);
  track->setCamstandVisible(false);
  track->setPreviewVisible(false);
  track->setOpacity(0);
  const auto source = DecalSource::bind(sheet, 0);
  const auto first  = source.read(sheet, .5);
  const TRasterImageP raster(first.image);
  check(first.state == State::Ready && first.cell == number && raster &&
            TRaster32P(raster->getRaster())->pixels(0)[1].m == 64,
        "hidden decal source lost its lettered drawing or transparency");
  const auto art = DecalPreview::compose(sheet, {DecalLayer{source}}, 0,
                                         QSize(32, 32), nullptr, true);
  check(art.size() == QSize(32, 16) && !qAlpha(art.pixel(0, 0)) &&
            qAlpha(art.pixel(31, 15)) == 64,
        "stamp artwork cropped transparent pixels or included letterboxing");
  check(source.read(sheet, 1).state == State::Blank &&
            source.read(sheet, -1).state == State::Blank &&
            source.read(sheet, 2).state == State::MissingDrawing,
        "empty and missing decal drawings must be distinguishable");

  TXshSimpleLevelP ink = new TXshSimpleLevel(L"Logo");
  ink->setScene(&scene);
  ink->setType(TZP_XSHLEVEL);
  ink->setPath(TFilePath(temp.filePath("logo..tlv")), true);
  ink->setPalette(new TPalette);
  auto *palette = ink->getPalette();
  palette->getStyle(1)->setMainColor(TPixel32::Red);
  palette->setKeyframe(1, 5);
  palette->getStyle(1)->setMainColor(TPixel32::Blue);
  palette->setKeyframe(1, 6);
  palette->setFrame(5);
  TRasterCM32P cm(1, 1);
  cm->pixels(0)[0] = TPixelCM32(1, 0, 64);
  ink->setFrame(fid, TToonzImageP(cm, cm->getBounds()));
  const TXshCell logo(ink.getPointer(), fid);
  check(sheet.setCell(5, 0, logo) && sheet.setCell(6, 0, logo),
        "hold an indexed decal");
  const auto late  = source.read(sheet, 6);
  const auto early = source.read(sheet, 5);
  check(late.state == State::Ready && early.state == State::Ready &&
            late.cell == logo && early.cell == logo &&
            late.palette->getStyle(1)->getMainColor() == TPixel32::Blue &&
            early.palette->getStyle(1)->getMainColor() == TPixel32::Red &&
            palette->getFrame() == 5 &&
            palette->getStyle(1)->getMainColor() == TPixel32::Red &&
            cm->pixels(0)[0].getTone() == 64,
        "held decal ignored palette keys or modified the editor's drawing");

  const QRgb inkPreview = centerPixel(sheet, {DecalLayer{source}}, 6);
  check(qBlue(inkPreview) > 0 && qRed(inkPreview) == 0 &&
            palette->getFrame() == 5 &&
            palette->getStyle(1)->getMainColor() == TPixel32::Red,
        "Toonz Raster preview ignored the evaluated palette or changed it");

  // Exercise the load flags, not just an already cached float image.
  struct FloatBuilder final : ImageBuilder {
    int reads = 0;
    bool getInfo(TImageInfo &, int, void *) override { return false; }
    TImageP build(int flags, void *) override {
      ++reads;
      if (!(flags & ImageManager::isFloatEnabled) ||
          (flags & ImageManager::toBeModified))
        return {};
      TRasterFP hdr(1, 1);
      hdr->pixels(0)[0] = TPixelF(4.f, .5f, 0.f, .5f);
      return TRasterImageP(hdr);
    }
  };
  TXshSimpleLevelP exr = new TXshExrLevel(L"Highlight");
  exr->setScene(&scene);
  exr->setPath(TFilePath(temp.filePath("highlight..exr")), true);
  exr->setFrame(fid, TImageP());
  const auto id = exr->getImageId(fid);
  auto *builder = new FloatBuilder;
  ImageManager::instance()->bind(id, builder);
  check(sheet.setCell(0, 0, TXshCell(exr.getPointer(), fid)),
        "replace a drawing with read-only EXR");
  const auto info = source.resolve(sheet, 0);
  check(info.state == State::Ready &&
            info.cell.getSimpleLevel() == exr.getPointer() && !info.image &&
            !info.palette && builder->reads == 0,
        "resolving a source decoded the drawing");
  const auto hdr = source.read(sheet, 0);
  const TRasterImageP highlight(hdr.image);
  const TRasterFP floatPixels = highlight ? highlight->getRaster() : TRasterP();
  check(hdr.state == State::Ready &&
            hdr.cell.getSimpleLevel() == exr.getPointer() && floatPixels &&
            floatPixels->pixels(0)[0].r == 4.f &&
            !ImageManager::instance()->isModified(id),
        "decal failed to follow replacement or clipped a float highlight");

  const auto swatch = centerPixel(sheet, {DecalLayer{source}}, 0);
  check(qAbs(qAlpha(swatch) - 128) <= 1 && qRed(swatch) == qAlpha(swatch) &&
            floatPixels->pixels(0)[0].r == 4.f,
        "preview clipped the source or exposed invalid premultiplied colors");

  sheet.moveColumn(0, 1);
  sheet.getStageObject(TStageObjectId::ColumnId(1))->setName("Renamed");
  check(source.columnIndex(sheet) == 1 && source.read(sheet, 5).cell == logo,
        "decal followed the old column number");
  sheet.removeColumn(1);
  check(sheet.setCell(0, 1, number) &&
            source.read(sheet, 0).state == State::MissingSource &&
            DecalSource{}.columnIndex(sheet) == -1,
        "deleted decal rebound to a neighboring or replacement column");
  check(sheet.setCell(0, 2, TXshCell(new TXshAMLevel, TFrameId(1))) &&
            DecalSource::bind(sheet, 2).identity.empty(),
        "model was accepted as a decal source");
  TXshSimpleLevelP deep = new TXshDeepExrLevel(L"Deep");
  deep->setScene(&scene);
  check(sheet.setCell(0, 3, TXshCell(deep.getPointer(), fid)) &&
            sheet.setCell(1, 3, number),
        "set up mixed decal source");
  const auto mixed = DecalSource::bind(sheet, 3);
  check(mixed.read(sheet, 0).state == State::Unsupported &&
            mixed.read(sheet, 1).state == State::Ready,
        "mixed source flattened a deep preview or lost the next drawing");
}

void checkManager(const QTemporaryDir &temp) {
  using State = DecalExposure::State;
  ToonzScene scene;
  auto &sheet        = *scene.getTopXsheet();
  TXshAMLevelP model = new TXshAMLevel(L"Receiver");
  model->setScene(&scene);
  model->setPath(TFilePath(temp.filePath("receiver.mdl")));
  const TXshCell instance(model.getPointer(), 1);
  check(sheet.setCell(0, 0, instance) && sheet.setCell(0, 1, instance),
        "expose two instances of one model");
  auto *target = sheet.getColumn(0)->getLevelColumn();

  TXshSimpleLevelP red = new TXshSimpleLevel(L"Paint");
  red->setScene(&scene);
  red->setType(OVL_XSHLEVEL);
  red->setPath(TFilePath(temp.filePath("paint..png")), true);
  TRaster32P pixels(16, 16);
  pixels->fill(TPixel32::Red);
  red->setFrame(7, TRasterImageP(pixels));
  const TXshCell drawing(red.getPointer(), 7);
  TFileType::declare("svg", TFileType::VECTOR_IMAGE);
  const auto path = temp.filePath("badge.svg");
  QFile file(path);
  const QByteArray bytes =
      "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='8'>"
      "<rect width='8' height='8' fill='#0000ff'/></svg>";
  check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
        "write SVG badge");
  file.close();
  auto *blue = dynamic_cast<TXshSvgLevel *>(
      SvgLevel::loadRetainedLevel(&scene, TFilePath(path)));
  check(blue && blue->isReadOnly() && sheet.setCell(2, 2, drawing) &&
            sheet.setCell(0, 3, TXshCell(blue, 1)),
        "expose paint and SVG badge");
  check(!DecalSource::canBind(sheet, 0) && DecalSource::canBind(sheet, 2) &&
            DecalSource::canBind(sheet, 3),
        "incorrect artwork candidates");
  const std::unique_ptr<TStageObjectParams> params(
      sheet.getStageObject(TStageObjectId::ColumnId(2))->getParams());
  check(params->m_constraintIdentity.empty(),
        "listing candidates created a persistent source identity");

  DecalLayer paint{DecalSource::bind(sheet, 2)};
  paint.opacity = 50;
  paint.offset  = 2;
  DecalLayer badge{DecalSource::bind(sheet, 3)};
  badge.offset   = -4;
  badge.fixedRow = 0;
  check(paint.sourceFrame(.5) == 2.5 && paint.read(sheet, .5).cell == drawing &&
            paint.read(sheet, 1).state == State::Blank &&
            badge.read(sheet, 44).cell.getSimpleLevel() == blue,
        "follow offset, subframe, blank row or fixed exposure changed");

  const QRgb mixed = centerPixel(sheet, {paint, badge}, 0);
  check(qAlpha(mixed) == 255 && qAbs(qRed(mixed) - 128) <= 1 &&
            qAbs(qBlue(mixed) - 128) <= 1 &&
            centerPixel(sheet, {badge, paint}, 0) == qRgb(0, 0, 255) &&
            centerPixel(sheet, {paint, badge}, 1) == qRgb(0, 0, 255),
        "artwork preview ignored stack order, opacity or timing");
  check(sheet.setCell(0, 3, drawing) &&
            centerPixel(sheet, {badge}, 44) == qRgb(255, 0, 0) &&
            sheet.setCell(0, 3, TXshCell(blue, 1)),
        "fixed row kept a stale drawing after a cell replacement");
  badge.enabled   = false;
  const QRgb solo = centerPixel(sheet, {paint, badge}, 0);
  check(qAbs(qAlpha(solo) - 128) <= 1 && qRed(solo) == qAlpha(solo) &&
            qBlue(solo) == 0 && pixels->pixels(0)[0] == TPixel32::Red &&
            blue->isReadOnly(),
        "muted artwork leaked or preview modified its source");

  const DecalLayers layers{paint, badge};
  target->setDecalLayers(layers);
  const TXshColumnP clone(target->clone());
  check(clone->getLevelColumn()->getDecalLayers() == layers &&
            sheet.getColumn(1)->getLevelColumn()->getDecalLayers().empty(),
        "layer stack did not belong to the model column");
  clone->getLevelColumn()->setDecalLayers({});
  check(target->getDecalLayers() == layers,
        "editing a clone modified the original");

  const auto reject = [&](const DecalLayers &bad) {
    try {
      target->setDecalLayers(bad);
    } catch (const TException &) {
      check(target->getDecalLayers() == layers,
            "invalid edit replaced valid layers");
      return;
    }
    throw std::runtime_error("accepted invalid decal layer settings");
  };
  reject({DecalLayer{}});
  reject(DecalLayers(DecalLayer::MaxLayers + 1, paint));
  auto invalid           = layers;
  invalid.back().opacity = 101;
  reject(invalid);
  invalid                 = layers;
  invalid.back().fixedRow = -2;
  reject(invalid);
  invalid               = layers;
  invalid.back().offset = -(DecalLayer::MaxRow + 1);
  reject(invalid);

  sheet.moveColumn(2, 3);
  const auto reopened =
      reopenSheet(&sheet, TFilePath(temp.filePath("layers.xml")));
  const auto saved = reopened->getColumn(0)->getLevelColumn()->getDecalLayers();
  check(saved == layers && saved[0].source.columnIndex(*reopened) == 3 &&
            saved[1].source.columnIndex(*reopened) == 2 &&
            reopened->getColumn(1)->getLevelColumn()->getDecalLayers().empty(),
        "reopening changed layer order, timing, visibility or source links");
  sheet.removeColumn(3);
  check(sheet.setCell(2, 3, drawing) && target->getDecalLayers() == layers &&
            paint.read(sheet, 0).state == State::MissingSource,
        "removed artwork rebound to a replacement column");
  std::vector<State> states;
  const auto missing =
      DecalPreview::compose(sheet, layers, 0, QSize(32, 32), &states);
  check(states == std::vector<State>{State::MissingSource, State::Blank} &&
            !missing.isNull() && missing.pixel(16, 16) == 0,
        "missing or muted artwork left a stale preview");
}

void checkPointIdentities(const QTemporaryDir &temp) {
  using Point     = VectorAction::Point;
  const auto line = [](double y) {
    auto *stroke = new TStroke({{0, y, 1}, {5, y, 1}, {10, y, 1}});
    stroke->setStyle(1);
    return stroke;
  };
  TVectorImageP source(new TVectorImage);
  source->setPalette(new TPalette);
  source->addStroke(line(0), false);
  source->addStroke(line(20), false);
  auto legacy = VectorAction::forDrawing(source, false);
  auto action = VectorAction::forDrawing(source);
  action.setKeys(0, {{{0, 0}, {3, 0}}, {{0, 1}, {0, 2}}, {{1, 2}, {0, 4}}});
  const auto original    = action.channels;
  action                 = VectorAction::read(action.write());
  const auto unedited    = action.resolvedPoints(source);
  auto corrupt           = action;
  corrupt.pointIds[0][1] = corrupt.pointIds[0][0];
  bool invalid           = false;
  try {
    VectorAction::read(corrupt.write());
  } catch (const TException &) {
    invalid = true;
  }
  check(invalid, "duplicate point UUID accepted");
  auto v2 = action;
  v2.pointIds.clear();
  check(VectorAction::read(v2.write()).matches(source) &&
            VectorAction::read(legacy.write()).matches(source),
        "lost legacy Action compatibility");

  TVectorImageP reordered(new TVectorImage);
  reordered->addStroke(new TStroke(*source->getStroke(1)), false);
  reordered->addStroke(new TStroke(*source->getStroke(0)), false);
  check(!legacy.matches(reordered) &&
            action.resolvedPoints(reordered).at({0, 0}) == Point(1, 0),
        "equal-size reorder moved a key to another stroke");
  reordered->addStroke(new TStroke(*source->getStroke(0)), false);
  check(!action.resolvedPoints(reordered).count({0, 0}) &&
            action.resolvedPoints(reordered).at({1, 2}) == Point(0, 2),
        "duplicate stroke IDs were resolved by index");

  TVectorImageP removed(new TVectorImage);
  removed->addStroke(new TStroke(*source->getStroke(1)), false);
  check(!action.resolvedPoints(removed).count({0, 0}) &&
            action.resolvedPoints(removed).at({1, 2}) == Point(0, 2) &&
            action.resolvedPoints(source) == unedited &&
            action.channels == original,
        "deleting or restoring an equal-size stroke moved a key");
  auto edited = source->clone();
  edited->addStroke(line(40), false);
  check(legacy.matches(edited) && action.resolvedPoints(edited) == unedited,
        "append-only addition disrupted existing targets");
  edited->getStroke(0)->changeDirection();
  edited->getStroke(0)->insertControlPoints(0.5);
  const auto points = action.resolvedPoints(edited);
  check(points.at({0, 0}) == Point(0, 4) && points.at({0, 2}) == Point(0, 0) &&
            !points.count({0, 1}) && action.channels == original,
        "subdivision lost surviving anchors or guessed a replacement handle");
  const auto moved = VectorAction::keysForMovement(edited, {{&action, 0}}, 0,
                                                   {{{0, 4}, {1, 0}}});
  check(moved.at({0, 0}) == TPointD(4, 0),
        "editing used the old raw point index");

  bool rejected = false;
  try {
    action.remap({0, 1}, {1, 2}, edited);
  } catch (const TException &) {
    rejected = true;
  }
  check(rejected && action.remaps.empty(), "remap stole a keyed target");
  action.remap({0, 1}, {2, 1}, edited);
  const auto saved = VectorAction::read(action.write());
  check(saved.resolvedPoints(edited).at({0, 1}) == Point(2, 1) &&
            saved.channels == original && saved.remaps == action.remaps,
        "explicit cross-stroke recovery lost its keys or target");
  auto rebuilt = edited->clone();
  std::vector<TThickPoint> pointsBefore;
  rebuilt->getStroke(0)->getControlPoints(pointsBefore);
  rebuilt->getStroke(0)->reshape(pointsBefore.data(), int(pointsBefore.size()));
  check(!saved.resolvedPoints(rebuilt).count({0, 0}) &&
            saved.resolvedPoints(rebuilt).at({0, 1}) == Point(2, 1) &&
            saved.resolvedPoints(edited).at({0, 0}) == Point(0, 4),
        "an unverified same-size rebuild silently reused point indices");

  TVectorImageP loop(new TVectorImage);
  auto *curve =
      new TStroke({{0, 0, 1}, {5, 10, 1}, {10, 0, 1}, {5, -10, 1}, {0, 0, 1}});
  curve->setSelfLoop();
  loop->addStroke(curve, false);
  const auto loopAction = VectorAction::forDrawing(loop);
  curve->changeDirection();
  const auto reversed = loopAction.resolvedPoints(loop);
  check(reversed.size() == 4 && reversed.at({0, 0}) == Point(0, 0) &&
            reversed.at({0, 1}) == Point(0, 3),
        "closed curve reversal moved or duplicated the seam");

  initImageIo();
  const TFilePath path(temp.filePath("identity.pli"));
  {
    TLevelWriterP writer(path);
    writer->getFrameWriter(TFrameId(1))->save(edited);
  }
  TLevelReaderP reader(path);
  reader->loadInfo();
  const TVectorImageP reopened(reader->getFrameReader(TFrameId(1))->load());
  check(reopened &&
            saved.resolvedPoints(reopened) == saved.resolvedPoints(edited),
        "PLI reopen lost persistent control point targets");
}

void checkLayerPlayback(const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *sheet = scene.getTopXsheet();
  scene.getProperties()->getOutputProperties()->setFrameRate(24);
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Layered Actions");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("layered.pli")));
  level->setPalette(new TPalette);
  TVectorImageP image(new TVectorImage);
  image->setPalette(level->getPalette());
  image->addStroke(new TStroke({{0, 0, 1}, {5, 0, 1}, {10, 0, 1}}), false);
  image->getStroke(0)->setStyle(1);
  const TXshCell cell(level.getPointer(), TFrameId(1));
  level->setFrame(cell.m_frameId, image);
  check(sheet->setCell(0, 0, cell), "expose vector layers");
  auto *column = sheet->getColumn(0)->getLevelColumn();
  auto lower   = VectorAction::forDrawing(image);
  lower.setKeys(0, {{{0, 0}, {8, 0}}, {{0, 2}, {2, 0}}});
  auto upper = VectorAction::forDrawing(image);
  upper.setKeys(0, {{{0, 0}, {0, 0}}});
  upper.setKeys(0.5, {{{0, 0}, {4, 0}}});
  VectorActionBinding binding{level.getPointer(), cell.m_frameId,
                              TFilePath(temp.filePath("lower.vact")), 0,
                              std::make_shared<const VectorAction>(lower)};
  binding.position = 0;
  binding.others.push_back({TFilePath(temp.filePath("upper.vact")),
                            2,
                            std::make_shared<const VectorAction>(upper),
                            {VectorActionMode::Blend, 0.5, 24}});
  auto x = [&](int frame, int point = 0) {
    TVectorImageP posed(column->vectorActionPose(cell, image, frame));
    return posed->getStroke(0)->getControlPoint(point).x;
  };
  column->setVectorAction(binding);
  check(x(1) == 8 && x(2) == 4 && x(14) == 6 && x(26) == 4 && x(14, 2) == 12,
        "loop, keyed blend or start mismatch");
  const auto keys = VectorAction::keysForMovement(
      image, binding.timedActions(sheet, 14), 0, {{{0, 0}, {1, 0}}});
  check(keys.at({0, 0}) == TPointD(10, 0), "wrong lower-layer edit");
  auto hidden                         = binding;
  hidden.others.front().playback.mode = VectorActionMode::Replace;
  bool rejected                       = false;
  try {
    VectorAction::keysForMovement(image, hidden.timedActions(sheet, 14), 0,
                                  {{{0, 0}, {1, 0}}});
  } catch (const TException &) {
    rejected = true;
  }
  check(rejected, "edited a point hidden by Replace");
  binding.setLayers(binding.layers(), 1);
  column->setVectorAction(binding);
  check(x(14) == 6, "choosing the active layer changed the mix");
  int writes = 0;
  column->setVectorActionWriter([&](const VectorAction &) {
    ++writes;
    return true;
  });
  binding.playback.solo = true;
  column->applyVectorActionEdit(binding);
  check(writes == 0, "changing playback overwrote an Action file");
  column->setVectorActionWriter({});
  check(x(14) == 2 && x(14, 2) == 10, "solo included another layer");
  binding.playback.mute = true;
  binding.setLayers(binding.layers(), 0);
  column->setVectorAction(binding);
  check(x(14) == 8, "muted solo suppressed the other layer");
  const auto sheet2 = reopenSheet(sheet, TFilePath(temp.filePath("stack.xml")));
  const auto loaded = sheet2->getColumn(0)->getLevelColumn()->getVectorAction();
  check(loaded.activeIndex() == 0 && loaded.others.size() == 1 &&
            loaded.others[0].startRow == 2 &&
            loaded.others[0].playback == binding.others[0].playback,
        "scene lost layer settings or active position");
}

void checkTimedArtwork(const QTemporaryDir &temp) {
  using State = DecalExposure::State;
  ToonzScene scene;
  auto &sheet        = *scene.getTopXsheet();
  const auto drawing = [&](const wchar_t *name, const char *file) {
    TXshSimpleLevelP level = new TXshSimpleLevel(name);
    level->setScene(&scene);
    level->setType(PLI_XSHLEVEL);
    level->setPath(TFilePath(temp.filePath(file)));
    level->setPalette(new TPalette);
    TVectorImageP image(new TVectorImage);
    image->setPalette(level->getPalette());
    image->addStroke(new TStroke({{0, 0, 1}, {5, 0, 1}, {10, 0, 1}}), false);
    image->getStroke(0)->setStyle(1);
    level->setFrame(1, image);
    return TXshCell(level.getPointer(), 1);
  };
  const auto face  = drawing(L"Face", "face.pli");
  const auto teeth = drawing(L"Teeth", "teeth.pli");
  face.getSimpleLevel()->setFrame(2, TVectorImageP(new TVectorImage));
  for (int row = 0; row < 30; ++row) {
    if (row != 9)
      check(sheet.setCell(row, 0, row == 10 ? TXshCell(face.m_level, 2) : face),
            "expose face with a gap and a different drawing");
    check(sheet.setCell(row, 1, teeth), "hold companion artwork");
  }
  auto *owner = sheet.getColumn(0)->getLevelColumn();
  auto *art   = sheet.getColumn(1)->getLevelColumn();
  auto smile  = VectorAction::forDrawing(TVectorImageP(face.getImage(false)));
  smile.setKeys(0, {{{0, 0}, {0, 1}}});
  VectorActionBinding binding{face.m_level, face.m_frameId,
                              TFilePath("smile.vact"), 4,
                              std::make_shared<VectorAction>(smile)};
  binding.position            = 0;
  binding.playback.loopFrames = 12;
  binding.others.push_back(
      {TFilePath("blink.vact"), 0, std::make_shared<VectorAction>(smile)});
  owner->setVectorAction(binding);
  binding       = owner->getVectorAction();
  const auto id = binding.instanceId;
  check(!id.isNull() && id != binding.others.front().instanceId,
        "Action instances need distinct identities");
  art->setActionArtwork(
      {DecalSource::bind(sheet, 0), id, teeth.m_level, teeth.m_frameId, 3, 6});
  const auto decal = DecalSource::bind(sheet, 1);
  const TRenderSettings settings;
  Stage::Player player;
  player.m_xsh       = &sheet;
  player.m_sl        = teeth.getSimpleLevel();
  player.m_fid       = teeth.m_frameId;
  const auto visible = [&](double row, bool expected) {
    player.m_column = decal.columnIndex(sheet);
    player.m_frame  = int(row);
    check(bool(player.image()) == expected &&
              !art->getFx()->getAlias(row, settings).empty() == expected,
          "Viewer and render cache disagree with artwork timing");
    check(art->actionArtworkVisible(teeth, row) == expected &&
              decal.resolve(sheet, row).state ==
                  (expected ? State::Ready : State::Blank),
          "companion and decal missed the owning Action's timing");
  };
  // The UI counts from one. Smile starts on frame 5, with 10 and 11 excluded.
  for (int frame = 1; frame <= 30; ++frame)
    visible(frame - 1,
            frame == 8 || frame == 9 || (frame >= 20 && frame <= 23));
  visible(22.75, true);
  visible(23, false);
  player.m_isEditingLevel = true;
  check(bool(player.image()), "hidden artwork cannot be edited in Level mode");
  player.m_isEditingLevel = false;

  binding.setLayers(binding.layers(), 1);
  owner->setVectorAction(binding);
  visible(7, true);
  binding.playback.solo = true;
  owner->setVectorAction(binding);
  visible(7, false);
  binding.playback.solo = false;
  auto &layer           = binding.others.front();
  layer.playback.mute   = true;
  owner->setVectorAction(binding);
  visible(7, false);
  layer.playback.mute      = false;
  layer.playback.influence = 0;
  owner->setVectorAction(binding);
  visible(7, false);
  layer.playback.influence = 0.5;
  layer.startRow           = 6;
  binding.position = 0;  // Move Blink ahead of Smile without changing targets.
  owner->setVectorAction(binding);
  for (int frame = 1; frame <= 30; ++frame)
    visible(frame - 1,
            frame == 12 || frame == 13 || (frame >= 22 && frame <= 25));

  sheet.moveColumn(0, 1);
  visible(11, true);
  const auto restored =
      reopenSheet(&sheet, TFilePath(temp.filePath("teeth.xml")));
  auto *saved     = restored->getColumn(0)->getLevelColumn();
  const auto link = saved->getActionArtwork();
  check(link.instanceId == id && link.owner.columnIndex(*restored) == 1 &&
            link.first == 3 && link.last == 6 &&
            saved->actionArtworkVisible(restored->getCell(11, 0), 11) &&
            !saved->actionArtworkVisible(restored->getCell(13, 0), 13),
        "reopening lost a link to an inactive layer after moving its column");
  owner->setVectorAction({});
  visible(11, false);
  owner->setVectorAction(binding);
  visible(11, true);
  sheet.removeColumn(1);
  check(sheet.setCell(11, 1, face), "replace the owner column");
  sheet.getColumn(1)->getLevelColumn()->setVectorAction(binding);
  visible(11, false);
  art->setActionArtwork({});
  visible(11, true);
  check(sheet.getCell(11, 0) == teeth, "visibility edits replaced the artwork");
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
  source->addStroke(new TStroke({{0, 0, 1}, {5, 0, 1}, {10, 0, 1}}), false);
  source->getStroke(0)->setStyle(1);
  const TFrameId fid(1);
  level->setFrame(fid, source);
  const TXshCell cell(level.getPointer(), fid);
  check(sheet->setCell(1, 0, cell) && sheet->setCell(13, 0, cell) &&
            sheet->setCell(13, 1, cell),
        "expose the same vector drawing in two columns");
  auto action = VectorAction::forDrawing(source);
  VectorAction::Offsets offsets;
  for (int i = 0; i < 3; ++i) offsets[{0, i}] = TPointD(40, 20);
  action.setKeys(1, offsets);
  auto *column = sheet->getColumn(0)->getLevelColumn();
  column->setVectorAction({level.getPointer(), fid,
                           TFilePath(temp.filePath("drawing.vact")), 1,
                           std::make_shared<const VectorAction>(action)});
  const auto decal = DecalSource::bind(*sheet, 0);
  const TVectorImageP held(decal.read(*sheet, 13).image);
  const TVectorImageP other(
      DecalSource::bind(*sheet, 1).read(*sheet, 13).image);
  check(held && other &&
            held->getStroke(0)->getControlPoint(0) == TThickPoint(20, 10, 1) &&
            source->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1) &&
            other->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1),
        "decal missed a held Vector Action or posed another instance");

  // A later edit target must not hide an earlier Action in the Viewer.
  const auto first = column->getVectorAction();
  auto later       = VectorAction::forDrawing(source);
  later.setKeys(0, offsets);
  VectorActionBinding stack{level.getPointer(), fid,
                            TFilePath(temp.filePath("later.vact")), 25,
                            std::make_shared<const VectorAction>(later)};
  stack.others.push_back({first.path, first.startRow, first.action});
  column->setVectorAction(stack);
  Stage::Player player;
  player.m_sl          = level.getPointer();
  player.m_fid         = fid;
  player.m_xsh         = sheet;
  player.m_column      = 0;
  const auto checkPose = [&](int row, const TThickPoint &expected) {
    player.m_frame = row;
    const TVectorImageP viewer(player.image());
    const TVectorImageP render(column->vectorActionPose(cell, source, row));
    const TVectorImageP artwork(decal.read(*sheet, row).image);
    check(viewer && render && artwork &&
              viewer->getStroke(0)->getControlPoint(0) == expected &&
              render->getStroke(0)->getControlPoint(0) == expected &&
              artwork->getStroke(0)->getControlPoint(0) == expected,
          "Viewer, renderer and decal must honor each Vector Action start");
  };
  checkPose(13, TThickPoint(20, 10, 1));
  check(sheet->setCell(25, 0, cell), "expose both Vector Actions");
  checkPose(25, TThickPoint(80, 40, 1));
  checkPose(13, TThickPoint(20, 10, 1));

  const auto pose = [&](int row) {
    return DecalPreview::compose(*sheet, {DecalLayer{decal}}, row,
                                 QSize(512, 256));
  };
  check(pose(1) != pose(13), "preview ignored the animated vector stroke");
  const auto restored =
      reopenSheet(sheet, TFilePath(temp.filePath("vector-action-sheet.xml")));
  check(decal.columnIndex(*restored) == 0,
        "decal source identity was lost when the Xsheet reopened");
}
}  // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  TThread::init();
  TRenderer::initialize();
  try {
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    checkDecalSources(temp);
    checkManager(temp);
    checkPointIdentities(temp);
    checkLayerPlayback(temp);
    checkTimedArtwork(temp);
    checkVectorAction(temp);
    checkDecalManager();
    checkVectorActions(temp);
  } catch (const TException &e) {
    std::wcerr << e.getMessage() << '\n';
    return 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 0;
}
