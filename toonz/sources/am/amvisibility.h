#pragma once

#include "ammodel.h"

#include <algorithm>
#include <set>
#include <unordered_map>

namespace otam {
// Store native point IDs in the scene. Never serialize preview triangle
// indices.
struct PointVisibility {
  std::set<Id> hidden, isolated, invisible;

  bool empty() const {
    return hidden.empty() && isolated.empty() && invisible.empty();
  }
  bool operator==(const PointVisibility &other) const {
    return hidden == other.hidden && isolated == other.isolated &&
           invisible == other.invisible;
  }
};

// Immutable for the lifetime of a source revision and a visibility edit.
// All poses of a model have the same topology, including attachment heads.
struct VisibilityMask {
  std::vector<bool> hidden, hiddenPatches;
  std::vector<bool> invisible, invisiblePatches;
  bool hasEditMask = false;

  bool hasOutputMask = false;

  explicit VisibilityMask(const Model &model, const PointVisibility &state)
      : hidden(model.points.size())
      , invisible(model.points.size())
      , hasEditMask(!state.hidden.empty() || !state.isolated.empty())
      , hasOutputMask(!state.invisible.empty()) {
    std::unordered_map<Id, std::size_t> heads;
    heads.reserve(model.points.size());
    std::vector<bool> outside(model.points.size());
    std::size_t found = 0;
    for (std::size_t i = 0; i < model.points.size(); ++i) {
      const auto &point = model.points[i];
      heads.emplace(point.id, point.head);
      if (point.head != i || point.isSplineHook) continue;
      const auto hide = state.hidden.count(point.id);
      const auto keep = state.isolated.count(point.id);
      const auto omit = state.invisible.count(point.id);
      found += hide + keep + omit;
      outside[i]   = !state.isolated.empty() && !keep;
      hidden[i]    = hide || omit || outside[i];
      invisible[i] = omit;
    }
    if (found !=
        state.hidden.size() + state.isolated.size() + state.invisible.size())
      throw std::runtime_error("Invalid A:M visibility point ID");

    // Hooks are derived. Their host span controls visibility, in dependency
    // order.
    for (const auto &hook : model.splineHooks) {
      const auto &points = model.splines.at(hook.spline).points;
      const auto a       = model.points.at(points.at(hook.segment)).head;
      const auto b =
          model.points.at(points.at((hook.segment + 1) % points.size())).head;
      outside.at(hook.point) = outside.at(a) || outside.at(b);
      hidden.at(hook.point) =
          outside[hook.point] || (hidden.at(a) && hidden.at(b));
      invisible.at(hook.point) = invisible.at(a) && invisible.at(b);
    }
    // Hiding one shared CP must not punch holes in every neighboring patch.
    // Isolate keeps only complete patches within the selection.
    for (const auto &patch : model.patches) {
      bool hide = true, omit = true, excluded = false;
      for (auto id : patch.points) {
        const auto h = heads.at(id);
        hide &= hidden.at(h);
        omit &= invisible.at(h);
        excluded |= outside.at(h);
      }
      hiddenPatches.push_back(hide || excluded);
      invisiblePatches.push_back(omit);
    }
  }

  // The editing overlay and picking must agree, including at welded points.
  bool hidesSegment(const Model &model, const SplineSegment &segment) const {
    return hidden[model.points[segment.from].head] ||
           hidden[model.points[segment.to].head];
  }

  void filterPatches(Mesh &mesh, bool viewer) const {
    const auto &excluded = viewer ? hiddenPatches : invisiblePatches;
    auto &faces          = mesh.triangles;
    faces.erase(std::remove_if(faces.begin(), faces.end(),
                               [&](const Triangle &face) {
                                 return excluded.at(face.patch);
                               }),
                faces.end());
    auto &edges = mesh.adjoiningPatches;
    edges.erase(std::remove_if(edges.begin(), edges.end(),
                               [&](const auto &pair) {
                                 return excluded.at(pair.first) ||
                                        excluded.at(pair.second);
                               }),
                edges.end());
  }

  // Filter only the fresh working mesh. Preserve patch IDs, atlas tiles and
  // group membership. Gaps in an ink spline must not reconnect across a cut.
  void applyOutput(const Model &model, Mesh &mesh) const {
    if (!hasOutputMask) return;
    filterPatches(mesh, false);
    std::size_t next = 0;
    for (const auto &s : model.splines) {
      if (s.points.size() < 2) continue;
      auto &spline = mesh.splines.at(next++);
      for (std::size_t i = 0; i < spline.curves.size(); ++i) {
        const auto a = model.points[s.points[i]].head;
        const auto b = model.points[s.points[(i + 1) % s.points.size()]].head;
        spline.curves[i].invisible = invisible[a] && invisible[b];
      }
    }
  }
};
}  // namespace otam
