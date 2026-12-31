// SPDX-License-Identifier: BSD-3-Clause
#include "vectoractions.h"

#include "historytypes.h"
#include "tcurves.h"
#include "tstroke.h"
#include "toonz/preferences.h"
#include "texception.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/vectoraction.h"
#include "tpalette.h"
#include "tundo.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QSpinBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QMutexLocker>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
QString mixLabel(VectorActionMode mode) {
  switch (mode) {
  case VectorActionMode::Add:
    return QObject::tr("Add");
  case VectorActionMode::Replace:
    return QObject::tr("Replace");
  case VectorActionMode::Blend:
    return QObject::tr("Blend");
  case VectorActionMode::Subtract:
    return QObject::tr("Subtract");
  }
  return {};
}

// Every exposure retains a full drawing, even before the first key. Count
// curve data and length/parameter arrays without cloning the image. Fills
// and allocator overhead can make actual memory consumption higher.
double estimateBytes(const TVectorImageP &drawing,
                     const std::vector<int> &rows) {
  if (!drawing || rows.empty()) return 0;
  QMutexLocker lock(drawing->getMutex());
  double bytes = sizeof(TVectorImage);
  for (UINT i = 0; i < drawing->getStrokeCount(); ++i) {
    const auto *stroke = drawing->getStroke(i);
    bytes +=
        sizeof(TStroke) + sizeof(TStroke *) +
        stroke->getChunkCount() * (sizeof(TThickQuadratic) + sizeof(void *)) +
        stroke->getControlPointCount() * 2.0 * sizeof(double);
  }
  return bytes * rows.size() +
         (rows.back() - rows.front() + 1.0) * sizeof(TXshCell);
}

enum class Output { Bake, Artwork, ParentedArtwork };

// Append a separate column. Only baked poses are hidden, so the composite
// stays unchanged until the animator draws on the new artwork level.
class NewLevelUndo final : public TUndo {
  VectorActionsHandles m_handles;
  ToonzScene *m_scene;
  TXsheetP m_sheet;
  TXshSimpleLevelP m_level;
  TXshLevelColumnP m_output = new TXshLevelColumn;
  int m_index;
  int m_size;
  TXshLevelColumnP m_source;
  Output m_kind;

  void notify() const {
    m_handles.scene->notifyCastChange();
    m_handles.scene->notifySceneChanged();
    if (m_sheet.getPointer() == m_handles.sheet->getXsheet())
      m_handles.sheet->notifyXsheetChanged();
  }

public:
  NewLevelUndo(const VectorActionsHandles &handles, TXshLevelColumn *column,
               const TXshCell &cell, const std::vector<int> &rows,
               const TImageP &source, int size, Output kind)
      : m_handles(handles)
      , m_scene(handles.scene->getScene())
      , m_sheet(column->getXsheet())
      , m_index(m_sheet->getColumnCount())
      , m_size(size)
      , m_source(column)
      , m_kind(kind) {
    auto *original = cell.getSimpleLevel();
    const TVectorImageP drawing(source);
    if (!drawing || !original || !original->getPalette() || rows.empty())
      throw TException("The source drawing or palette is unavailable.");

    // Use the scene's collision checks, then detach the new level from the
    // cast while preparing the drawings. Redo reuses these same drawings.
    const bool bake = kind == Output::Bake;
    const auto name = original->getName() + (bake ? L"Baked" : L"Artwork");
    m_level = m_scene->createNewLevel(PLI_XSHLEVEL, name)->getSimpleLevel();
    m_scene->getLevelSet()->removeLevel(m_level.getPointer());
    m_level->clonePropertiesFrom(original);
    m_level->setPalette(original->getPalette()->clone());
    m_level->getPalette()->setPaletteName(m_level->getName());
    if (!bake) {
      // A single held drawing can be edited with the regular vector tools.
      m_level->setFrame(1, TVectorImageP(new TVectorImage));
      for (int row : rows)
        if (!m_output->setCell(row, TXshCell(m_level.getPointer(), 1)))
          throw TException("Could not expose the companion drawing.");
      return;
    }
    for (int row : rows) {
      auto pose = column->vectorActionPose(cell, source, row);
      if (!pose) throw TException("Could not sample the Vector Action.");
      if (pose == source) {
        // A muted layer or a zero offset can return the input itself.
        QMutexLocker lock(drawing->getMutex());
        pose = drawing->clone();
      }
      const TFrameId fid(row + 1);
      m_level->setFrame(fid, pose);
      if (!m_output->setCell(row, TXshCell(m_level.getPointer(), fid)))
        throw TException("Could not expose the baked vector drawing.");
    }
    m_output->setCamstandVisible(false);
    m_output->setPreviewVisible(false);
  }

