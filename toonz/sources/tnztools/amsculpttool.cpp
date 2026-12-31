#include "amsculptbrush.h"
#include "amtoolprojection.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "toonz/stage2.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheethandle.h"
#include "tproperty.h"
#include "tundo.h"

#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QOpenGLContext>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>

namespace {
using otam::SculptBrush;
using otam::SculptPose;
using otam::Vec3;
using Heads = std::vector<std::pair<otam::Id, Vec3>>;

struct Target {
  TXshAMLevelP level;
  TXshLevelColumnP column;
  TXsheet *sheet = nullptr;
  int index = -1, row = -1;
  std::string revision;

  bool stale() const {
    const auto binding = column->getAMSculpt();
    return binding.action && binding.revision != revision;
  }

  bool operator==(const Target &other) const {
    return level.getPointer() == other.level.getPointer() &&
           column.getPointer() == other.column.getPointer() &&
           sheet == other.sheet && index == other.index && row == other.row &&
           revision == other.revision;
  }
};

bool sameBinding(const AMSculptBinding &a, const AMSculptBinding &b) {
  return a.level == b.level && a.revision == b.revision && a.action == b.action;
}

void notifySculptChange() {
  auto *app = TTool::getApplication();
  app->getCurrentScene()->notifySceneChanged();
  app->getCurrentXsheet()->notifyXsheetChanged();
}

class UndoSculpt final : public TUndo {
  TXshLevelColumnP m_column;
  AMSculptBinding m_before, m_after;

  void apply(const AMSculptBinding &expected,
             const AMSculptBinding &replacement) const {
    const auto &level = expected.level ? expected.level : replacement.level;
    if (!level ||
        level->getScene() !=
            TTool::getApplication()->getCurrentScene()->getScene() ||
        !sameBinding(m_column->getAMSculpt(), expected))
      return;
    m_column->setAMSculpt(replacement);
    notifySculptChange();
  }

public:
  UndoSculpt(const TXshLevelColumnP &column, const AMSculptBinding &before,
             const AMSculptBinding &after)
      : m_column(column), m_before(before), m_after(after) {}
  void undo() const override { apply(m_after, m_before); }
  void redo() const override { apply(m_before, m_after); }
  QString getHistoryString() override {
    return QObject::tr("Edit A:M Sculpt Key");
  }
  int getSize() const override {
    std::size_t size = sizeof(*this);
    for (const auto *binding : {&m_before, &m_after})
      if (binding->action)
        for (const auto &[row, key] : binding->action->keys)
          size += sizeof(row) + sizeof(key) +
                  (key.offsets.size() + key.bias.size()) *
                      (sizeof(otam::Id) + sizeof(Vec3) + 4 * sizeof(void *));
    return int(size);
  }
};

SculptPose sample(const AMSculptBinding &binding, int row) {
  return binding.action ? otam::sampleSculpt(*binding.action, row)
                        : SculptPose{};
}

// Publish complete, immutable poses. Never change keys in a snapshot that
// the Viewer, a render thread, an undo step or a cloned column might own.
AMSculptBinding withKey(const Target &target, const AMSculptBinding &before,
                        const SculptPose *pose) {
  auto action = before.action
                    ? std::make_shared<otam::SculptAction>(*before.action)
                    : std::make_shared<otam::SculptAction>();
  if (pose)
    otam::setSculptKey(*action, target.row, *pose);
  else
    action->keys.erase(target.row);
  if (action->keys.empty()) return {};
  return {TXshLevelP(target.level.getPointer()), target.revision,
          std::move(action)};
}

struct Stroke {
  Target target;
  const TToolViewer *viewer;
  AMToolProjection projection;
  std::shared_ptr<const otam::Model> posed;
  TPointD start;
  double radius;
  SculptBrush brush;
  otam::SculptFootprint footprint;
  AMSculptBinding before, after;
  SculptPose initial, last;
};

class AMSculptTool final : public TTool {
  TPropertyGroup m_properties;
  TEnumProperty m_brush{"Brush:"};
  TIntProperty m_radius{"Radius:", 4, 500, 64};
  TIntProperty m_strength{"Strength:", 1, 100, 100};
  TBoolProperty m_through{"Through", false};
  Target m_drawTarget;
  const TToolViewer *m_drawViewer = nullptr;
  std::optional<AMToolProjection> m_projection;
  std::optional<TPointD> m_cursor;
  std::optional<Stroke> m_stroke;
  QElapsedTimer m_timer;

