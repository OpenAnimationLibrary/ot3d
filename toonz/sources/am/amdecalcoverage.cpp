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
bool readStamp(std::string_view line, Corners &ids, bool &five) {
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
  }
  return (in >> std::ws).eof();
}

}  // namespace

DecalCoverage inspectDecalCoverage(const Document &d) {
  DecalCoverage result;
  if (d.models.size() != 1) return result;
  const auto &model = d.models.front();
  const auto count  = model.patches.size();
  result.mapped.resize(count);
  std::vector<std::size_t> data;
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
    directLines(d, node, [&](std::string_view line) {
      if (line == "Name=BakedSurface" || line == "Name=BakedStamp")
        result.hasBake = true;
    });
    if (node.name == "STAMP")
      for (const auto child : node.children)
        if (d.nodes[child].name == "DATA") data.push_back(child);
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

  for (const auto index : data) {
    directLines(d, d.nodes[index], [&](std::string_view line) {
      Corners cp;
      bool five;
      if (readStamp(line, cp, five)) {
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
          result.mapped[patch->second] = true;
          return;
        }
      }
      ++result.unresolved;
    });
  }
  return result;
}

}  // namespace otam
