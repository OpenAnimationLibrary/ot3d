// SPDX-License-Identifier: BSD-3-Clause
#include "amgeneratedmodel.h"
#include "ammodel.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace otam {
namespace {
[[noreturn]] void invalid(const char *message) {
  throw std::runtime_error(message);
}
std::string trim(const std::string &s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  return first == std::string::npos
             ? ""
             : s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

}  // namespace

const char *generatedModelInstructions() {
  return R"PROMPT(Return only a complete, plain-text Animation:Master 19.5 .mdl file, not Python, OBJ, GLB, XML attributes, Markdown or an explanation. Create ONE static, editable, low-density native spline-patch model. Infer depth from the reference views; favor recognizable silhouette and broad curved patches over dense polygon meshes. Use X right, Y up, center near the origin. Use separate named colored groups where useful. No textures, decals, rigging, external resources, actions or scripts. Use only the following tags and property names, with one tag or record per line. The small example demonstrates a single patch and is NOT the requested geometry:
<MODELFILE>
ProductVersion=19.5
<OBJECTS>
<MODEL>
Name=Example
<MESH>
<SPLINE>
262144 0 1 -5 0 0 . .
262144 0 2 5 0 0 . .
</SPLINE>
<SPLINE>
262144 0 3 -5 10 0 . .
262144 0 4 5 10 0 . .
</SPLINE>
<SPLINE>
262144 1 5 1 . .
262144 1 6 3 . .
</SPLINE>
<SPLINE>
262144 1 7 2 . .
262144 1 8 4 . .
</SPLINE>
<PATCHES>
24 1 2 4 3
</PATCHES>
</MESH>
<GROUPS>
<GROUP>
Name=Surface
DiffuseColor=120 150 200
<CPS>
1 2 3 4
</CPS>
</GROUP>
</GROUPS>
</MODEL>
</OBJECTS>
</MODELFILE>
Every CP occurrence has a unique positive integer ID. A kind-0 record specifies XYZ; a kind-1 record attaches to an existing kind-0 CP ID (not a duplicate position). The first field must be exactly 262144 (peaked) or 262145 (smooth), except on the final point of a closed spline where it is 262148 (peaked) or 262149 (smooth). The second field is 0 for XYZ or 1 for attachment. Start IDs at 1. Never add an attachment bit to the first field. Use ". ." for both default biases. For every patch list 3 or 4 distinct CP head IDs in consistent boundary order with actual adjacent spline segments forming every edge. Prefer quads and continuous shared splines; no fake patch edges, duplicate faces, coincident unwelded CPs, or degenerate patches. Include an explicit PATCHES table. Use fewer patches wherever possible; do not meet the limit by subdividing. Names should contain letters, digits, spaces, underscores or hyphens. RGB values are 0-255. Build the requested 3D form, not just a flat silhouette.)PROMPT";
}

