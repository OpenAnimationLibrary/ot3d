#include "vectoractionmenu.h"

#include "functioneditortracks.h"
#include "tapp.h"
#include "texception.h"
#include "tstroke.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/vectoraction.h"
#include "toonzqt/dvdialog.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QLabel>
#include <QMutexLocker>
#include <QSaveFile>
#include <QSignalBlocker>

#include <algorithm>
#include <limits>

namespace {

struct Target {
  TXsheet *xsheet;
  TXshLevelColumnP column;
  TXshCell cell;
  int row;

  bool isCurrent() const {
    auto *app       = TApp::instance();
    const int index = column->getIndex();
    return app->getCurrentXsheet()->getXsheet() == xsheet && index >= 0 &&
           xsheet->getColumn(index) == column.getPointer() &&
           !app->getCurrentFrame()->isPlaying() && !column->isLocked() &&
           xsheet->getCell(row, index) == cell;
  }

  QString path(const TFilePath &file) const {
    return xsheet->getScene()->decodeFilePath(file).getQString();
  }

  void change(const VectorActionBinding &binding, const QString &label) const {
    auto *app = TApp::instance();
    changeVectorActionBinding(column.getPointer(), binding,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              label);
  }

  void attach(const QString &path, std::shared_ptr<const VectorAction> action,
              const QString &label) const {
    auto previous = column->getVectorAction();
    VectorActionBinding next{cell.m_level, cell.m_frameId, TFilePath(path), row,
                             std::move(action)};
    if (previous.matches(cell)) next.others = previous.layers();
    change(next, label);
    TApp::instance()->getCurrentFrame()->setFrame(row);
  }
};

bool isActionPath(const QString &path) {
  return QFileInfo(path).suffix().compare("vact", Qt::CaseInsensitive) == 0;
}

QString chooseSavePath(QWidget *parent, const QString &title,
                       const QString &suggested) {
  QString path = QFileDialog::getSaveFileName(
      parent, title, suggested, QObject::tr("Vector Actions (*.vact)"), nullptr,
      QFileDialog::DontConfirmOverwrite);
  if (path.isEmpty()) return {};
  if (QFileInfo(path).suffix().isEmpty()) path += ".vact";
  const QFileInfo info(path);
  if (!isActionPath(path) ||
      (info.isSymLink() && !isActionPath(info.canonicalFilePath())))
    throw TException(
        QObject::tr("Choose a file with the .vact extension.").toStdWString());
  if (info.exists() &&
      QMessageBox::question(parent, title,
                            QObject::tr("Overwrite %1?").arg(path)) !=
          QMessageBox::Yes)
    return {};
  return info.absoluteFilePath();
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    throw TException(QObject::tr("Could not save the vector Action.\n%1")
                         .arg(file.errorString())
                         .toStdWString());
}

QByteArray readActionBytes(const QString &path) {
  QFile file(path);
  if (!isActionPath(path) || !QFileInfo(path).isFile() ||
      !file.open(QIODevice::ReadOnly))
    throw TException(
        QObject::tr("Choose an existing .vact file.").toStdWString());
  const auto bytes = file.read(VectorAction::MaxBytes + 1);
  if (file.error() != QFileDevice::NoError)
    throw TException(file.errorString().toStdWString());
  return bytes;
}

VectorAction readFile(const QString &path) {
  return VectorAction::read(readActionBytes(path));
}

std::shared_ptr<const VectorAction> readFile(const QString &path,
                                             const TVectorImageP &image) {
  auto action = std::make_shared<VectorAction>(readFile(path));
  if (!action->matches(image))
    throw TException(
        action->strokeIds.empty()
            ? QObject::tr("The vector Action requires the same stroke "
                          "order and control point layout as its source "
                          "drawing.")
                  .toStdWString()
            : QObject::tr("No compatible stroke IDs were found. "
                          "Load the original drawing saved with this Action.")
                  .toStdWString());
  // Establish a local reference for legacy files and exact-layout retargets.
  if (action->strokeIds.empty() &&
      image->getStrokeCount() == action->topology.size())
    action->sourceDigest = VectorAction::forDrawing(image, false).sourceDigest;
  return action;
}

bool confirmReplace(const Target &target, QWidget *parent,
                    const QString &title) {
  const auto binding = target.column->getVectorAction();
  return !binding.action || binding.matches(target.cell) ||
         QMessageBox::question(
             parent, title,
             QObject::tr(
                 "Replace all Actions on the other drawing in this column?")) ==
             QMessageBox::Yes;
}

void checkActionPath(const Target &target, const QString &path,
                     bool saving = false) {
  const auto binding = target.column->getVectorAction();
  if (!binding.matches(target.cell)) return;
  auto check = [&](const TFilePath &other) {
    if (!other.isEmpty() && QFileInfo(target.path(other)) == QFileInfo(path))
      throw TException(
          QObject::tr("This Action is already attached. Select it in "
                      "Active Action or choose a different file.")
              .toStdWString());
  };
  if (!saving) check(binding.path);
  for (const auto &layer : binding.others) check(layer.path);
}

QByteArray fingerprint(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

void enableAutoSave(TXshLevelColumn *column, const QString &path,
                    const QByteArray &baseline) {
  const auto file = QFileInfo(path).absoluteFilePath();
  column->setVectorActionWriter([file, expected = fingerprint(baseline)](
                                    const VectorAction &action) mutable {
    try {
      const auto bytes = action.write();
      if (QFileInfo(file).isSymLink() ||
          fingerprint(readActionBytes(file)) != expected)
        throw TException(
            QObject::tr("The Action file changed outside this column.")
                .toStdWString());
      writeFile(file, bytes);
      expected = fingerprint(bytes);
      return true;
    } catch (const TException &error) {
      const auto message =
          QObject::tr(
              "Auto Save Action paused for %1.\n%2\n"
              "Your edits remain in the scene. Use Save Action to save a copy.")
              .arg(file, QString::fromStdWString(error.getMessage()));
      // Show warnings after the current undo transaction has completed.
      QTimer::singleShot(0, [message] { DVGui::warning(message); });
      return false;
    }
  });
}

// Show Action slots alongside their current drawing targets. A lost channel
// stays in the file until the animator explicitly chooses a new target.
void remapPoint(const Target &target, QWidget *parent) {
  auto binding = target.column->getVectorAction();
  const TVectorImageP image(target.cell.getImage(false));
  if (!binding.matches(target.cell) || !image || !image->getStrokeCount() ||
      !target.cell.getSimpleLevel() ||
      target.cell.getSimpleLevel()->isReadOnly() ||
      binding.action->channels.empty())
    return;

  const auto resolved = binding.action->resolvedPoints(image);
  QDialog dialog(parent);
  dialog.setWindowTitle(QObject::tr("Remap Vector Action Point"));
  QFormLayout form(&dialog);
  QComboBox channel;
  std::vector<VectorAction::Point> keys;
  int firstMissing = -1;
  for (const auto &entry : binding.action->channels) {
    const auto key   = entry.first;
    const auto found = resolved.find(key);
    if (found == resolved.end() && firstMissing < 0)
      firstMissing = int(keys.size());
    keys.push_back(key);
    const auto targetLabel = found == resolved.end()
                                 ? QObject::tr("Unresolved")
                                 : QObject::tr("Stroke %1, point %2")
                                       .arg(found->second.first + 1)
                                       .arg(found->second.second + 1);
    channel.addItem(QObject::tr("Stroke %1, point %2 → %3")
                        .arg(key.first + 1)
                        .arg(key.second + 1)
                        .arg(targetLabel));
  }
  if (firstMissing >= 0) channel.setCurrentIndex(firstMissing);

  QSpinBox stroke, point;
  QLabel coordinates;
  stroke.setRange(1, int(image->getStrokeCount()));
  const auto update = [&] {
    QMutexLocker lock(image->getMutex());
    if (stroke.value() > int(image->getStrokeCount())) return;
    const auto *curve = image->getStroke(stroke.value() - 1);
    const QSignalBlocker blocker(&point);
    point.setRange(1, curve->getControlPointCount() - int(curve->isSelfLoop()));
    const auto pos = curve->getControlPoint(point.value() - 1);
    coordinates.setText(QObject::tr("%1 at (%2, %3)")
                            .arg(point.value() % 2 ? QObject::tr("Anchor")
                                                   : QObject::tr("Handle"))
                            .arg(pos.x, 0, 'f', 2)
                            .arg(pos.y, 0, 'f', 2));
  };
  QObject::connect(&stroke, qOverload<int>(&QSpinBox::valueChanged), &dialog,
                   update);
  QObject::connect(&point, qOverload<int>(&QSpinBox::valueChanged), &dialog,
                   update);
  update();
  form.addRow(QObject::tr("Action channel"), &channel);
  form.addRow(QObject::tr("Drawing stroke"), &stroke);
  form.addRow(QObject::tr("Drawing point"), &point);
  form.addRow(&coordinates);
  form.addRow(new QLabel(
      QObject::tr("This moves all keys on the selected channel.\nSave the "
                  "level to keep the point IDs.")));
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  form.addRow(&buttons);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  const auto reference = VectorAction::forDrawing(image, false).sourceDigest;
  if (dialog.exec() != QDialog::Accepted || !target.isCurrent() ||
      target.column->getVectorAction().revision != binding.revision)
    return;
  const TVectorImageP current(target.cell.getImage(true));
  if (!current || reference.isEmpty() ||
      target.cell.getSimpleLevel()->isReadOnly() ||
      reference != VectorAction::forDrawing(current, false).sourceDigest ||
      resolved != binding.action->resolvedPoints(current))
    throw TException(
        QObject::tr("The drawing changed. Choose the target again.")
            .toStdWString());
  const auto key = keys.at(channel.currentIndex());
  const VectorAction::Point destination(stroke.value() - 1, point.value() - 1);
  if (resolved.count(key) && resolved.at(key) == destination &&
      !binding.action->pointIds.empty())
    return;
  auto action = std::make_shared<VectorAction>(*binding.action);
  action->remap(key, destination, current);
  target.cell.getSimpleLevel()->touchFrame(target.cell.m_frameId);
  action->write();  // Check the embedded snapshot size before committing.
  binding.action = std::move(action);
  target.change(binding, dialog.windowTitle());
}

template <typename Command>
void runCommand(const Target &target, Command command) {
  if (!target.isCurrent()) return;
  try {
    command();
  } catch (const TException &error) {
    DVGui::warning(QString::fromStdWString(error.getMessage()));
  }
}

}  // namespace

bool vectorActionFileDiffers(const ToonzScene &scene,
                             const VectorActionBinding &binding) {
  if (!binding.action) return false;
  if (binding.path.isEmpty()) return true;
  try {
    const auto saved =
        readFile(scene.decodeFilePath(binding.path).getQString());
    return saved.strokeIds != binding.action->strokeIds ||
           saved.pointIds != binding.action->pointIds ||
           saved.remaps != binding.action->remaps ||
           saved.topology != binding.action->topology ||
           saved.channels != binding.action->channels;
  } catch (const TException &) {
    return true;
  }
}

void reloadVectorActionFromFile(TXshLevelColumn *column, QWidget *parent) {
  auto *app          = TApp::instance();
  auto *xsheet       = app->getCurrentXsheet()->getXsheet();
  const int index    = column->getIndex();
  const auto current = column->getVectorAction();
  if (!xsheet || column->getXsheet() != xsheet || index < 0 ||
      xsheet->getColumn(index) != column || column->isLocked() ||
      app->getCurrentFrame()->isPlaying() || !current.action ||
      current.path.isEmpty())
    return;

  const TXshLevelColumnP owner(column);
  const auto title = QObject::tr("Reload Vector Action");
  try {
    const TXshCell cell(current.level, current.fid);
    const auto path = xsheet->getScene()->decodeFilePath(current.path);
    auto binding    = current;
    binding.action =
        readFile(path.getQString(), TVectorImageP(cell.getImage(false)));
    if (QMessageBox::question(parent, title,
                              QObject::tr("Replace the attached keys with the "
                                          "saved keys from %1?")
                                  .arg(path.getQString())) !=
            QMessageBox::Yes ||
        app->getCurrentXsheet()->getXsheet() != xsheet ||
        owner->getXsheet() != xsheet || owner->getIndex() < 0 ||
        xsheet->getColumn(owner->getIndex()) != owner.getPointer() ||
        app->getCurrentFrame()->isPlaying() || owner->isLocked() ||
        owner->getVectorAction().revision != current.revision)
      return;
    owner->setVectorActionWriter({});
    changeVectorActionBinding(owner.getPointer(), binding,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              title);
  } catch (const TException &error) {
    DVGui::warning(QString::fromStdWString(error.getMessage()));
  }
}

void editVectorActionLayer(TXshLevelColumn *column, QWidget *parent) {
  auto *app   = TApp::instance();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (!column || !sheet) return;
  const TXshLevelColumnP owner(column);
  auto binding   = owner->getVectorAction();
  auto isCurrent = [&] {
    const int index = owner->getIndex();
    return sheet == app->getCurrentXsheet()->getXsheet() && index >= 0 &&
           sheet->getColumn(index) == owner.getPointer() &&
           !owner->isLocked() && !app->getCurrentFrame()->isPlaying() &&
           owner->getVectorAction().revision == binding.revision;
  };
  if (!binding.action || !isCurrent()) return;

  QDialog dialog(parent);
  dialog.setWindowTitle(QObject::tr("Vector Action Layer Settings"));
  QFormLayout form(&dialog);
  QSpinBox position, start, loop;
  position.setRange(1, int(binding.others.size()) + 1);
  position.setValue(binding.activeIndex() + 1);
  position.setToolTip(QObject::tr("Layer 1 is evaluated first."));
  start.setRange(1, (std::numeric_limits<int>::max)());
  start.setValue(std::min(binding.startRow, start.maximum() - 1) + 1);
  loop.setRange(0, (std::numeric_limits<int>::max)());
  loop.setSpecialValueText(QObject::tr("Off"));
  loop.setValue(binding.playback.loopFrames);
  loop.setToolTip(
      QObject::tr("Repeat this many scene frames from the start. "
                  "Off holds the last key."));
  QComboBox mode;
  mode.addItems({QObject::tr("Add"), QObject::tr("Replace"),
                 QObject::tr("Blend"), QObject::tr("Subtract")});
  mode.setCurrentIndex(int(binding.playback.mode));
  mode.setToolTip(
      QObject::tr("Replace overrides lower offsets on keyed points. "
                  "Blend crossfades with them."));
  QDoubleSpinBox weight;
  weight.setRange(0, 100);
  weight.setSuffix("%");
  weight.setValue(binding.playback.influence * 100);
  QCheckBox mute(QObject::tr("Mute")), solo(QObject::tr("Solo"));
  mute.setChecked(binding.playback.mute);
  solo.setChecked(binding.playback.solo);
  form.addRow(QObject::tr("Layer Order"), &position);
  form.addRow(QObject::tr("Start Frame"), &start);
  form.addRow(QObject::tr("Loop Length (Frames)"), &loop);
  form.addRow(QObject::tr("Mix Mode"), &mode);
  form.addRow(QObject::tr("Influence"), &weight);
  form.addRow(&mute, &solo);
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  form.addRow(&buttons);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted || !isCurrent()) return;

