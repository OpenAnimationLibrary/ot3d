#include "ampicking.h"
#include "amfixture.h"
#include <stdexcept>

int main() {
  using namespace otam;
  using namespace otam::picking;
  const auto require = [](bool ok) {
    if (!ok) throw std::runtime_error("A:M picking mismatch");
  };
  auto model = parse(amtest::source).models.front();
  require(members(model, {8, 2, 3, 999}) == Heads{0, 1});
  require(members(model, model.groups.front().points) == Heads{0, 1, 3, 5});
  const auto project = [](Vec3 p) { return std::optional<Vec3>(p); };
  require(splineAt(model, 0, -1, .01, project) == Heads{0, 1});
  require(splineAt(model, 1, 0, .01, project) == Heads{1, 3});
  require(splineAt(model, 0, 0, .01, project).empty());
  require(resizeSelection(model, {1}, true) == Heads{0, 1, 3});
  require(resizeSelection(model, {0, 1, 3}, false) == Heads{1});
  model.splines = {{{0, 1, 3, 5}, true}};
  require(resizeSelection(model, {0}, true) == Heads{0, 1, 5});
  model.points[3].isSplineHook = true;
  require(members(model, {4, 5, 6}) == Heads{5});

  Mesh mesh;
  Triangle t{};
  t.vertices = {{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}}};
  t.patch    = 4;
  mesh.triangles.push_back(t);
  for (auto &v : t.vertices) v[2] = 1;
  t.patch = 17;
  mesh.triangles.push_back(t);
  require(patchAt(mesh, {0, 0, 3}, {0, 0, -2}, false) == 17);
  require(!patchAt(mesh, {0, 0, 3}, {0, 0, 2}, false));
  require(patchAt(mesh, {0, 0, 3}, {0, 0, 2}, true) == 17);
  require(!patchAt(mesh, {0, 0, 3}, {0, 0, 4}, true));
  mesh.triangles.back().opacity = 0;
  require(patchAt(mesh, {0, 0, 3}, {0, 0, -2}, false) == 4);
  require(!patchAt(mesh, {2, 2, 3}, {2, 2, -2}, false));
}
