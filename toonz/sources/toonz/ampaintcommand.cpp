#include "ampaintdialog.h"

#include "historytypes.h"
#include "hybridsceneviewer.h"
#include "menubarcommandids.h"
#include "tapp.h"
#include "tcolorstyles.h"
#include "toonzqt/menubarcommand.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "tundo.h"

#include <QMessageBox>
#include <QPointer>

namespace {
class CreatePaintSurfaceUndo final : public TUndo {
  TXshAMLevelP m_level;
  ToonzScene *m_scene;
  std::string m_revision;
  int m_resolution;

public:
  CreatePaintSurfaceUndo(TXshAMLevel *level, const std::string &revision,
                         int resolution)
      : m_level(level)
      , m_scene(level->getScene())
      , m_revision(revision)
      , m_resolution(resolution) {}

  bool apply(bool create) const {
    auto *scene = TApp::instance()->getCurrentScene();
    if (!m_scene || scene->getScene() != m_scene ||
        m_level->getScene() != m_scene)
      return false;
    try {
      const bool changed =
          create ? m_level->createPaintSurface(m_resolution, m_revision)
                 : m_level->removePaintSurface(m_revision);
      if (changed) scene->notifySceneChanged();
      return changed;
    } catch (const std::exception &e) {
      QMessageBox::warning(nullptr, QObject::tr("Patch Painter"),
                           QString::fromUtf8(e.what()));
      return false;
    }
  }
  void undo() const override { apply(false); }
  void redo() const override { apply(true); }
  int getSize() const override {
    return int(sizeof(*this) + m_revision.size());
  }
  QString getHistoryString() override {
    return QObject::tr("Create A:M Paint Surface");
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

void refreshPaint() {
  auto *app = TApp::instance();
  app->getCurrentScene()->notifySceneChanged();
  app->getCurrentXsheet()->notifyXsheetChanged();
}

// One scene history entry per accepted session. The same compressed pixel
// difference works in both directions, even for strokes on distant islands.
class PaintUndo final : public TUndo {
  TXshAMLevelP m_level;
  ToonzScene *m_scene;
  std::string m_revision;
  QByteArray m_delta, m_before, m_after;

  void restore(const QByteArray &expected) const {
    if (!m_scene ||
        TApp::instance()->getCurrentScene()->getScene() != m_scene ||
        m_level->getScene() != m_scene || m_level->revision() != m_revision)
      return;
    try {
      const auto surface = m_level->paintSurface();
      if (!surface || surface->digest != expected) return;
      QImage pixels          = surface->pixels.copy();
      const QByteArray delta = qUncompress(m_delta);
      if (pixels.isNull() || pixels.sizeInBytes() != delta.size()) return;
      auto *out = pixels.bits();
      for (int i = 0; i < delta.size(); ++i) out[i] ^= uchar(delta.at(i));
      if (m_level->setPaintPixels(pixels, m_revision)) refreshPaint();
    } catch (const std::exception &e) {
      QMessageBox::warning(nullptr, QObject::tr("Patch Painter"),
                           QString::fromUtf8(e.what()));
    }
  }

public:
  PaintUndo(TXshAMLevel *level, const AMPaintSurface &before,
            const QImage &pixels)
      : m_level(level)
      , m_scene(level->getScene())
      , m_revision(level->revision())
      , m_before(before.digest) {
    QByteArray bytes(int(pixels.sizeInBytes()), Qt::Uninitialized);
    auto *out       = bytes.data();
    const auto *src = before.pixels.constBits(), *dst = pixels.constBits();
    for (int i = 0; i < bytes.size(); ++i) out[i] = char(src[i] ^ dst[i]);
    m_delta = qCompress(bytes, 1);
    if (m_delta.isEmpty())
      throw std::runtime_error("Could not store paint undo.");
  }
  bool apply(const QImage &pixels) {
    if (!m_level->setPaintPixels(pixels, m_revision)) return false;
    m_after = m_level->paintSurface()->digest;
    refreshPaint();
    return true;
  }
  void undo() const override { restore(m_after); }
  void redo() const override { restore(m_before); }
  int getSize() const override {
    return int(sizeof(*this) + m_revision.size() + m_delta.size() +
               m_before.size() + m_after.size());
  }
  QString getHistoryString() override { return QObject::tr("Paint A:M Model"); }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

QColor initialInk(const otam::Mesh &mesh) {
  // A model palette often opens on the same solid color as the entire
  // model. Make the first stroke visible in that case.
  QColor ink(89, 38, 160);
  if (auto *style = TApp::instance()->getCurrentLevelStyle()) {
    const auto p = style->getMainColor();
    if (p.m) ink = QColor(p.r, p.g, p.b);
  }
  for (const auto &face : mesh.triangles) {
    const auto &c = face.color;
    if (QColor::fromRgbF(c[0], c[1], c[2]).rgb() != ink.rgb()) return ink;
  }
  return ink.lightness() < 128 ? Qt::white : Qt::black;
}
}  // namespace

void openAMPaintDialog(QWidget *parent, TXshAMLevel *level) {
  const TXshAMLevelP owner(level);
  auto *app           = TApp::instance();
  const int row       = app->getCurrentFrame()->getFrame();
  const int column    = app->getCurrentColumn()->getColumnIndex();
  const auto revision = level->revision();
  const auto current  = [&] {
    auto *scene = app->getCurrentScene()->getScene();
    auto *sheet = app->getCurrentXsheet()->getXsheet();
    if (!scene || !sheet || sheet != scene->getTopXsheet() || row < 0 ||
        column < 0 || app->getCurrentFrame()->isPlaying() ||
        app->getCurrentFrame()->isEditingLevel() ||
        app->getCurrentFrame()->getFrame() != row ||
        app->getCurrentColumn()->getColumnIndex() != column ||
        level->revision() != revision)
      return false;
    const auto *col = sheet->getColumn(column);
    return col && !col->isLocked() && col->isCamstandVisible() &&
           col->getOpacity() &&
           sheet->getCell(row, column).m_level.getPointer() == level;
  };
  if (!current()) return;
  const auto title = QObject::tr("Patch Painter");
  try {
    const auto document = level->document();
    const auto mesh     = level->renderMesh(row);
    auto surface        = level->paintSurface();
    if (!document || !mesh || !level->editableModel() ||
        (level->hasPaintSurface() && !surface)) {
      QMessageBox::warning(
          parent, title,
          QObject::tr(
              "Restore the original A:M model to inspect its paint surface."));
      return;
    }
    if (!surface) {
      const int size = chooseAMPaintSurface(parent, *document, *mesh, 0);
      if (!size) return;
      if (!current() || level->hasPaintSurface()) {
        QMessageBox::warning(parent, title,
                             QObject::tr("The model changed. Reopen Patch "
                                         "Painter to create the surface."));
        return;
      }
      auto undo =
          std::make_unique<CreatePaintSurfaceUndo>(level, revision, size);
      if (!undo->apply(true)) return;
      TUndoManager::manager()->add(undo.release());
      surface = level->paintSurface();
      if (!surface || !current()) return;
    }
    QImage pixels = surface->pixels;
    QPointer<HybridSceneViewer> viewer =
        dynamic_cast<HybridSceneViewer *>(parent);
    bool solid = false;
    if (!editAMPaintSurface(
            parent, *mesh, surface->layout, pixels, initialInk(*mesh),
            document.get(),
            viewer && viewer->is3DWireframeEnabled() ? &solid : nullptr))
      return;
    if (!current() || level->paintSurface() != surface) {
      QMessageBox::warning(
          parent, title,
          QObject::tr("The model or paint surface changed. "
                      "Reopen Patch Painter before painting."));
      return;
    }
    auto undo = std::make_unique<PaintUndo>(level, *surface, pixels);
    if (!undo->apply(pixels)) return;
    TUndoManager::manager()->add(undo.release());
    if (solid && viewer) {
      viewer->set3DWireframeEnabled(false);
      if (viewer == app->getActiveViewer())
        CommandManager::instance()->setChecked(MI_3DWireframe, false);
    }
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, title, QString::fromUtf8(e.what()));
  }
}
