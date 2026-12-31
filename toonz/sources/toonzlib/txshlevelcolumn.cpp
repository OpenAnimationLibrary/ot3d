

#include "toonz/txshlevelcolumn.h"
#include "amaction.h"
#include "ambones.h"
#include "amsculpt.h"
#include "historytypes.h"
#include "tundo.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/vectoraction.h"

// TnzLib includes
#include "toonz/txshsimplelevel.h"
#include "toonz/txshcell.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshleveltypes.h"

// TnzCore includes
#include "tstream.h"

// Qt includes
#include <QByteArray>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <limits>

#include <algorithm>
#include <atomic>
#include <optional>
#include <stdexcept>
#include <utility>

//-----------------------------------------------------------------------------

namespace {
TFrameId qstringToFrameId(const QString &str) {
  if (str.isEmpty() || str == "-1") {
    return TFrameId::EMPTY_FRAME;
  } else if (str == "-" || str == "-2") {
    return TFrameId::NO_FRAME;
  }

  QString regExpStr = QString("^%1$").arg(TFilePath::fidRegExpStr());
  QRegularExpression rx(regExpStr);
  QRegularExpressionMatch match = rx.match(str);

  if (!match.hasMatch()) {
    return TFrameId();
  }

  if (match.captured(2).isEmpty()) {
    return TFrameId(match.captured(1).toInt());
  } else {
    return TFrameId(match.captured(1).toInt(), match.captured(2));
  }
}
}  // namespace

//-----------------------------------------------------------------------------

//=============================================================================
// TXshLevelColumn

TXshLevelColumn::TXshLevelColumn()
    : m_fx(new TLevelColumnFx()), m_iconVisible(false) {
  m_fx->addRef();
  m_fx->setColumn(this);
}

//-----------------------------------------------------------------------------

TXshLevelColumn::~TXshLevelColumn() {
  m_fx->setColumn(nullptr);
  m_fx->release();
  m_fx = nullptr;
}

//-----------------------------------------------------------------------------

void TXshLevelColumn::setModelProxyEnabled(bool enabled) {
  m_modelProxyEnabled = enabled;
  if (enabled && !m_modelProxyId) refreshModelProxy();
}

void TXshLevelColumn::refreshModelProxy() {
  // Cache identities follow the column across moves and distinguish columns
  // exposing the same model with different animation.
  static std::uint64_t nextId = 1;
  m_modelProxyId              = nextId++;
  if (!nextId) ++nextId;
}

//-----------------------------------------------------------------------------

TXshColumn::ColumnType TXshLevelColumn::getColumnType() const {
  return ColumnType::eLevelType;
}

//----------------------------------------------------------------------------

bool TXshLevelColumn::canSetCell(const TXshCell &cell) const {
  if (cell.isEmpty()) {
    return true;
  }

  if (!isEmpty()) {
    int first, last;
    getRange(first, last);
    if (nativeModelColumnKind(getCell(first).m_level->getType()) !=
        nativeModelColumnKind(cell.m_level->getType()))
      return false;
  }
  if (isNativeModelLevel(cell.m_level->getType())) return true;
  TXshSimpleLevel *sl = cell.getSimpleLevel();
  if (sl) {
    return (sl->getType() & LEVELCOLUMN_XSHLEVEL) != 0;
  }

  return cell.getChildLevel() != nullptr;
}

//-----------------------------------------------------------------------------

TLevelColumnFx *TXshLevelColumn::getLevelColumnFx() const { return m_fx; }

//-----------------------------------------------------------------------------

TFx *TXshLevelColumn::getFx() const { return m_fx; }

//-----------------------------------------------------------------------------

DecalLayers TXshLevelColumn::getDecalLayers() const {
  const auto layers = std::atomic_load(&m_decalLayers);
  return layers ? *layers : DecalLayers{};
}

void TXshLevelColumn::setDecalLayers(const DecalLayers &layers) {
  // Validate the whole stack before replacing anything. The linked column
  // may be missing or still loading, so never resolve links at this point.
  if (layers.size() > DecalLayer::MaxLayers)
    throw TException("Too many decal layers on a column.");
  for (const auto &layer : layers) {
    if (layer.source.identity.empty() || layer.source.identity.size() > 128 ||
        layer.source.columnHint < -1 || layer.opacity < 0 ||
        layer.opacity > 100 || layer.offset < -DecalLayer::MaxRow ||
        layer.offset > DecalLayer::MaxRow || layer.fixedRow < -1 ||
        layer.fixedRow > DecalLayer::MaxRow)
      throw TException("Invalid decal layer settings.");
  }

  std::shared_ptr<const DecalLayers> replacement;
  if (!layers.empty())
    replacement = std::make_shared<const DecalLayers>(layers);
  std::atomic_store(&m_decalLayers, std::move(replacement));
}

