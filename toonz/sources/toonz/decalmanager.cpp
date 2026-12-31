// SPDX-License-Identifier: BSD-3-Clause
#include "decalmanager.h"
#include "decalpreview.h"

#include "historytypes.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "tundo.h"

#include <QComboBox>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <memory>

namespace {
using State = DecalExposure::State;

bool isModel(TXshLevelColumn *column) {
  if (!column || column->isEmpty()) return false;
  const auto &first = column->getCell(column->getFirstRow());
  return !first.isEmpty() && isNativeModelLevel(first.m_level->getType());
}

QString columnName(TXsheet &sheet, int index) {
  auto *obj = sheet.getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  return obj ? QString::fromStdString(obj->getFullName())
             : QObject::tr("Col%1").arg(index + 1);
}

class DecalUndo final : public TUndo {
  TSceneHandle *m_sceneHandle;
  TXsheetHandle *m_sheetHandle;
  ToonzScene *m_scene;
  TXsheetP m_owner;
  TXshLevelColumnP m_model;
  DecalLayers m_before, m_after;
  QString m_label;

  void apply(const DecalLayers &layers) const {
    if (m_sceneHandle->getScene() != m_scene) return;
    auto *sheet = m_owner.getPointer();
    if (!sheet || sheet != m_model->getXsheet() || m_model->getIndex() < 0 ||
        sheet->getScene() != m_scene ||
        sheet->getColumn(m_model->getIndex()) != m_model.getPointer())
      return;
    m_model->setDecalLayers(layers);
    m_sceneHandle->notifySceneChanged();
    if (sheet == m_sheetHandle->getXsheet())
      m_sheetHandle->notifyXsheetChanged();
  }

public:
  DecalUndo(const DecalManagerHandles &handles, TXshLevelColumn *column,
            const DecalLayers &after, const QString &label)
      : m_sceneHandle(handles.scene)
      , m_sheetHandle(handles.sheet)
      , m_scene(handles.scene->getScene())
      , m_owner(column->getXsheet())
      , m_model(column)
      , m_before(column->getDecalLayers())
      , m_after(after)
      , m_label(label) {}
  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  QString getHistoryString() override { return m_label; }
  int getHistoryType() override { return HistoryType::Xsheet; }
  int getSize() const override {
    size_t size = sizeof(*this);
    for (auto *layers : {&m_before, &m_after})
      for (const auto &layer : *layers)
        size += sizeof(layer) + layer.source.identity.size();
    return int(size);
  }
};

// Hold column objects while the picker is open. A stale index after a sheet
// change must never attach art to a different instance.
class Picker final : public QComboBox {
  std::vector<TXshLevelColumnP> m_choices;

public:
  Picker(const char *name, QWidget *parent) : QComboBox(parent) {
    setObjectName(name);
    setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(8);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }
  TXshLevelColumn *selected() const {
    const int i = currentIndex();
    return i >= 0 && i < int(m_choices.size()) ? m_choices[i].getPointer()
                                               : nullptr;
  }
  TXshLevelColumn *live(TXsheet *sheet) const {
    auto *column = selected();
    return sheet && column && sheet->getColumn(currentData().toInt()) == column
               ? column
               : nullptr;
  }
  void reset() {
    clear();
    m_choices.clear();
  }
  void append(TXsheet &sheet, int index, TXshLevelColumn *column) {
    QString name     = columnName(sheet, index);
    const auto &cell = column->getCell(column->getFirstRow());
    if (!cell.isEmpty()) {
      const QString art = QString::fromStdWString(cell.m_level->getName());
      if (!art.isEmpty() && !name.startsWith(art + " (")) name += "  /  " + art;
    }
    m_choices.emplace_back(column);
    addItem(name, index);
  }
};

class DecalManager final : public QWidget {
  DecalManagerHandles m_handles;
  Picker *m_model       = new Picker("decalModel", this);
  Picker *m_source      = new Picker("decalSource", this);
  QTreeWidget *m_list   = new QTreeWidget(this);
  QPushButton *m_add    = new QPushButton(tr("Add"), this);
  QPushButton *m_relink = new QPushButton(tr("Relink"), this);
  QPushButton *m_remove = new QPushButton(tr("Remove"), this);
  QPushButton *m_up     = new QPushButton(tr("Move Up"), this);
  QPushButton *m_down   = new QPushButton(tr("Move Down"), this);
  QSpinBox *m_opacity   = new QSpinBox(this);
  QComboBox *m_timing   = new QComboBox(this);
  QSpinBox *m_time      = new QSpinBox(this);
  QLabel *m_timeLabel   = new QLabel(this);
  QLabel *m_status      = new QLabel(this);
  QLabel *m_preview     = new QLabel(this);
  QLabel *m_frameLabel  = new QLabel(this);
  QTimer m_refresh;
  DecalLayers m_layers;
  bool m_catalogDirty    = true;
  bool m_followSelection = true;

