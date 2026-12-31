#pragma once

#ifndef TXSHLEVELCOLUMN_INCLUDED
#define TXSHLEVELCOLUMN_INCLUDED

#include "amaction.h"
#include "toonz/decalsource.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevel.h"
#include "toonz/vectoractionplayback.h"
#include "timage.h"

#include <QUuid>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <memory>

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

// Forward declarations
class TLevelColumnFx;
class TXshCell;
class TSceneHandle;
class TXsheetHandle;
struct VectorAction;
struct VectorActionPreview;

namespace otam {
struct BoneAnimation;
struct SculptAction;
}

struct AMActionBinding {
  TXshLevelP level;
  TFilePath path{};
  int startRow = 0;
  std::shared_ptr<const otam::Action> action;
  otam::ActionPlayback playback;
};

struct AMBoneBinding {
  TXshLevelP level;
  std::shared_ptr<const otam::BoneAnimation> animation;
};

// Scene-local surface keys target the CP IDs of one source revision.
struct AMSculptBinding {
  TXshLevelP level;
  std::string revision;
  std::shared_ptr<const otam::SculptAction> action;
};

// Scene-local visibility for one companion drawing. Timing is measured in
// inclusive zero-based frames of the owning Action instance.
struct VectorActionArtwork {
  DecalSource owner;
  QUuid instanceId;
  TXshLevelP level;
  TFrameId fid;
  int first = 0;
  int last  = 0;
};

// All layers share the level and drawing of their column binding.
struct VectorActionLayer {
  TFilePath path;
  int startRow = 0;
  std::shared_ptr<const VectorAction> action;
  VectorActionPlayback playback;
  QUuid instanceId;
};

struct VectorActionBinding {
  TXshLevelP level;
  TFrameId fid;
  TFilePath path{};
  int startRow = 0;
  std::shared_ptr<const VectorAction> action;
  std::uint64_t revision = 0;
  // The existing path/startRow/action fields are the active editing target.
  std::vector<VectorActionLayer> others;
  VectorActionPlayback playback;
  // Legacy columns evaluated the active layer last (-1).
  int position = -1;
  QUuid instanceId;

  int activeIndex() const {
    return position < 0 ? int(others.size()) : position;
  }
  DVAPI std::vector<VectorActionLayer> layers() const;
  DVAPI void setLayers(const std::vector<VectorActionLayer> &ordered,
                       int active);
  DVAPI bool activeEnabled() const;
  // Pointers borrow this binding. Inactive entries keep their index with t < 0.
  DVAPI std::vector<TimedVectorAction> timedActions(const TXsheet *sheet,
                                                    double frame) const;

  DVAPI bool matches(const TXshCell &cell) const;
};

DVAPI void changeVectorActionBinding(TXshLevelColumn *column,
                                     const VectorActionBinding &binding,
                                     TSceneHandle *sceneHandle,
                                     TXsheetHandle *xsheetHandle,
                                     const QString &label);

//=============================================================================
//! The TXshLevelColumn class provides a column of levels in xsheet and allows
//! its management.
/*!
Inherits \b TXshCellColumn.

The class defines column of levels getLevelColumn(), more than \b TXshCellColumn
has a pointer to \b TLevelColumnFx getLevelColumnFx().

Note: Previously had an icon identification string for level icon management,
but it has been removed in the current implementation.
*/
//=============================================================================

class DVAPI TXshLevelColumn final : public TXshCellColumn {
  PERSIST_DECLARATION(TXshLevelColumn)

