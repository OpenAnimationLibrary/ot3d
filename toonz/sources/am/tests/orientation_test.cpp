#include "amorientation.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace otam;
namespace {
void check(bool v, const char *s) {
  if (!v) throw std::runtime_error(s);
}
void near(double a, double b) {
  check(std::abs(a - b) < 1e-8, "orientation mismatch");
}
void equal(const Matrix &a, const Matrix &b) {
  for (int i = 0; i < 16; ++i) near(a[i], b[i]);
}
void cameraAim() {
  const auto pose = translation(10, 20, 1000);
  const Vec3 eye{{10, 20, 1000}}, forward{{10, 20, 0}}, side{{110, 20, 1000}};
  equal(aimCamera(pose, forward, identity(), 1), pose);
  equal(aimCamera(pose, eye, identity(), 1), pose);
  equal(aimCamera(pose, side, identity(), 0), pose);
  equal(aimCamera(pose, side, identity(), .5),
        multiply(pose, rotation(0, -45, 0)));
  equal(aimCamera(pose, forward, rotation(0, 0, 30), 1),
        multiply(pose, rotation(0, 0, 30)));
  // The optical axis must hit the target even under non-uniform parent
  // scale and shear. Include both vertical poles and a target behind us.
  auto parent    = scaling(-2, 3, 1);
  parent[6]      = .4;
  const auto rig = multiply(pose, multiply(parent, rotation(15, 40, 25)));
  for (const auto &point : {side, Vec3{{10, 40, 1000}}, Vec3{{10, -20, 1000}},
                            Vec3{{10, 20, 1200}}, Vec3{{-5, 85, 300}}}) {
    const auto aimed = aimCamera(rig, point, identity(), 1);
    for (int k = 0; k < 3; ++k) near(aimed[4 * k + 3], eye[k]);
    const auto view = transform(inverse(aimed), point);
    near(view[0], 0);
    near(view[1], 0);
    check(view[2] < 0, "camera pointed away from target");
  }
  const auto singular = scaling(1, 1, 0);
  equal(aimCamera(singular, side, identity(), 1), singular);
}
}  // namespace
int main() {
  try {
    cameraAim();
    const auto goal = rotation(33, -74, 129);
    const auto source =
        multiply(translation(10, 20, 30),
                 multiply(rotation(-12, 35, 8), scaling(2, 3, 4)));
    const Vec3 pivot{{10, 20, 30}};
    auto result = orientPlacement(source, goal, pivot, 1);
    equal(*orientation(result), goal);
    near(result[3], 10);
    near(result[7], 20);
    near(result[11], 30);
    for (int i = 0; i < 3; ++i) {
      double square = 0;
      for (int k = 0; k < 3; ++k)
        square += result[4 * k + i] * result[4 * k + i];
      near(square, double((i + 2) * (i + 2)));
    }
    // Parent-scaled/sheared geometry keeps its shape under orientation changes.
    auto shear   = identity();
    shear[1]     = .4;
    shear[6]     = -.3;
    auto shaped  = multiply(source, shear);
    auto changed = orientPlacement(shaped, goal, pivot, .73);
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        double before = 0, after = 0;
        for (int k = 0; k < 3; ++k) {
          before += shaped[4 * k + i] * shaped[4 * k + j];
          after += changed[4 * k + i] * changed[4 * k + j];
        }
        near(before, after);
      }
    // Rotation goes through 180, not through zero, across the wrap boundary.
    auto halfway = orientPlacement(rotation(0, 0, 170), rotation(0, 0, -170),
                                   {{0, 0, 0}}, .5);
    equal(halfway, rotation(0, 0, 180));
    equal(orientPlacement(source, goal, pivot, 0), source);
    auto singular = scaling(0, 1, 1);
    check(!orientation(singular), "collapsed axis acquired an orientation");
    equal(orientPlacement(singular, goal, pivot, 1), singular);
    auto aim = aimOrientation({{0, 0, 0}}, {{1, 2, 3}}, true);
    check(bool(aim), "spatial aim missing");
    near((*aim)[0], 1 / std::sqrt(14.));
    near((*aim)[4], 2 / std::sqrt(14.));
    near((*aim)[8], 3 / std::sqrt(14.));
    check(bool(aimOrientation({{0, 0, 0}}, {{0, 0, 3}}, true)),
          "pole aim failed");
    check(!aimOrientation({{1, 2, 3}}, {{1, 2, 3}}, true),
          "coincident aim moved");
    auto flat = aimOrientation({{0, 0, 0}}, {{0, 2, 9}}, false);
    equal(*flat, rotation(0, 0, 90));
    // An offset-center object rotates around its pivot, not its image origin.
    const Vec3 localPivot{{2, 3, 4}},
        worldPivot    = transform(source, localPivot);
    const auto offset = orientPlacement(source, goal, worldPivot, 1);
    const auto after  = transform(offset, localPivot);
    for (int k = 0; k < 3; ++k) near(after[k], worldPivot[k]);
    // Cover trace-negative quaternion extraction and reflected source scale.
    for (int x = -180; x <= 180; x += 60)
      for (int y = -180; y <= 180; y += 60)
        for (int z = -180; z <= 180; z += 60) {
          const auto r = rotation(x, y, z);
          equal(*orientation(orientPlacement(source, r, pivot, 1)), r);
        }
    const auto mirror   = multiply(source, scaling(-1, 1, 1));
    const auto mirrored = orientPlacement(mirror, goal, pivot, 1);
    equal(*orientation(mirrored), goal);
    std::cout << "Orientation behavior passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