//-----------------------------------------------------------------------------

AMActionBinding TXshLevelColumn::getAMAction() const {
  const auto binding = std::atomic_load(&m_amAction);
  return binding ? *binding : AMActionBinding{};
}

void TXshLevelColumn::setAMAction(const AMActionBinding &binding) {
  if (binding.action &&
      (!binding.level || !binding.level->getAMLevel() || binding.startRow < 0 ||
       !binding.playback.valid(binding.action->duration)))
    throw TException("A:M action: invalid column attachment");
  std::shared_ptr<const AMActionBinding> replacement;
  if (binding.action)
    replacement = std::make_shared<const AMActionBinding>(binding);
  std::atomic_store(&m_amAction, std::move(replacement));
}

//-----------------------------------------------------------------------------

AMBoneBinding TXshLevelColumn::getAMBones() const {
  const auto binding = std::atomic_load(&m_amBones);
  return binding ? *binding : AMBoneBinding{};
}

void TXshLevelColumn::setAMBones(const AMBoneBinding &binding) {
  std::shared_ptr<const AMBoneBinding> replacement;
  if (binding.animation && !binding.animation->empty()) {
    if (!binding.level || !binding.level->getAMLevel())
      throw TException("A:M bones: invalid column attachment");
    replacement = std::make_shared<const AMBoneBinding>(binding);
  }
  std::atomic_store(&m_amBones, std::move(replacement));
}

//-----------------------------------------------------------------------------

AMSculptBinding TXshLevelColumn::getAMSculpt() const {
  const auto binding = std::atomic_load(&m_amSculpt);
  return binding ? *binding : AMSculptBinding{};
}

void TXshLevelColumn::setAMSculpt(const AMSculptBinding &binding) {
  std::shared_ptr<const AMSculptBinding> replacement;
  if (binding.action && !binding.action->keys.empty()) {
    // Models can load after their column. Check the actual source revision
    // when evaluating the pose so a missing or changed file preserves keys.
    if (!binding.level || !binding.level->getAMLevel() ||
        binding.revision.size() != 64 ||
        binding.revision.find_first_not_of("0123456789abcdef") !=
            std::string::npos)
      throw TException("A:M sculpt: invalid column attachment");
    replacement = std::make_shared<const AMSculptBinding>(binding);
  }
  std::atomic_store(&m_amSculpt, std::move(replacement));
}

//-----------------------------------------------------------------------------

struct VectorActionPreview {
  std::uint64_t revision;
  int row;
  TImageP image;
};

bool VectorActionBinding::matches(const TXshCell &cell) const {
  return action && level == cell.m_level && fid == cell.m_frameId;
}

std::vector<VectorActionLayer> VectorActionBinding::layers() const {
  if (!action) return {};
  auto ordered = others;
  ordered.insert(
      ordered.begin() + activeIndex(),
      VectorActionLayer{path, startRow, action, playback, instanceId});
  return ordered;
}

void VectorActionBinding::setLayers(
    const std::vector<VectorActionLayer> &ordered, int active) {
  if (ordered.empty()) {
    *this = VectorActionBinding{};
    return;
  }
  if (active < 0 || active >= int(ordered.size()))
    throw TException("Invalid active vector Action layer.");
  const auto &selected = ordered[active];
  path                 = selected.path;
  startRow             = selected.startRow;
  action               = selected.action;
  playback             = selected.playback;
  instanceId           = selected.instanceId;
  position             = active;
  others               = ordered;
  others.erase(others.begin() + active);
}

namespace {
// Assign once, before capturing undo state. Changing the edit target, timing,
// order or file name must never transfer a companion to a different instance.
void ensureInstances(VectorActionBinding &binding) {
  if (!binding.action) return;
  QSet<QUuid> seen;
  const auto add = [&](QUuid &id) {
    if (id.isNull()) id = QUuid::createUuid();
    if (seen.contains(id))
      throw TException("Duplicate Vector Action instance.");
    seen.insert(id);
  };
  add(binding.instanceId);
  for (auto &other : binding.others) add(other.instanceId);
}

bool anySolo(const VectorActionBinding &binding) {
  if (binding.playback.solo && binding.playback.enabled(false)) return true;
  return std::any_of(binding.others.begin(), binding.others.end(),
                     [](const VectorActionLayer &layer) {
                       return layer.playback.solo &&
                              layer.playback.enabled(false);
                     });
}
}  // namespace

bool VectorActionBinding::activeEnabled() const {
  return action && playback.enabled(anySolo(*this));
}