  static Target target(int row, int index) {
    auto *app = getApplication();
    if (row < 0 || index < 0 || app->getCurrentFrame()->isEditingLevel() ||
        app->getCurrentFrame()->isPlaying() ||
        CameraTestCheck::instance()->isEnabled())
      return {};
    auto *sheet = app->getCurrentXsheet()->getXsheet();
    auto *scene = app->getCurrentScene()->getScene();
    if (!scene || !sheet || sheet != scene->getTopXsheet()) return {};
    auto *xcol   = sheet->getColumn(index);
    auto *column = xcol ? xcol->getLevelColumn() : nullptr;
    if (!column || column->isLocked() || !column->isCamstandVisible() ||
        !column->getOpacity())
      return {};
    const auto cell = sheet->getCell(row, index);
    auto *level     = cell.isEmpty() ? nullptr : cell.m_level->getAMLevel();
    if (!level || !level->editableModel()) return {};
    const auto binding  = column->getAMSculpt();
    const auto revision = level->revision();
    if (revision.empty() || (binding.action && binding.level != cell.m_level))
      return {};
    return {TXshAMLevelP(level),
            TXshLevelColumnP(column),
            sheet,
            index,
            row,
            revision};
  }

  static Target current() {
    auto *app = getApplication();
    return target(app->getCurrentFrame()->getFrame(),
                  app->getCurrentColumn()->getColumnIndex());
  }

  bool live(const Target &active) const {
    return active.level && !active.stale() && m_projection &&
           m_drawTarget == active && getViewer() &&
           getViewer() == m_drawViewer && !getViewer()->isPreviewEnabled();
  }

  static Heads heads(const otam::Model &model,
                     const AMToolProjection &projection,
                     const otam::VisibilityMask *mask) {
    Heads result;
    for (std::size_t i = 0; i < model.points.size(); ++i) {
      const auto &cp = model.points[i];
      if (cp.head != i || cp.isSplineHook || (mask && mask->hidden[i]))
        continue;
      if (auto screen = projection.project(cp.position))
        result.emplace_back(cp.id, *screen);
    }
    return result;
  }

  otam::SculptFootprint pick(const Heads &points, const TPointD &center,
                             double radius) const {
    const auto &m      = m_projection->filmToScreen;
    const double scale = std::sqrt(std::abs(m[0] * m[5] - m[1] * m[4]));
    return otam::sculptFootprint(
        points, center.x, center.y, radius, m_strength.getValue() / 100.0,
        m_through.getValue(), scale, m_projection->perspective);
  }

  void finish(bool commit) {
    if (!m_stroke) return;
    auto stroke = std::move(*m_stroke);
    m_stroke.reset();
    if (sameBinding(stroke.before, stroke.after) ||
        !sameBinding(stroke.target.column->getAMSculpt(), stroke.after))
      return;
    if (commit && stroke.target == current()) {
      TUndoManager::manager()->add(
          new UndoSculpt(stroke.target.column, stroke.before, stroke.after));
      notifySculptChange();
    } else {
      stroke.target.column->setAMSculpt(stroke.before);
    }
    invalidate();
  }