  TXsheet *sheet() const {
    auto *current = m_handles.sheet->getXsheet();
    auto *scene   = m_handles.scene->getScene();
    return scene && current && current->getScene() == scene ? current : nullptr;
  }

  int selectedRow() const {
    return m_list->indexOfTopLevelItem(m_list->currentItem());
  }

  TXshLevelColumn *editableModel() const {
    // A queued picker refresh must not leave the previous model writable.
    if (m_followSelection) return nullptr;
    auto *model = m_model->live(sheet());
    if (!isModel(model) || model->isLocked() || m_handles.frame->isPlaying() ||
        m_handles.frame->isEditingLevel() ||
        model->getDecalLayers() != m_layers)
      return nullptr;
    return model;
  }

  void schedule(bool catalog = false) {
    m_catalogDirty |= catalog;
    if (isVisible() && !m_refresh.isActive())
      m_refresh.start(m_handles.frame->isPlaying() ? 65 : 0);
  }

  void updateCatalog() {
    QSignalBlocker blockModel(m_model), blockSource(m_source);
    const TXshLevelColumnP previousModel  = m_model->selected();
    const TXshLevelColumnP previousSource = m_source->selected();
    m_model->reset();
    m_source->reset();
    auto *xsh = sheet();
    if (xsh) {
      const int active = m_handles.column->getColumnIndex();
      for (int i = 0; i < xsh->getColumnCount(); ++i) {
        auto *column = xsh->getColumn(i);
        auto *track  = column ? column->getLevelColumn() : nullptr;
        if (!track || track->isEmpty()) continue;
        const bool model = isModel(track);
        if (!model && !DecalSource::canBind(*xsh, i)) continue;
        auto *picker = model ? m_model : m_source;
        picker->append(*xsh, i, track);
        if (track == (model ? previousModel : previousSource).getPointer())
          picker->setCurrentIndex(picker->count() - 1);
      }
      if (m_followSelection)
        for (auto *picker : {m_model, m_source}) {
          const int i = picker->findData(active);
          if (i >= 0) picker->setCurrentIndex(i);
        }
    }
    m_catalogDirty = m_followSelection = false;
    m_model->setEnabled(m_model->count() > 0);
    m_source->setEnabled(m_source->count() > 0);
    loadStack(m_model->selected() == previousModel.getPointer() ? selectedRow()
                                                                : 0);
  }

