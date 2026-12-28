#include "ampaintsurface.h"

#include <algorithm>
#include <map>

namespace otam {
namespace {
using UV = std::array<double, 2>;

// Clockwise in image space. The triangular axes match CubicTriangle::sample,
// and the five sectors of a pentagon can fan out from the island center.
constexpr UV triangle[] = {{0, 0}, {1, 0}, {0, 1}};
constexpr UV quad[]     = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
constexpr UV pentagon[] = {
    {.5, 0}, {1, .375}, {.8125, 1}, {.1875, 1}, {0, .375}};

constexpr int gutter  = 2;
constexpr int minTile = 2 * gutter + 4;
}  // namespace

PaintLayout makePaintLayout(const Model &model, int resolution) {
  if (resolution != 1024 && resolution != 2048 && resolution != 4096)
    throw std::runtime_error("Choose a 1K, 2K or 4K paint surface.");
  const auto count = model.patches.size();
  if (!count) throw std::runtime_error("The model has no explicit patches.");
  const std::size_t limit = resolution / minTile;
  if (count > limit * limit)
    throw std::runtime_error("Too many patches for this paint resolution.");

  std::map<Id, std::size_t> heads;
  for (const auto &cp : model.points) {
    if (cp.head >= model.points.size() ||
        model.points[cp.head].head != cp.head ||
        !heads.emplace(cp.id, cp.head).second)
      throw std::runtime_error(
          "Invalid control point identity in paint surface.");
  }

  std::size_t side = 1;
  while (side * side < count) ++side;
  // Round tile boundaries independently so a grid like 3x3 uses every pixel.
  // UV edges lie on texel centers, leaving two complete pixels on each side.
  const auto edge = [&](std::size_t i) {
    return double(i * resolution / side);
  };
  PaintLayout result{resolution, {}};
  result.islands.reserve(count);
  for (std::size_t p = 0; p < count; ++p) {
    const auto &ids = model.patches[p].points;
    if (ids.size() < 3 || ids.size() > 5)
      throw std::runtime_error("Unsupported patch size in paint surface.");

    // Follow previewMesh's welded corner order without discarding source IDs.
    std::array<std::size_t, 5> corners, indices;
    std::size_t n = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
      const auto it = heads.find(ids[i]);
      if (it == heads.end())
        throw std::runtime_error(
            "Paint patch references a missing control point.");
      const auto head = it->second;
      if (!n || head != corners[n - 1]) corners[n++] = head;
      indices[i] = n - 1;
    }
    if (n > 1 && corners[n - 1] == corners[0]) {
      --n;
      for (std::size_t i = 0; i < ids.size(); ++i)
        if (indices[i] == n) indices[i] = 0;
    }
    if (n < 3)
      throw std::runtime_error("A paint patch has fewer than three corners.");
    for (std::size_t i = 1; i < n; ++i)
      if (std::find(corners.begin(), corners.begin() + i, corners[i]) !=
          corners.begin() + i)
        throw std::runtime_error("A paint patch repeats a nonadjacent corner.");

    const auto shape = n == 3 ? triangle : n == 4 ? quad : pentagon;
    const auto x = p % side, y = p / side;
    const double left = edge(x) + gutter + .5, top = edge(y) + gutter + .5;
    const double right  = edge(x + 1) - gutter - .5;
    const double bottom = edge(y + 1) - gutter - .5;
    PaintIsland island{p, ids, {}};
    island.uv.reserve(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
      const auto &uv = shape[indices[i]];
      island.uv.push_back({(left + uv[0] * (right - left)) / resolution,
                           (top + uv[1] * (bottom - top)) / resolution});
    }
    result.islands.push_back(std::move(island));
  }
  return result;
}
}  // namespace otam
