// Exercise actual dialog input without an OpenGL context or a running Viewer.
#include "../../toonz/ampaintdialog.h"
#include "amfixture.h"
#include "ampaintsurface.h"

#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QImage>
#include <QMouseEvent>
#include <QPushButton>
#include <QTimer>

namespace {
bool named(const QWidget *widget) {
  return widget && !widget->accessibleName().trimmed().isEmpty();
}

bool described(const QWidget *widget) {
  return named(widget) && !widget->toolTip().trimmed().isEmpty();
}

void drag(QWidget *canvas) {
  const QPointF start(canvas->width() * .38, canvas->height() * .5);
  const QPointF end(canvas->width() * .62, start.y());
  QMouseEvent press(QEvent::MouseButtonPress, start, Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QMouseEvent move(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton,
                   Qt::NoModifier);
  QMouseEvent release(QEvent::MouseButtonRelease, end, Qt::LeftButton,
                      Qt::NoButton, Qt::NoModifier);
  for (auto *event : {&press, &move, &release})
    QApplication::sendEvent(canvas, event);
}
}  // namespace

void checkPaintDialog() {
  auto document = otam::parse(amtest::source);
  auto mesh     = otam::previewMesh(document);
  bool mappingAccessible = false;
  QTimer::singleShot(0, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) {
      QApplication::closeAllWindows();
      return;
    }
    mappingAccessible =
        described(dialog->findChild<QWidget *>("AMPaintMappingView")) &&
        described(dialog->findChild<QWidget *>("AMPaintResolution")) &&
        described(dialog->findChild<QWidget *>("AMPaintPatch")) &&
        named(dialog->findChild<QWidget *>("AMPaintModelMap")) &&
        named(dialog->findChild<QWidget *>("AMPaintTextureMap"));
    dialog->reject();
  });
  if (chooseAMPaintSurface(nullptr, document, mesh, 0) || !mappingAccessible)
    throw std::runtime_error("Patch Painter mapping accessibility");

  // Add an identical quad just behind the first. Their texture islands
  // occupy the top left and top right quadrants, respectively.
  auto &patches = document.models.front().patches;
  patches.push_back(patches.front());
  const auto layout = otam::makePaintLayout(document.models.front(), 1024);
  auto back         = mesh.triangles;
  for (auto &t : back) {
    t.patch = 1;
    for (auto &v : t.vertices) v[2] -= 1;
    mesh.triangles.push_back(t);
  }
  QImage pixels(1024, 1024, QImage::Format_ARGB32_Premultiplied);
  pixels.fill(Qt::transparent);
  const QImage blank = pixels;
  const QColor ink(35, 115, 241);
  auto run = [&](int mode, bool accept) {
    bool done = false;
    bool accessible = false;
    QTimer::singleShot(0, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) {
        QApplication::closeAllWindows();
        return;
      }
      auto *canvas = dialog->findChild<QWidget *>("AMModelPaintCanvas");
      auto *tool   = dialog->findChild<QComboBox *>("AMPaintTool");
      auto *undo   = dialog->findChild<QPushButton *>("AMPaintUndo");
      auto *redo   = dialog->findChild<QPushButton *>("AMPaintRedo");
      auto *apply  = dialog->findChild<QPushButton *>("AMPaintApply");
      accessible   = named(canvas) &&
                   named(dialog->findChild<QWidget *>("AMPaintTexture")) &&
                   described(tool) &&
                   described(dialog->findChild<QWidget *>("AMPaintView")) &&
                   described(dialog->findChild<QWidget *>("AMPaintSize"));
      if (canvas && tool && undo && redo && apply) {
        tool->setCurrentIndex(mode);
        drag(canvas);
        if (undo->isEnabled()) {
          undo->click();
          if (redo->isEnabled()) {
            redo->click();
            done = true;
          }
        }
      }
      if (done && accept)
        apply->click();
      else
        dialog->reject();
    });
    const bool changed = editAMPaintSurface(nullptr, mesh, layout, pixels, ink);
    if (!accessible)
      throw std::runtime_error("Patch Painter editor accessibility");
    if (!done || changed != accept)
      throw std::runtime_error("Patch Painter dialog input");
  };
  run(0, true);
  if (pixels.pixel(256, 256) != ink.rgb() || pixels.pixel(55, 55))
    throw std::runtime_error(
        "Brush missed the stroke or filled its whole patch");
  const QImage stroke = pixels;
  run(1, false);
  if (pixels != stroke)
    throw std::runtime_error("Canceled paint changed the surface");
  run(1, true);
  if (pixels != blank) throw std::runtime_error("Eraser left brush pixels");
  run(2, true);
  if (pixels.pixel(55, 55) != ink.rgb() || pixels.pixel(256, 256) != ink.rgb())
    throw std::runtime_error("Patch fill missed its island");
  run(3, true);
  if (pixels != blank)
    throw std::runtime_error(
        "Clear Patch left paint or ink reached the hidden quad");
}
