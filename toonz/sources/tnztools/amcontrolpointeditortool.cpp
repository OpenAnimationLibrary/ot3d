#include "actionpointselection.h"
#include "amaction.h"
#include "amconnected.h"
#include "amselection.h"
#include "amtopology.h"
#include "amtoolprojection.h"
#include "ampicking.h"
#include "tools/alignmentselection.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "tools/toolhandle.h"
#include "toonz/amlevelrender.h"
#include "toonz/levelset.h"
#include "toonz/stage2.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheethandle.h"
#include "toonzqt/tselectionhandle.h"
#include "historytypes.h"
#include "tproperty.h"
#include "tgl.h"
#include "tundo.h"

#include <QDebug>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryFile>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QInputDialog>
#include <QMessageBox>
#include <QLineEdit>
#include <QMenu>
#include <QOpenGLContext>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace {
using otam::Vec3;
using PointValues     = TXshAMLevel::PointValues;
using HeadSelection   = std::set<std::size_t>;
using PositionOffsets = std::map<otam::Id, Vec3>;

Vec3 offsetFrom(const Vec3 &position, const Vec3 &base) {
  return {
      {position[0] - base[0], position[1] - base[1], position[2] - base[2]}};
}

void notifyModelChanged(const TXshAMLevel &level) {
  auto *app = TTool::getApplication();
  if (app->getCurrentScene()->getScene() != level.getScene()) return;
  app->getCurrentScene()->notifySceneChanged();
  app->getCurrentXsheet()->notifyXsheetChanged();
}

class UndoAMPoints final : public TUndo {
  TXshAMLevelP m_level;
  PointValues m_before, m_after;
  std::string m_revision;
  bool m_bias;
  QString m_history;

  void apply(const PointValues &values) const {
    if (m_level->setControlPoints(values, m_revision))
      notifyModelChanged(*m_level);
  }

public:
  UndoAMPoints(TXshAMLevelP level, PointValues before, PointValues after,
               std::string revision, bool bias, QString history = {})
      : m_level(level)
      , m_before(std::move(before))
      , m_after(std::move(after))
      , m_revision(std::move(revision))
      , m_bias(bias)
      , m_history(std::move(history)) {}

  int getSize() const override {
    return int(sizeof(*this) + m_revision.size() +
               (m_before.size() + m_after.size()) *
                   sizeof(PointValues::value_type));
  }
  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  QString getHistoryString() override {
    if (!m_history.isEmpty()) return m_history;
    if (m_bias) return QObject::tr("Adjust A:M Spline Bias");
    return m_before.size() > 1 ? QObject::tr("Move A:M Control Points")
                               : QObject::tr("Move A:M Control Point");
  }
  int getHistoryType() override { return HistoryType::ControlPointEditorTool; }
};

class UndoAMVisibility final : public TUndo {
  TXshAMLevelP m_level;
  otam::PointVisibility m_before, m_after;
  std::string m_revision;
  QString m_history;

  void apply(const otam::PointVisibility &state) const {
    if (m_level->setPointVisibility(state, m_revision))
      notifyModelChanged(*m_level);
  }

public:
  UndoAMVisibility(TXshAMLevelP level, otam::PointVisibility before,
                   otam::PointVisibility after, std::string revision,
                   QString history)
      : m_level(level)
      , m_before(std::move(before))
      , m_after(std::move(after))
      , m_revision(std::move(revision))
      , m_history(std::move(history)) {}
  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  int getSize() const override {
    std::size_t size = sizeof(*this);
    for (const auto *state : {&m_before, &m_after})
      size += (state->hidden.size() + state->isolated.size() +
               state->invisible.size()) *
              (sizeof(otam::Id) + 4 * sizeof(void *));
    return int(size);
  }
  QString getHistoryString() override { return m_history; }
  int getHistoryType() override { return HistoryType::ControlPointEditorTool; }
};

class UndoAMPointGroups final : public TUndo {
  TXshAMLevelP m_level;
  TXshAMLevel::PointGroups m_before, m_after;
  std::string m_revision;
  void apply(const TXshAMLevel::PointGroups &groups) const {
    if (m_level->setPointGroups(groups, m_revision))
      notifyModelChanged(*m_level);
  }

public:
  UndoAMPointGroups(TXshAMLevelP level, TXshAMLevel::PointGroups before,
                    TXshAMLevel::PointGroups after, std::string revision)
      : m_level(level)
      , m_before(std::move(before))
      , m_after(std::move(after))
      , m_revision(std::move(revision)) {}
  void undo() const override { apply(m_before); }
  void redo() const override { apply(m_after); }
  int getSize() const override {
    std::size_t size = sizeof(*this);
    for (const auto *groups : {&m_before, &m_after})
      for (const auto &[name, ids] : *groups)
        size += name.size() * sizeof(wchar_t) + ids.size() * sizeof(otam::Id);
    return int(size);
  }
  QString getHistoryString() override {
    return QObject::tr("Edit A:M Point Groups");
  }
  int getHistoryType() override { return HistoryType::ControlPointEditorTool; }
};

bool sameBinding(const AMActionBinding &a, const AMActionBinding &b) {
  return a.level == b.level && a.path == b.path && a.startRow == b.startRow &&
         a.action == b.action && a.playback == b.playback;
}

class UndoAMPositionKey final : public TUndo {
  TXshLevelColumnP m_column;
  AMActionBinding m_before, m_after;
  bool m_removed, m_multiple;
  QString m_history;

  void apply(const AMActionBinding &expected,
             const AMActionBinding &replacement) const {
    auto *level = replacement.level->getAMLevel();
    auto *scene = TTool::getApplication()->getCurrentScene()->getScene();
    if (!level || level->getScene() != scene ||
        !sameBinding(m_column->getAMAction(), expected))
      return;
    m_column->setAMAction(replacement);
    notifyModelChanged(*level);
  }

public:
  UndoAMPositionKey(TXshLevelColumnP column, AMActionBinding before,
                    AMActionBinding after, bool removed, bool multiple,
                    QString history)
      : m_column(std::move(column))
      , m_before(std::move(before))
      , m_after(std::move(after))
      , m_removed(removed)
      , m_multiple(multiple)
      , m_history(std::move(history)) {}

  int getSize() const override {
    std::size_t bytes = sizeof(*this) + m_after.action->defaultModel.size();
    for (const auto &[id, channel] : m_after.action->channels)
      bytes += sizeof(id) + sizeof(channel) +
               channel.keys.size() * (sizeof(double) + sizeof(Vec3));
    return int(bytes);
  }

  void undo() const override { apply(m_after, m_before); }
  void redo() const override { apply(m_before, m_after); }
  QString getHistoryString() override {
    if (!m_history.isEmpty()) return m_history;
    if (m_removed)
      return m_multiple ? QObject::tr("Remove A:M Position Keys")
                        : QObject::tr("Remove A:M Position Key");
    return m_multiple ? QObject::tr("Set A:M Position Keys")
                      : QObject::tr("Set A:M Position Key");
  }
  int getHistoryType() override { return HistoryType::ControlPointEditorTool; }
};

struct ActionEdit {
  TXshLevelColumnP column;
  AMActionBinding before, after;
  std::shared_ptr<const otam::Model> rest;
  double time;

