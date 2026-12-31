#include "amselection.h"
#include "amconnected.h"
#include "amfixture.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <iostream>

static void testConnected() {
  using Set          = std::set<std::size_t>;
  auto model         = otam::parse(amtest::source).models.front();
  const auto require = [&](Set seed, Set want) {
    if (otam::connectedHeads(model, seed) != want)
      throw std::runtime_error("Bad connected control point selection");
  };
  // Several welded occurrences at each junction, including the closing
  // segment. A point at an identical position has no authored connection.
  model.points.push_back(model.points[0]);
  model.points.back().id   = 91;
  model.points.back().head = 8;
  require({}, {});
  require({2}, {0, 1, 3, 5});
  require({8}, {8});
  require({1, 8}, {0, 1, 3, 5, 8});
  require({99}, {});

  // Exercise outlines, closed loops, patch-only links and derived hooks.
  model.patches.clear();
  require({1}, {0, 1, 3, 5});
  model.splines = {{{0, 1, 3}, true}, {{5, 8}, false}};
  require({3}, {0, 1, 3});
  model.patches.push_back({0, {1, 2, 6}, {}});
  require({8}, {0, 1, 3, 5, 8});
  model.patches.clear();
  model.splineHooks.push_back({5, 0, 2, .5});
  model.points[5].isSplineHook = true;
  require({8}, {0, 1, 3, 8});
  require({0, 1, 3, 8}, {0, 1, 3, 8});
}

static void testGroupPivots() {
  auto input = amtest::source;
  // Duplicate names and overlapping members do not share a pivot. A missing
  // property differs from the explicit model origin. Matrix is independent.
  input.insert(input.find("</GROUPS>"), R"AM(<GROUP>
Name=Red
Matrix=1 0 0 12 0 1 0 4 0 0 1 6
<CPS>1 2 4 6</CPS>
Pivot=-3.25 4 -5e2
</GROUP>
<GROUP>
Name=Red
Pivot=0 0 0
<CPS>1 2 4 6</CPS>
</GROUP>)AM");
  const auto doc     = otam::parse(input);
  const auto &groups = doc.models.front().groups;
  if (doc.source != input || groups.size() != 3 || groups[0].pivot ||
      groups[1].pivot != otam::Vec3{-3.25, 4, -500} ||
      groups[2].pivot != otam::Vec3{})
    throw std::runtime_error("A:M group pivot import mismatch");

  for (const auto &bad : {"1 2", "1 2 3 4", "1-2-3", "0 1 nan", "1e10 0 0"}) {
    auto invalid = input;
    invalid.replace(input.find("0 0 0\n<CPS>"), 5, bad);
    const auto result = otam::parse(invalid);
    if (result.models.front().groups.back().pivot ||
        std::none_of(result.warnings.begin(), result.warnings.end(),
                     [](const std::string &warning) {
                       return warning.find("group pivot") != std::string::npos;
                     }))
      throw std::runtime_error("Invalid A:M group pivot was accepted");
  }
}

int main() {
  testConnected();
  testGroupPivots();
  const auto id = otam::identity();
  const std::array<double, 6> rotate{{0, -1, 0, 1, 0, 0}};
  const std::array<double, 6> scale{{2, 0, 0, 0, .5, 0}};
  const std::array<double, 6> move{{1, 0, 10, 0, 1, -20}};
  auto near = [](const otam::Vec3 &a, const otam::Vec3 &b) {
    for (int i = 0; i < 3; ++i)
      if (std::abs(a[i] - b[i]) > 1e-8)
        throw std::runtime_error("Selection plane transform mismatch");
  };
  // A depth-spanning selection must have the same displacement and scale at
  // every depth. Screen-space per-point perspective transforms fail this.
  for (bool perspective : {false, true}) {
    for (double depth : {-250., -1000., -2000.}) {
      const otam::Vec3 p{{20, 10, depth}};
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        move),
           {{30, -10, depth}});
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        scale),
           {{40, 5, depth}});
      near(otam::transformSelectedPoint(p, id, id, id, id, perspective, -1000,
                                        rotate),
           {{-10, 20, depth}});
    }
  }
  // Rotate around a group pivot at (3,4,-500), projected to (6,8).
  // Use the pivot plane even when the first selected CP is much farther away.
  const std::array<double, 6> aboutPivot{{0, -1, 14, 1, 0, 2}};
  near(otam::transformSelectedPoint({3, 4, -500}, id, id, id, id, true, -500,
                                    aboutPivot),
       {3, 4, -500});
  near(otam::transformSelectedPoint({5, 4, -2000}, id, id, id, id, true, -500,
                                    aboutPivot),
       {3, 6, -2000});
  // Viewer zoom/pan and a rotated model must compose through the same mapping.
  auto view = id;
  view[0] = view[5] = 2;
  view[3]           = 30;
  view[7]           = -40;
  const auto model  = otam::rotation(0, 0, 90);
  const auto result = otam::transformSelectedPoint(
      {{20, 10, -2000}}, model, otam::inverse(model), view, otam::inverse(view),
      true, -1000, move);
  near(result, {{10, 5, -2000}});
  std::cout << "PASS common-depth selection translation, scale, rotation and "
               "viewer transforms\n";
}