std::vector<TimedVectorAction> VectorActionBinding::timedActions(
    const TXsheet *sheet, double frame) const {
  if (!action) return {};
  const bool solo = anySolo(*this);
  std::vector<TimedVectorAction> result;
  result.reserve(others.size() + 1);
  const auto append = [&](const auto &layer) {
    const auto &settings = layer.playback;
    const auto local     = settings.localFrame(frame - layer.startRow);
    const auto time      = settings.enabled(solo) && local >= 0
                               ? vectorActionTime(sheet, 0, local)
                               : -1.0;
    result.push_back({layer.action.get(), time, settings});
  };
  for (int i = 0; i <= int(others.size()); ++i) {
    if (i == activeIndex()) append(*this);
    if (i < int(others.size())) append(others[i]);
  }
  return result;
}

VectorActionBinding TXshLevelColumn::getVectorAction() const {
  const auto binding = std::atomic_load(&m_vectorAction);
  return binding ? *binding : VectorActionBinding{};
}

void TXshLevelColumn::setVectorAction(const VectorActionBinding &binding) {
  static std::atomic<std::uint64_t> nextRevision{1};
  std::shared_ptr<const VectorActionBinding> replacement;
  if (binding.action) {
    if (!binding.level || binding.level->getType() != PLI_XSHLEVEL ||
        binding.startRow < 0 || !binding.playback.valid() ||
        binding.position < -1 || binding.position > int(binding.others.size()))
      throw TException("Invalid vector Action attachment.");
    for (const auto &layer : binding.others)
      if (!layer.action || layer.startRow < 0 || !layer.playback.valid())
        throw TException("Invalid vector Action layer.");
    auto revised     = binding;
    ensureInstances(revised);
    revised.revision = nextRevision++;
    replacement =
        std::make_shared<const VectorActionBinding>(std::move(revised));
  }
  std::atomic_store(&m_vectorAction, std::move(replacement));
}

VectorActionArtwork TXshLevelColumn::getActionArtwork() const {
  const auto link = std::atomic_load(&m_actionArtwork);
  return link ? *link : VectorActionArtwork{};
}

void TXshLevelColumn::setActionArtwork(const VectorActionArtwork &link) {
  std::shared_ptr<const VectorActionArtwork> replacement;
  if (link.level) {
    if (link.level->getType() != PLI_XSHLEVEL || link.instanceId.isNull() ||
        link.owner.identity.empty() || link.owner.identity.size() > 128 ||
        link.owner.columnHint < -1 || link.first < 0 ||
        link.last < link.first || link.last > DecalLayer::MaxRow)
      throw TException("Invalid Vector Action artwork link.");
    replacement = std::make_shared<const VectorActionArtwork>(link);
  }
  std::atomic_store(&m_actionArtwork, std::move(replacement));
}

bool TXshLevelColumn::actionArtworkVisible(const TXshCell &cell,
                                           double frame) const {
  const auto link = std::atomic_load(&m_actionArtwork);
  if (!link || link->level != cell.m_level || link->fid != cell.m_frameId)
    return true;
  auto *sheet = getXsheet();
  if (!sheet || !std::isfinite(frame) || frame < 0 ||
      frame > (std::numeric_limits<int>::max)())
    return false;
  const int index = link->owner.columnIndex(*sheet);
  if (index < 0) return false;
  const auto *owner = sheet->getColumn(index)->getLevelColumn();
  // Read timing only. Never recurse into another linked drawing or fetch
  // the owner's image from the render thread.
  if (!owner || owner == this || std::atomic_load(&owner->m_actionArtwork))
    return false;
  const auto binding = std::atomic_load(&owner->m_vectorAction);
  if (!binding || !binding->matches(sheet->getCell(int(frame), index)))
    return false;
  const auto visible = [&](const auto &layer) {
    const auto &settings = layer.playback;
    const double local   = settings.localFrame(frame - layer.startRow);
    return settings.enabled(anySolo(*binding)) && local >= link->first &&
           local < link->last + 1;
  };
  if (binding->instanceId == link->instanceId) return visible(*binding);
  for (const auto &layer : binding->others)
    if (layer.instanceId == link->instanceId) return visible(layer);
  return false;
}

// Called once per committed edit, including undo and redo. Preview samples,
// scene reads and render-time evaluations never invoke a file writer.
void TXshLevelColumn::applyVectorActionEdit(
    const VectorActionBinding &binding) {
  const auto previous = getVectorAction();
  setVectorAction(binding);
  if (m_actionWriters.empty()) return;
  if (!binding.action || previous.level != binding.level ||
      previous.fid != binding.fid) {
    m_actionWriters.clear();
    return;
  }
  // Switching targets must never write one Action into another file.
  for (auto it = m_actionWriters.begin(); it != m_actionWriters.end();) {
    bool retained = it->first == binding.path;
    for (const auto &layer : binding.others)
      if (layer.path == it->first) retained = true;
    if (!retained)
      it = m_actionWriters.erase(it);
    else
      ++it;
  }
  if (previous.path != binding.path || previous.action == binding.action)
    return;
  auto writer = m_actionWriters.find(binding.path);
  if (writer != m_actionWriters.end() && !writer->second(*binding.action))
    m_actionWriters.erase(writer);
}