  const int index = position.value() - 1;
  VectorActionPlayback playback{
      static_cast<VectorActionMode>(mode.currentIndex()), weight.value() / 100,
      loop.value(), mute.isChecked(), solo.isChecked()};
  if (binding.activeIndex() == index && binding.startRow == start.value() - 1 &&
      binding.playback == playback)
    return;
  binding.position = index;
  binding.startRow = start.value() - 1;
  binding.playback = playback;
  changeVectorActionBinding(owner.getPointer(), binding, app->getCurrentScene(),
                            app->getCurrentXsheet(), dialog.windowTitle());
}

void createVectorAction(TXshLevelColumn *column, int row, QWidget *parent) {
  if (!column || !column->getXsheet() || row < 0) return;
  const auto cell = column->getCell(row);
  if (!cell.m_level || cell.m_level->getType() != PLI_XSHLEVEL) return;
  const Target target{column->getXsheet(), TXshLevelColumnP(column), cell, row};
  runCommand(target, [&] {
    const auto title = QObject::tr("Create Vector Action");
    const auto suggested =
        target.path(target.cell.m_level->getPath().withType("vact"));
    if (!confirmReplace(target, parent, title) || !target.isCurrent()) return;
    const auto path = chooseSavePath(parent, title, suggested);
    if (path.isEmpty() || !target.isCurrent()) return;
    checkActionPath(target, path);
    const TVectorImageP image(target.cell.getImage(true));
    if (!image || !image->getStrokeCount())
      throw TException(
          QObject::tr("Choose a vector drawing with strokes.").toStdWString());
    auto action =
        std::make_shared<const VectorAction>(VectorAction::forDrawing(image));
    target.cell.getSimpleLevel()->touchFrame(target.cell.m_frameId);
    const auto bytes = action->write();
    writeFile(path, bytes);
    target.attach(path, action, title);
    enableAutoSave(target.column.getPointer(), path, bytes);
  });
}

