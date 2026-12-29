#include "modelproxybake.h"

#include "columnselection.h"
#include "tapp.h"
#include "texception.h"
#include "tundo.h"
#include "toonz/amlevelrender.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonzqt/tselectionhandle.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QThread>
#include <algorithm>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
QString tr(const char *message) { return QObject::tr(message); }

QString bakeTitle(int columns) {
  return columns == 1 ? tr("Bake Model Proxy to Level")
                      : tr("Bake Model Proxies to Levels");
}

bool chooseResolution(QWidget *parent, const TDimension &camera, int columns,
                      int count, TDimension &size, bool &show) {
  QDialog dialog(parent);
  dialog.setWindowTitle(bakeTitle(columns));
  auto *form = new QFormLayout(&dialog);
  form->addRow(
      new QLabel(tr("Bake the main camera view to transparent PNGs before "
                    "downstream effects.\n"
                    "Each model column gets its own raster level at the chosen "
                    "resolution.")));
  if (columns > 1)
    form->addRow(tr("Model columns"), new QLabel(QString::number(columns)));
  form->addRow(tr("Total drawings"), new QLabel(QString::number(count)));
  auto *presets = new QComboBox;
  presets->addItems({tr("Full camera"), tr("Half camera"), tr("Quarter camera"),
                     tr("Custom")});
  form->addRow(tr("Resolution"), presets);
  auto *width  = new QSpinBox;
  auto *height = new QSpinBox;
  for (auto *box : {width, height}) {
    box->setRange(1, NativeModelProxyMaxSide);
    box->setSuffix(tr(" px"));
  }
  form->addRow(tr("Width"), width);
  form->addRow(tr("Height"), height);
  auto *warning =
      new QLabel(tr("Choose up to %1 pixels per side and %2 pixels in total.")
                     .arg(NativeModelProxyMaxSide)
                     .arg(NativeModelProxyMaxPixels));
  form->addRow(warning);
  auto *swap = new QCheckBox(
      columns == 1
          ? tr("Show baked level and hide model in Camstand and Preview")
          : tr("Show baked levels and hide models in Camstand and Preview"));
  swap->setChecked(true);
  swap->setToolTip(
      tr("Uncheck to hide the new drawings and keep each model's visibility "
         "unchanged."));
  form->addRow(swap);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto *start   = buttons->addButton(tr("Bake"), QDialogButtonBox::AcceptRole);
  form->addRow(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  const auto update = [&] {
    size             = TDimension(width->value(), height->value());
    const bool valid = size.lx <= NativeModelProxyMaxSide &&
                       size.ly <= NativeModelProxyMaxSide &&
                       qint64(size.lx) * size.ly <= NativeModelProxyMaxPixels;
    warning->setVisible(!valid);
    start->setEnabled(valid);
  };
  for (auto *box : {width, height})
    QObject::connect(box, qOverload<int>(&QSpinBox::valueChanged), &dialog,
                     update);
  const auto applyPreset = [&](int index) {
    const bool custom = index == 3;
    width->setEnabled(custom);
    height->setEnabled(custom);
    // Display oversize camera presets accurately, but never allow baking one.
    const int divisor = 1 << index;
    for (auto *box : {width, height}) {
      const int pixels = (box == width ? camera.lx : camera.ly) / divisor;
      box->setMaximum(custom ? NativeModelProxyMaxSide
                             : std::max(pixels, NativeModelProxyMaxSide));
      if (!custom) box->setValue(pixels);
    }
    update();
  };
  QObject::connect(presets, qOverload<int>(&QComboBox::currentIndexChanged),
                   &dialog, applyPreset);
  applyPreset(0);
  if (dialog.exec() != QDialog::Accepted || !start->isEnabled()) return false;
  show = swap->isChecked();
  return true;
}

// Keep the scene modal until the in-flight frame has finished, even after
// Escape or Cancel. Worker jobs own immutable snapshots and never touch Qt UI.
class Progress final : public QDialog {
  QLabel *m_status;
  QProgressBar *m_bar;
  QPushButton *m_cancel;
  bool m_canceled = false;

public:
  Progress(QWidget *parent, int count) : QDialog(parent) {
    setWindowTitle(tr("Baking Model Proxies"));
    setWindowModality(Qt::ApplicationModal);
    auto *form = new QFormLayout(this);
    m_status   = new QLabel;
    form->addRow(m_status);
    m_bar      = new QProgressBar;
    m_bar->setRange(0, count);
    m_bar->setValue(0);
    m_bar->setFormat(tr("%v of %m drawings"));
    form->addRow(m_bar);
    m_cancel = new QPushButton(tr("Cancel"));
    form->addRow(m_cancel);
    connect(m_cancel, &QPushButton::clicked, this, &Progress::reject);
  }

  void setSource(int number, int total, int column) {
    m_status->setText(tr("Model %1 of %2 (column %3)")
                          .arg(number)
                          .arg(total)
                          .arg(column + 1));
  }

  void reject() override {
    m_canceled = true;
    m_cancel->setEnabled(false);
    m_cancel->setText(tr("Canceling after this frame..."));
  }

  bool writeFrame(ModelProxyBake::Sequence &files, int row,
                  const std::function<TRaster32P()> &job, const TPointD &dpi) {
    if (!job) throw std::runtime_error("The model is unavailable.");
    std::exception_ptr failure;
    QEventLoop loop;
    std::unique_ptr<QThread> worker(QThread::create([&] {
      try {
        files.write(row, job(), dpi);
      } catch (...) {
        failure = std::current_exception();
      }
    }));
    connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit);
    worker->start();
    loop.exec();
    worker->wait();
    if (failure) std::rethrow_exception(failure);
    m_bar->setValue(m_bar->value() + 1);
    return !m_canceled;
  }
};