  bool replace(const AMActionBinding &replacement) {
    if (!sameBinding(column->getAMAction(), after)) return false;
    column->setAMAction(replacement);
    after = replacement;
    return true;
  }

  bool setPositions(const PositionOffsets &offsets) {
    try {
      auto action = std::make_shared<otam::Action>(*before.action);
      otam::setPositionKeys(*action, *rest, offsets, time);
      auto updated   = before;
      updated.action = std::move(action);
      return replace(updated);
    } catch (const std::exception &error) {
      qWarning() << "A:M position keys:" << error.what();
      return false;
    }
  }

  bool removeKeys(const std::vector<otam::Id> &ids) {
    auto action  = std::make_shared<otam::Action>(*before.action);
    bool changed = false;
    for (const auto id : ids) {
      auto track = action->channels.find(id);
      if (track == action->channels.end() || !track->second.keys.erase(time))
        continue;
      changed = true;
      if (track->second.keys.empty()) action->channels.erase(track);
    }
    if (!changed) return false;
    auto updated   = before;
    updated.action = std::move(action);
    return replace(updated);
  }

  void finish(bool multiple, bool removed = false, QString history = {}) const {
    if (before.action == after.action ||
        !sameBinding(column->getAMAction(), after))
      return;
    TUndoManager::manager()->add(new UndoAMPositionKey(
        column, before, after, removed, multiple, std::move(history)));
    notifyModelChanged(*after.level->getAMLevel());
  }
};

bool hasPositionKey(const AMActionBinding &binding, otam::Id id, double time) {
  if (!binding.action || time < 0) return false;
  const auto track = binding.action->channels.find(id);
  return track != binding.action->channels.end() &&
         track->second.keys.count(time);
}

using Projection = AMToolProjection;

Projection modelProjection(TXsheet *xsheet, int column, int row, bool view3D) {
  return amToolProjection(xsheet, row, amModelPlacement(xsheet, column, row),
                          view3D);
}

TPointD xy(const Vec3 &p) { return {p[0], p[1]}; }

class AMControlPointEditor final : public TTool {
  struct Target {
    TXshAMLevelP level;
    int row = -1, column = -1;
    TXsheet *xsheet = nullptr;

    bool operator==(const Target &other) const {
      return level.getPointer() == other.level.getPointer() &&
             row == other.row && column == other.column &&
             xsheet == other.xsheet;
    }
  };

  struct Handle {
    otam::BiasHandle geometry;
    Vec3 screen;
    TPointD marker;
    bool incoming;
  };

  struct Drag {
    Target target;
    Projection projection;
    std::string revision;
    PointValues before, after;
    TPointD mouseStart;
    Vec3 screenStart, anchor;
    std::optional<Handle> handle;
    std::optional<ActionEdit> action;
    std::vector<Vec3> restPositions;
    std::optional<ActionPointTransform> transform;
  };

  struct SelectionGesture {
    Target target;
    ActionPointSelectionRegion region;
    bool add;
  };

  const bool m_selectionTool;
  Target m_drawTarget;
  const TToolViewer *m_drawViewer = nullptr;
  std::string m_revision;
  std::optional<Projection> m_projection;
  HeadSelection m_selectedHeads;
  std::optional<Vec3> m_groupPivot;
  std::optional<std::size_t> m_occurrence;
  std::optional<SelectionGesture> m_selectionGesture;
  std::optional<ActionPointSelectionBox> m_transformBox;
  TPropertyGroup m_properties;
  TEnumProperty m_selectionType{"Type:"};
  std::vector<Handle> m_handles;
  std::optional<Drag> m_drag;
  QElapsedTimer m_updateTimer;

  Target target(int row, int column) const {
    auto *app = getApplication();
    if (column < 0 || app->getCurrentFrame()->isEditingLevel() ||
        app->getCurrentFrame()->isPlaying() ||
        CameraTestCheck::instance()->isEnabled())
      return {};
    auto *xsheet = app->getCurrentXsheet()->getXsheet();
    auto *scene  = app->getCurrentScene()->getScene();
    if (!scene || !xsheet || xsheet != scene->getTopXsheet()) return {};
    const auto *xcol = xsheet->getColumn(column);
    if (!xcol || xcol->isLocked() || !xcol->isCamstandVisible() ||
        !xcol->getOpacity())
      return {};
    const auto cell = xsheet->getCell(row, column);
    auto *level     = cell.isEmpty() ? nullptr : cell.m_level->getAMLevel();
    return {TXshAMLevelP(level), row, column, xsheet};
  }

  Target currentTarget() const {
    auto *app = getApplication();
    return target(app->getCurrentFrame()->getFrame(),
                  app->getCurrentColumn()->getColumnIndex());
  }

  static TXshLevelColumn *levelColumn(const Target &target) {
    auto *column =
        target.xsheet ? target.xsheet->getColumn(target.column) : nullptr;
    return column ? column->getLevelColumn() : nullptr;
  }

  static AMActionBinding actionBinding(const Target &target) {
    auto *column = levelColumn(target);
    if (!column) return {};
    const auto binding = column->getAMAction();
    return binding.level.getPointer() == target.level.getPointer()
               ? binding
               : AMActionBinding{};
  }

  static double keyTime(const Target &target, const AMActionBinding &binding) {
    if (!binding.action || target.row < binding.startRow) return -1;
    try {
      const auto seconds =
          amPlaybackTime(target.xsheet, binding, target.row, true);
      return seconds < 0 ? -1 : otam::canonicalActionTime(seconds);
    } catch (const std::exception &) {
      return -1;
    }
  }

  static std::optional<ActionEdit> beginActionEdit(const Target &target) {
    const auto binding = actionBinding(target);
    const double time  = keyTime(target, binding);
    if (time < 0) return {};
    auto rest = target.level->editableModel();
    if (!rest) return {};
    try {
      otam::validateAction(*binding.action, *rest);
      return ActionEdit{TXshLevelColumnP(levelColumn(target)), binding, binding,
                        std::move(rest), time};
    } catch (const std::exception &) {
      return {};
    }
  }

  void editSelectedKeys(bool remove) {
    const auto active = currentTarget();
    if (m_selectedHeads.empty() || !active.level || !(m_drawTarget == active) ||
        m_revision != active.level->revision())
      return;
    auto edit = beginActionEdit(active);
    if (!edit) return;
    const auto model = amModelAt(active.xsheet, active.column, active.row);
    if (!model || *m_selectedHeads.rbegin() >= model->points.size()) return;

    bool changed;
    if (remove) {
      std::vector<otam::Id> ids;
      for (auto head : m_selectedHeads) ids.push_back(model->points[head].id);
      changed = edit->removeKeys(ids);
    } else {
      PositionOffsets offsets;
      for (auto head : m_selectedHeads) {
        const auto &point = model->points[head];
        if (hasPositionKey(edit->before, point.id, edit->time)) continue;
        offsets.emplace(
            point.id,
            offsetFrom(point.position, edit->rest->points[head].position));
      }
      changed = !offsets.empty() && edit->setPositions(offsets);
    }
    if (changed) {
      edit->finish(m_selectedHeads.size() > 1, remove);
      invalidate();
    }
  }

  // Keep the selection in the tool so dragging, key editing and alignment
  // always address the same welded point heads.
  class PointSelection final : public AlignmentSelection {
    AMControlPointEditor &m_editor;