  void updateStroke(const TMouseEvent &event, bool final) {
    m_cursor = event.m_pos;
    if (!m_stroke) return;
    auto &s = *m_stroke;
    if (!(s.target == current()) || s.viewer != getViewer() || !getViewer() ||
        getViewer()->isPreviewEnabled() ||
        !sameBinding(s.target.column->getAMSculpt(), s.after)) {
      finish(false);
      return;
    }
    if (!final && m_timer.isValid() && m_timer.elapsed() < 16) return;
    const auto delta = event.m_pos - s.start;
    auto move        = s.projection.unproject(event.m_pos, s.footprint.depth);
    const auto from  = s.projection.unproject(s.start, s.footprint.depth);
    for (int i = 0; i < 3; ++i) move[i] -= from[i];
    const double amount =
        (s.brush == SculptBrush::Bias ? delta.y
                                      : std::hypot(delta.x, delta.y)) /
        s.radius;
    // Evaluate from the press, independent of tablet event rate or redraws.
    auto pose = otam::sculptStroke(*s.posed, s.initial, s.footprint.weights,
                                   s.brush, move, amount);
    if (pose == s.last) return;
    try {
      auto changed =
          pose == s.initial ? s.before : withKey(s.target, s.before, &pose);
      s.target.column->setAMSculpt(changed);
      s.after = std::move(changed);
      s.last  = std::move(pose);
      m_timer.restart();
      invalidate();
    } catch (const std::runtime_error &error) {
      finish(false);
      QMessageBox::warning(nullptr, QObject::tr("A:M Sculpt Tool"),
                           QString::fromUtf8(error.what()));
    }
  }

  enum class KeyEdit { Set, Neutral, Remove };
  void editKey(const Target &active, KeyEdit edit) {
    if (m_stroke || !live(active) || !(active == current())) return;
    const auto before = active.column->getAMSculpt();
    const auto pose =
        edit == KeyEdit::Set ? sample(before, active.row) : SculptPose{};
    const bool keyed = before.action && before.action->keys.count(active.row);
    if ((edit == KeyEdit::Remove && !keyed) ||
        (edit != KeyEdit::Remove && keyed &&
         before.action->keys.at(active.row) == pose))
      return;
    try {
      const auto after =
          withKey(active, before, edit == KeyEdit::Remove ? nullptr : &pose);
      active.column->setAMSculpt(after);
      TUndoManager::manager()->add(
          new UndoSculpt(active.column, before, after));
      notifySculptChange();
      invalidate();
    } catch (const std::runtime_error &error) {
      QMessageBox::warning(nullptr, QObject::tr("A:M Sculpt Tool"),
                           QString::fromUtf8(error.what()));
    }
  }

public:
  AMSculptTool() : TTool(T_AMSculpt) {
    bind(AMModel);
    for (const auto *name : {L"Grab", L"Smooth", L"Bias", L"Restore"})
      m_brush.addValue(name);
    m_brush.setValue(L"Grab");
    m_properties.bind(m_brush);
    m_properties.bind(m_radius);
    m_properties.bind(m_strength);
    m_properties.bind(m_through);
  }
  TPropertyGroup *getProperties(int) override { return &m_properties; }
  void updateTranslation() override {
    m_brush.setQStringName(QObject::tr("Brush:"));
    m_brush.setItemUIName(L"Grab", QObject::tr("Grab"));
    m_brush.setItemUIName(L"Smooth", QObject::tr("Smooth"));
    m_brush.setItemUIName(L"Bias", QObject::tr("Bias"));
    m_brush.setItemUIName(L"Restore", QObject::tr("Restore"));
    m_radius.setQStringName(QObject::tr("Radius (px):"));
    m_strength.setQStringName(QObject::tr("Strength (%):"));
    m_through.setQStringName(QObject::tr("Through"));
  }
  ToolType getToolType() const override { return ColumnTool; }
  unsigned int getToolHints() const override { return HintNone; }
  int getCursorId() const override { return ToolCursor::PenCrosshairCursor; }
  void updateMatrix() override { setMatrix(TAffine()); }
  bool isDragging() const override { return bool(m_stroke); }
  bool onPropertyChanged(std::string) override {
    invalidate();
    return true;
  }
  QString updateEnabled(int row, int column) override {
    enable(bool(target(row, column).level));
    return isEnabled() ? QString()
                       : QObject::tr(
                             "Select an editable A:M model in the top Xsheet. "
                             "An existing Sculpt Action requires its original "
                             "model and source revision.");
  }
  void onDeactivate() override {
    finish(false);
    m_drawTarget = {};
    m_drawViewer = nullptr;
    m_projection.reset();
    m_cursor.reset();
  }
  void onImageChanged() override {
    if (m_stroke && !(m_stroke->target == current())) finish(false);
  }
  void onFrameSwitched() override { onImageChanged(); }
  void onLeave() override {
    m_cursor.reset();
    invalidate();
  }
  void mouseMove(const TPointD &, const TMouseEvent &event) override {
    m_cursor = event.m_pos;
    invalidate();
  }