class BakeUndo final : public TUndo {
  ModelProxyBake::Batch m_batch;

  void notify(TApp *app, bool inserting) const {
    auto *current = app->getCurrentColumn();
    current->setColumnIndex(
        m_batch.remap(current->getColumnIndex(), inserting));
    auto *handle = app->getCurrentSelection();
    if (auto *selected =
            dynamic_cast<TColumnSelection *>(handle->getSelection())) {
      const auto indices = selected->getIndices();
      selected->selectNone();
      for (int index : indices)
        selected->selectColumn(m_batch.remap(index, inserting));
      handle->notifySelectionChanged();
    }
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->notifyCastChange();
    app->getCurrentScene()->notifySceneChanged();
  }

public:
  explicit BakeUndo(ModelProxyBake::Batch &&batch)
      : m_batch(std::move(batch)) {}

  int getSize() const override {
    return int(sizeof(*this)) + m_batch.memorySize();
  }
  QString getHistoryString() override { return bakeTitle(m_batch.size()); }

  void undo() const override {
    auto *app = TApp::instance();
    if (m_batch.contains(app->getCurrentLevel()->getLevel()))
      app->getCurrentLevel()->setLevel(nullptr);
    m_batch.remove(app->getCurrentXsheet()->getXsheet(),
                   *app->getCurrentScene()->getScene()->getLevelSet());
    notify(app, false);
  }

  void redo() const override {
    auto *app = TApp::instance();
    m_batch.insert(app->getCurrentXsheet()->getXsheet(),
                   *app->getCurrentScene()->getScene()->getLevelSet());
    notify(app, true);
  }
};

struct Source {
  int index;
  TXshLevelColumnP column;
  std::vector<int> rows;
  std::unique_ptr<ModelProxyBake::Sequence> files;
};

