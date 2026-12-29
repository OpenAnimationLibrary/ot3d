#include "modelproxybake.h"

#include "toonz/levelset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonzqt/gutil.h"
#include "tdoubleparam.h"
#include <QDir>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <algorithm>
#include <stdexcept>

namespace ModelProxyBake {

TXshLevelColumn *nativeModelTrack(TXshColumn *column) {
  auto *track = column ? column->getLevelColumn() : nullptr;
  // The playhead can be in a gap. All exposures share a column kind.
  int first, last;
  if (!track || !track->getRange(first, last)) return nullptr;
  const auto &level = track->getCell(first).m_level;
  return level && isNativeModelLevel(level->getType()) ? track : nullptr;
}

std::vector<int> modelColumns(TXsheet *sheet, const std::set<int> *selection) {
  std::vector<int> indices;
  if (!sheet) return indices;
  const int count = sheet->getColumnCount();
  for (int i = 0; i < count; ++i) {
    if (selection && !selection->count(i)) continue;
    if (nativeModelTrack(sheet->getColumn(i))) indices.push_back(i);
  }
  return indices;
}

std::vector<int> exposedRows(const TXshLevelColumn &source) {
  std::vector<int> rows;
  int first, last;
  if (!source.getRange(first, last)) return rows;
  for (int row = first; row <= last; ++row) {
    const auto &cell = source.getCell(row);
    if (cell.isEmpty()) continue;
    if (!isNativeModelLevel(cell.m_level->getType()))
      throw std::runtime_error("The column contains non-model drawings.");
    rows.push_back(row);
  }
  return rows;
}

Sequence::Sequence(const QString &parent, QString modelName,
                   const TLevelSet &cast) {
  if (!QDir::isAbsolutePath(parent) || !QDir().mkpath(parent))
    throw std::runtime_error("Could not create the raster level directory.");
  const QDir directory(parent);
  modelName.replace(QRegularExpression("[^\\p{L}\\p{N}_-]+"), "_");
  const QString base = modelName.left(60) + "Proxy";
  for (int i = 1; i < 10000; ++i) {
    m_name = i == 1 ? base : base + QString::number(i);
    if (cast.hasLevel(m_name.toStdWString()) || directory.exists(m_name))
      continue;
    if (!directory.mkdir(m_name)) break;
    m_folder = directory.filePath(m_name);
    return;
  }
  throw std::runtime_error("Could not reserve a new model proxy directory.");
}

Sequence::~Sequence() {
  for (const auto &file : m_pending) QFile::remove(file);
  if (!m_folder.isEmpty()) QDir().rmdir(m_folder);
}

void Sequence::keep() {
  m_pending.clear();
  m_folder.clear();
}

TFilePath Sequence::path() const {
  return TFilePath(QDir(m_folder).filePath(m_name + "..png"));
}

void Sequence::write(int row, const TRaster32P &raster, const TPointD &dpi) {
  if (!raster) throw std::runtime_error("Could not render the model.");
  const auto name = path().withFrame(TFrameId(row + 1)).getQString();
  QFile file(name);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
    throw std::runtime_error("Could not create a new proxy image.");
  m_pending.append(name);

  // The renderer uses bottom-up premultiplied pixels. QImage's PNG writer
  // converts premultiplied ARGB to straight alpha when encoding.
  raster->lock();
  auto image = rasterToQImage(raster, true, true);
  raster->unlock();
  image.setDotsPerMeterX(qRound(dpi.x / 0.0254));
  image.setDotsPerMeterY(qRound(dpi.y / 0.0254));
  if (!image.save(&file, "PNG") || !file.flush() ||
      file.error() != QFileDevice::NoError)
    throw std::runtime_error("Could not save a proxy image. Check disk space.");
}

Column::Column(TXsheet *sheet, int index, TXshSimpleLevel *level,
               const std::vector<int> &rows, const TPointD &dpi, bool show)
    : m_level(level)
    , m_baked(new TXshLevelColumn)
    , m_index(index)
    , m_cameraId(sheet->getStageObjectTree()->getCurrentCameraId())
    , m_pixelAspect(dpi.x / dpi.y)
    , m_show(show) {
  if (rows.empty()) throw std::invalid_argument("Empty model column.");
  auto *source = sheet->getColumn(index);
  m_camstand   = source->isCamstandVisible();
  m_preview    = source->isPreviewVisible();
  m_baked->setOpacity(source->getOpacity());
  m_baked->setColorFilterId(source->getColorFilterId());

  // Resolve source animation before inserting anything into the sheet. Redo
  // reuses these samples even if the active camera has since changed.
  auto *model  = sheet->getStageObject(TStageObjectId::ColumnId(index));
  auto *camera = sheet->getStageObject(m_cameraId);
  m_samples.reserve(rows.size());
  for (int row : rows) {
    if (!m_baked->setCell(row, TXshCell(level, TFrameId(row + 1))))
      throw std::runtime_error("Could not expose the baked drawings.");
    // A model's origin may cross the near plane while parts remain visible.
    m_samples.push_back({row,
                         std::min(999., model->getZ(row) - camera->getZ(row)),
                         model->getSO(row) - camera->getSO(row)});
  }
}

void Column::insert(TXsheet *sheet) const {
  m_baked->setCamstandVisible(m_show);
  m_baked->setPreviewVisible(m_show);
  sheet->insertColumn(m_index + 1, m_baked.getPointer());
  auto *target = sheet->getStageObject(TStageObjectId::ColumnId(m_index + 1));
  auto *camera = sheet->getStageObject(m_cameraId);

  // The camera view is already baked in. Follow its frame, retaining the
  // original stacking depth and canceling TStageObject::perspective's zoom.
  target->setParent(m_cameraId);
  target->setNoScaleZ(-camera->getGlobalNoScaleZ());
  target->getParam(TStageObject::T_ScaleY)->setDefaultValue(m_pixelAspect);
  const auto place = [&](auto channel, auto value) {
    auto *param        = target->getParam(channel);
    const double first = value(m_samples.front());
    if (std::all_of(m_samples.begin(), m_samples.end(),
                    [&](const Sample &s) { return value(s) == first; })) {
      param->setDefaultValue(first);
      return;
    }
    for (const auto &s : m_samples) param->setValue(s.row, value(s));
  };
  place(TStageObject::T_Z, [](const Sample &s) { return s.depth; });
  place(TStageObject::T_Scale,
        [](const Sample &s) { return 1. - s.depth / 1000.; });
  place(TStageObject::T_SO, [](const Sample &s) { return s.order; });
  if (m_show) {
    sheet->getColumn(m_index)->setCamstandVisible(false);
    sheet->getColumn(m_index)->setPreviewVisible(false);
  }
}

void Column::remove(TXsheet *sheet) const {
  sheet->removeColumn(m_index + 1);
  if (m_show) {
    sheet->getColumn(m_index)->setCamstandVisible(m_camstand);
    sheet->getColumn(m_index)->setPreviewVisible(m_preview);
  }
}

void Batch::add(TXsheet *sheet, int index, TXshSimpleLevel *level,
                const std::vector<int> &rows, const TPointD &dpi, bool show) {
  if (!m_columns.empty() && index <= m_columns.back().m_index)
    throw std::invalid_argument("Expected ascending model column indices.");
  m_columns.emplace_back(sheet, index, level, rows, dpi, show);
}

void Batch::insert(TXsheet *sheet, TLevelSet &cast) const {
  // Insert from right to left so earlier source indices remain valid.
  // Restore the successful suffix in reverse order if an insertion fails.
  auto first = m_columns.end();
  try {
    while (first != m_columns.begin()) {
      const auto &column = *(first - 1);
      auto *level        = column.m_level.getPointer();
      if (cast.hasLevel(level->getName()))
        throw std::runtime_error("A baked level name is already in use.");
      const int before = sheet->getColumnCount();
      cast.insertLevel(level);
      try {
        column.insert(sheet);
      } catch (...) {
        if (sheet->getColumnCount() > before) column.remove(sheet);
        cast.removeLevel(level);
        throw;
      }
      --first;
    }
  } catch (...) {
    for (; first != m_columns.end(); ++first) {
      first->remove(sheet);
      cast.removeLevel(first->m_level.getPointer());
    }
    throw;
  }
}

void Batch::remove(TXsheet *sheet, TLevelSet &cast) const {
  for (const auto &column : m_columns) {
    column.remove(sheet);
    cast.removeLevel(column.m_level.getPointer());
  }
}

int Batch::remap(int index, bool inserting) const {
  // Selections and the current column use indices. When undo removes a
  // selected raster, move its selection back to the corresponding model.
  if (inserting) {
    for (auto it = m_columns.rbegin(); it != m_columns.rend(); ++it)
      if (index > it->m_index) ++index;
  } else {
    for (const auto &column : m_columns)
      if (index > column.m_index) --index;
  }
  return index;
}

bool Batch::contains(TXshLevel *level) const {
  return std::any_of(
      m_columns.begin(), m_columns.end(),
      [&](const Column &col) { return col.m_level.getPointer() == level; });
}

int Batch::memorySize() const {
  size_t bytes = m_columns.size() * sizeof(Column);
  for (const auto &col : m_columns)
    bytes += col.m_samples.size() * (sizeof(TXshCell) + sizeof(Column::Sample));
  return int(bytes);
}

}  // namespace ModelProxyBake
