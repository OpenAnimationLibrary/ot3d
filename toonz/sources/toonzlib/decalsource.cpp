#include "toonz/decalsource.h"

#include "toonz/imagemanager.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshexrlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"

#include <cmath>
#include <limits>

namespace {
TXshSimpleLevel *drawingLevel(const TXshCell &cell) {
  auto *level = cell.getSimpleLevel();
  if (!level || level->getType() == META_XSHLEVEL ||
      !(level->getType() & LEVELCOLUMN_XSHLEVEL))
    return nullptr;
  // A deep source needs an explicit flattening choice, never an implicit
  // substitution of its preview for the original sample data.
  const auto *exr = dynamic_cast<TXshExrLevel *>(level);
  return exr && exr->isDeep() ? nullptr : level;
}
}  // namespace

bool DecalSource::canBind(const TXsheet &sheet, int column) {
  if (column < 0 || column >= sheet.getColumnCount()) return false;
  auto *track  = sheet.getColumn(column);
  auto *source = track ? track->getLevelColumn() : nullptr;
  if (!source) return false;
  // A mixed column can start with an unsupported drawing. Inspect only
  // level types here, never decode images while choosing a source.
  int first, last;
  source->getRange(first, last);
  for (int row = first; row <= last; ++row) {
    const auto &cell = source->getCell(row);
    if (!cell.isEmpty() && isNativeModelLevel(cell.m_level->getType()))
      return false;  // Model columns never mix with ordinary image levels.
    if (drawingLevel(cell)) return true;
  }
  return false;
}

DecalSource DecalSource::bind(TXsheet &sheet, int column) {
  if (!canBind(sheet, column)) return {};
  auto *object = sheet.getStageObject(TStageObjectId::ColumnId(column));
  return {object->getConstraintIdentity(), column};
}

int DecalSource::columnIndex(const TXsheet &sheet) const {
  const auto hint = columnHint >= 0 && columnHint < sheet.getColumnCount()
                        ? TStageObjectId::ColumnId(columnHint)
                        : TStageObjectId::NoneId;
  auto *object = sheet.getStageObjectTree()->findLinkedObject(hint, identity);
  if (!object || !object->getId().isColumn()) return -1;
  const int index = object->getId().getIndex();
  if (index < 0 || index >= sheet.getColumnCount()) return -1;
  auto *track     = sheet.getColumn(index);
  return track && track->getLevelColumn() ? index : -1;
}

DecalExposure DecalSource::resolve(const TXsheet &sheet, double frame) const {
  DecalExposure result;
  result.column = columnIndex(sheet);
  if (result.column < 0) return result;
  result.state = DecalExposure::State::Blank;
  if (!std::isfinite(frame) || frame < 0 ||
      frame > (std::numeric_limits<int>::max)())
    return result;
  const int row = static_cast<int>(std::floor(frame));
  result.cell   = sheet.getCell(row, result.column);
  if (result.cell.isEmpty()) return result;
  if (!sheet.getColumn(result.column)
           ->getLevelColumn()
           ->actionArtworkVisible(result.cell, frame))
    return result;

  result.state = DecalExposure::State::Unsupported;
  auto *level  = drawingLevel(result.cell);
  if (!level) return result;
  result.state = level->isFid(result.cell.m_frameId)
                     ? DecalExposure::State::Ready
                     : DecalExposure::State::MissingDrawing;
  return result;
}

DecalExposure DecalSource::read(const TXsheet &sheet, double frame) const {
  auto result = resolve(sheet, frame);
  if (result.state != DecalExposure::State::Ready) return result;
  auto *level = result.cell.getSimpleLevel();
  // Match the full-precision column loader. Never mark a shared drawing as
  // modified or replace its cached preview with a render-sized copy.
  const auto flags = ImageManager::dontPutInCache |
                     ImageManager::is64bitEnabled |
                     ImageManager::isFloatEnabled;
  auto image = level->getFullsampledFrame(result.cell.m_frameId, flags);
  if (!image) {
    result.state = DecalExposure::State::MissingDrawing;
    return result;
  }
  if (image->getType() == TImage::VECTOR) {
    auto *column = sheet.getColumn(result.column)->getLevelColumn();
    image        = column->vectorActionPose(result.cell, image, frame);
  }
  if (image->getType() == TImage::VECTOR ||
      image->getType() == TImage::TOONZ_RASTER) {
    auto *palette = image->getPalette();
    if (!palette) {
      result.state = DecalExposure::State::MissingDrawing;
      return result;
    }
    QMutexLocker lock(palette->mutex());
    if (palette->isAnimated()) {
      result.palette = palette->clone();
      result.palette->setFrame(static_cast<int>(std::floor(frame)));
    } else {
      result.palette = palette;
    }
  } else if (image->getType() != TImage::RASTER) {
    result.state = DecalExposure::State::Unsupported;
    return result;
  }
  result.image = image;
  return result;
}

bool DecalLayer::operator==(const DecalLayer &other) const {
  return source.identity == other.source.identity &&
         source.columnHint == other.source.columnHint &&
         enabled == other.enabled && opacity == other.opacity &&
         offset == other.offset && fixedRow == other.fixedRow;
}

double DecalLayer::sourceFrame(double localFrame) const {
  return fixedRow >= 0 ? fixedRow : localFrame + offset;
}

DecalExposure DecalLayer::read(const TXsheet &sheet, double localFrame) const {
  return source.read(sheet, sourceFrame(localFrame));
}
