#include "amaction.h"
#include "amfixture.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

template <typename Function>
void rejects(Function operation, const char *message) {
  try {
    operation();
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error(message);
}

void testPlayback() {
  otam::ActionPlayback clip;
  expect(clip.valid(0) && clip.sourceTime(1, -1, 24) < 0 &&
             clip.sourceTime(1, 30, 24, true) == 1.25,
         "default attachment cannot extend the Action");

  // Crop to the middle half second. Two cycles over one scene second
  // restart halfway through the exposure and end at the last source tick.
  clip.cropIn  = 33750;
  clip.cropOut = 101250;
  clip.repeat  = 2;
  for (int fps : {24, 30}) {
    clip.span       = fps;
    const auto time = [&](double frame) {
      return clip.sourceTime(1, frame, fps);
    };
    expect(time(0) == .25 && time(fps * .25) == .5 && time(fps * .5) == .25 &&
               time(fps * .75) == .5 && time(fps) == .75 &&
               time(fps + 1) == .75,
           "frame range or repeat timing");
    expect(clip.sourceTime(1, fps * .75, fps, true) == .5 &&
               clip.sourceTime(1, fps + 1, fps, true) < 0,
           "source key edit outside clip or wrong cycle");
    clip.holdLast = false;
    expect(time(-1) < 0 && time(fps) == .75 && time(fps + .25) < 0,
           "inactive interval or end frame omitted");
    clip.holdLast = true;
  }
  clip = {33750, -1, 0, 1, false};
  expect(clip.sourceTime(1, 18, 24) == 1 && clip.sourceTime(1, 19, 24) < 0 &&
             clip.sourceTime(2, 19, 24) > 1,
         "automatic range failed to follow duration");
  clip = {0, 2288, 0, 1, false};
  expect(clip.sourceTime(1, 1, 59) == 2288.0 / 135000,
         "rounded scene frame lost the last source tick");
  clip = {33750, 33750, 0, 4, true};
  expect(clip.sourceTime(1, 0, 24) == .25 && clip.sourceTime(1, 1, 24) == .25,
         "zero-length crop failed");
  for (const auto &invalid : {otam::ActionPlayback{-1, -1},
                              {0, -2},
                              {4, 3},
                              {1, 135001},
                              {0, -1, -1},
                              {0, -1, 1, 0}})
    expect(!invalid.valid(1) && invalid.sourceTime(1, 1, 24) < 0,
           "invalid playback accepted");
}

std::string source(std::string channels) {
  return "<ACTIONFILE>\r\nProductVersion=19.5\r\n<ACTIONS><ACTION>\r\n"
         "DefaultModel=Regression\r\nFrames=1:0\r\nPlayRange=0 1:0\r\n"
         "<SPLINECONTAINERSHORTCUT><COMPACTMUSCLECHANNELS>\r\n" +
         channels +
         "\r\n</COMPACTMUSCLECHANNELS></SPLINECONTAINERSHORTCUT>\r\n"
         "<FileInfo>\r\nEmbedded=FALSE\r\nCreatedBy=synthetic\r\n</"
         "FileInfo>\r\n"
         "</ACTION></ACTIONS></ACTIONFILE>\r\n";
}
}  // namespace