GeneratedModel validateGeneratedModel(std::string source,
                                      std::size_t maxPatches) {
  if (source.size() > GeneratedModelBytes || !maxPatches ||
      maxPatches > GeneratedModelMaxPatches)
    invalid("Model size or patch budget exceeds the generation limit.");
  source = trim(source);
  // Accept a single fenced response, but not arbitrary surrounding prose.
  if (source.compare(0, 3, "```") == 0) {
    const auto newline = source.find('\n');
    if (newline == std::string::npos || source.size() < newline + 4 ||
        source.compare(source.size() - 3, 3, "```") != 0)
      invalid("Expected one complete MDL document.");
    source = trim(source.substr(newline + 1, source.size() - newline - 4));
  }
  const std::map<std::string, std::set<std::string>> children = {
      {"", {"MODELFILE"}},
      {"MODELFILE", {"OBJECTS"}},
      {"OBJECTS", {"MODEL"}},
      {"MODEL", {"MESH", "GROUPS"}},
      {"MESH", {"SPLINE", "PATCHES"}},
      {"GROUPS", {"GROUP"}},
      {"GROUP", {"CPS"}}};
  std::vector<std::string> stack;
  std::map<std::string, int> tagCounts;
  std::istringstream input(source);
  std::string line, normalized;
  int lineNumber = 0;
  while (std::getline(input, line)) {
    ++lineNumber;
    line = trim(line);
    if (line.empty()) continue;
    if (line.front() == '<' && line.back() == '>') {
      const auto tag = line.substr(1, line.size() - 2);
      if (!tag.empty() && tag.front() == '/') {
        if (stack.empty() || stack.back() != tag.substr(1))
          invalid("Mismatched model tags.");
        stack.pop_back();
      } else {
        const auto parent = children.find(stack.empty() ? "" : stack.back());
        if (parent == children.end() || !parent->second.count(tag))
          invalid("Unsupported model tag. Generate geometry only.");
        ++tagCounts[tag];
        stack.push_back(tag);
      }
    } else {
      if (stack.empty() ||
          line.find_first_of("<>\0", 0, 3) != std::string::npos)
        invalid("Unexpected text outside model geometry.");
      const auto &tag = stack.back();
      if (tag == "MODELFILE") {
        if (line != "ProductVersion=19.5")
          invalid("Use the Animation:Master 19.5 geometry dialect.");
      } else if (tag == "MODEL" || tag == "GROUP") {
        const auto name = line.compare(0, 5, "Name=") == 0;
        const auto color =
            tag == "GROUP" && line.compare(0, 13, "DiffuseColor=") == 0;
        if (name) {
          const auto value = line.substr(5);
          if (value.empty() || value.size() > 100 ||
              value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMN"
                                      "OPQRSTUVWXYZ0123456789 _-") !=
                  std::string::npos)
            invalid("Invalid model or group name.");
        } else if (color) {
          std::istringstream values(line.substr(13));
          int r, g, b;
          std::string extra;
          if (!(values >> r >> g >> b) || values >> extra ||
              std::min({r, g, b}) < 0 || std::max({r, g, b}) > 255)
            invalid("Invalid group color.");
        } else
          invalid("Unsupported property in generated model.");
      } else if (tag == "SPLINE" || tag == "PATCHES" || tag == "CPS") {
        if (line.find_first_not_of("0123456789eE+-. \t") != std::string::npos)
          invalid("Expected numeric geometry records.");
        if (tag == "SPLINE") {
          // Some responses emit just the smooth and loop bits. Restore the
          // native base only for those four combinations. Never mask off
          // unknown bits (hooks and other special records have different
          // layouts).
          const auto end  = line.find_first_of(" \t");
          const auto flag = line.substr(0, end);
          if (flag == "0" || flag == "1" || flag == "4" || flag == "5")
            line.replace(0, end, std::to_string(262144 + flag[0] - '0'));
          else if (flag != "262144" && flag != "262145" && flag != "262148" &&
                   flag != "262149") {
            std::istringstream record(line);
            std::string field, kind, id;
            record >> field >> kind >> id;
            throw std::runtime_error(
                "Line " + std::to_string(lineNumber) + ", CP " +
                id.substr(0, 20) + ": unsupported flag " + flag.substr(0, 20) +
                ". Expected 262144, 262145, 262148 or 262149.");
          }
        }
      } else
        invalid("Unexpected model property.");
    }
    normalized += line + "\n";
  }
  if (!stack.empty() || tagCounts["MODELFILE"] != 1 ||
      tagCounts["OBJECTS"] != 1 || tagCounts["MODEL"] != 1 ||
      tagCounts["MESH"] != 1 || tagCounts["PATCHES"] != 1 ||
      tagCounts["GROUPS"] > 1)
    invalid("Expected one complete mesh with an explicit patch table.");
  Limits limits;
  limits.bytes     = GeneratedModelBytes;
  limits.records   = 20000;
  limits.triangles = 100000;
  auto doc         = parse(normalized, limits);
  if (doc.version != "19.5" || doc.models.size() != 1)
    invalid("Expected one 19.5 model.");
  const auto &model = doc.models.front();
  if (model.patches.empty() || model.patches.size() > maxPatches ||
      model.points.empty() || model.points.size() > 5000)
    invalid("Model exceeds its patch/CP budget or has no surfaces.");

  std::map<Id, std::size_t> ids;
  std::set<std::pair<std::size_t, std::size_t>> edges;
  for (const auto &p : model.points) {
    // parse() already checks uniqueness, nonnegative IDs, attachment
    // chains and patch references. Zero is a valid ID, including as a target.
    ids.emplace(p.id, p.head);
    for (const auto x : p.position)
      if (!std::isfinite(x) || std::abs(x) > 100000.)
        invalid("Control point coordinate exceeds the generation limit.");
  }
  for (const auto &s : model.splines) {
    for (std::size_t i = 0; i < s.points.size(); ++i) {
      const auto &p = model.points[s.points[i]];
      if ((p.flags & 4u) && i + 1 != s.points.size())
        invalid("Closed spline flag must be on its last CP.");
      if (i + 1 == s.points.size() && !s.closed) break;
      const auto b = model.points[s.points[(i + 1) % s.points.size()]].head;
      if (p.head == b) invalid("Zero length spline segment.");
      edges.insert(std::minmax(p.head, b));
    }
  }
  std::set<std::vector<std::size_t>> faces;
  for (const auto &p : model.patches) {
    if (p.flags != 24 || (p.points.size() != 3 && p.points.size() != 4))
      invalid("Use ordinary three- or four-corner patches.");
    std::vector<std::size_t> heads;
    for (auto id : p.points) heads.push_back(ids.at(id));
    for (std::size_t i = 0; i < heads.size(); ++i)
      if (!edges.count(std::minmax(heads[i], heads[(i + 1) % heads.size()])))
        invalid("A patch boundary is missing its shared spline segment.");
    std::sort(heads.begin(), heads.end());
    if (std::adjacent_find(heads.begin(), heads.end()) != heads.end() ||
        !faces.insert(heads).second)
      invalid("Duplicate or degenerate patch.");
  }
  for (const auto &g : model.groups)
    for (auto id : g.points)
      if (!ids.count(id)) invalid("Group references an unknown control point.");
  const auto mesh = previewMesh(doc, 0, 2, limits);
  // A native patch must produce a finite, nonzero-area preview.
  std::set<std::size_t> visible;
  for (const auto &t : mesh.triangles) {
    const auto &a = t.vertices[0], &b = t.vertices[1], &c = t.vertices[2];
    const Vec3 u{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const Vec3 v{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const auto area =
        std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                   u[0] * v[1] - u[1] * v[0]);
    if (std::isfinite(area) && area > 1e-9) visible.insert(t.patch);
  }
  if (visible.size() != model.patches.size())
    invalid("One or more patches have no renderable surface.");
  return {normalized, model.patches.size(), model.points.size()};
}
}  // namespace otam