void bake(QWidget *parent, const std::vector<int> &indices) {
  auto *app   = TApp::instance();
  auto *scene = app->getCurrentScene()->getScene();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (!scene || !sheet || indices.empty()) return;

  std::vector<Source> sources;
  int count = 0;
  for (int index : indices) {
    auto *column = ModelProxyBake::nativeModelTrack(sheet->getColumn(index));
    if (!column) throw std::runtime_error("The model column is unavailable.");
    auto rows = ModelProxyBake::exposedRows(*column);
    if (rows.size() > size_t(std::numeric_limits<int>::max() - count))
      throw std::runtime_error("Too many drawings in one bake.");
    count += int(rows.size());
    sources.push_back(
        {index, TXshLevelColumnP(column), std::move(rows), nullptr});
  }
  const auto *camera = sheet->getStageObjectTree()->getCurrentCamera();
  if (!camera) throw std::runtime_error("No scene camera is available.");
  const auto inches = camera->getSize();
  const auto resolution = camera->getRes();
  const auto validate   = [&](const Source &source) {
    if (app->getCurrentScene()->getScene() != scene ||
        app->getCurrentXsheet()->getXsheet() != sheet ||
        sheet->getColumn(source.index) != source.column.getPointer() ||
        sheet->getStageObjectTree()->getCurrentCamera() != camera ||
        camera->getSize() != inches || camera->getRes() != resolution)
      throw std::runtime_error(
            "The source column or camera changed during baking.");
  };
  TDimension size;
  bool show;
  if (!chooseResolution(parent, resolution, int(sources.size()), count, size,
                        show))
    return;
  validate(sources.front());
  const TPointD dpi(size.lx / inches.lx, size.ly / inches.ly);
  const auto folder =
      scene->decodeFilePath(scene->getDefaultLevelPath(OVL_XSHLEVEL, L"Proxy"))
          .getParentDir();
  auto &cast = *scene->getLevelSet();
  Progress progress(parent, count);
  int number = 0;
  // Keep every sequence pending until the whole batch succeeds. Rendering
  // one frame at a time keeps peak working memory independent of model count.
  for (auto &source : sources) {
    validate(source);
    const auto &cell = source.column->getCell(source.rows.front());
    source.files     = std::make_unique<ModelProxyBake::Sequence>(
        folder.getQString(), QString::fromStdWString(cell.m_level->getName()),
        cast);
    progress.setSource(++number, int(sources.size()), source.index);
    if (number == 1) progress.show();
    for (int row : source.rows) {
      validate(source);
      auto job = prepareNativeModelProxy(sheet, source.index, row, false, size);
      if (!progress.writeFrame(*source.files, row, job, dpi)) return;
    }
  }

  // PNG physical resolution is rounded. Use exact horizontal DPI and let
  // each column compensate for non-square pixels via its Y scale.
  LevelOptions options;
  options.m_dpiPolicy = LevelOptions::DP_CustomDpi;
  options.m_dpi       = dpi.x;
  ModelProxyBake::Batch batch;
  for (const auto &source : sources) {
    validate(source);
    const auto path = source.files->path();
    // loadLevel registers the level immediately. Pin it locally and defer
    // cast membership until all sequences have passed validation.
    TXshLevelP loaded(scene->loadLevel(path, &options, path.getWideName()));
    if (loaded) cast.removeLevel(loaded.getPointer());
    auto *level = loaded ? loaded->getSimpleLevel() : nullptr;
    if (!level || level->getType() != OVL_XSHLEVEL ||
        level->getFrameCount() != int(source.rows.size()))
      throw std::runtime_error("Could not load the complete PNG sequence.");
    for (int row : source.rows)
      if (!level->isFid(TFrameId(row + 1)))
        throw std::runtime_error("Unexpected drawing numbers in PNG sequence.");
    batch.add(sheet, source.index, level, source.rows, dpi, show);
  }
  auto command = std::make_unique<BakeUndo>(std::move(batch));
  command->redo();
  TUndoManager::manager()->add(command.release());
  for (auto &source : sources) source.files->keep();
}
}  // namespace

void bakeModelProxiesToLevels(QWidget *parent,
                              const std::vector<int> &columns) {
  try {
    bake(parent, columns);
  } catch (const TException &e) {
    QMessageBox::warning(parent, bakeTitle(int(columns.size())),
                         QString::fromStdWString(e.getMessage()));
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, bakeTitle(int(columns.size())),
                         QString::fromUtf8(e.what()));
  } catch (...) {
    QMessageBox::warning(parent, bakeTitle(int(columns.size())),
                         QObject::tr("Could not bake the model columns."));
  }
}