    void align(VectorAlignment::Type type) override {
      m_editor.alignPoints(type, alignmentMethod());
    }

  public:
    explicit PointSelection(AMControlPointEditor &editor) : m_editor(editor) {}
    bool isEmpty() const override { return m_editor.m_selectedHeads.empty(); }
    void selectNone() override { m_editor.setSelection({}); }
    std::size_t alignmentCount() const override {
      return m_editor.canAlignPoints() ? m_editor.m_selectedHeads.size() : 0;
    }
  };

  PointSelection m_pointSelection{*this};
  std::vector<std::size_t> m_selectionOrder;

  bool canAlignPoints() const {
    const auto active = currentTarget();
    return getApplication()->getCurrentTool()->getTool() == this &&
           !isDragging() && active.level && m_drawTarget == active &&
           getViewer() && m_drawViewer == getViewer() &&
           !getViewer()->isPreviewEnabled() &&
           m_revision == active.level->revision() &&
           (!actionBinding(active).action ||
            keyTime(active, actionBinding(active)) >= 0);
  }

  void alignPoints(VectorAlignment::Type type, VectorAlignment::Method method) {
    if (!canAlignPoints() || m_selectionOrder.size() < 2) return;
    const auto active = currentTarget();
    const auto model  = amModelAt(active.xsheet, active.column, active.row);
    if (!model || *m_selectedHeads.rbegin() >= model->points.size()) return;

    std::vector<TRectD> boxes;
    for (auto head : m_selectionOrder) {
      const auto &p = model->points[head].position;
      boxes.emplace_back(p[0], p[1], p[0], p[1]);
    }
    const auto deltas     = VectorAlignment::offsets(boxes, type, method);
    const bool actionMode = bool(actionBinding(active).action);
    auto action           = actionMode ? beginActionEdit(active) : std::nullopt;
    if (actionMode && !action) return;

    PointValues before, after;
    PositionOffsets keyOffsets;
    for (std::size_t i = 0; i < deltas.size(); ++i) {
      const auto head   = m_selectionOrder[i];
      const auto &point = model->points[head];
      auto position     = point.position;
      position[0] += deltas[i].x;
      position[1] += deltas[i].y;
      if (position == point.position) continue;

      if (action) {
        keyOffsets.emplace(
            point.id,
            offsetFrom(position, action->rest->points[head].position));
      } else {
        before.emplace_back(
            point.id, TXshAMLevel::PointValue{point.position, point.bias});
        after.emplace_back(point.id,
                           TXshAMLevel::PointValue{position, point.bias});
      }
    }

    const auto history = VectorAlignment::isDistribution(type)
                             ? QObject::tr("Distribute A:M Control Points")
                             : QObject::tr("Align A:M Control Points");
    if (action) {
      if (keyOffsets.empty() || !action->setPositions(keyOffsets)) return;
      action->finish(true, false, history);
    } else {
      if (after.empty() || !active.level->setControlPoints(after, m_revision))
        return;
      TUndoManager::manager()->add(
          new UndoAMPoints(active.level, std::move(before), std::move(after),
                           m_revision, false, history));
      notifyModelChanged(*active.level);
    }
    invalidate();
  }

  void setSelection(HeadSelection heads, std::optional<Vec3> groupPivot = {}) {
    const auto originalSize = heads.size();
    // This also filters group recall and programmatic selection expansion.
    if (!heads.empty() && m_drawTarget.level) {
      if (const auto mask = m_drawTarget.level->visibilityMask()) {
        for (auto it = heads.begin(); it != heads.end();) {
          if (*it >= mask->hidden.size() || mask->hidden[*it])
            it = heads.erase(it);
          else
            ++it;
        }
      }
    }
    // Two imported groups may have the same members and different pivots.
    // Partial groups and all ordinary point selections use the box center.
    if (heads.size() < 2 || heads.size() != originalSize) groupPivot.reset();
    if (m_selectedHeads == heads && m_groupPivot == groupPivot) return;
    m_groupPivot = groupPivot;
    m_selectionOrder.erase(
        std::remove_if(m_selectionOrder.begin(), m_selectionOrder.end(),
                       [&](auto head) { return !heads.count(head); }),
        m_selectionOrder.end());
    for (auto head : heads)
      if (!m_selectedHeads.count(head)) m_selectionOrder.push_back(head);
    m_selectedHeads = std::move(heads);
    m_occurrence.reset();
    m_transformBox.reset();
    if (m_selectedHeads.size() == 1) m_occurrence = *m_selectedHeads.begin();
    m_handles.clear();
    invalidate();
    if (TSelection::getCurrent() == &m_pointSelection)
      TSelectionHandle::getCurrent()->notifySelectionChanged();
  }

  void finishSelection(const TPointD &pos) {
    auto gesture = std::move(*m_selectionGesture);
    m_selectionGesture.reset();
    const auto active = currentTarget();
    if (m_projection && gesture.target == active && m_drawTarget == active &&
        m_drawViewer == getViewer() && !getViewer()->isPreviewEnabled() &&
        active.level->revision() == m_revision) {
      const auto model = amModelAt(active.xsheet, active.column, active.row);
      if (model) {
        gesture.region.update(pos);
        auto selected = gesture.add ? m_selectedHeads : HeadSelection{};
        for (std::size_t i = 0; i < model->points.size(); ++i) {
          const auto &point = model->points[i];
          if (point.head != i || point.isSplineHook) continue;
          const auto screen = m_projection->project(point.position);
          if (screen && gesture.region.contains(xy(*screen)))
            selected.insert(i);
        }
        setSelection(std::move(selected));
      }
    }
    invalidate();
  }

  void finishDrag() {
    if (!m_drag) return;
    auto drag = std::move(*m_drag);
    m_drag.reset();
    if (drag.before == drag.after ||
        drag.target.level->getScene() !=
            getApplication()->getCurrentScene()->getScene() ||
        drag.revision != drag.target.level->revision())
      return;
    QString history;
    if (drag.transform)
      history = drag.transform->mode == ActionPointTransform::Mode::Rotate
                    ? QObject::tr("Rotate A:M Control Points")
                    : QObject::tr("Scale A:M Control Points");
    if (drag.action) {
      drag.action->finish(drag.before.size() > 1, false, history);
      return;
    }
    TUndoManager::manager()->add(new UndoAMPoints(
        drag.target.level, std::move(drag.before), std::move(drag.after),
        std::move(drag.revision), drag.handle.has_value(), history));
    notifyModelChanged(*drag.target.level);
  }

  std::optional<std::size_t> nextOccurrence(const otam::Model &model) const {
    if (!m_occurrence || m_selectedHeads.size() != 1) return {};
    const auto head = *m_selectedHeads.begin();
    const auto size = model.points.size();
    for (std::size_t offset = 1; offset < size; ++offset) {
      const auto i = (*m_occurrence + offset) % size;
      if (model.points[i].head == head) return i;
    }
    return {};
  }

  void selectOccurrence(std::size_t occurrence) {
    m_occurrence = occurrence;
    m_handles.clear();
    invalidate();
  }