  void undo() const override {
    if (m_handles.scene->getScene() != m_scene ||
        m_sheet->getColumn(m_index) != m_output.getPointer())
      return;
    if (m_handles.level->getLevel() == m_level.getPointer()) {
      m_handles.level->setLevel(nullptr);
      if (m_handles.frame->isEditingLevel())
        m_handles.frame->setFrame(m_handles.frame->getFrame());
    }
    if (m_handles.sheet->getXsheet() == m_sheet.getPointer() &&
        m_handles.column->getColumnIndex() == m_index)
      m_handles.column->setColumnIndex(m_source->getIndex());
    m_sheet->removeColumn(m_index);
    auto *cast = m_scene->getLevelSet();
    if (cast->getLevel(m_level->getName()) == m_level.getPointer())
      cast->removeLevel(m_level.getPointer());
    notify();
  }

  bool insert() const {
    const int index = m_source->getIndex();
    if (m_handles.scene->getScene() != m_scene || index < 0 ||
        m_sheet->getColumn(index) != m_source.getPointer() ||
        m_sheet->getColumnCount() != m_index)
      return false;
    auto *cast = m_scene->getLevelSet();
    if (cast->hasLevel(m_level->getName()) ||
        cast->hasLevel(*m_scene, m_level->getPath()))
      return false;
    cast->insertLevel(m_level.getPointer());
    try {
      m_sheet->insertColumn(m_index, m_output.getPointer());
      if (m_kind == Output::ParentedArtwork)
        m_sheet->getStageObject(TStageObjectId::ColumnId(m_index))
            ->setParent(TStageObjectId::ColumnId(index));
    } catch (...) {
      if (m_sheet->getColumn(m_index) == m_output.getPointer())
        m_sheet->removeColumn(m_index);
      cast->removeLevel(m_level.getPointer());
      return false;
    }
    notify();
    return true;
  }

  void redo() const override { insert(); }

  QString getHistoryString() override {
    return m_kind == Output::Bake ? QObject::tr("Bake Vector Actions")
                                  : QObject::tr("Create Companion Artwork");
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
  int getSize() const override { return m_size; }
};

class VectorActions final : public QWidget {
  VectorActionsHandles m_handles;
  QLabel *m_target        = new QLabel(this);
  QTreeWidget *m_list     = new QTreeWidget(this);
  QPushButton *m_menu     = new QPushButton(tr("Action…"), this);
  QPushButton *m_up       = new QPushButton(tr("Move Up"), this);
  QPushButton *m_down     = new QPushButton(tr("Move Down"), this);
  QPushButton *m_mute     = new QPushButton(tr("Mute"), this);
  QPushButton *m_solo     = new QPushButton(tr("Solo"), this);
  QPushButton *m_settings = new QPushButton(tr("Settings…"), this);
  QPushButton *m_bake     = new QPushButton(tr("Bake to Level"), this);
  QPushButton *m_base     = new QPushButton(tr("Edit Base"), this);
  QPushButton *m_current  = new QPushButton(tr("Edit Current Action"), this);
  QPushButton *m_create   = new QPushButton(tr("New Action…"), this);
  QPushButton *m_artwork  = new QPushButton(tr("Companion Artwork…"), this);
  QLabel *m_status        = new QLabel(this);
  TXshLevelColumnP m_column;
  TXshCell m_cell;
  int m_row                = -1;
  std::uint64_t m_revision = 0;

  TXshLevelColumn *currentColumn() const {
    auto *sheet     = m_handles.sheet->getXsheet();
    const int index = m_handles.column->getColumnIndex();
    if (!sheet || index < 0 || !m_handles.scene->getScene() ||
        sheet->getScene() != m_handles.scene->getScene())
      return nullptr;
    auto *column = sheet->getColumn(index);
    return column ? column->getLevelColumn() : nullptr;
  }

