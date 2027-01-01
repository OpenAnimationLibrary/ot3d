// SPDX-License-Identifier: BSD-3-Clause
#include "tapp.h"
#include "iocommand.h"
#include "menubarcommandids.h"
#include "toonzqt/menubarcommand.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshexrlevel.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "tdoubleparam.h"
#include "tundo.h"
#include "../toonzlib/exrlevelloader.h"
#include "../exr/exrdocument.h"
#include "../exr/deepexplode.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QSpinBox>
#include <QTemporaryDir>

namespace {
std::filesystem::path nativePath(const QString &name) {
#ifdef Q_OS_WIN
  return std::filesystem::path(name.toStdWString());
#else
  return std::filesystem::u8path(name.toUtf8().constData());
#endif
}
class PlacementUndo final : public TUndo {
  int col;
  double oldZ, oldSO, z, so;
  TStageObject *object() const {
    return TApp::instance()->getCurrentXsheet()->getXsheet()->getStageObject(
        TStageObjectId::ColumnId(col));
  }
  void apply(double depth, double order) const {
    auto *obj = object();
    obj->getParam(TStageObject::T_Z)->setDefaultValue(depth);
    obj->getParam(TStageObject::T_SO)->setDefaultValue(order);
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  }

public:
  PlacementUndo(int c, const otexr::SplitLayer &layer)
      : col(c), z(layer.stageZ), so(layer.so) {
    oldZ  = object()->getParam(TStageObject::T_Z)->getDefaultValue();
    oldSO = object()->getParam(TStageObject::T_SO)->getDefaultValue();
  }
  void undo() const override { apply(oldZ, oldSO); }
  void redo() const override { apply(z, so); }
  int getSize() const override { return sizeof(*this); }
};
class ExplodeExr final : public MenuItemHandler {
public:
  ExplodeExr() : MenuItemHandler(MI_ExplodeDeepExr) {}
  void execute() override {
    using Options    = otexr::SplitOptions;
    auto *app        = TApp::instance();
    auto *parent     = QApplication::activeWindow();
    const auto title = QObject::tr("Explode Deep EXR to Levels");
    QString saved;
    try {
      auto *sheet = app->getCurrentXsheet()->getXsheet();
      int row     = app->getCurrentFrame()->getFrameIndex(),
          col     = app->getCurrentColumn()->getColumnIndex();
      if (!sheet || row < 0 || col < 0)
        throw std::runtime_error("Select a Deep EXR cell in the Xsheet.");
      auto cell   = sheet->getCell(row, col);
      auto *level = dynamic_cast<TXshDeepExrLevel *>(cell.getSimpleLevel());
      if (!level)
        throw std::runtime_error("Select a Deep EXR cell in the Xsheet.");
      QDialog dlg(parent);
      dlg.setWindowTitle(title);
      QFormLayout form(&dlg);
      QComboBox mode;
      mode.addItems({QObject::tr("Original column"), QObject::tr("ID channel"),
                     QObject::tr("Sample index"), QObject::tr("Depth slices")});
      QLineEdit channel("ObjectID");
      QDoubleSpinBox start, width;
      for (auto *box : {&start, &width}) {
        box->setDecimals(6);
        box->setRange(-1e12, 1e12);
      }
      width.setMinimum(0.000001);
      width.setValue(100);
      QSpinBox count;
      count.setRange(1, 64);
      count.setValue(10);
      QCheckBox restore(QObject::tr("Restore ColumnZ and SO"));
      QCheckBox expose(QObject::tr("Append levels to the Xsheet"));
      expose.setChecked(true);
      form.addRow(QObject::tr("Split current frame by"), &mode);
      form.addRow(QObject::tr("Channel name"), &channel);
      form.addRow(QObject::tr("First depth"), &start);
      form.addRow(QObject::tr("Slice width"), &width);
      form.addRow(QObject::tr("Slice count"), &count);
      form.addRow(&expose);
      form.addRow(&restore);
      auto update = [&]() {
        int m = mode.currentIndex();
        channel.setEnabled(m == Options::Identifier);
        start.setEnabled(m == Options::Slice);
        width.setEnabled(m == Options::Slice);
        count.setEnabled(m == Options::Slice);
        restore.setEnabled(m == Options::Column && expose.isChecked());
      };
      QObject::connect(&mode,
                       QOverload<int>::of(&QComboBox::currentIndexChanged),
                       &dlg, update);
      QObject::connect(&expose, &QCheckBox::toggled, &dlg, update);
      update();
      QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
      form.addRow(&buttons);
      QObject::connect(&buttons, &QDialogButtonBox::accepted, &dlg,
                       &QDialog::accept);
      QObject::connect(&buttons, &QDialogButtonBox::rejected, &dlg,
                       &QDialog::reject);
      if (dlg.exec() != QDialog::Accepted) return;
      auto dir = QFileDialog::getExistingDirectory(
          parent, QObject::tr("Choose parent folder for new EXR levels"));
      if (dir.isEmpty()) return;
      if (app->getCurrentXsheet()->getXsheet() != sheet ||
          sheet->getCell(row, col) != cell)
        throw std::runtime_error("The selected exposure changed.");
      int part    = -1;
      auto source = ExrLevel::resolveDeepFrame(level, cell.m_frameId, part);
      Options options{
          mode.currentIndex(), channel.text().toUtf8().toStdString(),
          start.value(),       width.value(),
          count.value(),       restore.isEnabled() && restore.isChecked()};
      auto image  = otexr::readDeepScanlines(nativePath(source.getQString()),
                                             part, otexr::frameLimits());
      auto layers = otexr::splitPoints(image, options);
      auto window = image.displayWindow;
      image       = {};
      QTemporaryDir folder(dir + "/DeepEXR-XXXXXX");
      if (!folder.isValid())
        throw std::runtime_error("Cannot create output folder.");
      QStringList paths;
      for (auto &entry : layers) {
        auto key       = entry.first;
        QString prefix = "Column";
        if (options.mode == Options::Identifier) prefix = "ID";
        if (options.mode == Options::Rank) {
          prefix = "Sample";
          key    = UINT32_MAX - key;
        }
        if (options.mode == Options::Slice) {
          prefix = "Slice";
          key    = options.slices - 1 - key;
        }
        auto path =
            folder.filePath(prefix + "_" + QString::number(key) + "_RGBA.exr");
        otexr::writeSplitFrame(nativePath(path), window, entry.second.pixels);
        paths.append(path);
        std::vector<otexr::FlatPoint>().swap(entry.second.pixels);
      }
      folder.setAutoRemove(false);
      saved = folder.path();
      if (expose.isChecked()) {
        IoCmd::LoadResourceArguments::ScopedBlock block;
        auto layer = layers.begin();
        for (const auto &path : paths) {
          if (app->getCurrentXsheet()->getXsheet() != sheet)
            throw std::runtime_error("Active sheet changed.");
          int destination = sheet->getColumnCount();
          IoCmd::LoadResourceArguments args{TFilePath(path)};
          args.importPolicy = IoCmd::LoadResourceArguments::LOAD;
          args.row0         = row;
          args.col0         = destination;
          args.expose       = true;
          if (IoCmd::loadResources(args, false, &block) != 1 ||
              args.loadedLevels.size() != 1 ||
              sheet->getCell(row, destination).getSimpleLevel() !=
                  args.loadedLevels.front())
            throw std::runtime_error(
                "Import stopped. Undo any partial import before retrying.");
          if (options.restore) {
            auto *placement = new PlacementUndo(destination, layer->second);
            TUndoManager::manager()->add(placement);
            placement->redo();
          }
          ++layer;
        }
      }
      QMessageBox::information(
          parent, title,
          QObject::tr("Saved %1 levels in %2").arg(paths.size()).arg(saved));
    } catch (const TException &e) {
      QMessageBox::warning(
          parent, title,
          QString::fromStdWString(e.getMessage()) + "\n" + saved);
    } catch (const std::exception &e) {
      QMessageBox::warning(parent, title,
                           QString::fromUtf8(e.what()) + "\n" + saved);
    } catch (...) {
      QMessageBox::warning(
          parent, title,
          QObject::tr("Could not split the Deep EXR.") + "\n" + saved);
    }
  }
} explodeExr;
}  // namespace
