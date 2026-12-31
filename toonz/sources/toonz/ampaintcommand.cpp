#include "ampaintdialog.h"
#include "ampaintdelta.h"
#include "decalpreview.h"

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
#include "toonz/txshlevelcolumn.h"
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

// The first Viewer stroke and its automatically generated surface are
// one undo step. A surface explicitly created in the dialog stays independent.
class PaintUndo final : public TUndo {
  TXshAMLevelP m_level;
  ToonzScene *m_scene;
  std::string m_revision;
  AMPaintDelta m_delta;
  QByteArray m_before, m_after;
  bool m_create;

  bool publish(const QImage &pixels) const {
    if (!m_create) return m_level->setPaintPixels(pixels, m_revision);
    if (!m_level->createPaintSurface(pixels.width(), m_revision)) return false;
    try {
      if (m_level->setPaintPixels(pixels, m_revision)) return true;
    } catch (...) {
      m_level->removePaintSurface(m_revision);
      throw;
    }
    m_level->removePaintSurface(m_revision);
    return false;
  }

  void restore(bool redo) const {
    if (!m_scene ||
        TApp::instance()->getCurrentScene()->getScene() != m_scene ||
        m_level->getScene() != m_scene || m_level->revision() != m_revision)
      return;
    try {
      if (m_create && redo) {
        if (!m_level->hasPaintSurface() && publish(m_delta.toggle({})))
          refreshPaint();
        return;
      }
      const auto surface = m_level->paintSurface();
      if (!surface || surface->digest != (redo ? m_before : m_after)) return;
      if (m_create ? m_level->removePaintSurface(m_revision)
                   : publish(m_delta.toggle(surface->pixels)))
        refreshPaint();
    } catch (const std::exception &e) {
      QMessageBox::warning(nullptr, QObject::tr("Patch Painter"),
                           QString::fromUtf8(e.what()));
    }
  }

public:
  PaintUndo(TXshAMLevel *level, const AMPaintSurface *before,
            const QImage &pixels, const QRegion &dirty)
      : m_level(level)
      , m_scene(level->getScene())
      , m_revision(level->revision())
      , m_delta(before ? before->pixels : QImage(), pixels, dirty)
      , m_before(before ? before->digest : QByteArray())
      , m_create(!before) {}
  bool apply(const QImage &pixels) {
    if (!publish(pixels)) return false;
    m_after = m_level->paintSurface()->digest;
    return true;
  }
  void undo() const override { restore(false); }
  void redo() const override { restore(true); }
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

bool commitAMPaint(TXshAMLevel *level, const QImage &pixels,
                   const QRegion &dirty) {
  const auto before = level->paintSurface();
  if (!before && level->hasPaintSurface()) return false;
  auto undo = std::make_unique<PaintUndo>(level, before.get(), pixels, dirty);
  if (!undo->apply(pixels)) return false;
  TUndoManager::manager()->add(undo.release());
  refreshPaint();
  return true;
}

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
    // Resolve the live Xsheet art only on a deliberate stamp action. Never
    // open an image path embedded in the A:M document.
    std::function<QImage()> artwork;
    auto *track = app->getCurrentXsheet()
                      ->getXsheet()
                      ->getColumn(column)
                      ->getLevelColumn();
    if (track && !track->getDecalLayers().empty()) {
      artwork = [&, ownerColumn = TXshLevelColumnP(track)]() -> QImage {
        if (!current()) return {};
        auto *sheet = app->getCurrentXsheet()->getXsheet();
        if (sheet->getColumn(column)->getLevelColumn() !=
            ownerColumn.getPointer())
          return {};
        using State = DecalExposure::State;
        std::vector<State> states;
        const auto image =
            DecalPreview::compose(*sheet, ownerColumn->getDecalLayers(), row,
                                  QSize(2048, 2048), &states, true);
        bool ready = false;
        for (auto state : states) {
          if (state == State::Ready)
            ready = true;
          else if (state != State::Blank)
            return {};  // Do not silently bake a partially missing stack.
        }
        return ready ? image : QImage{};
      };
    }
    bool solid = false;
    if (!editAMPaintSurface(
            parent, *mesh, surface->layout, pixels, initialInk(*mesh),
            document.get(),
            viewer && viewer->is3DWireframeEnabled() ? &solid : nullptr,
            artwork))
      return;
    if (!current() || level->paintSurface() != surface) {
      QMessageBox::warning(
          parent, title,
          QObject::tr("The model or paint surface changed. "
                      "Reopen Patch Painter before painting."));
      return;
    }
    if (!commitAMPaint(level, pixels, QRegion(pixels.rect()))) return;
    if (solid && viewer) {
      viewer->set3DWireframeEnabled(false);
      if (viewer == app->getActiveViewer())
        CommandManager::instance()->setChecked(MI_3DWireframe, false);
    }
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, title, QString::fromUtf8(e.what()));
  }
}