  void loadStack(int selection) {
    QSignalBlocker block(m_list);
    auto *model         = m_model->live(sheet());
    m_layers            = model ? model->getDecalLayers() : DecalLayers{};
    const bool writable = editableModel();
    while (m_list->topLevelItemCount() > int(m_layers.size()))
      delete m_list->takeTopLevelItem(m_list->topLevelItemCount() - 1);
    for (int i = 0; i < int(m_layers.size()); ++i) {
      auto *item = m_list->topLevelItem(i);
      if (!item) item = new QTreeWidgetItem(m_list);
      const auto &layer = m_layers[i];
      const auto col    = layer.source.columnIndex(*sheet());
      item->setFlags((Qt::ItemIsEnabled | Qt::ItemIsSelectable) |
                     (writable ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
      item->setCheckState(0, layer.enabled ? Qt::Checked : Qt::Unchecked);
      item->setText(0,
                    col < 0 ? tr("Missing column") : columnName(*sheet(), col));
      item->setToolTip(0, item->text(0));
      item->setText(2, tr("%1%").arg(layer.opacity));
      item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    }
    const int count = int(m_layers.size());
    if (count)
      m_list->setCurrentItem(
          m_list->topLevelItem(std::clamp(selection, 0, count - 1)));
    updateControls();
  }

  void updateControls() {
    const auto *model    = m_model->live(sheet());
    const bool canEdit   = editableModel();
    const int i          = selectedRow();
    const bool selected  = i >= 0 && i < int(m_layers.size());
    const bool edit      = canEdit && selected;
    const bool candidate = m_source->live(sheet());
    m_add->setEnabled(canEdit && candidate &&
                      m_layers.size() < DecalLayer::MaxLayers);
    m_relink->setEnabled(edit && candidate);
    m_remove->setEnabled(edit);
    m_up->setEnabled(edit && i > 0);
    m_down->setEnabled(edit && i + 1 < int(m_layers.size()));
    m_opacity->setEnabled(edit);
    m_timing->setEnabled(edit);
    m_time->setEnabled(edit);
    QSignalBlocker opacity(m_opacity), timing(m_timing), time(m_time);
    const auto layer = selected ? m_layers[i] : DecalLayer{};
    const bool fixed = layer.fixedRow >= 0;
    m_opacity->setValue(layer.opacity);
    m_timing->setCurrentIndex(fixed ? 1 : 0);
    m_timeLabel->setText(fixed ? tr("Frame") : tr("Offset"));
    m_time->setRange(fixed ? 1 : -DecalLayer::MaxRow,
                     fixed ? DecalLayer::MaxRow + 1 : DecalLayer::MaxRow);
    m_time->setValue(fixed ? layer.fixedRow + 1 : layer.offset);
    m_time->setToolTip(
        fixed ? tr("Read this Xsheet row even when the playhead moves.")
              : tr("Add this many frames to the playhead. Negative offsets "
                   "read earlier drawings."));
    QString note;
    if (!model)
      note = tr("Expose an A:M or GLB model in this Xsheet.");
    else if (m_handles.frame->isEditingLevel())
      note = tr("Return to the Xsheet to edit decals.");
    else if (m_handles.frame->isPlaying())
      note = tr("Stop playback to edit decals.");
    else if (model->isLocked())
      note = tr("The model column is locked.");
    else if (!candidate)
      note = tr("Expose a drawing in another column to use it as a source.");
    else if (!selected)
      note = tr("Choose a source column and click Add.");
    else if (layer.source.columnIndex(*sheet()) < 0)
      note = tr("Choose a replacement source and click Relink.");
    else if (m_layers.size() >= DecalLayer::MaxLayers)
      note = tr("This column has reached its layer limit.");
    m_status->setText(note);
    m_status->setVisible(!note.isEmpty());
  }

  void commit(DecalLayers next, int selection, const QString &label) {
    auto *model = editableModel();
    if (!model || next == m_layers) {
      schedule(true);
      return;
    }
    auto undo = std::make_unique<DecalUndo>(m_handles, model, next, label);
    undo->redo();
    TUndoManager::manager()->add(undo.release());
    loadStack(selection);
    schedule();
  }

  template <class Edit>
  void editLayer(const QString &label, Edit edit) {
    const int i = selectedRow();
    if (i < 0 || i >= int(m_layers.size())) return;
    auto next = m_layers;
    edit(next[i]);
    commit(std::move(next), i, label);
  }

  void link(bool replace) {
    auto *xsh = sheet();
    if (!editableModel() || !m_source->live(xsh) ||
        (!replace && m_layers.size() >= DecalLayer::MaxLayers))
      return;
    auto source = DecalSource::bind(*xsh, m_source->currentData().toInt());
    if (source.identity.empty()) {
      schedule(true);
      return;
    }
    if (replace) {
      editLayer(tr("Relink Decal"), [&](DecalLayer &l) { l.source = source; });
    } else {
      auto next = m_layers;
      next.insert(next.begin(), DecalLayer{source});
      commit(std::move(next), 0, tr("Add Decal"));
    }
  }

  void moveLayer(int delta) {
    const int i = selectedRow();
    if (i < 0 || i >= int(m_layers.size()) || i + delta < 0 ||
        i + delta >= int(m_layers.size()))
      return;
    auto next = m_layers;
    if (delta)
      std::swap(next[i], next[i + delta]);
    else
      next.erase(next.begin() + i);
    commit(std::move(next), i + delta,
           delta ? tr("Move Decal") : tr("Remove Decal"));
  }

  void refresh() {
    if (!isVisible()) return;
    if (m_catalogDirty) updateCatalog();
    auto *xsh     = sheet();
    const int row = m_handles.frame->getFrame();
    m_frameLabel->setText(tr("Artwork preview  /  Frame %1").arg(row + 1));
    if (!xsh || !m_model->live(xsh) || m_layers.empty() ||
        m_handles.frame->isEditingLevel()) {
      m_preview->clear();
      return;
    }
    // Coalesce scrubbing and palette notifications. Only the visible panel
    // requests artwork and no preview bitmap is stored on the model column.
    QSize size =
        m_preview->contentsRect().size() * m_preview->devicePixelRatioF();
    if (size.isEmpty()) return;
    if (size.width() > 768 || size.height() > 768)
      size.scale(768, 768, Qt::KeepAspectRatio);
    std::vector<State> states;
    const auto art = DecalPreview::compose(*xsh, m_layers, row, size, &states);
    if (art.isNull()) {
      m_preview->clear();
    } else {
      auto pixmap = QPixmap::fromImage(art);
      pixmap.setDevicePixelRatio(m_preview->devicePixelRatioF());
      m_preview->setPixmap(pixmap);
    }
    QSignalBlocker block(m_list);
    for (int i = 0; i < int(m_layers.size()); ++i) {
      const auto &layer  = m_layers[i];
      const double frame = layer.sourceFrame(row);
      const auto result  = layer.source.resolve(*xsh, frame);
      State state        = result.state;
      if (layer.enabled && layer.opacity && i < int(states.size()))
        state = states[i];
      QString text;
      switch (state) {
      case State::Ready:
        if (!result.cell.isEmpty())
          text = QString::fromStdWString(result.cell.m_level->getName()) +
                 "  " +
                 QString::fromStdString(
                     result.cell.m_frameId.expand(TFrameId::NO_PAD));
        break;
      case State::MissingSource:
        text = tr("Relink source");
        break;
      case State::Blank:
        text = tr("Blank");
        break;
      case State::MissingDrawing:
        text = tr("Missing drawing");
        break;
      case State::Unsupported:
        text = tr("Unsupported");
        break;
      }
      auto *item = m_list->topLevelItem(i);
      item->setText(1, text);
      item->setToolTip(1, text + "\n" + tr("Source frame %1").arg(frame + 1));
    }
  }

  void connectControls() {
    connect(m_model, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this] {
              loadStack(0);
              schedule();
            });
    connect(m_source, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this] { updateControls(); });
    connect(m_list, &QTreeWidget::currentItemChanged, this,
            [this] { updateControls(); });
    connect(m_list, &QTreeWidget::itemChanged, this,
            [this](QTreeWidgetItem *item, int col) {
              const int i = m_list->indexOfTopLevelItem(item);
              if (col || i < 0 || i >= int(m_layers.size())) return;
              auto next       = m_layers;
              next[i].enabled = item->checkState(0) == Qt::Checked;
              commit(std::move(next), i, tr("Toggle Decal"));
            });
    connect(m_add, &QPushButton::clicked, this, [this] { link(false); });
    connect(m_relink, &QPushButton::clicked, this, [this] { link(true); });
    connect(m_up, &QPushButton::clicked, this, [this] { moveLayer(-1); });
    connect(m_down, &QPushButton::clicked, this, [this] { moveLayer(1); });
    connect(m_remove, &QPushButton::clicked, this, [this] { moveLayer(0); });
    connect(m_opacity, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int v) {
              editLayer(tr("Change Decal Opacity"),
                        [v](DecalLayer &l) { l.opacity = v; });
            });
    connect(m_timing, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index) {
              editLayer(tr("Change Decal Timing"), [&](DecalLayer &l) {
                l.fixedRow =
                    index ? int(std::clamp(
                                l.sourceFrame(m_handles.frame->getFrame()), 0.,
                                double(DecalLayer::MaxRow)))
                          : -1;
              });
            });
    connect(m_time, qOverload<int>(&QSpinBox::valueChanged), this,
            [this](int v) {
              editLayer(tr("Change Decal Frame"), [v](DecalLayer &l) {
                if (l.fixedRow >= 0)
                  l.fixedRow = v - 1;
                else
                  l.offset = v;
              });
            });
  }

  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    m_followSelection = true;
    schedule(true);
  }
  void hideEvent(QHideEvent *event) override {
    m_refresh.stop();
    m_preview->clear();
    QSignalBlocker models(m_model), sources(m_source);
    m_model->reset();
    m_source->reset();
    QWidget::hideEvent(event);
  }
  void resizeEvent(QResizeEvent *event) override {
    QWidget::resizeEvent(event);
    schedule();
  }

