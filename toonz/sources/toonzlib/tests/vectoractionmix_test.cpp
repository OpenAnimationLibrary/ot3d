// Standalone C++17 regression test. Run with assertions enabled.
#include "../vectoractionmix.h"

#include <cassert>
#include <limits>
#include <map>
#include <utility>

int main() {
  using Point = std::pair<int, int>;
  using Map     = std::map<Point, double>;
  using Targets = std::map<Point, Point>;
  using Mode    = VectorActionMode;
  const Point a{1, 0}, b{0, 1};
  Map result;
  auto mix = [&](const Map &keys, const Targets &resolved, double time,
                 VectorActionPlayback playback = {}) {
    vector_action_detail::mixChannels(
        resolved, time, playback,
        [&](Point p, double t) { return keys.at(p) * t; }, result);
  };
  const Map body{{{0, 0}, 3}, {{1, 1}, 2}};
  const Targets moved{{{0, 0}, a}, {{1, 1}, b}};
  const Map turn{{b, 5}, {a, -1}, {{2, 0}, 100}};
  const Targets found{{a, a}, {b, b}};  // Missing third target.
  mix(body, moved, 2);
  mix(turn, found, -1);
  assert(result.size() == 2 && result.at(a) == 6 && result.at(b) == 4);
  mix(turn, found, 1);
  assert(result.size() == 2 && result.at(a) == 5 && result.at(b) == 9);
  const auto expected = result;
  result.clear();
  mix(turn, found, 1);
  mix(body, moved, 2);
  assert(result == expected);
  mix(body, {}, 2);
  mix(turn, found, 1, {Mode::Replace, 0});
  mix(turn, found, 1, {Mode::Add, 1, 0, true});
  assert(result == expected);

  const Targets onlyA{{a, a}};
  mix({{a, 0}}, onlyA, 1, {Mode::Replace});
  assert(!result.count(a) && result.at(b) == 9);
  mix({{a, 8}}, onlyA, 1, {Mode::Add, 0.5});
  assert(result.at(a) == 4);
  mix({{a, 12}}, onlyA, 1, {Mode::Blend, 0.25});
  assert(result.at(a) == 6);
  mix({{a, 4}}, onlyA, 1, {Mode::Subtract, 0.5});
  assert(result.at(a) == 4);
  mix({{a, 12}}, onlyA, 1, {Mode::Replace, 0.25});
  assert(result.at(a) == 3 && result.at(b) == 9);

  // Invert each mode, both for a new key over another pose and for a
  // pre-existing key covered by a subsequent 50% Blend.
  for (Mode mode : {Mode::Add, Mode::Replace, Mode::Blend, Mode::Subtract}) {
    const VectorActionPlayback settings{mode, 0.25};
    for (bool keyed : {false, true}) {
      const double lower = 8, sample = keyed ? 4 : 0;
      const auto compose = [&](double key) {
        return lower * settings.retained() + key * settings.gain();
      };
      const auto calculated = vector_action_detail::movementKey(
          settings, sample, keyed, lower, 0.5, 3.0);
      assert((compose(calculated) - (keyed ? compose(sample) : lower)) * 0.5 ==
             3);
    }
  }
  VectorActionPlayback settings;
  assert(settings.enabled(false) && !settings.enabled(true));
  assert(settings.localFrame(30) == 30);
  settings.loopFrames = 12;
  assert(settings.localFrame(-1) == -1 && settings.localFrame(24) == 0 &&
         settings.localFrame(25.5) == 1.5);
  settings.solo = true;
  assert(settings.enabled(true));
  settings.mute = true;
  assert(!settings.enabled(true) && !settings.enabled(false));
  settings.loopFrames = -1;
  assert(!settings.valid());
  settings.loopFrames = 0;
  settings.influence  = std::numeric_limits<double>::quiet_NaN();
  assert(!settings.valid());
  settings.influence = 1.1;
  assert(!settings.valid());
  settings.influence = 1;
  settings.mode      = static_cast<Mode>(4);
  assert(!settings.valid());
}
