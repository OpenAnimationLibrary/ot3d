#include "toonz/svglevelloader.h"
#include "svgrender.h"

#include "toonz/imagemanager.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/namebuilder.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsvglevel.h"
#include "tpalette.h"
#include "tpixel.h"
#include "trasterimage.h"
#include "tsystem.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

namespace SvgLevel {
namespace {

struct SvgSourceFrame {
  TFrameId fid;
  TFilePath path;
};

TRaster32P toRaster(const QImage &image) {
  if (image.isNull()) return {};
  const QSize rasterSize = image.size();
  TRaster32P raster(rasterSize.width(), rasterSize.height());
  raster->lock();
  for (int sourceY = 0; sourceY < rasterSize.height(); ++sourceY) {
    const QRgb *source =
        reinterpret_cast<const QRgb *>(image.constScanLine(sourceY));
    TPixel32 *destination = raster->pixels(rasterSize.height() - 1 - sourceY);
    for (int x = 0; x < rasterSize.width(); ++x) {
      const QRgb pixel = source[x];
      destination[x] =
          TPixel32(qRed(pixel), qGreen(pixel), qBlue(pixel), qAlpha(pixel));
    }
  }
  raster->unlock();

  return raster;
}

class SvgRasterImageBuilder final : public ImageBuilder {
  TFilePath m_path;
  QSize m_size;
  TPointD m_dpi;
  TPaletteP m_palette;

public:
  SvgRasterImageBuilder(const TFilePath &path, const QSize &size,
                        const TPointD &dpi, TPalette *palette)
      : m_path(path), m_size(size), m_dpi(dpi), m_palette(palette) {}

  TRaster32P render(const QSize &tile, const QTransform &placement) const {
    if (!SvgRender::fits(tile)) return {};
    QSvgRenderer renderer(m_path.getQString());
    return toRaster(SvgRender::render(renderer, m_size, tile, placement));
  }

protected:
  TImageP build(int imFlags, void *) override {
    auto raster = render(
        m_size,
        QTransform::fromTranslate(.5 * m_size.width(), .5 * m_size.height()));
    if (!raster) return {};
    TRasterImageP image(raster);
    image->setDpi(m_dpi.x, m_dpi.y);
    image->setPalette(m_palette.getPointer());
    getInfo(m_info, imFlags, nullptr);
    m_imFlags = imFlags & ImageManager::imageFlags;
    return image;
  }

