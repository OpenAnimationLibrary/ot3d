#include "exrdocument.h"
#include <chrono>
#include "deepexplode.h"
// SPDX-License-Identifier: BSD-3-Clause
#include <stdexcept>
using namespace otexr;
int main() {
  DeepImage im;
  im.dataWindow = im.displayWindow = {-1, 2, 0, 2};
  im.sampleCounts                  = {3, 0};
  using F                          = std::vector<float>;
  im.channels                      = {{"Z", SampleType::Float, F{3, 1, 1}},
                                      {"R", SampleType::Float, F{0, 1, 0}},
                                      {"G", SampleType::Float, F{1, 0, 0}},
                                      {"B", SampleType::Float, F{0, 0, 1}},
                                      {"A", SampleType::Float, F{1, 1, 1}},
                                      {"ColumnIndex", SampleType::UInt,
                                       std::vector<uint32_t>{4294967295u, 4, 5}}};
  auto check                       = [](bool ok) {
    if (!ok) throw std::runtime_error("deep selection regression");
  };

  im.displayWindow = {-2, 2, 0, 2};
  SplitOptions opt;
  auto layers = splitPoints(im, opt);
  check(layers.size() == 3 && layers.at(UINT32_MAX).pixels[1][1] == 1 &&
        layers.at(4).pixels[0][3] == 0);
  opt.mode = opt.Rank;
  auto path =
      std::filesystem::temp_directory_path() /
      ("ot3d-split-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()) +
       ".exr");
  writeSplitFrame(path, im.displayWindow, layers.at(4).pixels);
  auto parts = inspectDocument(path);
  std::filesystem::remove(path);
  check(parts.size() == 1 && !parts.front().deep &&
        parts.front().channels.size() == 4 &&
        parts.front().dataWindow.maxX == 2);
  auto ranks = splitPoints(im, opt);
  check(ranks.begin()->second.pixels[1][1] == 1 &&
        ranks.rbegin()->second.pixels[1][0] == 1);
  opt.mode    = opt.Slice;
  opt.start   = 1;
  opt.width   = 2;
  opt.slices  = 2;
  auto slices = splitPoints(im, opt);
  check(slices.size() == 2 && slices.at(0).pixels[1][1] == 1 &&
        slices.at(1).pixels[1][0] == 1);
  opt.mode    = opt.Column;
  opt.restore = true;
  im.channels.push_back({"SO", SampleType::Float, F{1, 2, 3}});
  im.channels.push_back({"ColumnZ", SampleType::Float, F{-2, 2, 3}});
  check(splitPoints(im, opt).at(UINT32_MAX).stageZ == -2);
  std::get<std::vector<uint32_t>>(im.channels[5].samples)[0] = 4;
  try {
    splitPoints(im, opt);
  } catch (const std::runtime_error&) {
    return 0;
  }
  return 1;
}
