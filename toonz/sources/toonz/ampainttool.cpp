#include "ampaintbrush.h"
#include "ampaintdialog.h"
#include "ampaintstroke.h"
#include "hybridsceneviewer.h"
#include "tapp.h"
#include "tcolorstyles.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "tools/toolhandle.h"
#include "tools/tooloptions.h"
#include "toonz/palettecontroller.h"
#include "toonz/stage2.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"

#include <QColorDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QOpenGLContext>
#include <QPointer>
#include <QPushButton>
#include <QToolTip>
#include <cmath>

namespace {
using Mode = AMPaintStroke::Tool;

TXshAMLevel *targetLevel(int row, int column) {
  auto *app   = TApp::instance();
  auto *scene = app->getCurrentScene()->getScene();
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  if (row < 0 || column < 0 || !scene || !sheet ||
      sheet != scene->getTopXsheet() || app->getCurrentFrame()->isPlaying() ||
      app->getCurrentFrame()->isEditingLevel() ||
      app->getCurrentObject()->isSpline() ||
      CameraTestCheck::instance()->isEnabled())
    return nullptr;
  auto *col = sheet->getColumn(column);
  if (!col || col->isLocked() || !col->isCamstandVisible() ||
      !col->getOpacity())
    return nullptr;
  const auto cell = sheet->getCell(row, column);
  auto *level     = cell.isEmpty() ? nullptr : cell.m_level->getAMLevel();
  return level && level->editableModel() ? level : nullptr;
}

// A local ink color lets artists paint without changing a linked A:M group
// style. Picking another palette style returns both tools to palette input.
QColor customInk;
QColor ink() {
  if (customInk.isValid()) return customInk;
  if (auto *style = TApp::instance()->getCurrentLevelStyle()) {
    const auto p = style->getMainColor();
    if (p.m) return QColor(p.r, p.g, p.b, p.m);
  }
  return QColor(89, 38, 160);
}

struct Gesture {
  QPointer<HybridSceneViewer> viewer;
  TXshAMLevelP level;
  int row, column;
  std::string revision;
  otam::Matrix toScreen;
  bool perspective;
  std::shared_ptr<const AMPaintSurface> before;
  std::shared_ptr<AMPaintSurface> layer;
  otam::Mesh screen;
  std::unique_ptr<AMPaintStroke> stroke;
  QRegion dirty;
  RasterBrushPreset brush;
  bool rasterPressure;
  AMPaintDab last;

  bool current() const {
    auto *app = TApp::instance();
    if (!viewer || viewer->isPreviewEnabled() ||
        app->getCurrentFrame()->getFrame() != row ||
        app->getCurrentColumn()->getColumnIndex() != column ||
        targetLevel(row, column) != level.getPointer() ||
        level->revision() != revision || level->paintSurface() != before ||
        level->hasPaintSurface() != bool(before))
      return false;
    const auto &view = viewer->paintView();
    return view.mesh && view.level == level.getPointer() && view.row == row &&
           view.column == column && view.toScreen == toScreen &&
           view.perspective == perspective && view.preview.lock() == layer;
  }

  ~Gesture() {
    if (viewer) {
      viewer->paintView().preview.reset();
      viewer->paintView().dirty = QRegion();
      viewer->update();
    }
  }
};

// These commands use the ordinary OpenToonz tool selector. Only AMModel
// dispatches here, so no 2D drawing level is created or touched.
class AMPaintTool final : public TTool {
  const Mode m_mode;
  TPropertyGroup m_properties;
  AMPaintBrush m_brush;
  TIntProperty m_fillOpacity{"Opacity", 0, 100, 100};
  TBoolProperty m_lock{"LockPatch", false};
  std::unique_ptr<Gesture> m_gesture;
  QPointer<HybridSceneViewer> m_hover;
  QPointF m_cursor;
  double m_diameter = 0;

