#include "amdecalcoverage.h"

#include <algorithm>
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <string_view>

namespace otam {
namespace {

// Read only the node's own lines. A nested DATA block must not be counted
// again while looking for the name of its parent stamp or decal.
template <class Visit>
void directLines(const Document &d, const SourceNode &node, Visit visit) {
  auto begin      = node.contentBegin;
  const auto scan = [&](std::size_t end) {
    auto text = std::string_view(d.source).substr(begin, end - begin);
    while (!text.empty()) {
      const auto line  = text.substr(0, text.find('\n'));
      const auto first = line.find_first_not_of(" \t\r");
      if (first != line.npos)
        visit(line.substr(first, line.find_last_not_of(" \t\r") - first + 1));
      if (line.size() == text.size()) break;
      text.remove_prefix(line.size() + 1);
    }
  };
  for (const auto child : node.children) {
    scan(d.nodes[child].begin);
    begin = d.nodes[child].end;
  }
  scan(node.contentEnd);
}

using Corners = std::array<Id, 4>;
using Key     = std::pair<bool, Corners>;

// Keep cyclic order, accepting either winding. A five-point stamp names only
// the first four corners, so do not guess which corner was omitted.
Key key(Corners cp, bool five) {
  auto best = cp;
  if (!five) {
    for (int i = 0; i < 4; ++i) {
      best = std::min(best, cp);
      best = std::min(best, Corners{cp[3], cp[2], cp[1], cp[0]});
      std::rotate(cp.begin(), cp.begin() + 1, cp.end());
    }
  }
  return {five, best};
}

// In the observed 19.5 dialect each corner has three UVW triples. A
// collapsed edge still occupies four slots. Bound the stream allocation
// independently of the length of a malformed source line.
bool readStamp(std::string_view line, Corners &ids, bool &five,
               StampQuad &quad) {
  if (line.size() > 4096) return false;
  std::istringstream in{std::string(line)};
  in.imbue(std::locale::classic());
  int kind;
  if (!(in >> kind) || (kind != 0 && kind != 5)) return false;
  five = kind == 5;
  for (auto &id : ids)
    if (!(in >> id)) return false;
  for (int i = 0; i < (five ? 45 : 36); ++i) {
    double value;
    if (!(in >> value) || !std::isfinite(value)) return false;
    if (!five && i % 3 != 2) quad.controls[i / 3][i % 3] = value;
  }
  return (in >> std::ws).eof();
}

// Align both corners and tangent controls. A reversed row also reverses
// the two interior controls of every cubic edge.
bool orient(StampQuad &quad, const Corners &cp, const Patch &patch,
            const std::map<Id, Id> &heads) {
  auto distinct = cp;
  std::sort(distinct.begin(), distinct.end());
  if (std::adjacent_find(distinct.begin(), distinct.end()) != distinct.end())
    return false;
  const int start = int(
      std::find(cp.begin(), cp.end(), heads.at(patch.points[0])) - cp.begin());
  const int step    = cp[(start + 1) % 4] == heads.at(patch.points[1]) ? 1 : -1;
  const auto source = quad.controls;
  for (int i = 0; i < 12; ++i)
    quad.controls[i] = source[(3 * start + 12 + step * i) % 12];
  return true;
}
}  // namespace

StampQuad::UV StampQuad::sample(double u, double v) const {
  // Coons interpolation, matching the preview mesh's local quad axes.
  const auto &p = controls;
  UV result;
  for (int k = 0; k < 2; ++k) {
    const auto edge = [&](int a, int b, int c, int d, double t) {
      const double s = 1 - t;
      return s * s * (s * p[a][k] + 3 * t * p[b][k]) +
             t * t * (3 * s * p[c][k] + t * p[d][k]);
    };
    const auto top    = (1 - u) * p[0][k] + u * p[3][k];
    const auto bottom = (1 - u) * p[9][k] + u * p[6][k];
    result[k]         = (1 - v) * (edge(0, 1, 2, 3, u) - top) +
                v * (edge(9, 8, 7, 6, u) - bottom) +
                (1 - u) * edge(0, 11, 10, 9, v) + u * edge(3, 4, 5, 6, v);
  }
  return result;
}

DecalCoverage inspectDecalCoverage(const Document &d,
                                   std::vector<DecalStamp> *stamps) {
  if (stamps) stamps->clear();
  DecalCoverage result;
  if (d.models.size() != 1) return result;
  const auto &model = d.models.front();
  const auto count  = model.patches.size();
  result.mapped.resize(count);
  std::vector<std::pair<std::size_t, std::size_t>> data;
  std::string decal;
  // Source nodes are in document order. Ignore similarly named records in
  // other sections of the file, e.g. a material outside the selected MODEL.
  std::size_t modelEnd = 0, decalEnd = 0;
  for (const auto &node : d.nodes) {
    if (node.name == "MODEL") modelEnd = node.end;
    if (node.begin >= modelEnd) continue;
    if (node.name == "DECAL")
      decalEnd = node.end;
    else if (node.name != "STAMP" || node.begin >= decalEnd)
      continue;
    result.hasDecals = true;
    std::string name;
    directLines(d, node, [&](std::string_view line) {
      if (stamps && line.substr(0, 5) == "Name=") name = line.substr(5, 256);
      if (line == "Name=BakedSurface" || line == "Name=BakedStamp")
        result.hasBake = true;
    });
    if (node.name == "DECAL") {
      decal = std::move(name);
      continue;
    }
    const auto index = stamps ? stamps->size() : 0;
    for (const auto child : node.children) {
      if (d.nodes[child].name != "DATA") continue;
      if (stamps && index == stamps->size()) {
        if (index >= 4096)
          throw std::runtime_error("Too many A:M stamps for Patch Painter.");
        stamps->push_back({decal, name, {}});
      }
      data.emplace_back(child, index);
    }
  }
  if (data.empty()) return result;

  // Resolve attachment aliases on both sides. Index once so a sparse or
  // reordered stamp never requires scanning every patch for each record.
  std::map<Id, Id> heads;
  for (const auto &point : model.points)
    heads.emplace(point.id, model.points[point.head].id);
  std::map<Key, std::size_t> patches;
  for (std::size_t i = 0; i < count; ++i) {
    const auto &points = model.patches[i].points;
    if (points.size() != 4 && points.size() != 5) continue;
    Corners cp;
    for (std::size_t j = 0; j < cp.size(); ++j) cp[j] = heads.at(points[j]);
    auto entry = patches.emplace(key(cp, points.size() == 5), i);
    if (!entry.second) entry.first->second = count;  // Ambiguous.
  }

  std::map<std::size_t, std::size_t> seen;
  std::size_t current = 0;
  for (const auto &[index, stampIndex] : data) {
    auto *stamp = stamps ? &(*stamps)[stampIndex] : nullptr;
    if (current != stampIndex) {
      seen.clear();
      current = stampIndex;
    }
    directLines(d, d.nodes[index], [&](std::string_view line) {
      Corners cp;
      bool five;
      StampQuad quad;
      if (stamp) ++stamp->skipped;
      if (readStamp(line, cp, five, quad)) {
        for (auto &id : cp) {
          const auto found = heads.find(id);
          if (found == heads.end()) {
            ++result.unresolved;
            return;
          }
          id = found->second;
        }
        const auto patch = patches.find(key(cp, five));
        if (patch != patches.end() && patch->second < count) {
          const auto p     = patch->second;
          result.mapped[p] = true;
          if (!stamp || five || !orient(quad, cp, model.patches[p], heads))
            return;
          const auto entry = seen.emplace(p, stamp->quads.size());
          if (entry.second) {
            quad.patch = p;
            stamp->quads.push_back(quad);
          } else {
            // Multiple mappings for the same patch in one stamp are ambiguous.
            stamp->quads[entry.first->second].patch = count;
          }
          return;
        }
      }
      ++result.unresolved;
    });
  }
  if (stamps)
    for (auto &stamp : *stamps) {
      auto &quads = stamp.quads;
      quads.erase(
          std::remove_if(quads.begin(), quads.end(),
                         [count](const auto &q) { return q.patch == count; }),
          quads.end());
      stamp.skipped -= quads.size();
    }
  return result;
}

}  // namespace otam