TImageP TXshLevelColumn::vectorActionPose(const TXshCell &cell,
                                          const TImageP &image,
                                          double frame) const {
  const auto binding = getVectorAction();
  if (!binding.matches(cell)) return image;
  return VectorAction::poseStack(TVectorImageP(image),
                                 binding.timedActions(getXsheet(), frame));
}

void TXshLevelColumn::setVectorActionPreview(std::uint64_t revision, int row,
                                             const TImageP &image) {
  std::shared_ptr<const VectorActionPreview> preview;
  if (image)
    preview = std::make_shared<const VectorActionPreview>(
        VectorActionPreview{revision, row, image});
  std::atomic_store(&m_vectorActionPreview, std::move(preview));
}

TImageP TXshLevelColumn::vectorActionPreview(const VectorActionBinding &binding,
                                             int row) const {
  const auto preview = std::atomic_load(&m_vectorActionPreview);
  return preview && preview->revision == binding.revision && preview->row == row
             ? preview->image
             : TImageP();
}

namespace {
class VectorActionUndo final : public TUndo {
  TXshLevelColumnP m_column;
  TSceneHandle *m_sceneHandle;
  TXsheetHandle *m_xsheetHandle;
  ToonzScene *m_scene;
  VectorActionBinding m_before, m_after;
  QString m_label;

  void apply(const VectorActionBinding &binding) const {
    const int index = m_column->getIndex();
    auto *sheet     = m_column->getXsheet();
    if (m_sceneHandle->getScene() != m_scene || !sheet || index < 0 ||
        sheet->getColumn(index) != m_column.getPointer())
      return;
    m_column->applyVectorActionEdit(binding);
    m_sceneHandle->notifySceneChanged();
    m_xsheetHandle->notifyXsheetChanged();
  }

public:
  VectorActionUndo(TXshLevelColumn *column, const VectorActionBinding &binding,
                   TSceneHandle *sceneHandle, TXsheetHandle *xsheetHandle,
                   const QString &label)
      : m_column(column)
      , m_sceneHandle(sceneHandle)
      , m_xsheetHandle(xsheetHandle)
      , m_scene(sceneHandle->getScene())
      , m_before(column->getVectorAction())
      , m_after(binding)
      , m_label(label) {
    ensureInstances(m_after);
  }

  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  int getSize() const override {
    std::size_t bytes = sizeof(*this);
    for (const auto &binding : {m_before, m_after}) {
      if (!binding.action) continue;
      bytes += binding.action->topology.size() * sizeof(int);
      bytes += binding.action->strokeIds.size() * sizeof(QUuid);
      for (const auto &ids : binding.action->pointIds)
        bytes += sizeof(ids) + ids.size() * sizeof(QUuid);
      bytes += binding.action->remaps.size() *
               (sizeof(VectorAction::Point) + sizeof(VectorAction::Target) +
                4 * sizeof(void *));
      for (const auto &track : binding.action->channels)
        bytes += sizeof(track) + 4 * sizeof(void *) +
                 track.second.size() * (sizeof(VectorAction::Keys::value_type) +
                                        4 * sizeof(void *));
    }
    return int(bytes);
  }
  QString getHistoryString() override { return m_label; }
  int getHistoryType() override { return HistoryType::Xsheet; }
};
}  // namespace

void changeVectorActionBinding(TXshLevelColumn *column,
                               const VectorActionBinding &binding,
                               TSceneHandle *sceneHandle,
                               TXsheetHandle *xsheetHandle,
                               const QString &label) {
  auto undo = std::make_unique<VectorActionUndo>(column, binding, sceneHandle,
                                                 xsheetHandle, label);
  undo->redo();
  TUndoManager::manager()->add(undo.release());
}

//-----------------------------------------------------------------------------

TXshColumn *TXshLevelColumn::clone() const {
  TXshLevelColumn *column = new TXshLevelColumn;
  column->setStatusWord(getStatusWord());
  column->setOpacity(getOpacity());
  column->m_cells = m_cells;
  column->m_first = m_first;
  column->setColorTag(getColorTag());
  column->setColorFilterId(getColorFilterId());
  column->setAMAction(getAMAction());
  column->setAMBones(getAMBones());
  column->setAMSculpt(getAMSculpt());
  column->setVectorAction(getVectorAction());
  column->setActionArtwork(getActionArtwork());
  column->setDecalLayers(getDecalLayers());

  return column;
}