  static QPointF point(const TMouseEvent &e) {
    return {e.m_pos.x + .5, e.m_pos.y + .5};
  }
  double cursorDiameter() const {
    return std::min(1024., double(m_brush.size.getValue().second) *
                               m_hover->getDevPixRatio());
  }
  AMPaintDab dab(const Gesture &g, const TMouseEvent &e) const {
    if (m_mode == Mode::Fill) return {1, m_fillOpacity.getValue() / 100.};
    return amPaintDab(g.brush.size, g.brush.opacity,
                      getViewer()->getDevPixRatio(), g.brush.pressure,
                      e.isTablet(), e.m_pressure, g.rasterPressure);
  }

  void cancel() {
    m_gesture.reset();
    setCanUndo(true);
  }
  void report(const QString &message) {
    cancel();
    QToolTip::showText(QCursor::pos(), message);
  }

  void begin(const TMouseEvent &e) {
    auto *viewer = dynamic_cast<HybridSceneViewer *>(getViewer());
    if (!viewer || viewer->isPreviewEnabled()) return;
    auto &view       = viewer->paintView();
    const int row    = TApp::instance()->getCurrentFrame()->getFrame();
    const int column = TApp::instance()->getCurrentColumn()->getColumnIndex();
    auto *level      = targetLevel(row, column);
    if (!level || !view.mesh || view.row != row || view.column != column ||
        view.level != level)
      return;

    auto g         = std::make_unique<Gesture>();
    g->viewer      = viewer;
    g->level       = TXshAMLevelP(level);
    g->row         = row;
    g->column      = column;
    g->revision    = level->revision();
    g->toScreen    = view.toScreen;
    g->perspective = view.perspective;
    g->before      = level->paintSurface();
    if (!g->before && level->hasPaintSurface()) {
      report(QObject::tr("Restore the original A:M model to resume painting."));
      return;
    }
    // A preset change during a pen drag applies to the next stroke.
    g->brush          = m_brush.settings();
    g->rasterPressure = m_brush.rasterPressure();
    if (!g->before && m_mode == Mode::Eraser) return;
    g->screen = view.screenMesh();
    if (!AMPaintStroke::hits(g->screen, point(e))) return;
    if (!g->before && g->brush.lockAlpha) {
      report(QObject::tr("Turn off Lock Alpha to paint the first mark."));
      return;
    }
    if (g->before) {
      g->layer = std::make_shared<AMPaintSurface>(*g->before);
    } else {
      // Keep automatic creation provisional until the first mark commits.
      // The dedicated window still allows choosing a different resolution.
      const auto model = level->editableModel();
      const int size   = model->patches.size() > 256 * 256 ? 4096 : 2048;
      g->layer         = std::make_shared<AMPaintSurface>();
      g->layer->layout = otam::makePaintLayout(*model, size);
      g->layer->pixels =
          QImage(size, size, QImage::Format_ARGB32_Premultiplied);
      if (g->layer->pixels.isNull())
        throw std::runtime_error("Could not allocate paint surface.");
      g->layer->pixels.fill(Qt::transparent);
    }
    g->stroke = std::make_unique<AMPaintStroke>(
        g->screen, g->layer->layout, g->perspective, m_mode, ink(),
        m_lock.getValue(), g->brush.hardness / 100., g->brush.lockAlpha);
    g->last              = dab(*g, e);
    view.preview = g->layer;
    view.previewRevision = g->revision;
    m_gesture            = std::move(g);
  }

  void sample(const TMouseEvent &e, bool release) {
    if (!m_gesture) return;
    auto &g = *m_gesture;
    if (getViewer() != g.viewer || !g.current()) {
      cancel();
      return;
    }
    // Some tablet drivers deliver a zero-pressure or mouse release. Keep
    // the preceding pressure so the final point doesn't jump to full size.
    if (!release || (e.isTablet() && e.m_pressure > 0)) g.last = dab(g, e);
    m_hover    = g.viewer;
    m_cursor   = point(e);
    m_diameter = g.last.diameter;
    if (g.stroke->add(g.layer->pixels, m_cursor, g.last.diameter,
                      g.last.opacity)) {
      const auto changed = g.stroke->takeDirty();
      g.dirty += changed;
      g.viewer->paintView().dirty += changed;
    }
    g.viewer->update();
    if (!release) return;
    // Detach before scene notifications can re-enter this tool.
    auto done = std::move(m_gesture);
    if (!done->dirty.isEmpty() && done->current())
      commitAMPaint(done->level.getPointer(), done->layer->pixels, done->dirty);
  }