void addVectorActionMenu(QMenu &menu, TXsheet *xsheet, int row, int index) {
  auto *app = TApp::instance();
  if (!xsheet || !xsheet->getScene() || row < 0 || index < 0 ||
      app->getCurrentFrame()->isPlaying())
    return;

  const auto cell = xsheet->getCell(row, index);
  auto *xcolumn   = xsheet->getColumn(index);
  auto *column    = xcolumn ? xcolumn->getLevelColumn() : nullptr;
  if (!column || !cell.m_level || cell.m_level->getType() != PLI_XSHLEVEL)
    return;

  const Target target{xsheet, TXshLevelColumnP(column), cell, row};
  auto *actions = menu.addMenu(QObject::tr("Action"));
  actions->setEnabled(!column->isLocked());
  auto *parent = menu.parentWidget();

  actions->addAction(QObject::tr("Create Action…"), actions, [target, parent] {
    if (target.isCurrent())
      createVectorAction(target.column.getPointer(), target.row, parent);
  });

  actions->addAction(
      QObject::tr("Load Action…"), actions, [target, parent] {
        runCommand(target, [&] {
          const auto title = QObject::tr("Load Vector Action");
          if (!confirmReplace(target, parent, title) || !target.isCurrent())
            return;
          const auto path = QFileDialog::getOpenFileName(
              parent, title,
              QFileInfo(target.path(target.cell.m_level->getPath()))
                  .absolutePath(),
              QObject::tr("Vector Actions (*.vact)"));
          if (path.isEmpty() || !target.isCurrent()) return;
          checkActionPath(target, path);
          const TVectorImageP image(target.cell.getImage(false));
          if (!image) return;
          auto action = std::make_shared<VectorAction>(readFile(path));
          if (!action->matches(image)) {
            if (action->channels.empty() ||
                QMessageBox::question(
                    parent, title,
                    QObject::tr(
                        "No matching targets were found. Attach the keys "
                        "without playback "
                        "and use Remap Control Point to choose targets?"),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) != QMessageBox::Yes)
              return;
          } else if (action->strokeIds.empty() &&
                     action->sourceDigest.isEmpty()) {
            if (QMessageBox::question(
                    parent, title,
                    QObject::tr(
                        "This legacy Action has no stroke IDs or drawing "
                        "fingerprint. "
                        "Use the current stroke and control point order?"),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) != QMessageBox::Yes)
              return;
            action->sourceDigest =
                VectorAction::forDrawing(image, false).sourceDigest;
          }
          if (!target.isCurrent()) return;
          target.attach(path, std::move(action), title);
        });
      });

  const auto current = column->getVectorAction();
  if (!current.matches(cell)) return;
  actions->addSeparator();
  auto *active = actions->addMenu(QObject::tr("Active Action"));
  const auto ordered = current.layers();
  for (int i = 0; i < int(ordered.size()); ++i) {
    const auto &layer = ordered[i];
    auto *item        = active->addAction(
               QObject::tr("%1. %2 (frame %3)")
                   .arg(i + 1)
                   .arg(QFileInfo(target.path(layer.path)).fileName())
                   .arg(qint64(layer.startRow) + 1));
    item->setCheckable(true);
    item->setChecked(i == current.activeIndex());
    item->setEnabled(!item->isChecked());
    QObject::connect(
        item, &QAction::triggered, active,
        [target, i, revision = current.revision] {
          if (!target.isCurrent()) return;
          auto binding = target.column->getVectorAction();
          if (binding.revision != revision) return;
          binding.setLayers(binding.layers(), i);
          target.change(binding, QObject::tr("Select Active Vector Action"));
        });
  }
  actions->addAction(QObject::tr("Layer Settings…"), actions, [target, parent] {
    if (target.isCurrent())
      editVectorActionLayer(target.column.getPointer(), parent);
  });
  actions->addAction(
      QObject::tr("Duplicate Active Action As…"), actions,
      [target, parent, revision = current.revision] {
        runCommand(target, [&] {
          auto binding = target.column->getVectorAction();
          if (binding.revision != revision) return;
          const auto title = QObject::tr("Duplicate Vector Action");
          const QFileInfo file(target.path(binding.path));
          const auto path =
              chooseSavePath(parent, title,
                             file.absolutePath() + "/" +
                                 file.completeBaseName() + "-copy.vact");
          if (path.isEmpty() || !target.isCurrent() ||
              target.column->getVectorAction().revision != revision)
            return;
          checkActionPath(target, path);
          const auto bytes = binding.action->write();
          writeFile(path, bytes);
          // The immutable snapshot is shared until edited. Give the copy its
          // own file so automatic saves never overwrite the source layer.
          binding.others   = binding.layers();
          binding.instanceId = QUuid::createUuid();
          binding.position = -1;
          binding.path     = TFilePath(path);
          binding.startRow = target.row;
          target.change(binding, title);
          enableAutoSave(target.column.getPointer(), path, bytes);
        });
      });
  actions
      ->addAction(QObject::tr("Remap Control Point…"), actions,
                  [target, parent, revision = current.revision] {
                    runCommand(target, [&] {
                      if (target.column->getVectorAction().revision == revision)
                        remapPoint(target, parent);
                    });
                  })
      ->setEnabled(!current.action->channels.empty() && cell.getSimpleLevel() &&
                   !cell.getSimpleLevel()->isReadOnly());
  auto *automatic =
      actions->addAction(QObject::tr("Auto Save Action (This Session)"));
  automatic->setCheckable(true);
  automatic->setEnabled(!current.path.isEmpty());
  automatic->setChecked(column->autoSavesVectorAction());
  QObject::connect(
      automatic, &QAction::triggered, actions,
      [target, revision = current.revision](bool enabled) {
        runCommand(target, [&] {
          const auto binding = target.column->getVectorAction();
          if (binding.revision != revision) return;
          if (!enabled) {
            target.column->setVectorActionWriter({});
            return;
          }
          const auto path  = target.path(binding.path);
          const auto bytes = readActionBytes(path);
          const auto saved = VectorAction::read(bytes);
          if (saved.strokeIds != binding.action->strokeIds ||
              saved.pointIds != binding.action->pointIds ||
              saved.remaps != binding.action->remaps ||
              saved.topology != binding.action->topology ||
              saved.channels != binding.action->channels)
            throw TException(
                QObject::tr("The file differs. Save or reload the Action "
                            "before enabling automatic saves.")
                    .toStdWString());
          enableAutoSave(target.column.getPointer(), path, bytes);
        });
      });
  const auto saveLabel = vectorActionFileDiffers(*xsheet->getScene(), current)
                             ? QObject::tr("Save Action… (File Differs)")
                             : QObject::tr("Save Action…");
  actions->addAction(saveLabel, actions, [target, parent] {
    runCommand(target, [&] {
      auto binding = target.column->getVectorAction();
      if (!binding.matches(target.cell)) return;
      const auto path = chooseSavePath(
          parent, QObject::tr("Save Vector Action"), target.path(binding.path));
      if (path.isEmpty() || !target.isCurrent() ||
          binding.revision != target.column->getVectorAction().revision)
        return;
      checkActionPath(target, path, true);
      const auto bytes = binding.action->write();
      writeFile(path, bytes);
      const TFilePath saved(path);
      if (saved != binding.path) {
        binding.path = saved;
        target.change(binding, QObject::tr("Set Vector Action File"));
      }
      enableAutoSave(target.column.getPointer(), path, bytes);
    });
  });
  actions
      ->addAction(QObject::tr("Reload Action from File…"), actions,
                  [target, parent] {
                    if (target.isCurrent())
                      reloadVectorActionFromFile(target.column.getPointer(),
                                                 parent);
                  })
      ->setEnabled(!current.path.isEmpty());
  actions
      ->addAction(
          QObject::tr("Set Start to This Frame"), actions,
          [target] {
            if (!target.isCurrent()) return;
            auto binding = target.column->getVectorAction();
            if (!binding.matches(target.cell) || binding.startRow == target.row)
              return;
            binding.startRow = target.row;
            target.change(binding, QObject::tr("Move Vector Action Start"));
          })
      ->setEnabled(current.startRow != row);
  actions->addAction(QObject::tr("Remove Active Action"), actions,
                     [target, revision = current.revision] {
                       if (!target.isCurrent()) return;
                       auto binding = target.column->getVectorAction();
                       if (binding.revision != revision) return;
                       auto layers     = binding.layers();
                       const int index = binding.activeIndex();
                       layers.erase(layers.begin() + index);
                       binding.setLayers(
                           layers, std::min(index, int(layers.size()) - 1));
                       target.change(
                           binding, QObject::tr("Remove Active Vector Action"));
                     });
  actions
      ->addAction(
          QObject::tr("Show Control Point in Function Editor…"), actions,
          [target, parent] {
            if (!target.isCurrent()) return;
            const auto binding = target.column->getVectorAction();
            if (!binding.matches(target.cell) ||
                binding.action->channels.empty())
              return;
            QStringList labels;
            std::vector<VectorAction::Point> points;
            for (const auto &[point, keys] : binding.action->channels) {
              labels << QObject::tr("Stroke %1, Point %2")
                            .arg(point.first + 1)
                            .arg(point.second + 1);
              points.push_back(point);
            }
            bool ok           = false;
            const auto choice = QInputDialog::getItem(
                parent, QObject::tr("Vector Action Curves"),
                QObject::tr("Control Point"), labels, 0, false, &ok);
            const int selected = labels.indexOf(choice);
            if (ok && selected >= 0 && target.isCurrent() &&
                target.column->getVectorAction().revision == binding.revision)
              showVectorActionInFunctionEditor(target.column.getPointer(),
                                               points[selected]);
          })
      ->setEnabled(!current.action->channels.empty());
}