//-----------------------------------------------------------------------------

void TXshLevelColumn::loadData(TIStream &is) {
  m_modelProxyEnabled = false;
  m_modelProxyId      = 0;
  VectorActionBinding stack;
  std::optional<otam::ActionPlayback> playback;
  VectorActionArtwork artwork;
  DecalLayers decals;
  std::string tagName;
  while (is.openChild(tagName)) {
    if (tagName == "status") {
      int status = 0;
      is >> status;
      setStatusWord(status);
      if ((status & eCamstandTransparent43) != 0) {
        setOpacity(128);
        status = status & ~eCamstandTransparent43;
      }
    } else if (tagName == "camerastand_opacity") {
      int opacity = 0;
      is >> opacity;
      setOpacity(static_cast<UCHAR>(opacity));
    } else if (tagName == "filter_color_id") {
      int id = 0;
      is >> id;
      setColorFilterId(id);
    } else if (tagName == "cells") {
      while (is.openChild(tagName)) {
        if (tagName == "cell") {
          TPersist *p = nullptr;
          std::string str;
          int row = 1, rowCount = 1, increment = 0;
          TFilePath path;
          is >> row >> rowCount >> p >> str >> increment;

          TFrameId fid = qstringToFrameId(QString::fromStdString(str));
          assert((fid.getLetter().isEmpty() && rowCount >= 0) ||
                 (!fid.getLetter().isEmpty() && rowCount == 1));

          TXshLevel *xshLevel = dynamic_cast<TXshLevel *>(p);
          if (xshLevel) {
            int fidNumber = fid.getNumber();
            for (int i = 0; i < rowCount; i++) {
              TXshCell cell(xshLevel, fid);
              setCell(row++, cell);
              // rowCount > 1 => fid has no letter.
              fidNumber += increment;
              fid = TFrameId(fidNumber);
            }
          }
        } else {
          throw TException("TXshLevelColumn, unknown tag(2): " + tagName);
        }
        is.closeChild();
      }
    } else if (tagName == "decalLayer") {
      if (decals.size() >= DecalLayer::MaxLayers)
        throw TException("Too many decal layers on a column.");
      DecalLayer layer;
      int enabled = 0;
      is >> layer.source.columnHint >> enabled >> layer.opacity >>
          layer.offset >> layer.fixedRow;
      if (!is || (enabled != 0 && enabled != 1))
        throw TException("Invalid decal layer.");
      if (is.matchEndTag() || !is)
        throw TException("Missing decal source identity.");
      is >> layer.source.identity;
      layer.enabled = enabled != 0;
      decals.push_back(std::move(layer));
    } else if (tagName == "vectorActionArtwork") {
      if (artwork.level)
        throw TException("Duplicate Vector Action artwork link.");
      TPersist *persist = nullptr;
      std::string fid, instance;
      is >> persist >> fid >> artwork.owner.columnHint >>
          artwork.owner.identity >> instance >> artwork.first >> artwork.last;
      artwork.level      = dynamic_cast<TXshLevel *>(persist);
      artwork.fid        = qstringToFrameId(QString::fromStdString(fid));
      artwork.instanceId = QUuid(QString::fromStdString(instance));
      if (!is || !artwork.level)
        throw TException("Invalid Vector Action artwork.");
    } else if (tagName == "vectorAction" || tagName == "vectorActionLayer") {
      if (tagName == "vectorAction" && stack.action)
        throw TException("Duplicate vector Action attachment.");
      TPersist *persist = nullptr;
      VectorActionBinding binding;
      const auto id = is.getTagAttribute("instance");
      if (!id.empty()) {
        binding.instanceId = QUuid(QString::fromStdString(id));
        if (binding.instanceId.isNull())
          throw TException("Invalid Vector Action instance.");
      }
      std::string fid, encoded;
      is >> persist >> fid >> binding.path >> binding.startRow >> encoded;
      if (encoded.size() > (VectorAction::MaxBytes + 2) / 3 * 4)
        throw TException("Vector Action exceeds the file size limit.");
      binding.level = dynamic_cast<TXshLevel *>(persist);
      binding.fid   = qstringToFrameId(QString::fromStdString(fid));
      const auto bytes =
          QByteArray::fromBase64(QByteArray::fromStdString(encoded),
                                 QByteArray::AbortOnBase64DecodingErrors);
      binding.action =
          std::make_shared<const VectorAction>(VectorAction::read(bytes));
      if (!is.eos()) {
        int mode = 0, mute = 0, solo = 0;
        auto &settings = binding.playback;
        is >> mode >> settings.influence >> settings.loopFrames >> mute >> solo;
        if (tagName == "vectorAction") is >> binding.position;
        settings.mode = static_cast<VectorActionMode>(mode);
        settings.mute = mute != 0;
        settings.solo = solo != 0;
        if (!is || !settings.valid() || (mute != 0 && mute != 1) ||
            (solo != 0 && solo != 1))
          throw TException("Invalid vector Action playback settings.");
      }
      if (tagName == "vectorAction") {
        stack = std::move(binding);
      } else {
        if (!stack.action || stack.level != binding.level ||
            stack.fid != binding.fid)
          throw TException("Vector Action layer has no matching drawing.");
        stack.others.push_back({binding.path, binding.startRow, binding.action,
                                binding.playback, binding.instanceId});
      }
    } else if (tagName == "amBoneAnimation") {
      if (getAMBones().animation)
        throw TException("A:M bones: duplicate column attachment");
      TPersist *persist = nullptr;
      std::string encoded;
      is >> persist >> encoded;
      auto *level = dynamic_cast<TXshLevel *>(persist);
      if (!level || !level->getAMLevel() ||
          encoded.size() > (otam::Limits().bytes + 2) / 3 * 4)
        throw TException("A:M bones: invalid column attachment");
      const auto bytes =
          QByteArray::fromBase64(QByteArray::fromStdString(encoded),
                                 QByteArray::AbortOnBase64DecodingErrors);
      try {
        setAMBones({TXshLevelP(level),
                    std::make_shared<const otam::BoneAnimation>(
                        otam::readBoneAnimation(bytes.toStdString()))});
      } catch (const std::runtime_error &e) {
        throw TException(e.what());
      }
    } else if (tagName == "amSculptAction") {
      if (getAMSculpt().action)
        throw TException("A:M sculpt: duplicate column attachment");
      TPersist *persist = nullptr;
      AMSculptBinding binding;
      std::string encoded;
      is >> persist >> binding.revision >> encoded;
      binding.level = dynamic_cast<TXshLevel *>(persist);
      if (encoded.size() > (otam::Limits().bytes + 2) / 3 * 4)
        throw TException("A:M sculpt: action exceeds the file size limit");
      const auto bytes =
          QByteArray::fromBase64(QByteArray::fromStdString(encoded),
                                 QByteArray::AbortOnBase64DecodingErrors);
      if (bytes.isEmpty())
        throw TException("A:M sculpt: invalid encoded action");
      try {
        binding.action = std::make_shared<const otam::SculptAction>(
            otam::readSculptAction(bytes.toStdString()));
      } catch (const std::runtime_error &e) {
        throw TException(e.what());
      }
      setAMSculpt(binding);
    } else if (tagName == "amActionPlayback") {
      if (playback) throw TException("Duplicate A:M Action playback settings");
      auto &p = playback.emplace();
      QString first, last;
      int hold = -1;
      is >> first >> last >> p.span >> p.repeat >> hold;
      bool validFirst, validLast;
      p.cropIn  = first.toLongLong(&validFirst);
      p.cropOut = last.toLongLong(&validLast);
      if (!validFirst || !validLast || (hold != 0 && hold != 1))
        throw TException("Invalid A:M Action playback settings");
      p.holdLast = hold != 0;
    } else if (tagName == "amAction") {
      if (getAMAction().action)
        throw TException("A:M action: duplicate column attachment");
      TPersist *persist = nullptr;
      AMActionBinding binding;
      std::string encoded;
      is >> persist >> binding.path >> binding.startRow >> encoded;
      auto *level = dynamic_cast<TXshLevel *>(persist);
      if (!level || !level->getAMLevel() || binding.startRow < 0 ||
          encoded.size() > (otam::Limits().bytes + 2) / 3 * 4)
        throw TException("A:M action: invalid column attachment");
      const auto bytes =
          QByteArray::fromBase64(QByteArray::fromStdString(encoded),
                                 QByteArray::AbortOnBase64DecodingErrors);
      try {
        binding.action = std::make_shared<const otam::Action>(
            otam::parseAction(bytes.toStdString()));
      } catch (const std::runtime_error &e) {
        throw TException(e.what());
      }
      binding.level = level;
      setAMAction(binding);
    } else if (tagName == "fx") {
      TPersist *p = nullptr;
      is >> p;
      if (TLevelColumnFx *lcf = dynamic_cast<TLevelColumnFx *>(p)) {
        lcf->addRef();
        if (m_fx) {
          m_fx->release();
        }
        m_fx = lcf;
        lcf->setColumn(this);
      }
    } else if (tagName ==
               "fxnodes") {  // For compatibility with 1.x and earlier
      TFxSet fxSet;
      fxSet.loadData(is);
    } else if (loadCellMarks(tagName, is)) {
      // Do nothing
    } else {
      throw TException("TXshLevelColumn, unknown tag: " + tagName);
    }
    is.closeChild();
  }
  if (playback) {
    auto binding = getAMAction();
    if (!binding.action)
      throw TException("Missing A:M Action for playback settings");
    binding.playback = *playback;
    setAMAction(binding);
  }
  setDecalLayers(decals);
  setActionArtwork(artwork);
  if (stack.action) setVectorAction(stack);
}

