// Synthetic, scene-thread source reads. No viewport or model fixture needed.
#include "toonz/decalsource.h"
#include "toonz/imagemanager.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txshamlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshexrlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/vectoraction.h"
#include "toutputproperties.h"
#include "trasterimage.h"
#include "trenderer.h"
#include "tstream.h"
#include "tstroke.h"
#include "tthread.h"
#include "ttoonzimage.h"

#include <QApplication>
#include <QTemporaryDir>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void check(bool result, const char *message) {
  if (!result) throw std::runtime_error(message);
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

  // Exercise the load flags, not just an already cached float image.
  struct FloatBuilder final : ImageBuilder {
    bool getInfo(TImageInfo &, int, void *) override { return false; }
    TImageP build(int flags, void *) override {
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
  ImageManager::instance()->bind(id, new FloatBuilder);
  check(sheet.setCell(0, 0, TXshCell(exr.getPointer(), fid)),
        "replace a drawing with read-only EXR");
  const auto hdr = source.read(sheet, 0);
  const TRasterImageP highlight(hdr.image);
  const TRasterFP floatPixels = highlight ? highlight->getRaster() : TRasterP();
  check(hdr.state == State::Ready &&
            hdr.cell.getSimpleLevel() == exr.getPointer() && floatPixels &&
            floatPixels->pixels(0)[0].r == 4.f &&
            !ImageManager::instance()->isModified(id),
        "decal failed to follow replacement or clipped a float highlight");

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
    checkVectorAction(temp);
  } catch (const TException &e) {
    std::wcerr << e.getMessage() << '\n';
    return 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 0;
}
