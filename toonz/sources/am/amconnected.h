#pragma once
#include "ammodel.h"

#include <numeric>
#include <set>
#include <unordered_map>

namespace otam {
// Return editable position heads, never spline occurrences or derived hooks.
// Build the components once per command. Traversing the source cage avoids
// tessellating the current pose or joining unrelated points at equal XYZ.
inline std::set<std::size_t> connectedHeads(
    const Model &model, const std::set<std::size_t> &seeds) {
  if (seeds.empty()) return {};
  const auto count = model.points.size();
  std::vector<std::size_t> parent(count);
  std::iota(parent.begin(), parent.end(), std::size_t(0));
  const auto root = [&](std::size_t i) {
    while (i != parent[i]) {
      parent[i] = parent[parent[i]];
      i         = parent[i];
    }
    return i;
  };
  auto join = [&](std::size_t a, std::size_t b) { parent[root(a)] = root(b); };
  const auto head = [&](std::size_t i) { return model.points[i].head; };
  for (const auto &spline : model.splines)
    for (auto i : spline.points) join(head(spline.points.front()), head(i));

  for (const auto &hook : model.splineHooks) {
    const auto &host = model.splines[hook.spline];
    join(head(hook.point), head(host.points[hook.segment]));
  }

  // An explicit patch can span separate splines with no shared occurrence.
  if (!model.patches.empty()) {
    std::unordered_map<Id, std::size_t> heads;
    heads.reserve(count);
    for (const auto &point : model.points) heads.emplace(point.id, point.head);
    for (const auto &patch : model.patches)
      for (auto id : patch.points)
        join(heads.at(patch.points.front()), heads.at(id));
  }

  std::vector<bool> marked(count);
  for (auto i : seeds)
    if (i < count) marked[root(head(i))] = true;
  std::set<std::size_t> result;
  for (std::size_t i = 0; i < count; ++i)
    if (head(i) == i && !model.points[i].isSplineHook && marked[root(i)])
      result.emplace_hint(result.end(), i);
  return result;
}
}  // namespace otam
