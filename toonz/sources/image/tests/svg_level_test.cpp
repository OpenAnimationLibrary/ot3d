// SPDX-License-Identifier: BSD-3-Clause
#include "toonz/svglevelloader.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsvglevel.h"
#include "tconvert.h"
#include "tenv.h"
#include "tfiletype.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tsystem.h"
#include "tthread.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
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
    TFileType::declare("svg", TFileType::VECTOR_IMAGE);
    checkScene(dir);
    return 0;
  } catch (const TException &error) {
    std::cerr << ::to_string(error.getMessage()) << '\n';
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