  bool editable(bool allowLevel = false) const {
    return m_column && currentColumn() == m_column.getPointer() &&
           !m_column->isLocked() && !m_handles.frame->isPlaying() &&
           (allowLevel || !m_handles.frame->isEditingLevel()) &&
           m_row == m_handles.frame->getFrame() &&
           m_cell == m_column->getCell(m_row) &&
           m_column->getVectorAction().revision == m_revision;
  }

  void refresh() {
    if (!isVisible()) return;
    m_row    = m_handles.frame->getFrame();
    m_column = currentColumn();
    m_cell   = m_column ? m_column->getCell(m_row) : TXshCell();
    if (!m_cell.m_level || m_cell.m_level->getType() != PLI_XSHLEVEL) {
      m_column = nullptr;
      m_cell   = TXshCell();
    }
    const auto binding =
        m_column ? m_column->getVectorAction() : VectorActionBinding{};
    m_revision       = binding.revision;
    const bool bound = binding.matches(m_cell);
    const auto layers =
        bound ? binding.layers() : std::vector<VectorActionLayer>{};
    const int active    = bound ? binding.activeIndex() : -1;
    const int count     = int(layers.size());
    const bool writable = editable();
    const bool canEdit  = writable && bound;
    m_target->setText(
        m_column ? tr("Col %1  /  %2  /  Drawing %3")
                       .arg(m_column->getIndex() + 1)
                       .arg(QString::fromStdWString(m_cell.m_level->getName()))
                       .arg(QString::fromStdString(
                           m_cell.m_frameId.expand(TFrameId::NO_PAD)))
                 : tr("Select an exposed vector drawing."));
    QSignalBlocker blocker(m_list);
    while (m_list->topLevelItemCount() > count)
      delete m_list->takeTopLevelItem(m_list->topLevelItemCount() - 1);
    for (int i = 0; i < count; ++i) {
      const auto &layer = layers[i];
      const auto &p     = layer.playback;
      auto *item        = m_list->topLevelItem(i);
      if (!item) item = new QTreeWidgetItem(m_list);
      const auto path = layer.path.getQString();
      item->setText(
          0, path.isEmpty() ? tr("Embedded") : QFileInfo(path).fileName());
      item->setToolTip(0, path);
      item->setText(1, QString::number(qint64(layer.startRow) + 1));
      item->setText(2,
                    p.loopFrames ? QString::number(p.loopFrames) : tr("Off"));
      item->setText(3, mixLabel(p.mode));
      item->setText(4, tr("%1%").arg(p.influence * 100));
      item->setText(5, p.mute ? tr("Muted") : p.solo ? tr("Solo") : QString());
    }
    m_list->setCurrentItem(bound ? m_list->topLevelItem(active) : nullptr);
    m_list->setEnabled(canEdit);
    m_menu->setEnabled(writable);
    m_up->setEnabled(canEdit && active > 0);
    m_down->setEnabled(canEdit && active + 1 < count);
    m_mute->setEnabled(canEdit);
    m_solo->setEnabled(canEdit);
    m_mute->setChecked(bound && binding.playback.mute);
    m_solo->setChecked(bound && binding.playback.solo);
    m_settings->setEnabled(canEdit);
    m_bake->setEnabled(canEdit);
    const bool base =
        m_handles.frame->isEditingLevel() && bound &&
        m_handles.level->getLevel() == m_cell.m_level.getPointer() &&
        m_handles.frame->getFid() == m_cell.m_frameId;
    m_base->setEnabled(canEdit && m_cell.getSimpleLevel() &&
                       !m_cell.getSimpleLevel()->isReadOnly() &&
                       m_cell.getSimpleLevel()->isFid(m_cell.m_frameId));
    m_current->setEnabled(canEdit || (base && editable(true)));
    m_create->setEnabled(writable);
    m_artwork->setEnabled(canEdit);
    QString note;
    if (m_handles.frame->isPlaying())
      note = tr("Stop playback to edit Actions.");
    else if (base)
      note =
          tr("Editing the base drawing affects every exposure. Return to Edit "
             "Current Action to animate points.");
    else if (m_handles.frame->isEditingLevel())
      note = tr("Return to the Xsheet to edit Actions.");
    else if (m_column && m_column->isLocked())
      note = tr("This column is locked.");
    else if (m_column && !bound)
      note =
          binding.action
              ? tr("The Actions in this column belong to a different drawing.")
              : tr("Use Action to create or load a Vector Action.");
    else if (bound && !binding.activeEnabled())
      note = tr(
          "The active layer is muted, excluded by Solo or has zero influence.");
    else if (bound && m_row < binding.startRow)
      note = tr("Key the active Action from frame %1.")
                 .arg(qint64(binding.startRow) + 1);
    else if (bound)
      note = tr("Layers play from top to bottom. Select a layer to edit it.");
    m_status->setText(note);
  }

