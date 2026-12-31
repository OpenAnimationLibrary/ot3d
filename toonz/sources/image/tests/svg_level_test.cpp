// SPDX-License-Identifier: BSD-3-Clause
#include "toonz/svglevelloader.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsvglevel.h"
#include "tconvert.h"
#include "tenv.h"
#include "tnzimage.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "tsystem.h"
#include "tthread.h"
#include "tvectorimage.h"
#include "../svg/plisvgexport.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

void checkPliExport(const QDir &dir) {
  const QString single = dir.filePath("bird.v2.svg");
  const TFrameId last(7, 'b');
  require(PliSvg::outputPaths(dir.filePath("bird.v2"), {last}) ==
              QStringList{single},
          "A single SVG should keep its exact name");
  const auto paths = PliSvg::outputPaths(single, {1, last});
  require(paths == QStringList{dir.filePath("bird.v2.0001.svg"),
                               dir.filePath("bird.v2.0007b.svg")},
          "SVG sequence lost a dotted name or sparse drawing ID");
  bool rejected = false;
  try {
    PliSvg::outputPaths(single, {last, TFrameId(7, 'B')});
  } catch (const TImageException &) {
    rejected = true;
  }
  require(rejected, "Duplicate SVG destinations were accepted");

  TPaletteP palette     = new TPalette;
  TVectorImageP drawing = new TVectorImage;
  drawing->setPalette(palette.getPointer());
  auto *stroke = new TStroke(std::vector<TThickPoint>{
      {-13.125, 7.625, 8}, {36.875, 7.625, 8}, {86.875, 7.625, 8}});
  stroke->setStyle(palette->addStyle(TPixel32(200, 50, 30, 255)));
  drawing->addStroke(stroke);
  const TRectD bounds    = drawing->getBBox();
  const QString viewport = QString("0 0 %1 %2")
                               .arg(QString::number(bounds.getLx(), 'g', 17),
                                    QString::number(bounds.getLy(), 'g', 17));

  for (bool outline : {false, true}) {
    const QString path = outline ? paths.back() : single;
    PliSvg::writeDrawing(TFilePath(path), last, drawing, outline);
    QFile document(path);
    require(document.open(QIODevice::ReadOnly), "Missing exported SVG");
    QXmlStreamReader xml(&document);
    require(xml.readNextStartElement() && xml.name() == QLatin1String("svg") &&
                xml.attributes().value("viewBox") == viewport,
            "SVG viewport lost its drawing bounds");
    bool hasPath = false;
    while (!xml.atEnd()) {
      if (xml.readNext() == QXmlStreamReader::StartElement &&
          xml.name() == QLatin1String("path")) {
        const QString style = xml.attributes().value("style").toString();
        hasPath |= style.contains(outline ? "fill:" : "stroke:");
      }
    }
    require(!xml.hasError() && hasPath, "Missing exported vector stroke");
  }

  // A blank drawing must replace any old artwork at the same destination.
  TVectorImageP blank = new TVectorImage;
  blank->setPalette(palette.getPointer());
  PliSvg::writeDrawing(TFilePath(single), last, blank, false);
  QFile emptySvg(single);
  require(emptySvg.open(QIODevice::ReadOnly), "Missing blank SVG");
  QXmlStreamReader xml(&emptySvg);
  require(xml.readNextStartElement() && xml.name() == QLatin1String("svg") &&
              !xml.readNextStartElement() && !xml.hasError(),
          "Blank drawing retained old artwork");

  require(dir.mkdir("blocked.svg"), "Could not create a blocked destination");
  try {
    PliSvg::writeDrawing(TFilePath(dir.filePath("blocked.svg")), last, drawing,
                         false);
  } catch (const TImageException &) {
    return;
  }
  throw std::runtime_error("SVG write failure went unreported");
}

void writeSvg(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Could not create SVG fixture");
}

QByteArray readSvg(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Missing SVG drawing");
  return file.readAll();
}

void checkReadOnly(TXshSvgLevel &level, const TFrameId &fid) {
  require(level.isReadOnly() && level.isFrameReadOnly(fid) &&
              level.getPalette() && level.getPalette()->isLocked(),
          "Restored SVG or its palette is editable");
  TXshSimpleLevel &base = level;
  base.setIsReadOnly(false);
  require(base.isFrameReadOnly(fid), "SVG drawing became editable");
  base.updateReadOnly();
  require(base.isReadOnly(), "Read-only refresh unlocked the SVG level");
  base.save();
  try {
    base.save(level.getPath());
  } catch (const TSystemException &) {
    return;
  }
  throw std::runtime_error("Save As allowed overwriting the SVG source");
}

void checkDrawing(TXshSvgLevel &level, const TFrameId &fid,
                  const TPixel32 &expected) {
  TRasterImageP image = level.getFrame(fid, false);
  require(image, "SVG preview missing");
  TRaster32P preview = image->getRaster();
  require(preview && preview->getSize() == TDimension(16, 8) &&
              preview->pixels(4)[8] == expected,
          "SVG preview used the wrong drawing");
  auto tile = SvgLevel::renderTile(level, fid, TDimension(64, 32),
                                   TTranslation(32, 16) * TScale(4));
  require(tile && tile->pixels(16)[32] == expected,
          "SVG tile used the wrong drawing");
}

