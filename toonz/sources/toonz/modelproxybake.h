#pragma once

#include "toonz/tstageobjectid.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "traster.h"
#include <QStringList>
#include <vector>

class QWidget;
class TLevelSet;
class TXsheet;

void bakeModelProxyToLevel(QWidget *parent, int column);

namespace ModelProxyBake {

std::vector<int> exposedRows(const TXshLevelColumn &source);

// Reserve a fresh level directory. A canceled or failed bake removes only the
// files this operation created. Successful files belong to the user, even
// after undo, just like any imported PNG sequence.
class Sequence {
  QString m_folder, m_name;
  QStringList m_pending;

public:
  Sequence(const QString &parent, QString modelName, const TLevelSet &cast);
  ~Sequence();
  Sequence(const Sequence &)            = delete;
  Sequence &operator=(const Sequence &) = delete;

  TFilePath path() const;
  void write(int row, const TRaster32P &raster, const TPointD &dpi);
  void keep();
};

// An ordinary raster column, with a drawing for each exposed scene row.
// No model transform, rig or other source binding is copied to the drawing.
class Column {
  struct Sample {
    int row;
    double depth, order;
  };
  TXshLevelColumnP m_baked;
  int m_index;
  TStageObjectId m_cameraId;
  std::vector<Sample> m_samples;
  double m_pixelAspect;
  bool m_show, m_camstand, m_preview;

public:
  Column(TXsheet *sheet, int index, TXshSimpleLevel *level,
         const std::vector<int> &rows, const TPointD &dpi, bool show);
  void insert(TXsheet *sheet) const;
  void remove(TXsheet *sheet) const;
};

}  // namespace ModelProxyBake