  template <class Change>
  void edit(const QString &label, Change change) {
    if (!editable()) return refresh();
    auto binding = m_column->getVectorAction();
    if (!binding.matches(m_cell)) return refresh();
    auto layers = binding.layers();
    int active  = binding.activeIndex();
    if (!change(layers, active)) return refresh();
    binding.setLayers(layers, active);
    changeVectorActionBinding(m_column.getPointer(), binding, m_handles.scene,
                              m_handles.sheet, label);
  }

  void move(int step) {
    edit(tr("Move Vector Action"), [step](auto &layers, int &active) {
      if (active + step < 0 || active + step >= int(layers.size()))
        return false;
      std::swap(layers[active], layers[active + step]);
      active += step;
      return true;
    });
  }

  void editBase() {
    if (!editable() || !m_column->getVectorAction().matches(m_cell)) return;
    auto *level = m_cell.getSimpleLevel();
    if (!level || level->isReadOnly() || !level->isFid(m_cell.m_frameId))
      return;
    // Native Level mode shows the original without changing scene playback.
    m_handles.level->setLevel(level);
    m_handles.frame->setFrameIds(level->getFids());
    m_handles.frame->setFid(m_cell.m_frameId);
  }

  void editCurrent() {
    if (!editable(true) || !m_column->getVectorAction().matches(m_cell)) return;
    auto *frame = m_handles.frame;
    if (frame->isEditingLevel() &&
        (m_handles.level->getLevel() != m_cell.m_level.getPointer() ||
         frame->getFid() != m_cell.m_frameId))
      return;
    frame->setFrame(m_row);
    m_handles.editPoints();
  }

  std::vector<int> exposures() const {
    std::vector<int> rows;
    int first, last;
    if (m_column->getRange(first, last))
      for (int row = first; row <= last; ++row)
        if (m_column->getCell(row) == m_cell) rows.push_back(row);
    return rows;
  }

