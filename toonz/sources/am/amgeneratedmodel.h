// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstddef>
#include <string>

namespace otam {
struct GeneratedModel {
  std::string source;
  std::size_t patches, controlPoints;
};

// Geometry-only subset of the 19.5 MDL dialect. Never executes model output.
// Throws on malformed, excessive, externally dependent or empty geometry.
GeneratedModel validateGeneratedModel(std::string source,
                                      std::size_t maxPatches);
constexpr std::size_t GeneratedModelBytes      = 2 * 1024 * 1024;
constexpr std::size_t GeneratedModelMaxPatches = 500;
const char *generatedModelInstructions();
}  // namespace otam