  TLevelColumnFx *m_fx;
  bool m_iconVisible;
  // Viewer preference for this column instance. Never serialized or cloned.
  bool m_modelProxyEnabled     = false;
  std::uint64_t m_modelProxyId = 0;
  std::shared_ptr<const AMActionBinding> m_amAction;
  std::shared_ptr<const AMBoneBinding> m_amBones;
  std::shared_ptr<const AMSculptBinding> m_amSculpt;
  // UI-thread only. Write permission never travels with the scene or a clone.
  std::map<TFilePath, std::function<bool(const VectorAction &)>>
      m_actionWriters;
  std::shared_ptr<const VectorActionBinding> m_vectorAction;
  std::shared_ptr<const VectorActionArtwork> m_actionArtwork;
  std::shared_ptr<const VectorActionPreview> m_vectorActionPreview;
  std::shared_ptr<const DecalLayers> m_decalLayers;

public:
  // Icon visibility management
  bool isIconVisible() const { return m_iconVisible; }
  void setIconVisible(bool visible) { m_iconVisible = visible; }

  // UI thread only. Zero displays the live model. Switching back can reuse
  // cached frames until explicitly refreshed.
  std::uint64_t modelProxyId() const {
    return m_modelProxyEnabled ? m_modelProxyId : 0;
  }
  void setModelProxyEnabled(bool enabled);
  void refreshModelProxy();

  // Construction/Destruction
  TXshLevelColumn();
  ~TXshLevelColumn() override;

  // Type information
  TXshColumn::ColumnType getColumnType() const override;

  // Cell validation
  bool canSetCell(const TXshCell &cell) const override;

  // Column type casting
  TXshLevelColumn *getLevelColumn() override { return this; }

  AMActionBinding getAMAction() const;
  void setAMAction(const AMActionBinding &binding);
  AMBoneBinding getAMBones() const;
  void setAMBones(const AMBoneBinding &binding);
  AMSculptBinding getAMSculpt() const;
  void setAMSculpt(const AMSculptBinding &binding);

  // Each column has its own links even when several expose the same model.
  DecalLayers getDecalLayers() const;
  void setDecalLayers(const DecalLayers &layers);

  bool autoSavesVectorAction() const {
    return m_actionWriters.count(getVectorAction().path) != 0;
  }
  void setVectorActionWriter(std::function<bool(const VectorAction &)> writer) {
    const auto binding = getVectorAction();
    if (writer && binding.action)
      m_actionWriters[binding.path] = std::move(writer);
    else
      m_actionWriters.erase(binding.path);
  }
  VectorActionArtwork getActionArtwork() const;
  void setActionArtwork(const VectorActionArtwork &link);
  bool actionArtworkVisible(const TXshCell &cell, double frame) const;
  void applyVectorActionEdit(const VectorActionBinding &binding);
  VectorActionBinding getVectorAction() const;
  void setVectorAction(const VectorActionBinding &binding);
  TImageP vectorActionPose(const TXshCell &cell, const TImageP &image,
                           double frame) const;
  void setVectorActionPreview(std::uint64_t revision, int row,
                              const TImageP &image);
  TImageP vectorActionPreview(const VectorActionBinding &binding,
                              int row) const;

  // Cloning
  TXshColumn *clone() const override;

  // Serialization
  void loadData(TIStream &is) override;
  void saveData(TOStream &os) override;

  // Effects access
  TLevelColumnFx *getLevelColumnFx() const;
  TFx *getFx() const override;

  // Cell operations
  // Used in TCellData::getNumbers
  // reservedLevel can be nonzero if the preferences option
  // "LinkColumnNameWithLevel" is ON and the column name is the same as some
  // level in the scene cast.
  bool setNumbers(int row, int rowCount, const TXshCell cells[],
                  TXshLevel *reservedLevel = nullptr);

  // Disable copying and moving
  TXshLevelColumn(const TXshLevelColumn &)            = delete;
  TXshLevelColumn &operator=(const TXshLevelColumn &) = delete;

  TXshLevelColumn(TXshLevelColumn &&)            = delete;
  TXshLevelColumn &operator=(TXshLevelColumn &&) = delete;

private:
  // Private helper methods if needed
};

#ifdef _WIN32
template class DV_EXPORT_API TSmartPointerT<TXshLevelColumn>;
#endif

// Smart pointer typedef for TXshLevelColumn
typedef TSmartPointerT<TXshLevelColumn> TXshLevelColumnP;

#endif  // TXSHLEVELCOLUMN_INCLUDED