  void newLevel(Output kind) {
    if (!editable() || !m_column->getVectorAction().matches(m_cell)) return;
    auto rows = exposures();
    if (rows.empty()) return;
    const bool bake = kind == Output::Bake;
    if (!bake) {
      const auto column   = m_column;
      const auto revision = m_revision;
      const auto row      = m_row;
      QDialog dialog(this);
      dialog.setObjectName("companionDialog");
      dialog.setWindowTitle(tr("Companion Artwork"));
      QFormLayout form(&dialog);
      QLabel note(
          tr("Create one blank vector drawing on the matching exposures in "
             "this range. The exposure timing is copied once. Later changes to "
             "the Action will not retime the artwork."));
      note.setWordWrap(true);
      form.addRow(&note);
      QSpinBox start, end;
      start.setObjectName("artworkStart");
      end.setObjectName("artworkEnd");
      start.setRange(rows.front() + 1, rows.back() + 1);
      end.setRange(start.minimum(), start.maximum());
      end.setValue(end.maximum());
      connect(&start, qOverload<int>(&QSpinBox::valueChanged), &end,
              &QSpinBox::setMinimum);
      form.addRow(tr("First Frame"), &start);
      form.addRow(tr("Last Frame"), &end);
      QCheckBox follow(tr("Follow source column transforms"));
      follow.setObjectName("artworkFollow");
      follow.setChecked(true);
      follow.setToolTip(
          tr("Parent the new column to this one. Control point deformation "
             "stays separate."));
      form.addRow(&follow);
      QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
      form.addRow(&buttons);
      connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
      connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
      if (dialog.exec() != QDialog::Accepted || !editable() ||
          column != m_column || row != m_row || revision != m_revision ||
          rows != exposures())
        return;
      kind = follow.isChecked() ? Output::ParentedArtwork : Output::Artwork;
      const auto first =
          std::lower_bound(rows.begin(), rows.end(), start.value() - 1);
      const auto last = std::upper_bound(first, rows.end(), end.value() - 1);
      rows            = std::vector<int>(first, last);
      if (rows.empty()) {
        m_status->setText(
            tr("This range contains no exposures of the drawing."));
        return;
      }
    }
    try {
      const auto source = m_cell.getImage(false);
      const double bytes =
          sizeof(NewLevelUndo) +
          (bake ? estimateBytes(TVectorImageP(source), rows)
                : sizeof(TVectorImage) +
                      (rows.back() - rows.front() + 1.0) * sizeof(TXshCell));
      constexpr int MiB = 1024 * 1024;
      const int budget =
          std::max(1, Preferences::instance()->getUndoMemorySize()) * MiB;
      if (bake && bytes > std::min(budget, 128 * MiB)) {
        const auto column   = m_column;
        const auto revision = m_revision;
        const auto row      = m_row;
        if (QMessageBox::question(
                this, tr("Bake Vector Actions"),
                tr("Create %1 vector drawings? Estimated memory is %2 MiB plus "
                   "fills and temporary storage.")
                    .arg(int(rows.size()))
                    .arg(bytes / MiB, 0, 'f', 1),
                QMessageBox::Yes | QMessageBox::Cancel,
                QMessageBox::Cancel) != QMessageBox::Yes ||
            !editable() || m_column != column || m_row != row ||
            m_revision != revision || m_cell.getImage(false) != source)
          return;
        if (rows != exposures()) return;
      }
      constexpr int limit = (std::numeric_limits<int>::max)();
      auto undo           = std::make_unique<NewLevelUndo>(
          m_handles, m_column.getPointer(), m_cell, rows, source,
          int(std::min<double>(bytes, limit)), kind);
      if (!undo->insert())
        throw TException("Could not add the new vector column to this scene.");
      TUndoManager::manager()->add(undo.release());
      const int count = m_handles.sheet->getXsheet()->getColumnCount();
      if (bake) {
        m_status->setText(tr("Baked %1 drawing(s) into hidden column %2.")
                              .arg(int(rows.size()))
                              .arg(count));
      } else {
        m_handles.column->setColumnIndex(count - 1);
        m_handles.frame->setFrame(rows.front());
        m_status->setText(
            tr("Draw on the new companion level in column %1.").arg(count));
      }
    } catch (const TException &error) {
      m_status->setText(QString::fromStdWString(error.getMessage()));
    } catch (const std::exception &error) {
      m_status->setText(QString::fromUtf8(error.what()));
    }
  }

  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    refresh();
  }
  void hideEvent(QHideEvent *event) override {
    m_column = nullptr;
    m_cell   = TXshCell();
    QWidget::hideEvent(event);
  }

public:
  VectorActions(QWidget *parent, const VectorActionsHandles &handles)
      : QWidget(parent), m_handles(handles) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    auto *top = new QHBoxLayout;
    m_menu->setObjectName("actionMenu");
    m_target->setTextFormat(Qt::PlainText);
    m_target->setWordWrap(true);
    top->addWidget(m_target, 1);
    top->addWidget(m_menu);
    layout->addLayout(top);
    auto *modes = new QHBoxLayout;
    m_base->setObjectName("actionBase");
    m_base->setToolTip(
        tr("Open the original drawing in Level mode. All exposures share these "
           "edits."));
    m_current->setObjectName("actionCurrent");
    m_current->setToolTip(
        tr("Use the Control Point Editor in the Xsheet to key the active "
           "Action."));
    m_create->setObjectName("actionCreate");
    for (auto *button : {m_base, m_current, m_create}) modes->addWidget(button);
    layout->addLayout(modes);
    m_list->setObjectName("actionLayers");
    m_list->setHeaderLabels({tr("Action"), tr("Start"), tr("Loop"), tr("Mix"),
                             tr("Weight"), tr("State")});
    m_list->setRootIsDecorated(false);
    m_list->setAlternatingRowColors(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setMinimumSectionSize(44);
    m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    layout->addWidget(m_list, 1);
    auto *controls = new QHBoxLayout;
    m_up->setObjectName("actionUp");
    m_down->setObjectName("actionDown");
    m_solo->setObjectName("actionSolo");
    m_mute->setObjectName("actionMute");
    m_mute->setCheckable(true);
    m_solo->setCheckable(true);
    for (auto *button : {m_up, m_down, m_mute, m_solo})
      controls->addWidget(button);
    layout->addLayout(controls);
    auto *commands = new QHBoxLayout;
    m_settings->setObjectName("actionSettings");
    m_bake->setObjectName("actionBake");
    m_bake->setToolTip(
        tr("Bake every exposure of this drawing to a new hidden vector column. "
           "Column transforms and effects are excluded."));
    commands->addWidget(m_settings);
    commands->addWidget(m_bake);
    m_artwork->setObjectName("actionArtwork");
    commands->addWidget(m_artwork);
    layout->addLayout(commands);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    setFocusProxy(m_list);

    connect(m_list, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *item) {
              const int row = m_list->indexOfTopLevelItem(item);
              edit(tr("Select Active Vector Action"),
                   [row](auto &layers, int &active) {
                     if (row < 0 || row >= int(layers.size()) || row == active)
                       return false;
                     active = row;
                     return true;
                   });
            });
    connect(m_up, &QPushButton::clicked, this, [this] { move(-1); });
    connect(m_down, &QPushButton::clicked, this, [this] { move(1); });
    connect(m_mute, &QPushButton::clicked, this, [this](bool mute) {
      edit(tr("Mute Vector Action"), [mute](auto &layers, int active) {
        layers[active].playback.mute = mute;
        return true;
      });
    });
    connect(m_solo, &QPushButton::clicked, this, [this](bool solo) {
      edit(tr("Solo Vector Action"), [solo](auto &layers, int active) {
        layers[active].playback.solo = solo;
        return true;
      });
    });
    connect(m_menu, &QPushButton::clicked, this, [this] {
      if (editable())
        m_handles.menu(m_menu, m_column->getXsheet(), m_row,
                       m_column->getIndex());
    });
    connect(m_settings, &QPushButton::clicked, this, [this] {
      if (editable()) m_handles.settings(m_column.getPointer(), this);
    });
    connect(m_base, &QPushButton::clicked, this, &VectorActions::editBase);
    connect(m_current, &QPushButton::clicked, this,
            &VectorActions::editCurrent);
    connect(m_create, &QPushButton::clicked, this, [this] {
      if (editable()) m_handles.create(m_column.getPointer(), m_row, this);
    });
    connect(m_bake, &QPushButton::clicked, this,
            [this] { newLevel(Output::Bake); });
    connect(m_artwork, &QPushButton::clicked, this,
            [this] { newLevel(Output::Artwork); });
    connect(handles.level, &TXshLevelHandle::xshLevelSwitched, this,
            &VectorActions::refresh);
    connect(handles.scene, &TSceneHandle::sceneSwitched, this,
            &VectorActions::refresh);
    connect(handles.sheet, &TXsheetHandle::xsheetSwitched, this,
            &VectorActions::refresh);
    connect(handles.sheet, &TXsheetHandle::xsheetChanged, this,
            &VectorActions::refresh);
    connect(handles.column, &TColumnHandle::columnIndexSwitched, this,
            &VectorActions::refresh);
    connect(handles.frame, &TFrameHandle::frameSwitched, this, [this] {
      if (!m_handles.frame->isPlaying()) refresh();
    });
    connect(handles.frame, &TFrameHandle::isPlayingStatusChanged, this,
            &VectorActions::refresh);
    connect(handles.level, &TXshLevelHandle::xshLevelTitleChanged, this,
            &VectorActions::refresh);
  }
};
}  // namespace

QWidget *createVectorActions(QWidget *parent,
                             const VectorActionsHandles &handles) {
  return new VectorActions(parent, handles);
}
