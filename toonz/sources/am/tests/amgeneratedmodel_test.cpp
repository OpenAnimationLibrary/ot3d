// SPDX-License-Identifier: BSD-3-Clause
#include "amgeneratedmodel.h"
#include <iostream>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
void check(bool condition) {
  if (!condition) throw std::runtime_error("Generated model regression failed");
}
template <class F>
void rejected(F f) {
  bool failed = false;
  try {
    f();
  } catch (const std::exception &) {
    failed = true;
  }
  check(failed);
}
std::string replace(std::string s, const std::string &from,
                    const std::string &to) {
  const auto pos = s.find(from);
  check(pos != std::string::npos);
  return s.replace(pos, from.size(), to);
}
}  // namespace

int main() {
  try {
    // Exercise the actual prompt fixture to keep its grammar and topology in
    // sync.
    const std::string prompt = otam::generatedModelInstructions();
    const auto begin         = prompt.find("<MODELFILE>");
    const auto end =
        prompt.find("</MODELFILE>") + std::string("</MODELFILE>").size();
    const auto sample = prompt.substr(begin, end - begin);
    const auto model  = otam::validateGeneratedModel(sample, 1);
    check(model.patches == 1 && model.controlPoints == 8);
    check(
        otam::validateGeneratedModel("```mdl\n" + sample + "\n```", 1).source ==
        model.source);
    auto zero = replace(sample, "262144 0 1 -5", "262144 0 0 -5");
    zero      = replace(zero, "262144 1 5 1", "262144 1 5 0");
    zero      = replace(zero, "24 1 2 4 3", "24 0 2 4 3");
    zero      = replace(zero, "1 2 3 4\n</CPS>", "0 2 3 4\n</CPS>");
    check(otam::validateGeneratedModel(zero, 1).patches == 1);
    auto compact = replace(sample, "262144 0 1", "0 0 1");
    compact      = replace(compact, "262144 1 5", "1 1 5");
    check(otam::validateGeneratedModel(compact, 1).source ==
          replace(model.source, "262144 1 5", "262145 1 5"));
    rejected([&] {
      otam::validateGeneratedModel(replace(zero, "262144 0 2", "262144 0 0"),
                                   1);
    });
    rejected([&] {
      otam::validateGeneratedModel(replace(sample, "262144 0 1", "5 0 1"), 1);
    });
    try {
      otam::validateGeneratedModel(replace(sample, "262144 1 5", "262161 1 5"),
                                   1);
      check(false);
    } catch (const std::runtime_error &error) {
      const std::string message = error.what();
      check(message.find("Line ") != std::string::npos &&
            message.find("CP 5: unsupported flag 262161") != std::string::npos);
    }
    rejected([&] { otam::validateGeneratedModel(sample, 0); });
    rejected([&] { otam::validateGeneratedModel(sample + "\nextra", 1); });
    rejected([&] {
      otam::validateGeneratedModel(
          replace(sample, "</MESH>",
                  "<DECALS>\nFilename=external.png\n</DECALS>\n</MESH>"),
          1);
    });
    rejected([&] {
      otam::validateGeneratedModel(replace(sample, "24 1 2 4 3", "24 1 4 2 3"),
                                   1);
    });
    rejected([&] {
      otam::validateGeneratedModel(
          replace(sample, "24 1 2 4 3", "24 1 2 4 3\n24 1 2 4 3"), 1);
    });
    rejected([&] {
      otam::validateGeneratedModel(
          replace(sample, "262144 1 8 4", "262144 1 8 99"), 1);
    });
    rejected([&] {
      otam::validateGeneratedModel(replace(sample, "24 1 2 4 3", ""), 1);
    });
    rejected([&] {
      otam::validateGeneratedModel(
          replace(sample, "1 2 3 4\n</CPS>", "1 2 3 999\n</CPS>"), 1);
    });
    std::ifstream pipeFile(PIPE_PATH);
    check(bool(pipeFile));
    const std::string pipe((std::istreambuf_iterator<char>(pipeFile)), {});
    const auto tube = otam::validateGeneratedModel(pipe, 4);
    check(tube.patches == 4 && tube.controlPoints == 16);
    auto abbreviated = replace(pipe, "262149 0 4", "5 0 4");
    abbreviated      = replace(abbreviated, "262149 0 8", "4 0 8");
    check(otam::validateGeneratedModel(abbreviated, 4).source ==
          replace(tube.source, "262149 0 8", "262148 0 8"));
    rejected([&] { otam::validateGeneratedModel(pipe, 3); });
    std::ifstream input(SCULPT_PAD_PATH);
    check(bool(input));
    std::string curved((std::istreambuf_iterator<char>(input)), {});
    const auto bones = curved.find("<BONES>");
    check(bones != std::string::npos);
    const auto endBones = curved.find("</BONES>", bones);
    check(endBones != std::string::npos);
    rejected([&] { otam::validateGeneratedModel(curved, 16); });
    curved.erase(bones, endBones + std::string("</BONES>").size() - bones);
    const auto multi = otam::validateGeneratedModel(curved, 16);
    check(multi.patches == 16 && multi.controlPoints == 50);
    rejected([&] { otam::validateGeneratedModel(curved, 15); });
    std::cout << "Generated model validation passed\n";
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