  void addHandle(const otam::BiasHandle &handle, bool incoming, double dpi) {
    if (handle.length <= 1e-12) return;
    const auto origin = m_projection->project(handle.origin);
    const auto end    = m_projection->project(handle.point());
    if (!origin || !end) return;
    TPointD marker    = xy(*end);
    TPointD direction = marker - xy(*origin);
    if (norm2(direction) < 144 * dpi * dpi) {
      // Give collapsed handles a screen-sized grab point without changing
      // the real tangent or jumping to the marker on the first drag.
      if (norm2(direction) < 1e-6) {
        auto reference    = handle;
        reference.bias[2] = 1;
        if (const auto p = m_projection->project(reference.point()))
          direction = xy(*p) - xy(*origin);
      }
      if (norm2(direction) < 1e-6) direction = {incoming ? -1.0 : 1.0, 0};
      marker = xy(*origin) + direction * (12 * dpi / norm(direction));
    }
    m_handles.push_back({handle, *end, marker, incoming});
    if (incoming)
      glColor3ub(255, 191, 88);
    else
      glColor3ub(207, 150, 255);
    glBegin(GL_LINES);
    glVertex2d((*origin)[0], (*origin)[1]);
    glVertex2d(marker.x, marker.y);
    glEnd();
    const double r = 3.5 * dpi;
    glRectd(marker.x - r, marker.y - r, marker.x + r, marker.y + r);
  }

  void updateDrag(const TMouseEvent &event, bool final) {
    if (!m_drag || !(m_drag->target == currentTarget()) ||
        m_drawViewer != getViewer() || getViewer()->isPreviewEnabled() ||
        m_drag->revision != m_drag->target.level->revision())
      return;
    if (!final && (event.isHighFrequent() ||
                   (m_updateTimer.isValid() && m_updateTimer.elapsed() < 25)))
      return;

    auto &drag       = *m_drag;
    auto values      = drag.before;
    const auto delta = event.m_pos - drag.mouseStart;
    if (drag.transform && norm2(delta) > 0) {
      const auto matrix = drag.transform->matrix(delta, event.isShiftPressed());
      if (!matrix.isIdentity()) {
        for (auto &[id, value] : values) {
          if (m_selectionTool) {
            const auto &p  = drag.projection;
            value.position = otam::transformSelectedPoint(
                value.position, p.modelToEye, p.eyeToModel, p.filmToScreen,
                p.screenToFilm, p.perspective, drag.screenStart[2],
                {{matrix.a11, matrix.a12, matrix.a13, matrix.a21, matrix.a22,
                  matrix.a23}});
          } else if (const auto projected =
                         drag.projection.project(value.position)) {
            value.position = drag.projection.unproject(matrix * xy(*projected),
                                                       (*projected)[2]);
          }
        }
      }
    } else if (norm2(delta) > 0) {
      const auto point = drag.projection.unproject(xy(drag.screenStart) + delta,
                                                   drag.screenStart[2]);
      if (drag.handle) {
        const auto bias =
            drag.handle->geometry.biasAt(point, event.isShiftPressed());
        std::copy(bias.begin(), bias.end(),
                  values.front().second.bias.begin() +
                      (drag.handle->incoming ? 0 : 3));
      } else {
        // Use the grabbed point's depth for a single model-space translation.
        // Applying a screen-space delta to each depth would deform the
        // selection.
        const auto movement = offsetFrom(point, drag.anchor);
        for (auto &[id, value] : values)
          for (int axis = 0; axis < 3; ++axis)
            value.position[axis] += movement[axis];
      }
    }
    if (values == drag.after) return;
    bool changed;
    if (!drag.action) {
      changed = drag.target.level->setControlPoints(values, drag.revision);
    } else if (values == drag.before) {
      changed = drag.action->replace(drag.action->before);
    } else {
      PositionOffsets offsets;
      for (std::size_t i = 0; i < values.size(); ++i)
        offsets.emplace(values[i].first, offsetFrom(values[i].second.position,
                                                    drag.restPositions[i]));
      changed = drag.action->setPositions(offsets);
    }
    if (changed) {
      drag.after = std::move(values);
      m_updateTimer.restart();
      invalidate();
    }
  }

  void beginDrag(const Target &active, const otam::Model &model,
                 std::size_t hit, const Vec3 &screen, const TMouseEvent &event,
                 std::optional<Handle> handle, bool actionMode,
                 std::optional<ActionPointTransform> transform = {}) {
    auto action = actionMode ? beginActionEdit(active) : std::nullopt;
    if (actionMode && !action) return;

    PointValues values;
    std::vector<Vec3> rest;
    const auto addPoint = [&](std::size_t index) {
      const auto &point = model.points[index];
      values.emplace_back(point.id,
                          TXshAMLevel::PointValue{point.position, point.bias});
      if (action) rest.push_back(action->rest->points[index].position);
    };
    if (handle)
      addPoint(hit);
    else
      for (auto head : m_selectedHeads) addPoint(head);

    m_drag = Drag{
        active, *m_projection,     m_revision,      values,
        values, event.m_pos,       screen,          model.points[hit].position,
        handle, std::move(action), std::move(rest), std::move(transform)};
    // The common transform plane must pass through the pivot, even when
    // the first selected CP and the pivot have different camera depths.
    if (m_drag->transform && m_groupPivot &&
        m_projection->project(*m_groupPivot))
      m_drag->screenStart[2] =
          otam::transform(m_projection->modelToEye, *m_groupPivot)[2];
    m_updateTimer.invalidate();
  }

public:
  explicit AMControlPointEditor(bool selectionTool = false)
      : TTool(selectionTool ? T_Selection : T_ControlPointEditor)
      , m_selectionTool(selectionTool) {
    bind(AMModel);
    m_selectionType.addValue(L"Rectangular");
    m_selectionType.addValue(L"Freehand");
    if (m_selectionTool) {
      m_selectionType.addValue(L"Spline");
      m_selectionType.addValue(L"Patch");
    }
    m_selectionType.setId("Type");
    m_selectionType.setValue(m_selectionTool ? L"Freehand" : L"Rectangular");
    m_properties.bind(m_selectionType);
  }

  TPropertyGroup *getProperties(int) override { return &m_properties; }

  void updateTranslation() override {
    m_selectionType.setQStringName(QObject::tr("Type:"));
    m_selectionType.setItemUIName(L"Rectangular", QObject::tr("Rectangular"));
    m_selectionType.setItemUIName(L"Freehand", QObject::tr("Freehand"));
    if (m_selectionTool) {
      m_selectionType.setItemUIName(L"Spline", QObject::tr("Spline"));
      m_selectionType.setItemUIName(L"Patch", QObject::tr("Patch"));
    }
  }

  ToolType getToolType() const override { return ColumnTool; }
  unsigned int getToolHints() const override { return HintNone; }
  bool isDragging() const override { return m_drag || m_selectionGesture; }
  int getCursorId() const override { return ToolCursor::SplineEditorCursor; }
  void updateMatrix() override { setMatrix(TAffine()); }

  QString updateEnabled(int row, int column) override {
    const auto active = target(row, column);
    enable(active.level && active.level->editableModel());
    if (isEnabled()) return {};
    if (active.level && active.level->mesh())
      return QObject::tr(
          "Restore the original A:M source to resume control point edits.");
    return QObject::tr("Select an editable A:M model cell in the top Xsheet.");
  }