//-----------------------------------------------------------------------------

void TXshLevelColumn::saveData(TOStream &os) {
  os.child("status") << getStatusWord();

  if (getOpacity() < 255) {
    os.child("camerastand_opacity") << static_cast<int>(getOpacity());
  }

  if (getColorFilterId() != 0) {
    os.child("filter_color_id") << static_cast<int>(getColorFilterId());
  }

  int r0 = 0, r1 = 0;
  if (getRange(r0, r1)) {
    os.openChild("cells");
    for (int r = r0; r <= r1; r++) {
      TXshCell cell = getCell(r);
      if (cell.isEmpty()) {
        continue;
      }

      TFrameId fid = cell.m_frameId;
      int n = 1, inc = 0, dr = fid.getNumber();

      // If fid has no letter, save more than one cell and its increment;
      // otherwise save one cell.
      if (r < r1 && fid.getLetter().isEmpty()) {
        TXshCell cell2 = getCell(r + 1);
        TFrameId fid2  = cell2.m_frameId;
        if (cell2.m_level.getPointer() == cell.m_level.getPointer() &&
            fid2.getLetter().isEmpty()) {
          inc = cell2.m_frameId.getNumber() - dr;
          n++;
          for (;;) {
            if (r + n > r1) {
              break;
            }
            cell2         = getCell(r + n);
            TFrameId fid2 = cell2.m_frameId;
            if (cell2.m_level.getPointer() != cell.m_level.getPointer() ||
                !fid2.getLetter().isEmpty()) {
              break;
            }
            if (fid2.getNumber() != dr + n * inc) {
              break;
            }
            n++;
          }
        }
      }

      os.child("cell") << r << n << cell.m_level.getPointer() << fid.expand()
                       << inc;
      r += n - 1;
    }
    os.closeChild();
  }

  for (const auto &layer : getDecalLayers()) {
    os.child("decalLayer") << layer.source.columnHint << int(layer.enabled)
                           << layer.opacity << layer.offset << layer.fixedRow
                           << layer.source.identity;
  }

  const auto binding = getAMAction();
  if (binding.action) {
    const auto bytes =
        QByteArray::fromStdString(otam::writeAction(*binding.action));
    // Keep the native ACTIONFILE payload separate from the scene's tags.
    os.child("amAction") << binding.level.getPointer() << binding.path
                         << binding.startRow << bytes.toBase64().toStdString();
    // Default columns retain the original scene format. Store source times
    // as integer tick strings rather than rounded floating point values.
    const auto &p = binding.playback;
    if (!(p == otam::ActionPlayback{}))
      os.child("amActionPlayback") << QString::number(qlonglong(p.cropIn))
                                   << QString::number(qlonglong(p.cropOut))
                                   << p.span << p.repeat << int(p.holdLast);
  }

  const auto bones = getAMBones();
  if (bones.animation) {
    const auto bytes =
        QByteArray::fromStdString(otam::writeBoneAnimation(*bones.animation));
    os.child("amBoneAnimation")
        << bones.level.getPointer() << bytes.toBase64().toStdString();
  }

  const auto sculpt = getAMSculpt();
  if (sculpt.action) {
    const auto bytes =
        QByteArray::fromStdString(otam::writeSculptAction(*sculpt.action));
    os.child("amSculptAction") << sculpt.level.getPointer() << sculpt.revision
                               << bytes.toBase64().toStdString();
  }

  const auto artwork = getActionArtwork();
  if (artwork.level) {
    os.child("vectorActionArtwork")
        << artwork.level.getPointer() << artwork.fid.expand()
        << artwork.owner.columnHint << artwork.owner.identity
        << artwork.instanceId.toString(QUuid::WithoutBraces).toStdString()
        << artwork.first << artwork.last;
  }

  const auto vectorBinding = getVectorAction();
  if (vectorBinding.action) {
    const auto save = [&](const auto &layer, bool active) {
      os.openChild(
          active ? "vectorAction" : "vectorActionLayer",
          {{"instance",
            layer.instanceId.toString(QUuid::WithoutBraces).toStdString()}});
      os << vectorBinding.level.getPointer() << vectorBinding.fid.expand()
         << layer.path << layer.startRow
         << layer.action->write().toBase64().toStdString();
      const auto &settings = layer.playback;
      // Keep the legacy record for default playback and ordering.
      if (!(settings == VectorActionPlayback{}) ||
          (active &&
           vectorBinding.activeIndex() != int(vectorBinding.others.size()))) {
        os << int(settings.mode) << settings.influence << settings.loopFrames
           << int(settings.mute) << int(settings.solo);
        if (active) os << vectorBinding.activeIndex();
      }
      os.closeChild();
    };
    save(vectorBinding, true);
    for (const auto &layer : vectorBinding.others) save(layer, false);
  }

  os.child("fx") << m_fx;

  // Save cell marks
  saveCellMarks(os);
}