  void draw() override {
    const auto *viewer = getViewer();
    if (!viewer || QOpenGLContext::currentContext() != viewer->context())
      return;
    m_projection.reset();
    const auto active = current();
    if (!active.level || active.stale() || viewer->isPreviewEnabled()) return;
    std::shared_ptr<const otam::Model> model;
    try {
      model = amSculptModelAt(active.sheet, active.index, active.row);
      if (!model) return;
      m_projection = amToolProjection(
          active.sheet, active.row,
          amModelPlacement(active.sheet, active.index, active.row),
          viewer->is3DView());
    } catch (const std::exception &) {
      return;  // Singular view or invalid source.
    }
    m_drawTarget      = active;
    m_drawViewer      = viewer;
    const auto mask   = active.level->visibilityMask();
    const auto points = heads(*model, *m_projection, mask.get());
    const double dpi  = viewer->getDevPixRatio();
    const double radius =
        m_stroke ? m_stroke->radius : dpi * m_radius.getValue();
    const auto hover = !m_stroke && m_cursor ? pick(points, *m_cursor, radius)
                                             : otam::SculptFootprint{};
    const auto &weights =
        m_stroke ? m_stroke->footprint.weights : hover.weights;
    const auto binding = active.column->getAMSculpt();
    const bool keyed = binding.action && binding.action->keys.count(active.row);
    glPushAttrib(GL_ENABLE_BIT | GL_CURRENT_BIT | GL_POINT_BIT | GL_LINE_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glPushMatrix();
    glLoadIdentity();

    // Draw affected spline spans so even a bias-only stroke has feedback.
    glLineWidth(float(dpi));
    glColor3ub(137, 229, 240);
    if (!weights.empty()) {
      glBegin(GL_LINES);
      for (const auto &spline : model->splines) {
        const auto n = spline.points.size();
        for (std::size_t i = 0; i + 1 < n || (spline.closed && i < n); ++i) {
          const auto hit = [&](std::size_t j) {
            const auto &cp = model->points[spline.points[j]];
            return weights.count(model->points[cp.head].id);
          };
          if (!hit(i) && !hit((i + 1) % n)) continue;
          if (mask &&
              (mask->hidden[model->points[spline.points[i]].head] ||
               mask->hidden[model->points[spline.points[(i + 1) % n]].head]))
            continue;
          const auto bezier = otam::splineSegment(*model, spline, i).bezier();
          auto prev         = m_projection->project(bezier[0]);
          for (int j = 1; j <= 12; ++j) {
            const auto next =
                m_projection->project(otam::sampleSpline(bezier, j / 12.0));
            if (prev && next) {
              glVertex2d((*prev)[0], (*prev)[1]);
              glVertex2d((*next)[0], (*next)[1]);
            }
            prev = next;
          }
        }
      }
      glEnd();
    }
    glPointSize(float(5 * dpi));
    glBegin(GL_POINTS);
    for (const auto &[id, p] : points) {
      if (weights.count(id))
        glColor3ub(255, 196, 80);
      else if (keyed)
        glColor3ub(255, 148, 203);
      else
        glColor3ub(118, 177, 184);
      glVertex2d(p[0], p[1]);
    }
    glEnd();
    if (m_cursor) {
      const auto center = m_stroke && m_stroke->brush != SculptBrush::Grab
                              ? m_stroke->start
                              : *m_cursor;
      for (bool outline : {true, false}) {
        glLineWidth(float((outline ? 3 : 1) * dpi));
        if (outline)
          glColor3ub(42, 23, 62);
        else
          glColor3ub(235, 208, 255);
        glBegin(GL_LINE_LOOP);
        for (int i = 0; i < 80; ++i) {
          const double angle = 6.283185307179586 * i / 80;
          glVertex2d(center.x + radius * std::cos(angle),
                     center.y + radius * std::sin(angle));
        }
        glEnd();
      }
    }
    glPopMatrix();
    glPopAttrib();
  }

  void leftButtonDown(const TPointD &, const TMouseEvent &event) override {
    finish(false);
    const auto active = current();
    if (!live(active)) return;
    std::shared_ptr<const otam::Model> posed;
    try {
      posed = amSculptModelAt(active.sheet, active.index, active.row);
    } catch (const std::exception &) {
      return;
    }
    if (!posed) return;
    m_cursor            = event.m_pos;
    const double radius = m_radius.getValue() * getViewer()->getDevPixRatio();
    const auto mask     = active.level->visibilityMask();
    auto footprint =
        pick(heads(*posed, *m_projection, mask.get()), event.m_pos, radius);
    if (footprint.weights.empty()) return;
    const auto before  = active.column->getAMSculpt();
    const auto initial = sample(before, active.row);
    const auto brush   = event.isShiftPressed()
                             ? SculptBrush::Smooth
                             : static_cast<SculptBrush>(m_brush.getIndex());
    m_stroke =
        Stroke{active,      getViewer(), *m_projection, std::move(posed),
               event.m_pos, radius,      brush,         std::move(footprint),
               before,      before,      initial,       initial};
    m_timer.invalidate();
    invalidate();
  }
  void leftButtonDrag(const TPointD &, const TMouseEvent &event) override {
    updateStroke(event, false);
  }
  void leftButtonUp(const TPointD &, const TMouseEvent &event) override {
    updateStroke(event, true);
    finish(true);
  }
  bool keyDown(QKeyEvent *event) override {
    if (!m_stroke || event->key() != Qt::Key_Escape) return false;
    finish(false);
    return true;
  }

  void addContextMenuItems(QMenu *menu) override {
    const auto active = current();
    if (m_stroke || !active.level || !getViewer() ||
        getViewer()->isPreviewEnabled())
      return;
    const auto binding = active.column->getAMSculpt();
    if (binding.action) {
      menu->addAction(active.stale()
                          ? QObject::tr("Detach Sculpt Action (Source Changed)")
                          : QObject::tr("Detach Sculpt Action"),
                      menu, [this, active, binding] {
                        if (!(active == current()) ||
                            !sameBinding(active.column->getAMSculpt(), binding))
                          return;
                        active.column->setAMSculpt({});
                        TUndoManager::manager()->add(
                            new UndoSculpt(active.column, binding, {}));
                        notifySculptChange();
                        invalidate();
                      });
    }
    if (!live(active)) return;
    const bool keyed = binding.action && binding.action->keys.count(active.row);
    if (!keyed)
      menu->addAction(QObject::tr("Set Sculpt Key"), menu,
                      [this, active] { editKey(active, KeyEdit::Set); });
    menu->addAction(QObject::tr("Set Neutral Sculpt Key"), menu,
                    [this, active] { editKey(active, KeyEdit::Neutral); });
    if (keyed)
      menu->addAction(QObject::tr("Remove Sculpt Key"), menu,
                      [this, active] { editKey(active, KeyEdit::Remove); });
    if (!binding.action) return;
    const auto &keys = binding.action->keys;
    const auto jump  = [this, active](int row) {
      if (active == current())
        getApplication()->getCurrentFrame()->setFrame(row);
    };
    const auto lower = keys.lower_bound(active.row);
    if (lower != keys.begin())
      menu->addAction(QObject::tr("Previous Sculpt Key"), menu,
                      [jump, row = std::prev(lower)->first] { jump(row); });
    const auto upper = keys.upper_bound(active.row);
    if (upper != keys.end())
      menu->addAction(QObject::tr("Next Sculpt Key"), menu,
                      [jump, row = upper->first] { jump(row); });
  }
};

AMSculptTool amSculptTool;
}  // namespace
