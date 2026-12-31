#pragma once
#include "ammodel.h"

namespace otam {
enum class TopologyEdit {
  Export,
  Insert,
  Delete,
  Break,
  Connect,
  Weld,
  CreatePatch,
  RemovePatches
};

// Make a validated, standalone model copy from the editable rest shape.
// Selection indices refer to welded position heads, in user selection order.
// Source, Action pose and scene-owned paint are never mutated.
std::string editTopology(const Document &source, const Model &model,
                         TopologyEdit edit,
                         const std::vector<std::size_t> &orderedHeads);
}  // namespace otam