public:
  DecalManager(QWidget *parent, const DecalManagerHandles &handles)
      : QWidget(parent), m_handles(handles) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    auto *modelLine = new QHBoxLayout;
    modelLine->addWidget(new QLabel(tr("Model"), this));
    modelLine->addWidget(m_model, 1);
    layout->addLayout(modelLine);
    layout->addWidget(m_frameLabel);
    m_preview->setMinimumSize(160, 90);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setScaledContents(true);
    m_preview->setToolTip(
        tr("Flat composite of the linked drawings before surface placement."));
    m_preview->setObjectName("decalPreview");
    QPixmap checker(16, 16);
    checker.fill(QColor(118, 118, 118));
    QPainter p(&checker);
    p.fillRect(0, 0, 8, 8, QColor(150, 150, 150));
    p.fillRect(8, 8, 8, 8, QColor(150, 150, 150));
    p.end();
    QPalette colors = m_preview->palette();
    colors.setBrush(QPalette::Window, checker);
    m_preview->setPalette(colors);
    m_preview->setAutoFillBackground(true);
    layout->addWidget(m_preview, 3);

    auto *sourceLine = new QHBoxLayout;
    sourceLine->addWidget(new QLabel(tr("Source"), this));
    sourceLine->addWidget(m_source, 1);
    sourceLine->addWidget(m_add);
    sourceLine->addWidget(m_relink);
    m_add->setObjectName("addDecal");
    m_add->setToolTip(tr("Add this column as the top layer."));
    m_relink->setObjectName("relinkDecal");
    m_relink->setToolTip(
        tr("Replace the selected layer's source, keeping opacity and timing."));
    layout->addLayout(sourceLine);
    m_list->setObjectName("decalLayers");
    m_list->setHeaderLabels({tr("Layer"), tr("Drawing"), tr("Opacity")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setAlternatingRowColors(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_list->setToolTip(
        tr("The top layer is drawn last. Uncheck a layer to hide it."));
    layout->addWidget(m_list, 2);
    auto *buttons = new QHBoxLayout;
    m_up->setObjectName("raiseDecal");
    m_down->setObjectName("lowerDecal");
    m_remove->setObjectName("removeDecal");
    buttons->addWidget(m_up);
    buttons->addWidget(m_down);
    buttons->addStretch();
    buttons->addWidget(m_remove);
    layout->addLayout(buttons);

    auto *settings = new QGridLayout;
    m_opacity->setObjectName("decalOpacity");
    m_opacity->setRange(0, 100);
    m_opacity->setSuffix("%");
    m_opacity->setKeyboardTracking(false);
    m_timing->setObjectName("decalTiming");
    m_timing->addItems({tr("Follow Xsheet"), tr("Fixed Frame")});
    m_time->setObjectName("decalFrame");
    m_time->setKeyboardTracking(false);
    settings->addWidget(new QLabel(tr("Opacity"), this), 0, 0);
    settings->addWidget(m_opacity, 0, 1);
    settings->addWidget(new QLabel(tr("Timing"), this), 1, 0);
    settings->addWidget(m_timing, 1, 1);
    settings->addWidget(m_timeLabel, 1, 2);
    settings->addWidget(m_time, 1, 3);
    settings->setColumnStretch(1, 1);
    layout->addLayout(settings);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    setFocusProxy(m_list);
    m_refresh.setSingleShot(true);
    connect(&m_refresh, &QTimer::timeout, this, &DecalManager::refresh);
    connectControls();
    const auto catalog = [this] { schedule(true); };
    const auto redraw  = [this] { schedule(); };
    const auto follow  = [this] {
      m_followSelection = true;
      schedule(true);
    };
    connect(handles.scene, &TSceneHandle::sceneSwitched, this, follow);
    connect(handles.sheet, &TXsheetHandle::xsheetSwitched, this, follow);
    connect(handles.column, &TColumnHandle::columnIndexSwitched, this, follow);
    connect(handles.sheet, &TXsheetHandle::xsheetChanged, this, catalog);
    connect(handles.scene, &TSceneHandle::castChanged, this, catalog);
    connect(handles.level, &TXshLevelHandle::xshLevelTitleChanged, this,
            catalog);
    connect(handles.frame, &TFrameHandle::frameTypeChanged, this, catalog);
    connect(handles.frame, &TFrameHandle::isPlayingStatusChanged, this,
            catalog);
    connect(handles.frame, &TFrameHandle::frameSwitched, this, redraw);
    connect(handles.level, &TXshLevelHandle::xshLevelChanged, this, redraw);
    connect(handles.palette, &TPaletteHandle::paletteChanged, this, redraw);
    connect(handles.palette, &TPaletteHandle::colorStyleChangedOnMouseRelease,
            this, redraw);
    updateControls();
  }
};
}  // namespace

QWidget *createDecalManager(QWidget *parent,
                            const DecalManagerHandles &handles) {
  return new DecalManager(parent, handles);
}