  void input(const TMouseEvent &e, bool press, bool release) {
    try {
      if (press) {
        m_gesture.reset();
        begin(e);
      }
      sample(e, release);
    } catch (const std::exception &ex) {
      report(QString::fromUtf8(ex.what()));
    }
  }

public:
  AMPaintTool(const char *name, Mode mode)
      : TTool(name), m_mode(mode), m_brush(mode == Mode::Brush) {
    bind(AMModel);
    if (mode != Mode::Fill) {
      if (mode == Mode::Brush) m_properties.bind(m_brush.preset);
      m_properties.bind(m_brush.size);
      m_properties.bind(m_brush.pressure);
      m_properties.bind(m_brush.opacity);
      if (mode == Mode::Brush) {
        m_properties.bind(m_brush.hardness);
        m_properties.bind(m_brush.lockAlpha);
      }
      m_properties.bind(m_lock);
    } else
      m_properties.bind(m_fillOpacity);
  }

  ToolType getToolType() const override { return ColumnTool; }
  unsigned int getToolHints() const override { return HintNone; }
  TPropertyGroup *getProperties(int group) override {
    return group == 0 ? &m_properties : nullptr;
  }
  void updateMatrix() override { setMatrix(TAffine()); }
  void updateTranslation() override {
    m_brush.preset.setQStringName(QObject::tr("Preset:"));
    m_brush.hardness.setQStringName(QObject::tr("Hardness:"));
    m_brush.lockAlpha.setQStringName(QObject::tr("Lock Alpha"));
    m_brush.size.setQStringName(QObject::tr("Size"));
    m_brush.pressure.setQStringName(QObject::tr("Pressure"));
    m_lock.setQStringName(QObject::tr("Lock to Patch"));
    m_brush.opacity.setQStringName(QObject::tr("Opacity"));
    m_fillOpacity.setQStringName(QObject::tr("Opacity"));
  }
  ToolOptionsBox *createOptionsBox() override {
    auto *panel = TTool::createOptionsBox();
    if (m_mode == Mode::Eraser) return panel;
    auto *button = new QPushButton(QObject::tr("Paint Color..."), panel);
    button->setToolTip(
        QObject::tr("Choose a local paint color. Select a palette style to use "
                    "its color again."));
    panel->hLayout()->insertWidget(0, button);
    auto refresh = [button] {
      QPixmap swatch(20, 15);
      swatch.fill(ink());
      button->setIcon(QIcon(swatch));
    };
    auto *app    = TApp::instance();
    auto *handle = app->getPaletteController()->getCurrentLevelPalette();
    QObject::connect(handle, &TPaletteHandle::colorStyleSwitched, button,
                     [refresh] {
                       customInk = QColor();
                       refresh();
                     });
    QObject::connect(handle, &TPaletteHandle::colorStyleChanged, button,
                     refresh);
    QObject::connect(app->getCurrentTool(), &ToolHandle::toolSwitched, button,
                     refresh);
    QObject::connect(button, &QPushButton::clicked, button, [button, refresh] {
      const auto c = QColorDialog::getColor(ink(), button,
                                            QObject::tr("Patch Paint Color"));
      if (c.isValid()) {
        customInk = c;
        refresh();
      }
    });
    refresh();
    return panel;
  }
  int getCursorId() const override {
    return m_mode == Mode::Brush    ? ToolCursor::PenCrosshairCursor
           : m_mode == Mode::Eraser ? ToolCursor::NormalEraserCursor
                                    : ToolCursor::FillCursor;
  }
  QString updateEnabled(int row, int column) override {
    enable(targetLevel(row, column) != nullptr);
    return isEnabled()
               ? QString()
               : QObject::tr(
                     "Select a visible, unlocked A:M model in the top Xsheet.");
  }
  bool isDragging() const override { return bool(m_gesture); }
  bool onPropertyChanged(std::string name) override {
    if (m_mode == Mode::Brush && m_brush.changed(name))
      TApp::instance()->getCurrentTool()->notifyToolChanged();
    if (m_hover) {
      m_diameter = cursorDiameter();
      m_hover->update();
    }
    return true;
  }
  void onActivate() override {
    if (m_mode == Mode::Brush) m_brush.refresh(getRasterBrushPresets());
    // Style 1 is the ungrouped model's own diffuse color. Start with a
    // visible local ink when the entire model uses that default.
    auto *app = TApp::instance();
    if (m_mode == Mode::Eraser || customInk.isValid() ||
        app->getCurrentLevelStyleIndex() != 1)
      return;
    auto *level = targetLevel(app->getCurrentFrame()->getFrame(),
                              app->getCurrentColumn()->getColumnIndex());
    if (!level || level->hasPaintSurface()) return;
    const auto mesh = level->mesh();
    if (mesh && std::all_of(mesh->triangles.begin(), mesh->triangles.end(),
                            [](const auto &t) { return t.colorGroup < 0; }))
      customInk = QColor(89, 38, 160);
  }
  void onDeactivate() override {
    cancel();
    m_hover.clear();
  }
  void onFrameSwitched() override { cancel(); }
  void onImageChanged() override {
    if (m_gesture && !m_gesture->current()) cancel();
  }
  void onLeave() override {
    if (m_hover) m_hover->update();
    m_hover.clear();
  }
  bool keyDown(QKeyEvent *e) override {
    if (e->key() != Qt::Key_Escape || !m_gesture) return false;
    cancel();
    return true;
  }
  void leftButtonDown(const TPointD &, const TMouseEvent &e) override {
    input(e, true, false);
  }
  void leftButtonDrag(const TPointD &, const TMouseEvent &e) override {
    input(e, false, false);
  }
  void leftButtonUp(const TPointD &, const TMouseEvent &e) override {
    input(e, false, true);
  }
  void mouseMove(const TPointD &, const TMouseEvent &e) override {
    m_hover = dynamic_cast<HybridSceneViewer *>(getViewer());
    if (!m_hover || m_mode == Mode::Fill) return;
    m_cursor   = point(e);
    m_diameter = cursorDiameter();
    invalidate();
  }
  void draw() override {
    if (!m_hover || m_hover != getViewer() || m_hover->isPreviewEnabled() ||
        m_mode == Mode::Fill ||
        QOpenGLContext::currentContext() != m_hover->context())
      return;
    glPushAttrib(GL_ENABLE_BIT | GL_CURRENT_BIT | GL_LINE_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glPushMatrix();
    glLoadIdentity();
    for (bool outline : {true, false}) {
      glColor3d(outline ? 0 : 1, outline ? 0 : 1, outline ? 0 : 1);
      glLineWidth(outline ? 3 : 1);
      glBegin(GL_LINE_LOOP);
      for (int i = 0; i < 64; ++i) {
        const double angle = i * 6.283185307179586 / 64;
        glVertex2d(m_cursor.x() + .5 * m_diameter * std::cos(angle),
                   m_cursor.y() + .5 * m_diameter * std::sin(angle));
      }
      glEnd();
    }
    glPopMatrix();
    glPopAttrib();
  }
};

AMPaintTool brush(T_Brush, Mode::Brush);
AMPaintTool eraser(T_Eraser, Mode::Eraser);
AMPaintTool fill(T_Fill, Mode::Fill);
}  // namespace