void checkScene(const QDir &dir) {
  const QByteArray red =
      "<svg xmlns='http://www.w3.org/2000/svg' width='8' height='4'>"
      "<rect width='8' height='4' fill='#ff0000'/></svg>\r\n";
  const QByteArray blue = QByteArray(red).replace("#ff0000", "#0000ff");
  const QString single  = dir.filePath("badge.svg");
  const QString first   = dir.filePath("marks.0001.svg");
  const QString last    = dir.filePath("marks.0007.svg");
  writeSvg(single, red);
  writeSvg(first, blue);
  writeSvg(last, red);

  const TFilePath scenePath(dir.filePath("art.tnz"));
  const TFilePath sequence(dir.filePath("marks..svg"));
  const TPointD dpi(96, 144);
  {
    ToonzScene scene;
    scene.setScenePath(scenePath);
    auto *badge = dynamic_cast<TXshSvgLevel *>(
        SvgLevel::loadRetainedLevel(&scene, TFilePath(single)));
    auto *marks = dynamic_cast<TXshSvgLevel *>(
        SvgLevel::loadRetainedLevel(&scene, sequence, L"Turret markings"));
    require(badge && marks, "Could not open SVG sources");
    marks->setSourceDpi(dpi);
    auto *sheet = scene.getXsheet();
    require(sheet->setCell(0, 0, TXshCell(badge, 1)) &&
                sheet->setCell(0, 1, TXshCell(marks, 1)) &&
                sheet->setCell(1, 1, TXshCell(marks, 7)),
            "Could not expose SVG drawings");
    scene.save(scenePath, nullptr, false);
  }
  ToonzScene scene;
  scene.loadTnzFile(scenePath);
  scene.loadResources();
  auto *sheet = scene.getXsheet();
  auto *badge =
      dynamic_cast<TXshSvgLevel *>(sheet->getCell(0, 0).getSimpleLevel());
  auto *marks =
      dynamic_cast<TXshSvgLevel *>(sheet->getCell(0, 1).getSimpleLevel());
  require(badge && marks && badge->getType() == SVG_XSHLEVEL &&
              marks->getType() == SVG_XSHLEVEL &&
              scene.decodeFilePath(badge->getPath()) == TFilePath(single) &&
              scene.decodeFilePath(marks->getPath()) == sequence &&
              marks->getSourceDpi() == dpi &&
              marks->getName() == L"Turret markings",
          "Scene lost the SVG identity, name, path or source DPI");
  require(badge->getFrameCount() == 1 && marks->getFrameCount() == 2 &&
              sheet->getCell(1, 1) == TXshCell(marks, 7) &&
              !SvgLevel::renderTile(*marks, 2, TDimension(1, 1), TAffine()),
          "Sparse SVG exposures changed on reopen");
  checkDrawing(*badge, 1, TPixel32::Red);
  checkDrawing(*marks, 1, TPixel32::Blue);
  checkDrawing(*marks, 7, TPixel32::Red);
  checkReadOnly(*badge, 1);
  checkReadOnly(*marks, 7);
  badge->save(TFilePath(dir.filePath("copy.svg")));
  marks->save(TFilePath(dir.filePath("copies..svg")));
  require(readSvg(single) == red && readSvg(first) == blue &&
              readSvg(last) == red &&
              readSvg(dir.filePath("copy.svg")) == red &&
              readSvg(dir.filePath("copies.0001.svg")) == blue &&
              readSvg(dir.filePath("copies.0007.svg")) == red &&
              !QFile::exists(dir.filePath("copies.0002.svg")),
          "Save changed SVG source bytes or copied the wrong drawings");

  // Simulate an external edit after a preview has been cached.
  writeSvg(last, blue);
  marks->load();
  checkDrawing(*marks, 7, TPixel32::Blue);
  require(QFile::remove(single), "Could not remove temporary SVG");
  badge->load();
  badge->save();
  require(badge->isEmpty() && badge->isReadOnly() &&
              scene.decodeFilePath(badge->getPath()) == TFilePath(single) &&
              !QFile::exists(single),
          "Missing SVG was recreated or detached");
}
}  // namespace

int main(int argc, char **argv) {
  QGuiApplication application(argc, argv);
  QObject mainScope(&application);
  mainScope.setObjectName("mainScope");
  try {
    TThread::init();
    QTemporaryDir temp;
    require(temp.isValid(), "Could not create temporary directory");
    const QDir dir(temp.path());
    require(dir.mkpath("stuff/profiles/layouts/rooms/Default"),
            "Could not initialize test preferences");
    TEnv::setStuffDir(TFilePath(dir.filePath("stuff")));
    initImageIo();
    checkPliExport(dir);
    checkScene(dir);
    return 0;
  } catch (const TException &error) {
    std::cerr << ::to_string(error.getMessage()) << '\n';
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
