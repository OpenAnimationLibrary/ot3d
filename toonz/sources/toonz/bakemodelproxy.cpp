#include "modelproxybake.h"

#include "tapp.h"
#include "texception.h"
#include "tundo.h"
#include "toonz/amlevelrender.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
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
#include <memory>
#include <stdexcept>

namespace {
QString tr(const char *message) { return QObject::tr(message); }

bool chooseResolution(QWidget *parent, const TDimension &camera, int count,
                      TDimension &size, bool &show) {
  QDialog dialog(parent);
  dialog.setWindowTitle(tr("Bake Model Proxy to Level"));
  auto *form = new QFormLayout(&dialog);
  form->addRow(
      new QLabel(tr("Bake the main camera view to transparent PNGs.\n"
                    "The new raster level excludes downstream effects.")));
  form->addRow(tr("Exposed frames"), new QLabel(QString::number(count)));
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
      tr("Show baked level and hide model in Camstand and Preview"));
  swap->setChecked(true);
  swap->setToolTip(
      tr("Uncheck to create a hidden column and keep the "
         "model visibility unchanged."));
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
  QProgressBar *m_bar;
  QPushButton *m_cancel;
  bool m_canceled = false;

public:
  Progress(QWidget *parent, int count) : QDialog(parent) {
    setWindowTitle(tr("Baking Model Proxy"));
    setWindowModality(Qt::ApplicationModal);
    auto *form = new QFormLayout(this);
    m_bar      = new QProgressBar;
    m_bar->setRange(0, count);
    m_bar->setValue(0);
    m_bar->setFormat(tr("%v of %m frames"));
    form->addRow(m_bar);
    m_cancel = new QPushButton(tr("Cancel"));
    form->addRow(m_cancel);
    connect(m_cancel, &QPushButton::clicked, this, &Progress::reject);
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
  TXshSimpleLevelP m_level;
  ModelProxyBake::Column m_column;

  static void notify(TApp *app) {
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->notifyCastChange();
    app->getCurrentScene()->notifySceneChanged();
  }

public:
  BakeUndo(TXsheet *sheet, int index, TXshSimpleLevel *level,
           const std::vector<int> &rows, const TPointD &dpi, bool show)
      : m_level(level), m_column(sheet, index, level, rows, dpi, show) {}

  int getSize() const override {
    return int(sizeof(*this) +
               m_level->getFrameCount() *
                   (sizeof(TXshCell) + sizeof(int) + 2 * sizeof(double)));
  }
  QString getHistoryString() override {
    return tr("Bake Model Proxy to Level");
  }

  void undo() const override {
    auto *app = TApp::instance();
    m_column.remove(app->getCurrentXsheet()->getXsheet());
    if (app->getCurrentLevel()->getLevel() == m_level.getPointer())
      app->getCurrentLevel()->setLevel(nullptr);
    app->getCurrentScene()->getScene()->getLevelSet()->removeLevel(
        m_level.getPointer());
    notify(app);
  }

  void redo() const override {
    auto *app = TApp::instance();
    app->getCurrentScene()->getScene()->getLevelSet()->insertLevel(
        m_level.getPointer());
    m_column.insert(app->getCurrentXsheet()->getXsheet());
    notify(app);
  }
};

void bake(QWidget *parent, int index) {
  auto *app    = TApp::instance();
  auto *scene  = app->getCurrentScene()->getScene();
  auto *sheet  = app->getCurrentXsheet()->getXsheet();
  auto *column = sheet ? sheet->getColumn(index) : nullptr;
  if (!scene || !column || !column->getLevelColumn()) return;
  TXshLevelColumnP source(column->getLevelColumn());
  const auto rows = ModelProxyBake::exposedRows(*source);
  if (rows.empty()) return;
  const auto validate = [&] {
    if (app->getCurrentScene()->getScene() != scene ||
        app->getCurrentXsheet()->getXsheet() != sheet ||
        sheet->getColumn(index) != source.getPointer())
      throw std::runtime_error("The source column changed during baking.");
  };
  const auto *camera = sheet->getStageObjectTree()->getCurrentCamera();
  if (!camera) throw std::runtime_error("No scene camera is available.");
  const auto inches = camera->getSize();
  TDimension size;
  bool show;
  if (!chooseResolution(parent, camera->getRes(), int(rows.size()), size, show))
    return;
  validate();
  const TPointD dpi(size.lx / inches.lx, size.ly / inches.ly);
  const auto folder =
      scene->decodeFilePath(scene->getDefaultLevelPath(OVL_XSHLEVEL, L"Proxy"))
          .getParentDir();
  ModelProxyBake::Sequence files(
      folder.getQString(),
      QString::fromStdWString(source->getCell(rows.front()).m_level->getName()),
      *scene->getLevelSet());
  Progress progress(parent, int(rows.size()));
  progress.show();
  for (int row : rows) {
    validate();
    auto job = prepareNativeModelProxy(sheet, index, row, false, size);
    if (!progress.writeFrame(files, row, job, dpi)) return;
  }
  validate();
  // PNG physical resolution is rounded. Use the exact horizontal DPI and
  // compensate non-square pixels via the column's Y scale.
  LevelOptions options;
  options.m_dpiPolicy           = LevelOptions::DP_CustomDpi;
  options.m_dpi                 = dpi.x;
  const auto path               = files.path();
  const int previousColumnCount = sheet->getColumnCount();
  const bool camstand           = source->isCamstandVisible();
  const bool preview            = source->isPreviewVisible();
  auto *loaded = scene->loadLevel(path, &options, path.getWideName());
  try {
    auto *level = loaded ? loaded->getSimpleLevel() : nullptr;
    if (!level || level->getType() != OVL_XSHLEVEL ||
        level->getFrameCount() != int(rows.size()))
      throw std::runtime_error("Could not load the complete PNG sequence.");
    for (int row : rows)
      if (!level->isFid(TFrameId(row + 1)))
        throw std::runtime_error("Unexpected drawing numbers in PNG sequence.");
    auto command =
        std::make_unique<BakeUndo>(sheet, index, level, rows, dpi, show);
    command->redo();
    TUndoManager::manager()->add(command.release());
    files.keep();
  } catch (...) {
    if (sheet->getColumnCount() > previousColumnCount) {
      sheet->removeColumn(index + 1);
      source->setCamstandVisible(camstand);
      source->setPreviewVisible(preview);
    }
    if (loaded) scene->getLevelSet()->removeLevel(loaded);
    throw;
  }
}
}  // namespace

void bakeModelProxyToLevel(QWidget *parent, int column) {
  try {
    bake(parent, column);
  } catch (const TException &e) {
    QMessageBox::warning(parent, QObject::tr("Bake Model Proxy to Level"),
                         QString::fromStdWString(e.getMessage()));
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, QObject::tr("Bake Model Proxy to Level"),
                         QString::fromUtf8(e.what()));
  } catch (...) {
    QMessageBox::warning(parent, QObject::tr("Bake Model Proxy to Level"),
                         QObject::tr("Could not bake the model column."));
  }
}
