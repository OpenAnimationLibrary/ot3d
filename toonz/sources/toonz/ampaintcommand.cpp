#include "ampaintdialog.h"

#include "historytypes.h"
#include "tapp.h"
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
    const auto mesh     = level->mesh();
    const auto surface  = level->paintSurface();
    if (!document || !mesh || !level->editableModel() ||
        (level->hasPaintSurface() && !surface)) {
      QMessageBox::warning(
          parent, title,
          QObject::tr(
              "Restore the original A:M model to inspect its paint surface."));
      return;
    }
    const int size = chooseAMPaintSurface(
        parent, *document, *mesh, surface ? surface->layout.resolution : 0);
    if (!size) return;
    if (!current() || level->hasPaintSurface()) {
      QMessageBox::warning(parent, title,
                           QObject::tr("The model changed. Reopen Patch "
                                       "Painter to create the surface."));
      return;
    }
    auto undo = std::make_unique<CreatePaintSurfaceUndo>(level, revision, size);
    if (undo->apply(true)) TUndoManager::manager()->add(undo.release());
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, title, QString::fromUtf8(e.what()));
  }
}