  bool getInfo(TImageInfo &info, int, void *) override {
    ImageBuilder::setImageInfo(info,
                               TDimension(m_size.width(), m_size.height()));
    info.m_dpix           = m_dpi.x;
    info.m_dpiy           = m_dpi.y;
    info.m_samplePerPixel = 4;
    info.m_bitsPerSample  = 8;
    return true;
  }
};

std::wstring uniqueLevelName(ToonzScene *scene, const TFilePath &actualSvgPath,
                             const std::wstring &requestedName) {
  std::wstring baseName =
      requestedName.empty() ? actualSvgPath.getWideName() : requestedName;
  NameModifier modifier(baseName);
  std::wstring candidate = modifier.getNext();
  while (scene->getLevelSet()->hasLevel(candidate))
    candidate = modifier.getNext();
  return candidate;
}

TPointD baseLevelDpi(ToonzScene *scene) {
  if (!scene || !scene->getCurrentCamera()) return TPointD(120.0, 120.0);

  TPointD dpi = scene->getCurrentCamera()->getDpi();
  if (dpi.x <= 0.0 || dpi.y <= 0.0) return TPointD(120.0, 120.0);
  return dpi;
}

std::vector<SvgSourceFrame> collectSourceFrames(
    ToonzScene *scene, const TFilePath &actualSvgPath) {
  std::vector<SvgSourceFrame> frames;
  if (!scene) return frames;

  const TFilePath decodedPath = scene->decodeFilePath(actualSvgPath);

  if (!decodedPath.isLevelName()) {
    if (decodedPath.getType() == "svg" && TFileStatus(decodedPath).doesExist())
      frames.push_back({TFrameId(1), decodedPath});
    return frames;
  }

  const TFilePathSet files =
      TSystem::readDirectory(decodedPath.getParentDir(), false, true);
  for (const TFilePath &file : files) {
    if (file.getType() != "svg") continue;
    if (file.getLevelNameW() != decodedPath.getLevelNameW()) continue;

    const TFrameId fid = file.getFrame();
    if (fid.isEmptyFrame() || fid.isNoFrame()) continue;
    frames.push_back({fid, file});
  }

  std::sort(frames.begin(), frames.end(),
            [](const SvgSourceFrame &a, const SvgSourceFrame &b) {
              return a.fid < b.fid;
            });
  return frames;
}

bool bindDisplayFrame(TXshSimpleLevel *level, const SvgSourceFrame &source,
                      const TPointD &baseDpi, bool updateLevelProperties) {
  if (!level || !level->getScene()) return false;

  QSvgRenderer renderer(source.path.getQString());
  if (!renderer.isValid()) return false;
  const QSize natural    = SvgRender::naturalSize(renderer);
  const QSize rasterSize = SvgRender::previewSize(natural);
  if (!SvgRender::fits(rasterSize)) return false;
  // Keep the same physical dimensions even when the preview is capped or
  // rounded to whole pixels. Frames can have different viewport sizes.
  const TPointD representationDpi(
      baseDpi.x * rasterSize.width() / natural.width(),
      baseDpi.y * rasterSize.height() / natural.height());
  const std::string imageId = level->getImageId(source.fid);
  ImageManager::instance()->bind(
      imageId,
      new SvgRasterImageBuilder(source.path, rasterSize, representationDpi,
                                level->getPalette()));
  level->setFrame(source.fid, TImageP());

  if (updateLevelProperties) {
    LevelProperties *properties = level->getProperties();
    properties->setImageRes(
        TDimension(rasterSize.width(), rasterSize.height()));
    properties->setBpp(32);
    properties->setHasAlpha(true);
    properties->setDpiPolicy(LevelProperties::DP_ImageDpi);
    properties->setDpi(representationDpi);
    properties->setImageDpi(representationDpi);
    properties->setDoPremultiply(false);
  }

  return true;
}

void throwReadOnlySource(const TFilePath &path) {
  throw TSystemException(
      path,
      "SVG Levels retain a read-only authoritative SVG source and cannot "
      "overwrite it from OpenToonz. Edit the SVG in an external editor, or "
      "use Save Level As to create a new SVG source copy.");
}

}  // namespace

TRaster32P renderTile(const TXshSvgLevel &level, const TFrameId &fid,
                      const TDimension &size, const TAffine &placement) {
  const ImageBuilderP builder =
      ImageManager::instance()->acquireBuilder(level.getImageId(fid));
  const auto *svg =
      dynamic_cast<const SvgRasterImageBuilder *>(builder.getPointer());
  if (!svg) return {};
  return svg->render(QSize(size.lx, size.ly),
                     QTransform(placement.a11, placement.a21, placement.a12,
                                placement.a22, placement.a13, placement.a23));
}

bool restoreRetainedLevel(TXshSvgLevel *level) {
  if (!level || !level->getScene()) return false;

  TFrameId from, to;
  getLoadingLevelRange(from, to);
  setLoadingLevelRange(TFrameId(1), TFrameId(0));
  ToonzScene *scene = level->getScene();
  const std::vector<SvgSourceFrame> sources =
      collectSourceFrames(scene, level->getPath());
  level->clearFrames();
  if (sources.empty()) return false;

  TPointD baseDpi = level->getSourceDpi();
  if (baseDpi.x <= 0.0 || baseDpi.y <= 0.0) {
    baseDpi = baseLevelDpi(scene);
    level->setSourceDpi(baseDpi);
  }

  level->setType(SVG_XSHLEVEL);
  // SVG colors belong to the source. Sharing the project raster palette
  // would rename it on import and make its edits dirty this read-only level.
  if (!level->getPalette()) {
    level->setPalette(new TPalette());
    level->getPalette()->setIsLocked(true);
  }

  bool firstFrame = true;
  for (const SvgSourceFrame &source : sources) {
    if (from <= to && (source.fid < from || to < source.fid)) continue;
    if (level->isFid(source.fid) ||
        !bindDisplayFrame(level, source, baseDpi, firstFrame)) {
      level->clearFrames();
      level->setType(SVG_XSHLEVEL);
      level->setIsReadOnly(true);
      level->setDirtyFlag(false);
      return false;
    }
    firstFrame = false;
  }

  if (firstFrame) return false;
  level->setRenumberTable();
  level->setType(SVG_XSHLEVEL);
  level->setIsReadOnly(true);
  level->setDirtyFlag(false);
  return true;
}

TXshLevel *loadRetainedLevel(ToonzScene *scene, const TFilePath &actualSvgPath,
                             const std::wstring &requestedName) {
  if (!scene || actualSvgPath.getType() != "svg") return nullptr;

  const std::wstring name =
      uniqueLevelName(scene, actualSvgPath, requestedName);

  auto level = std::make_unique<TXshSvgLevel>(name);
  level->setScene(scene);
  level->setPath(scene->codeFilePath(actualSvgPath), true);
  level->setSourceDpi(baseLevelDpi(scene));

  level->load();
  if (level->isEmpty() || !scene->getLevelSet()->insertLevel(level.get()))
    return nullptr;

  return level.release();
}

void saveRetainedCopy(TXshSvgLevel *level, const TFilePath &destinationPath) {
  if (!level || !level->getScene())
    throw TSystemException("Cannot save an SVG Level that is not in a scene.");

  ToonzScene *scene             = level->getScene();
  const TFilePath sourcePattern = scene->decodeFilePath(level->getPath());
  TFilePath destination         = scene->decodeFilePath(destinationPath);

  if (destination.getType().empty()) destination = destination.withType("svg");
  if (destination.getType() != "svg") {
    throw TSystemException(
        destination,
        "Retained SVG Levels can only be saved as SVG source copies. Choose "
        "an .svg filename.");
  }

  const std::vector<SvgSourceFrame> sources =
      collectSourceFrames(scene, sourcePattern);
  if (sources.empty()) {
    throw TSystemException(sourcePattern,
                           "The retained SVG source could not be found.");
  }

  const bool sequence = sourcePattern.isLevelName() || sources.size() > 1;
  if (sequence && !destination.isLevelName())
    destination = destination.withFrame();
  else if (!sequence && destination.isLevelName())
    destination = destination.withNoFrame();

  // Check the entire copy before replacing any file. A linked directory can
  // give a different name to the same source, including another frame.
  std::set<TFilePath> originals;
  for (const SvgSourceFrame &source : sources) {
    const QString path =
        QFileInfo(source.path.getQString()).canonicalFilePath();
    if (path.isEmpty())
      throw TSystemException(source.path, "Cannot resolve the SVG source.");
    originals.emplace(path);
  }

  std::vector<TFilePath> targets;
  for (const SvgSourceFrame &source : sources) {
    const TFilePath dst =
        sequence ? destination.withFrame(source.fid) : destination;
    const QString path = QFileInfo(dst.getQString()).canonicalFilePath();
    if (dst == source.path ||
        (!path.isEmpty() && originals.count(TFilePath(path))))
      throwReadOnlySource(dst);
    targets.push_back(dst);
  }

  if (!TSystem::touchParentDir(destination))
    throw TSystemException(destination,
                           "The destination folder could not be created.");
  for (std::size_t i = 0; i < sources.size(); ++i) {
    QFile input(sources[i].path.getQString());
    QSaveFile output(targets[i].getQString());
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
      throw TSystemException(targets[i], "Cannot open the SVG source or copy.");
    // Replace each destination only after the complete file has been copied.
    char buffer[32768];
    qint64 count;
    while ((count = input.read(buffer, sizeof(buffer))) > 0) {
      if (output.write(buffer, count) != count)
        throw TSystemException(targets[i], "Cannot write the SVG copy.");
    }
    if (count < 0 || !output.commit())
      throw TSystemException(targets[i], "Cannot finish the SVG copy.");
  }
}

}  // namespace SvgLevel
