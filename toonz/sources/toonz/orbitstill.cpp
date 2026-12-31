#include "hybridsceneviewer.h"
#include "orbitstill.h"

#include "tapp.h"
#include "texception.h"
#include "toonz/amlevelrender.h"
#include "toonz/tframehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheethandle.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QtCore/qscopeguard.h>
#include <exception>
#include <utility>

bool HybridSceneViewer::canSave3DView() const {
  auto *app   = TApp::instance();
  auto *scene = app->getCurrentScene()->getScene();
  auto *frame = app->getCurrentFrame();
  return is3DView() && !isPreviewEnabled() && !frame->isPlaying() &&
         !frame->isEditingLevel() && scene &&
         app->getCurrentXsheet()->getXsheet() == scene->getTopXsheet();
}

void HybridSceneViewer::save3DViewAsPng() {
  if (!canSave3DView()) return;
  auto *app           = TApp::instance();
  const auto *scene   = app->getCurrentScene()->getScene();
  const int row       = app->getCurrentFrame()->getFrame();
  const QString title = tr("Save 3D View as PNG");
  const QSize viewport(width(), height());
  QDialog dialog(this);
  dialog.setWindowTitle(title);
  auto *form = new QFormLayout(&dialog);
  form->addRow(new QLabel(
      tr("Frame %1 uses the current 3D angle and pose, without guides or "
         "final effects.\nA different aspect ratio shows more of the scene.")
          .arg(row + 1)));
  auto *preset = new QComboBox;
  preset->addItems(
      {tr("Viewer size"), tr("Full HD"), tr("4K UHD"), tr("Custom")});
  form->addRow(tr("Resolution"), preset);
  auto *w = new QSpinBox;
  auto *h = new QSpinBox;
  for (auto *box : {w, h}) {
    box->setRange(1, NativeModelProxyMaxSide);
    box->setSuffix(tr(" px"));
  }
  form->addRow(tr("Width"), w);
  form->addRow(tr("Height"), h);
  auto *warning =
      new QLabel(tr("Choose up to %1 pixels per side and %2 pixels in total.")
                     .arg(NativeModelProxyMaxSide)
                     .arg(NativeModelProxyMaxPixels));
  form->addRow(warning);
  auto *background = new QComboBox;
  background->addItem(tr("Transparent"), QColor(Qt::transparent));
  background->addItem(tr("White"), QColor(Qt::white));
  background->addItem(tr("Black"), QColor(Qt::black));
  form->addRow(tr("Background"), background);
  auto *drawings = new QCheckBox(tr("Include 2D drawings behind models"));
  drawings->setChecked(true);
  form->addRow(drawings);
  auto *wireframe = new QCheckBox(tr("Show model wireframes"));
  form->addRow(wireframe);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto *next =
      buttons->addButton(tr("Save As..."), QDialogButtonBox::AcceptRole);
  form->addRow(buttons);
  const auto validate = [=] {
    const bool valid =
        w->value() <= NativeModelProxyMaxSide &&
        h->value() <= NativeModelProxyMaxSide &&
        qint64(w->value()) * h->value() <= NativeModelProxyMaxPixels;
    warning->setVisible(!valid);
    next->setEnabled(valid);
  };
  for (auto *box : {w, h})
    connect(box, qOverload<int>(&QSpinBox::valueChanged), &dialog, validate);
  const auto setSize = [=](int i) {
    const QSize sizes[] = {viewport, {1920, 1080}, {3840, 2160}};
    const bool custom   = i < 0 || i >= 3;
    for (auto *box : {w, h}) {
      box->setEnabled(custom);
      const int n = custom ? NativeModelProxyMaxSide
                           : (box == w ? sizes[i].width() : sizes[i].height());
      box->setMaximum(std::max(n, NativeModelProxyMaxSide));
      if (!custom) box->setValue(n);
    }
    validate();
  };
  connect(preset, qOverload<int>(&QComboBox::currentIndexChanged), &dialog,
          setSize);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  setSize(0);
  if (dialog.exec() != QDialog::Accepted || !next->isEnabled()) return;

  const auto name = QFileDialog::getSaveFileName(
      this, title, tr("3D-View-%1.png").arg(row + 1, 4, 10, QChar('0')),
      tr("PNG image (*.png)"), nullptr, QFileDialog::DontConfirmOverwrite);
  if (name.isEmpty()) return;
  const auto path = OrbitStill::pngPath(name);
  if (path.isEmpty()) {
    QMessageBox::warning(this, title,
                         tr("Choose a regular file with a .png extension."));
    return;
  }
  if (QFileInfo::exists(path) &&
      QMessageBox::question(this, title, tr("Replace %1?").arg(path),
                            QMessageBox::Yes | QMessageBox::Cancel,
                            QMessageBox::Cancel) != QMessageBox::Yes)
    return;
  if (!canSave3DView() || app->getCurrentScene()->getScene() != scene ||
      app->getCurrentFrame()->getFrame() != row ||
      QSize(width(), height()) != viewport) {
    QMessageBox::warning(this, title,
                         tr("The scene or view changed. Try again."));
    return;
  }

  QString error;
  try {
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto restore =
        qScopeGuard([] { QApplication::restoreOverrideCursor(); });
    auto image = capture3DView(QSize(w->value(), h->value()),
                               drawings->isChecked(), wireframe->isChecked());
    if (image.isNull())
      error = tr("Could not render the 3D view. Try a smaller resolution.");
    else if (!OrbitStill::hasArtwork(image))
      error = tr("No artwork is visible in this view.");
    else if (!OrbitStill::save(path, std::move(image),
                               background->currentData().value<QColor>()))
      error = tr("Could not save the PNG image.\n%1").arg(path);
  } catch (const TException &e) {
    error = QString::fromStdWString(e.getMessage());
  } catch (const std::exception &e) {
    error = QString::fromUtf8(e.what());
  }
  if (!error.isEmpty()) QMessageBox::warning(this, title, error);
}
