// Standalone handle geometry checks. No GL context or application is needed.
// Linux, from tnztools (join the following lines into one command)
// g++ -std=c++17 -DLINUX -Dx64 -DTNZ_LITTLE_ENDIAN=1 -fPIC -I../include
//   -ffunction-sections -Wl,--gc-sections tests/actionpointselection_test.cpp
//   actionpointselection.cpp ../common/tgeometry/tgeometry.cpp
//   $(pkg-config --cflags --libs Qt5Gui) -lGL -o /tmp/checkhandles
#include "../actionpointselection.h"

#include <cmath>
#include <stdexcept>

namespace {
void near(TPointD actual, TPointD expected) {
  if (!(norm2(actual - expected) < 1e-12))
    throw std::runtime_error("selection handle transform mismatch");
}
}  // namespace

int main() {
  const std::vector<TPointD> points{{0, 0}, {20, 10}};
  const ActionPointSelectionBox centered(points, 1);
  near(centered.hit({28, 18}).value().pivot, {10, 5});
  const TPointD pivot(-8, 2);
  const ActionPointSelectionBox box(points, 1, pivot);
  const auto scale = box.hit({-8, 18}).value();
  near(scale.pivot, pivot);
  near(scale.matrix({5, 16}, false) * TPointD(0, 10), {0, 18});
  near(scale.matrix({5, 16}, true) * TPointD(0, 10), {8, 18});
  const auto turn = box.hit({10, 34}).value();
  const auto rot  = turn.matrix({-50, -14}, false);
  near(rot * pivot, pivot);
  near(rot * TPointD(-6, 2), {-8, 4});

  // A pivot on a corner must not cause a divide by zero, even with Shift.
  const ActionPointSelectionBox corner(points, 1, TPointD(28, 18));
  const auto coincident = corner.hit({28, 18}).value();
  for (bool uniform : {false, true})
    near(coincident.matrix({4, 5}, uniform) * TPointD(1, 2), {1, 2});
  const ActionPointSelectionBox top(points, 1, TPointD(10, 34));
  near(top.hit({10, 58}).value().pivot, {10, 34});
}
