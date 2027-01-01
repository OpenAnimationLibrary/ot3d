#include "deepextract.h"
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

  DeepSelection s;
  auto front = extractPoints(im, s);
  check(front[0][0] == 1 && front[1][3] == 0);
  s.mode = s.Back;
  check(extractPoints(im, s)[0][1] == 1);
  s.mode  = s.Rank;
  s.index = 1;
  check(extractPoints(im, s)[0][2] == 1);
  s.mode = s.Id;
  s.id   = 4294967295u;
  check(extractPoints(im, s)[0][1] == 1);
  s.mode   = s.Range;
  s.nearZ  = 1;
  s.farZ   = 1;
  s.output = s.Count;
  check(extractPoints(im, s)[0][0] == 2);
  s.invert = true;
  s.output = s.Color;
  check(extractPoints(im, s)[0][1] == 1);
  im.channels.push_back({"ZBack", SampleType::Float, F{4, 1, 1}});
  try {
    extractPoints(im, s);
  } catch (const std::runtime_error&) {
    return 0;
  }
  return 1;
}