//-----------------------------------------------------------------------------
// Used in TCellData::getNumbers
// reservedLevel can be nonzero if the preferences option
// "LinkColumnNameWithLevel" is ON and the column name is the same as some level
// in the scene cast.
bool TXshLevelColumn::setNumbers(int row, int rowCount, const TXshCell cells[],
                                 TXshLevel *reservedLevel) {
  if (m_cells.empty() && !reservedLevel) {
    return false;
  }

  // Check availability.
  // - if source cells are all empty, do nothing
  // - also, if source or target cells contain NO_FRAME, do nothing
  bool isSrcAllEmpty = true;
  for (int i = 0; i < rowCount; i++) {
    // Checking target cells
    int currentTgtIndex = row + i - m_first;
    if (currentTgtIndex < static_cast<int>(m_cells.size())) {
      TXshCell tgtCell = m_cells[currentTgtIndex];
      if (!tgtCell.isEmpty() && tgtCell.m_frameId == TFrameId::NO_FRAME) {
        return false;
      }
    }

    // Checking source cells
    TXshCell srcCell = cells[i];
    if (!srcCell.isEmpty()) {
      if (srcCell.m_frameId == TFrameId::NO_FRAME) {
        return false;
      }
      isSrcAllEmpty = false;
    }
  }

  if (isSrcAllEmpty) {
    return false;
  }

  // Find a level to input.
  // If the first target cell is empty, search the upper cells, and lower cells
  // and use a level of first found occupied neighbor cell.
  TXshLevelP currentLevel = reservedLevel;
  int tmpIndex = std::min(row - m_first, static_cast<int>(m_cells.size()) - 1);

  // Search upper cells
  if (!currentLevel) {
    while (tmpIndex >= 0) {
      TXshCell tmpCell = m_cells[tmpIndex];
      if (!tmpCell.isEmpty() && tmpCell.m_frameId != TFrameId::NO_FRAME) {
        currentLevel = tmpCell.m_level;
        break;
      }
      tmpIndex--;
    }
  }

  // If not found any level in upper cells, then search the lower cells
  if (!currentLevel) {
    tmpIndex = std::max(row - m_first, 0);
    while (tmpIndex < static_cast<int>(m_cells.size())) {
      TXshCell tmpCell = m_cells[tmpIndex];
      if (!tmpCell.isEmpty() && tmpCell.m_frameId != TFrameId::NO_FRAME) {
        currentLevel = tmpCell.m_level;
        break;
      }
      tmpIndex++;
    }

    // In the case any level for input could not be found
    if (!currentLevel) {
      return false;
    }
  }

  // Resize the cell container
  int ra   = row;
  int rb   = row + rowCount - 1;
  int c_rb = m_first + static_cast<int>(m_cells.size()) - 1;

  if (row > c_rb) {
    int newCellCount = row - m_first + rowCount;
    m_cells.resize(newCellCount);
  } else if (row < m_first) {
    int delta = m_first - row;
    m_cells.insert(m_cells.begin(), delta, TXshCell());
    m_first = row;
  }

  if (rb > c_rb) {
    for (int i = 0; i < rb - c_rb; ++i) {
      m_cells.push_back(TXshCell());
    }
  }

  // Paste numbers
  for (int i = 0; i < rowCount; i++) {
    int dstIndex     = row - m_first + i;
    TXshCell dstCell = m_cells[dstIndex];
    TXshCell srcCell = cells[i];

    if (srcCell.isEmpty()) {
      m_cells[dstIndex] = TXshCell();
    } else {
      if (!dstCell.isEmpty()) {
        currentLevel = dstCell.m_level;
      }
      m_cells[dstIndex] = TXshCell(currentLevel, srcCell.m_frameId);
    }
  }

  // Update the cell container
  while (!m_cells.empty() && m_cells.back().isEmpty()) {
    m_cells.pop_back();
  }

  while (!m_cells.empty() && m_cells.front().isEmpty()) {
    m_cells.erase(m_cells.begin());
    m_first++;
  }

  if (m_cells.empty()) {
    m_first = 0;
  }

  return true;
}

//-----------------------------------------------------------------------------

PERSIST_IDENTIFIER(TXshLevelColumn, "levelColumn")