int main() {
  try {
    testPlayback();
    const auto document = otam::parse(amtest::source);
    const auto &base    = document.models.front();
    auto action         = otam::parseAction(source("2 1 0 0 0 0 1:0 4 2 -1"));
    otam::validateAction(action, base);
    expect(action.duration == 1, "one-second action");
    const auto posed = [&](double time) {
      auto model = base;
      otam::applyAction(action, model, time);
      return model;
    };
    expect(posed(0).points[1].position == base.points[1].position,
           "zero offset");
    const auto middle = posed(0.5);
    expect(middle.points[1].position == otam::Vec3{{3, 0, -0.5}},
           "linear displacement at midpoint");
    expect(otam::splineSegment(middle, middle.splines[1], 0).outgoing.origin ==
                   middle.points[1].position &&
               base.points[1].position == otam::Vec3{{1, -1, 0}},
           "weld follows animated head and rest geometry stays fixed");
    expect(posed(2).points[1].position == otam::Vec3{{5, 1, -1}},
           "last key holds beyond the action");
    expect(posed(-1).points[1].position == base.points[1].position,
           "first key holds before the action");

    otam::setPositionKey(action, base, 3, 6.0 / 24, {{1, 2, 3}});
    expect(
        action.channels.size() == 1 && action.channels.at(2).keys.count(0.25),
        "keying attached occurrence uses the existing head channel");
    otam::setPositionKey(action, base, 4, 47.0 / 24, {{3, 4, 5}});
    expect(action.channels.at(4).reference == 3 &&
               action.channels.at(4).keys.at(0) == otam::Vec3{} &&
               action.duration == 47.0 / 24,
           "new channel uses spline first CP and starts at its rest pose");
    const auto encoded = otam::writeAction(action);
    expect(encoded.find("1:28.3375") != std::string::npos &&
               encoded.find("7.2250") != std::string::npos,
           "fractional 30ths use integer ticks");
    expect(encoded.find("FileInfoPos=" +
                        std::to_string(encoded.find("<FileInfo>"))) !=
                   std::string::npos &&
               encoded.find("CreatedBy=") == std::string::npos,
           "file info position and private metadata exclusion");
    const auto decoded = otam::parseAction(encoded);
    expect(decoded.duration == action.duration &&
               decoded.defaultModel == action.defaultModel &&
               decoded.channels.at(2).keys == action.channels.at(2).keys &&
               decoded.channels.at(4).keys == action.channels.at(4).keys,
           "write/read round-trip");
    expect(otam::parseAction(otam::writeAction({})).channels.empty(),
           "new empty action can be saved and reopened");
    expect(otam::canonicalActionTime(1.0 / 59) == 2288.0 / 135000,
           "scene frame quantizes to the nearest A:M tick");
    expect(otam::isActionTimeAt(2288.0 / 135000, 1.0 / 59) &&
               !otam::isActionTimeAt(2289.0 / 135000, 1.0 / 59) &&
               !otam::isActionTimeAt(0, -1) && !otam::isActionTimeAt(0, 1e12),
           "scene-frame keys resolve without discarding neighboring subframes");
    expect(otam::samplePositionOffset(action, 2, 0.125) ==
                   otam::Vec3{{0.5, 1, 1.5}} &&
               otam::samplePositionOffset(action, 5, 0.125) == otam::Vec3{},
           "inserting a key samples the native offset or the rest pose");

    auto batch = action;
    otam::setPositionKeys(
        batch, base, {{2, {{2, 3, 4}}}, {3, {{2, 3, 4}}}, {6, {{-1, 0, 2}}}},
        2);
    expect(batch.duration == 2 && batch.channels.size() == 3 &&
               batch.channels.at(4).keys == action.channels.at(4).keys &&
               batch.channels.at(6).keys.at(0) == otam::Vec3{},
           "batch preserves unselected tracks and coalesces welded points");
    auto batchPose = base;
    otam::applyAction(batch, batchPose, 2);
    expect(batchPose.points[1].position == otam::Vec3{{3, 2, 4}} &&
               batchPose.points[5].position == otam::Vec3{{-2, 1, 2}},
           "batch applies offsets to both heads at the same time");
    otam::setPositionKeys(batch, base, {{2, {{1, 2, 3}}}, {6, {{4, 5, 6}}}}, 2);
    expect(batch.channels.at(2).keys.size() ==
                   action.channels.at(2).keys.size() + 1 &&
               batch.channels.at(2).keys.at(2) == otam::Vec3{{1, 2, 3}} &&
               batch.channels.at(6).keys.size() == 2 &&
               batch.channels.at(6).keys.at(2) == otam::Vec3{{4, 5, 6}},
           "batch replaces existing keys at the same time");

    const auto beforeConflict = otam::writeAction(batch);
    rejects(
        [&] {
          otam::setPositionKeys(batch, base,
                                {{2, {{1, 2, 3}}}, {3, {{4, 5, 6}}}}, 3);
        },
        "conflicting offsets for a welded point accepted");
    expect(otam::writeAction(batch) == beforeConflict,
           "conflicting offsets partially changed the action");

    batch.channels.at(4).reference = 1;
    const auto beforeIncompatible  = otam::writeAction(batch);
    rejects(
        [&] {
          otam::setPositionKeys(batch, base,
                                {{2, {{1, 2, 3}}}, {4, {{4, 5, 6}}}}, 3);
        },
        "batch accepted an incompatible track");
    expect(otam::writeAction(batch) == beforeIncompatible,
           "incompatible track partially changed the action");

    rejects([] { otam::parseAction(source("2 1 30 0 0 0")); },
            "project-only frame count accepted in a compact Action");
    rejects([] { otam::parseAction(source("2 1 0.4500 0 0 0")); },
            "out-of-range subframe accepted");
    rejects([] { otam::parseAction(source("2 1 0 0 0 0 0 1 1 1")); },
            "duplicate key time accepted");
    rejects([] { otam::parseAction(source("2 1 0 0 0")); },
            "incomplete position vector accepted");
    rejects([] { otam::parseAction(source("2 1 1:1 0 0 0")); },
            "key beyond declared duration accepted");
    rejects([] { otam::parseAction(source("<BONECHANNEL>0</BONECHANNEL>")); },
            "unsupported channel content accepted");
    const auto mismatched =
        otam::parseAction(source("1 1 0 1 1 1\n2 2 0 1 1 1"));
    auto unchanged = base;
    rejects([&] { otam::applyAction(mismatched, unchanged, 0); },
            "incorrect spline reference accepted");
    expect(unchanged.points.front().position == base.points.front().position,
           "invalid action partially changed the model");
    rejects(
        [&] {
          otam::validateAction(otam::parseAction(source("3 3 0 0 0 0")), base);
        },
        "non-position-owning occurrence accepted");
    rejects(
        [&] {
          otam::validateAction(otam::parseAction(source("99 99 0 0 0 0")),
                               base);
        },
        "missing control point accepted");
    std::cout << "A:M compact action format and position sampling passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