  void onDeactivate() override {
    finishDrag();
    m_pointSelection.makeNotCurrent();
    setSelection({});
    m_selectionGesture.reset();
    m_drawTarget = {};
    m_projection.reset();
  }

  void onImageChanged() override {
    if (!(m_drawTarget == currentTarget())) {
      finishDrag();
      m_selectionGesture.reset();
    }
  }

  void draw() override {
    const auto *viewer = getViewer();
    if (!viewer || QOpenGLContext::currentContext() != viewer->context())
      return;
    m_projection.reset();
    m_transformBox.reset();
    m_handles.clear();
    if (viewer->isPreviewEnabled()) return;
    auto active = currentTarget();
    if (!active.level) return;
    const auto model = amModelAt(active.xsheet, active.column, active.row);
    if (!model) return;

    const auto binding    = actionBinding(active);
    const bool actionMode = bool(binding.action);
    const double time     = keyTime(active, binding);
    const auto revision = active.level->revision();
    if (active.level.getPointer() != m_drawTarget.level.getPointer() ||
        active.xsheet != m_drawTarget.xsheet ||
        active.column != m_drawTarget.column || revision != m_revision)
      setSelection({});
    const bool targetChanged =
        !(m_drawTarget == active) || m_drawViewer != viewer;
    m_drawTarget = active;
    m_drawViewer = viewer;
    m_revision   = revision;
    const auto mask = active.level->visibilityMask();
    // Undo/Redo can hide points that were selected since the original command.
    if (mask && std::any_of(m_selectedHeads.begin(), m_selectedHeads.end(),
                            [&](auto h) { return mask->hidden[h]; }))
      setSelection(m_selectedHeads);

    try {
      m_projection = modelProjection(active.xsheet, active.column, active.row,
                                     viewer->is3DView());
    } catch (const std::exception &) {
      return;  // The column or camera placement can be singular.
    }
    const double dpi = viewer->getDevPixRatio();
    glPushAttrib(GL_ENABLE_BIT | GL_CURRENT_BIT | GL_POINT_BIT | GL_LINE_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glPushMatrix();
    glLoadIdentity();

    glLineWidth(float(dpi));
    for (const auto &spline : model->splines) {
      const auto size = spline.points.size();
      for (std::size_t i = 0; i + 1 < size || (spline.closed && i < size);
           ++i) {
        const auto segment = otam::splineSegment(*model, spline, i);
        if (mask && mask->hidesSegment(*model, segment)) continue;
        const bool selected =
            m_occurrence
                ? m_occurrence == segment.from || m_occurrence == segment.to
                : m_selectedHeads.count(model->points[segment.from].head) ||
                      m_selectedHeads.count(model->points[segment.to].head);
        if (selected)
          glColor3ub(123, 232, 229);
        else
          glColor3ub(88, 155, 161);
        const auto bezier = segment.bezier();
        auto previous     = m_projection->project(bezier.front());
        glBegin(GL_LINES);
        for (int sample = 1; sample <= 12; ++sample) {
          const auto p =
              m_projection->project(otam::sampleSpline(bezier, sample / 12.0));
          if (previous && p) {
            glVertex2d((*previous)[0], (*previous)[1]);
            glVertex2d((*p)[0], (*p)[1]);
          }
          previous = p;
        }
        glEnd();
        if (!m_selectionTool && !actionMode && m_occurrence == segment.from)
          addHandle(segment.outgoing, false, dpi);
        if (!m_selectionTool && !actionMode && m_occurrence == segment.to)
          addHandle(segment.incoming, true, dpi);
      }
    }

    std::vector<TPointD> selectedPositions;
    glPointSize(float(6 * dpi));
    glBegin(GL_POINTS);
    for (std::size_t i = 0; i < model->points.size(); ++i) {
      const auto &point = model->points[i];
      if (point.head != i || (mask && mask->hidden[i])) continue;
      const auto p = m_projection->project(point.position);
      if (!p) continue;
      const bool selected = m_selectedHeads.count(i);
      if (selected) selectedPositions.push_back(xy(*p));
      if (hasPositionKey(binding, point.id, time))
        glColor3ub(255, selected ? 119 : 163, 208);
      else if (selected)
        glColor3ub(255, 208, 90);
      else
        glColor3ub(221, 248, 248);
      glVertex2d((*p)[0], (*p)[1]);
    }
    glEnd();

    if (m_selectionGesture && m_selectionGesture->target == active) {
      tglColor(TPixel32(123, 232, 229));
      m_selectionGesture->region.draw();
    } else if ((m_selectionTool || actionMode) && (!actionMode || time >= 0) &&
               selectedPositions.size() > 1) {
      std::optional<TPointD> pivot;
      if (m_groupPivot)
        if (const auto p = m_projection->project(*m_groupPivot)) pivot = xy(*p);
      m_transformBox.emplace(selectedPositions, dpi, pivot);
      m_transformBox->draw();
      if (pivot) {
        tglColor(TPixel32(255, 208, 90));
        tglDrawCircle(*pivot, 5 * dpi);
        const TPointD dx(7 * dpi, 0), dy(0, 7 * dpi);
        tglDrawSegment(*pivot - dx, *pivot + dx);
        tglDrawSegment(*pivot - dy, *pivot + dy);
      }
    }
    glPopMatrix();
    glPopAttrib();
    if (targetChanged && TSelection::getCurrent() == &m_pointSelection)
      TSelectionHandle::getCurrent()->notifySelectionChanged();
  }

  HeadSelection pickPatch(const Target &active, const otam::Model &model,
                          const TPointD &pos) const {
    // Sample the same pre-rig pose used by this tool. Work in stage space
    // so a triangle crossing the near plane remains pickable.
    const auto mesh = prepareNativeModelGeometry(
        active.xsheet, active.column, active.row, false, false, false);
    if (!mesh) return {};
    const auto placement =
        amModelPlacement(active.xsheet, active.column, active.row);
    const auto point = [&](double z) {
      return otam::transform(placement, m_projection->unproject(pos, z));
    };
    const bool camera = m_projection->perspective;
    const auto patch =
        otam::picking::patchAt(*mesh, point(camera ? -1 : 4000),
                               point(camera ? -1000 : -4000), camera);
    if (!patch || *patch >= model.patches.size()) return {};
    return otam::picking::members(model, model.patches[*patch].points);
  }

  void leftButtonDown(const TPointD &, const TMouseEvent &event) override {
    finishDrag();
    m_selectionGesture.reset();
    const auto active = currentTarget();
    if (!m_projection || !active.level || !(m_drawTarget == active) ||
        m_drawViewer != getViewer() || getViewer()->isPreviewEnabled())
      return;
    const auto model = amModelAt(active.xsheet, active.column, active.row);
    if (!model || m_revision != active.level->revision()) return;
    const bool actionMode = bool(actionBinding(active).action);
    m_pointSelection.makeCurrent();
    if (m_selectionTool && (m_selectionType.getValue() == L"Spline" ||
                            m_selectionType.getValue() == L"Patch")) {
      try {
        const auto &pos = event.m_pos;
        auto heads =
            m_selectionType.getValue() == L"Patch"
                ? pickPatch(active, *model, pos)
                : otam::picking::splineAt(
                      *model, pos.x, pos.y, 7 * getViewer()->getDevPixRatio(),
                      [&](const Vec3 &p) { return m_projection->project(p); },
                      active.level->visibilityMask().get());
        if (event.isShiftPressed() || event.isCtrlPressed()) {
          auto combined = m_selectedHeads;
          for (auto h : heads) {
            if (event.isCtrlPressed())
              combined.erase(h);
            else
              combined.insert(h);
          }
          heads = std::move(combined);
        }
        setSelection(std::move(heads));
      } catch (const std::exception &e) {
        QMessageBox::warning(nullptr, QObject::tr("A:M Selection"),
                             QString::fromUtf8(e.what()));
      }
      return;
    }
    const auto transform = (m_selectionTool || actionMode) && m_transformBox &&
                                   !event.isCtrlPressed()
                               ? m_transformBox->hit(event.m_pos)
                               : std::nullopt;
    if (transform) {
      for (auto head : m_selectedHeads) {
        const auto screen = m_projection->project(model->points[head].position);
        if (!screen) continue;
        beginDrag(active, *model, head, *screen, event, {}, actionMode,
                  transform);
        break;
      }
      invalidate();
      return;
    }

    const double radius = 7 * getViewer()->getDevPixRatio();
    double nearest      = radius * radius;
    std::optional<Handle> handle;
    std::optional<std::size_t> hit;
    Vec3 screen{};
    for (const auto &candidate : m_handles) {
      if (actionMode) break;
      const double distance = norm2(candidate.marker - event.m_pos);
      if (distance >= nearest) continue;
      nearest = distance;
      handle  = candidate;
      hit     = m_occurrence;
      screen  = candidate.screen;
    }
    if (!hit || event.isShiftPressed()) {
      const auto mask = active.level->visibilityMask();
      for (std::size_t i = 0; i < model->points.size(); ++i) {
        const auto &point = model->points[i];
        if (point.head != i || point.isSplineHook || (mask && mask->hidden[i]))
          continue;
        const auto p = m_projection->project(point.position);
        if (!p) continue;
        const double distance = norm2(xy(*p) - event.m_pos);
        if (distance > nearest ||
            (hit && distance == nearest && (*p)[2] <= screen[2]))
          continue;
        nearest = distance;
        handle.reset();
        hit    = i;
        screen = *p;
      }
    }

    if (!hit) {
      const bool additive = event.isShiftPressed() || event.isCtrlPressed();
      if ((m_selectionTool || actionMode) && !additive && m_transformBox &&
          m_transformBox->contains(event.m_pos)) {
        for (auto head : m_selectedHeads) {
          const auto p = m_projection->project(model->points[head].position);
          if (!p) continue;
          beginDrag(active, *model, head, *p, event, {}, actionMode);
          break;
        }
      } else {
        m_selectionGesture = SelectionGesture{
            active,
            ActionPointSelectionRegion(
                event.m_pos, m_selectionType.getValue() == L"Freehand"),
            additive};
      }
    } else if (handle) {
      beginDrag(active, *model, *hit, screen, event, handle, actionMode);
    } else if (event.isShiftPressed() || event.isCtrlPressed()) {
      auto selected = m_selectedHeads;
      if (!selected.erase(*hit)) selected.insert(*hit);
      setSelection(std::move(selected));
    } else if (event.isAltPressed()) {
      setSelection({*hit});
      if (!actionMode) {
        if (const auto next = nextOccurrence(*model)) selectOccurrence(*next);
      }
    } else {
      if (!m_selectedHeads.count(*hit)) setSelection({*hit});
      beginDrag(active, *model, *hit, screen, event, {}, actionMode);
    }
    invalidate();
  }

  void leftButtonDrag(const TPointD &, const TMouseEvent &event) override {
    if (m_selectionGesture) {
      m_selectionGesture->region.update(event.m_pos);
      invalidate();
    } else {
      updateDrag(event, false);
    }
  }

  void leftButtonUp(const TPointD &, const TMouseEvent &event) override {
    if (m_selectionGesture) {
      finishSelection(event.m_pos);
    } else {
      updateDrag(event, true);
      finishDrag();
    }
    if (TSelection::getCurrent() == &m_pointSelection)
      TSelectionHandle::getCurrent()->notifySelectionChanged();
  }

  enum class VisibilityCommand { Hide, Isolate, Invisible, ShowAll };

  void addVisibilityMenu(QMenu *menu, const Target &active) {
    if (m_selectedHeads.empty() && !active.level->visibilityMask()) return;
    const auto revision = m_revision;
    menu->addSeparator();
    const auto add = [&](const QString &label, VisibilityCommand command) {
      menu->addAction(label, menu, [this, active, revision, label, command] {
        if (!(currentTarget() == active) || !(m_drawTarget == active) ||
            isDragging() || active.level->revision() != revision)
          return;
        auto before = active.level->pointVisibility();
        auto after  = before;
        if (command == VisibilityCommand::ShowAll) {
          after = {};
        } else {
          const auto model = active.level->editableModel();
          if (!model || m_selectedHeads.empty() ||
              *m_selectedHeads.rbegin() >= model->points.size())
            return;
          if (command == VisibilityCommand::Isolate) {
            after.hidden.clear();
            after.isolated.clear();
          }
          auto &ids = command == VisibilityCommand::Hide      ? after.hidden
                      : command == VisibilityCommand::Isolate ? after.isolated
                                                              : after.invisible;
          for (auto h : m_selectedHeads) ids.insert(model->points[h].id);
        }
        if (before == after) return;
        if (!active.level->setPointVisibility(after, revision)) {
          QMessageBox::warning(
              nullptr, label,
              QObject::tr("Cannot change visibility. Restore the original A:M "
                          "model to edit its visibility."));
          return;
        }
        TUndoManager::manager()->add(
            new UndoAMVisibility(active.level, std::move(before),
                                 std::move(after), revision, label));
        if (command != VisibilityCommand::Isolate) setSelection({});
        notifyModelChanged(*active.level);
        invalidate();
      });
    };
    if (!m_selectedHeads.empty()) {
      add(QObject::tr("Hide Selected"), VisibilityCommand::Hide);
      add(QObject::tr("Isolate Selection"), VisibilityCommand::Isolate);
      if (m_selectedHeads.size() > 1)
        add(QObject::tr("Make Selected Invisible in Renders"),
            VisibilityCommand::Invisible);
    }
    if (active.level->visibilityMask())
      add(QObject::tr("Show All"), VisibilityCommand::ShowAll);
    menu->addSeparator();
  }

  void changeGroups(const Target &active,
                    const TXshAMLevel::PointGroups &before,
                    const TXshAMLevel::PointGroups &after,
                    const std::string &revision) {
    if (!(currentTarget() == active) || isDragging() || before == after ||
        active.level->pointGroups() != before ||
        !active.level->setPointGroups(after, revision))
      return;
    TUndoManager::manager()->add(
        new UndoAMPointGroups(active.level, before, after, revision));
    notifyModelChanged(*active.level);
    invalidate();
  }

  void addGroupMenus(QMenu *menu, const Target &active,
                     const otam::Model &model) {
    const auto revision = m_revision;
    const auto groups   = active.level->pointGroups();
    if (!model.groups.empty())
      menu->addAction(
          QObject::tr("Select A:M Group..."), menu,
          [this, active, revision, menu] {
            if (!(currentTarget() == active) ||
                active.level->revision() != revision)
              return;
            const auto source = active.level->editableModel();
            if (!source) return;
            QStringList names;
            for (const auto &group : source->groups)
              names << QStringLiteral("%1. %2")
                           .arg(names.size() + 1)
                           .arg(QString::fromStdString(group.name));
            bool ok         = false;
            const auto item = QInputDialog::getItem(
                menu, QObject::tr("Select A:M Group"),
                QObject::tr("Imported group:"), names, 0, false, &ok);
            if (!ok || !(currentTarget() == active) || isDragging() ||
                active.level->revision() != revision ||
                !(m_drawTarget == active) ||
                active.level->editableModel() != source)
              return;
            const int i = names.indexOf(item);
            if (i < 0) return;
            const auto &group = source->groups[i];
            setSelection(otam::picking::members(*source, group.points),
                         group.pivot);
            m_pointSelection.makeCurrent();
          });
    if (!m_selectedHeads.empty()) {
      for (bool grow : {true, false})
        menu->addAction(grow ? QObject::tr("Grow Selection")
                             : QObject::tr("Shrink Selection"),
                        menu, [this, active, revision, grow] {
                          if (!(currentTarget() == active) || isDragging() ||
                              active.level->revision() != revision ||
                              !(m_drawTarget == active))
                            return;
                          const auto source = active.level->editableModel();
                          if (!source) return;
                          setSelection(otam::picking::resizeSelection(
                              *source, m_selectedHeads, grow));
                          m_pointSelection.makeCurrent();
                        });
    }
    if (!m_selectedHeads.empty()) {
      std::vector<otam::Id> ids;
      for (auto head : m_selectedHeads) ids.push_back(model.points[head].id);
      menu->addAction(
          QObject::tr("Create Point Group..."), menu,
          [this, active, revision, groups, ids] {
            bool ok         = false;
            const auto name = QInputDialog::getText(
                                  nullptr, QObject::tr("Create Point Group"),
                                  QObject::tr("Name (up to 80 characters):"),
                                  QLineEdit::Normal, {}, &ok)
                                  .trimmed();
            if (!ok || name.isEmpty()) return;
            if (name.size() > 80 || groups.count(name.toStdWString())) {
              QMessageBox::warning(
                  nullptr, QObject::tr("Create Point Group"),
                  QObject::tr("Choose a unique name of up to 80 characters."));
              return;
            }
            auto updated                 = groups;
            updated[name.toStdWString()] = ids;
            changeGroups(active, groups, updated, revision);
          });
    }
    if (!m_selectedHeads.empty())
      menu->addAction(QObject::tr("Select Connected\t/"), menu,
                      [this, active, revision] {
                        if (active == currentTarget() && m_revision == revision)
                          selectConnected();
                      });
    if (groups.empty()) return;
    auto *selectMenu = menu->addMenu(QObject::tr("Select Point Group"));
    auto *removeMenu = menu->addMenu(QObject::tr("Delete Point Group"));
    for (const auto &[name, ids] : groups) {
      selectMenu->addAction(
          QString::fromStdWString(name), menu, [this, active, revision, ids] {
            if (!(currentTarget() == active) || isDragging() ||
                active.level->revision() != revision)
              return;
            const auto model = active.level->editableModel();
            if (!model) return;
            const std::set<otam::Id> wanted(ids.begin(), ids.end());
            HeadSelection heads;
            for (std::size_t i = 0; i < model->points.size(); ++i)
              if (model->points[i].head == i &&
                  wanted.count(model->points[i].id))
                heads.insert(i);
            setSelection(std::move(heads));
            m_pointSelection.makeCurrent();
          });
      removeMenu->addAction(QString::fromStdWString(name), menu,
                            [this, active, revision, groups, name] {
                              auto updated = groups;
                              updated.erase(name);
                              changeGroups(active, groups, updated, revision);
                            });
    }
  }

  void saveModelCopy(const Target &active, otam::TopologyEdit edit) {
    const auto source  = active.level->document();
    const auto model   = active.level->editableModel();
    const auto ordered = m_selectionOrder;
    const auto *scene  = active.level->getScene();
    QPointer<TToolViewer> viewer(getViewer());
    const auto current = [&] {
      return viewer && viewer == getViewer() && !viewer->isPreviewEnabled() &&
             getApplication()->getCurrentTool()->getTool() == this &&
             !isDragging() && currentTarget() == active &&
             m_drawTarget == active && active.level->getScene() == scene &&
             m_selectionOrder == ordered &&
             active.level->document() == source &&
             active.level->editableModel() == model;
    };
    if (!source || !model || !scene || !current()) return;

    const auto title = QObject::tr("A:M Modeling");
    try {
      // Resolve topology against the editable rest shape, even while a muscle
      // Action or bone animation is displayed. Nothing mutates the source.
      const auto data = otam::editTopology(*source, *model, edit, ordered);
      QString question =
          QObject::tr("Save the edited rest model as a new MDL file?");
      if (edit == otam::TopologyEdit::Weld && ordered.size() == 2)
        question = QObject::tr("Weld point %1 to point %2 in a new MDL file?")
                       .arg(qlonglong(model->points[ordered[1]].id))
                       .arg(qlonglong(model->points[ordered[0]].id));
      else if (edit == otam::TopologyEdit::Delete)
        question = QObject::tr(
            "Delete %n selected point(s) and remove any "
            "invalid patches in a new MDL file?",
            nullptr, int(ordered.size()));
      else if (edit == otam::TopologyEdit::Break)
        question = QObject::tr(
            "Break this segment and remove patches that "
            "use it in a new MDL file?");
      QMessageBox prompt(QMessageBox::Information, title, question,
                         QMessageBox::Cancel, viewer);
      prompt.setTextFormat(Qt::PlainText);
      prompt.setInformativeText(QObject::tr(
          "The copy includes the rest shape, native groups and bones. Scene "
          "overlays, paint and Actions stay with the original. Undo can remove "
          "the newly loaded column. The saved file remains on disk."));
      auto *save =
          prompt.addButton(QObject::tr("Save Copy"), QMessageBox::AcceptRole);
      auto *open = prompt.addButton(QObject::tr("Save and Load in New Column"),
                                    QMessageBox::ActionRole);
      prompt.setDefaultButton(save);
      prompt.exec();
      const bool load = prompt.clickedButton() == open;
      if ((!load && prompt.clickedButton() != save) || !current()) return;

      const QFileInfo original(
          scene->decodeFilePath(active.level->getPath()).getQString());
      auto suggested = original.dir().filePath(original.completeBaseName() +
                                               QStringLiteral("_edited.mdl"));
      while (current()) {
        auto path = QFileDialog::getSaveFileName(
            viewer, QObject::tr("Save New A:M Model"), suggested,
            QObject::tr("Animation:Master Models (*.mdl)"), nullptr,
            QFileDialog::DontConfirmOverwrite);
        if (path.isEmpty() || !current()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".mdl");
        const QFileInfo destination(path);
        const TFilePath copy(destination.absoluteFilePath().toStdWString());
        // Also protect missing files already referenced by the scene.
        if (destination.suffix().compare(QStringLiteral("mdl"),
                                         Qt::CaseInsensitive) != 0 ||
            destination.exists() || destination.isSymLink() ||
            scene->getLevelSet()->getLevel(*scene, copy)) {
          QMessageBox::warning(
              viewer, title,
              QObject::tr("Choose a new .mdl file name that is not already "
                          "used by the scene."));
          suggested = path;
          continue;
        }
        QTemporaryFile file(
            destination.dir().filePath(QStringLiteral(".ot3d-am-copy-XXXXXX")));
        const auto size = qint64(data.size());
        // Publish a complete copy with a same-directory, no-overwrite rename.
        if (!file.open() || file.write(data.data(), size) != size ||
            !file.flush() || !file.rename(destination.absoluteFilePath())) {
          QMessageBox::warning(viewer, title,
                               QObject::tr("Could not save the new model.\n%1")
                                   .arg(file.errorString()));
          return;
        }
        file.setAutoRemove(false);
        if (!getApplication()->onAMModelCopySaved(copy, active.xsheet,
                                                  active.row, load))
          QMessageBox::warning(viewer, title,
                               QObject::tr("The copy was saved to %1 but could "
                                           "not be loaded in a new column.")
                                   .arg(destination.absoluteFilePath()));
        return;
      }
    } catch (const TException &e) {
      QMessageBox::warning(viewer, title,
                           QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      QMessageBox::warning(viewer, title, QString::fromUtf8(e.what()));
    }
  }

  void addModelingMenu(QMenu *menu, const Target &active) {
    using Edit     = otam::TopologyEdit;
    auto *modeling = menu->addMenu(QObject::tr("A:M Modeling"));
    modeling->addSection(QObject::tr("Edits create a new MDL file"));
    const auto revision = m_revision;
    const auto count    = m_selectionOrder.size();
    const auto add      = [&](QString label, Edit edit, bool enabled) {
      auto *action =
          modeling->addAction(label, menu, [this, active, revision, edit] {
            if (currentTarget() == active && m_revision == revision &&
                active.level->revision() == revision)
              saveModelCopy(active, edit);
          });
      action->setEnabled(enabled);
    };
    add(QObject::tr("Save Edited Rest Model…"), Edit::Export, true);
    modeling->addSeparator();
    add(QObject::tr("Insert Control Point…"), Edit::Insert, count == 2);
    add(QObject::tr("Delete Selected Control Points…"), Edit::Delete,
        count > 0);
    add(QObject::tr("Break Segment…"), Edit::Break, count == 2);
    add(QObject::tr("Connect Points…"), Edit::Connect, count == 2);
    add(QObject::tr("Weld Second Point to First…"), Edit::Weld, count == 2);
    modeling->addSeparator();
    add(QObject::tr("Create Patch in Selection Order…"), Edit::CreatePatch,
        count >= 3 && count <= 5);
    add(QObject::tr("Remove Selected Patches…"), Edit::RemovePatches,
        count >= 3);
  }

  void addContextMenuItems(QMenu *menu) override {
    const auto active = currentTarget();
    const auto *viewer =
        dynamic_cast<const TToolViewer *>(menu->parentWidget());
    if (isDragging() || !active.level || !(m_drawTarget == active) || !viewer ||
        viewer->isPreviewEnabled())
      return;
    const auto model = amModelAt(active.xsheet, active.column, active.row);
    if (!model || m_revision != active.level->revision()) return;
    if (m_selectionTool) addModelingMenu(menu, active);
    if (m_selectionTool) addGroupMenus(menu, active, *model);
    if (m_selectionTool) addVisibilityMenu(menu, active);
    const auto binding = actionBinding(active);
    if (binding.action) {
      if (m_selectedHeads.empty() ||
          *m_selectedHeads.rbegin() >= model->points.size())
        return;
      std::vector<otam::Id> points;
      for (auto head : m_selectedHeads)
        points.push_back(model->points[head].id);
      menu->addAction(QObject::tr("Show Action Curves in Function Editor"),
                      menu, [this, active, points = std::move(points)] {
                        if (currentTarget() == active)
                          getApplication()->showAMActionCurves(active.column,
                                                               points);
                      });
      const auto time = keyTime(active, binding);
      if (time < 0) return;
      const auto keyed = std::count_if(
          m_selectedHeads.begin(), m_selectedHeads.end(),
          [&](std::size_t head) {
            return hasPositionKey(binding, model->points[head].id, time);
          });
      const bool multiple = m_selectedHeads.size() > 1;
      if (std::size_t(keyed) < m_selectedHeads.size())
        menu->addAction(multiple ? QObject::tr("Set A:M Position Keys")
                                 : QObject::tr("Set A:M Position Key"),
                        menu, [this] { editSelectedKeys(false); });
      if (keyed)
        menu->addAction(multiple ? QObject::tr("Remove A:M Position Keys")
                                 : QObject::tr("Remove A:M Position Key"),
                        menu, [this] { editSelectedKeys(true); });
      return;
    }
    if (m_selectionTool || !nextOccurrence(*model)) return;
    menu->addAction(QObject::tr("Next Attached A:M Spline"), menu, [this] {
      const auto active = currentTarget();
      if (!active.level || !(m_drawTarget == active) ||
          m_revision != active.level->revision())
        return;
      const auto model = amModelAt(active.xsheet, active.column, active.row);
      if (model)
        if (const auto next = nextOccurrence(*model)) selectOccurrence(*next);
    });
  }

  bool canSelectConnected() const {
    if (!m_selectionTool || !isEnabled() || isDragging() ||
        m_selectedHeads.empty() || !m_projection || !getViewer() ||
        getViewer() != m_drawViewer || getViewer()->isPreviewEnabled())
      return false;
    const auto active = currentTarget();
    return active.level && m_drawTarget == active &&
           active.level->revision() == m_revision;
  }

  void selectConnected() {
    if (!canSelectConnected()) return;
    const auto model = m_drawTarget.level->editableModel();
    if (!model || *m_selectedHeads.rbegin() >= model->points.size()) return;
    setSelection(otam::connectedHeads(*model, m_selectedHeads));
    m_pointSelection.makeCurrent();
  }

  // Let Onion Skin and other global shortcuts keep their usual bindings
  // outside the editable Selection Tool context.
  bool isEventAcceptable(QEvent *event) override {
    if (event->type() != QEvent::ShortcutOverride &&
        event->type() != QEvent::KeyPress)
      return false;
    const auto *key = static_cast<QKeyEvent *>(event);
    return key->key() == Qt::Key_Slash && key->modifiers() == Qt::NoModifier &&
           canSelectConnected();
  }

  bool keyDown(QKeyEvent *event) override {
    if (isEventAcceptable(event)) {
      if (!event->isAutoRepeat()) selectConnected();
      return true;
    }
    if (event->key() != Qt::Key_Escape || !isDragging()) return false;
    if (m_selectionGesture) {
      m_selectionGesture.reset();
      invalidate();
      TSelectionHandle::getCurrent()->notifySelectionChanged();
      return true;
    }
    auto drag = std::move(*m_drag);
    m_drag.reset();
    if (drag.action)
      drag.action->replace(drag.action->before);
    else if (!(drag.before == drag.after))
      drag.target.level->setControlPoints(drag.before, drag.revision);
    invalidate();
    TSelectionHandle::getCurrent()->notifySelectionChanged();
    return true;
  }
};

AMControlPointEditor amControlPointEditor;
AMControlPointEditor amSelectionTool(true);
}  // namespace
