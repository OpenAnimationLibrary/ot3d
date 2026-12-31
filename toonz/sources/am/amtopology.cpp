#include "amtopology.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>

namespace otam {
namespace {
using Index = std::size_t;
using Edge  = std::pair<Index, Index>;
using Edit  = TopologyEdit;
using Heads = std::vector<Index>;

Edge edge(Index a, Index b) { return std::minmax(a, b); }
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

struct Replacement {
  Index begin, end;
  std::string text;
};

// Keep the sections we do not edit byte for byte, including material
// properties and bone transforms. Serialize by source offsets, so that a
// large model does not require one full string copy per control point.
std::string rewrite(const Document &source, std::vector<Replacement> changes) {
  const auto &bytes = source.source;
  std::sort(changes.begin(), changes.end(),
            [](const auto &a, const auto &b) { return a.begin < b.begin; });
  std::string result;
  Index offset = 0;
  for (const auto &r : changes) {
    require(offset <= r.begin && r.begin <= r.end && r.end <= bytes.size(),
            "Overlapping A:M source records.");
    result.append(bytes, offset, r.begin - offset);
    result += r.text;
    offset = r.end;
    require(result.size() <= Limits().bytes,
            "Edited model exceeds the size limit.");
  }
  result.append(bytes, offset, std::string::npos);
  const auto info       = result.find("<FileInfo>");
  const std::string key = "FileInfoPos=";
  const auto footer     = result.rfind(key);
  if (info != std::string::npos && footer != std::string::npos &&
      footer > info) {
    const auto start = footer + key.size();
    const auto stop  = result.find_first_not_of("0123456789", start);
    if (stop > start) result.replace(start, stop - start, std::to_string(info));
  }
  return result;
}

struct Editor {
  const Document &doc;
  const Model &original;
  const Heads &selection;
  const Edit edit;
  const std::set<Index> chosen;
  const std::string nl;
  Model model;
  std::map<Id, Index> byId;
  Id maxId = 0;
  // Once short strands drop out, some welded occurrences must take over
  // ownership of the shared position.
  std::vector<bool> live;
  std::map<Index, Index> owner;
  std::set<Edge> edges;
  std::vector<Replacement> changes;

  Editor(const Document &doc, const Model &shape, Edit op, const Heads &points)
      : doc(doc)
      , original(shape)
      , selection(points)
      , edit(op)
      , chosen(points.begin(), points.end())
      , nl(doc.source.find("\r\n") != std::string::npos ? "\r\n" : "\n")
      , model(shape) {
    require(doc.models.size() == 1 &&
                doc.models[0].points.size() == shape.points.size() &&
                doc.models[0].splines.size() == shape.splines.size() &&
                doc.models[0].patches.size() == shape.patches.size(),
            "The source model changed. Reload before editing.");
    require(chosen.size() == points.size(),
            "Duplicate control point in selection.");
    for (auto i : points)
      require(i < shape.points.size() && shape.points[i].head == i &&
                  !shape.points[i].isSplineHook,
              "Select editable control points.");
    for (Index i = 0; i < shape.points.size(); ++i) {
      const auto &p = shape.points[i];
      require(doc.models[0].points[i].id == p.id &&
                  doc.models[0].points[i].head == p.head,
              "The selected model does not match the source.");
      byId.emplace(p.id, i);
      maxId = std::max(maxId, p.id);
    }
    if (edit == Edit::Export) return;
    require(!points.empty(), "Select control points first.");
    require(shape.splineHooks.empty(),
            "Editing topology on a model with spline hooks is not supported.");
    for (const auto &warning : doc.warnings)
      require(warning.find("Native bone rig skipped:") == std::string::npos,
              "Cannot rebuild assignments for an unsupported bone rig.");
    for (const auto &node : doc.nodes) {
      const auto &tag = node.name;
      if (tag == "DECALS" || tag == "RELATIONSHIPS" || tag == "ACTIONS" ||
          tag == "CHOREOGRAPHIES" || tag == "WEIGHTEDCPS" || tag == "MORPHS" ||
          tag == "DEFORMERS" || tag == "CONSTRAINTS") {
        const auto body =
            std::string_view(doc.source)
                .substr(node.contentBegin, node.contentEnd - node.contentBegin);
        require(body.find_first_not_of(" \t\r\n") == std::string_view::npos,
                "This model contains unsupported animation, rig or decal "
                "references.");
      }
    }
  }

  Index head(Index i) const { return model.points[i].head; }
  Id freshId() {
    require(maxId < std::numeric_limits<Id>::max(),
            "No unused control point ID.");
    return ++maxId;
  }

  void editSplines() {
    if (edit == Edit::Delete) {
      for (auto &s : model.splines) {
        auto &points = s.points;
        points.erase(
            std::remove_if(points.begin(), points.end(),
                           [&](Index i) { return chosen.count(head(i)) != 0; }),
            points.end());
        if (points.size() < 3) s.closed = false;
      }
      auto &splines = model.splines;
      splines.erase(
          std::remove_if(splines.begin(), splines.end(),
                         [](const auto &s) { return s.points.size() < 2; }),
          splines.end());
      require(!splines.empty(), "Deletion would remove every spline.");
      return;
    }
    if (edit != Edit::Connect && edit != Edit::Weld && edit != Edit::Insert &&
        edit != Edit::Break)
      return;
    require(selection.size() == 2, "Select exactly two control points.");
    const auto a = selection[0], b = selection[1];
    if (edit == Edit::Weld) {
      if (!model.boneByHead.empty())
        require(model.boneByHead[a] == model.boneByHead[b],
                "Weld points with the same bone assignment.");
      for (const auto &s : model.splines) {
        bool first = false, second = false;
        for (auto i : s.points) {
          first |= head(i) == a;
          second |= head(i) == b;
        }
        require(!(first && second), "Welding would fold a spline onto itself.");
      }
      for (auto &p : model.points)
        if (p.head == b) p.head = a;
      return;
    }
    std::optional<Edge> found;
    for (Index k = 0; k < model.splines.size(); ++k) {
      const auto &s = model.splines[k];
      const auto n  = s.points.size();
      for (Index j = 0; j + 1 < n || (s.closed && j < n); ++j)
        if (edge(head(s.points[j]), head(s.points[(j + 1) % n])) ==
            edge(a, b)) {
          require(!found, "More than one segment joins these control points.");
          found = Edge{k, j};
        }
    }
    if (edit == Edit::Connect) {
      require(!found, "A segment already connects the selected points.");
      Spline added;
      for (auto h : selection) {
        ControlPoint p;
        p.flags = 262145;
        p.id    = freshId();
        p.head  = h;
        added.points.push_back(model.points.size());
        model.points.push_back(std::move(p));
      }
      model.splines.push_back(std::move(added));
      return;
    }
    require(bool(found), "Pick two adjacent points on one spline.");
    const auto [k, j] = *found;
    auto &s           = model.splines[k];
    auto split        = s.points.begin() + j + 1;
    if (edit == Edit::Insert) {
      ControlPoint p;
      p.id       = freshId();
      p.flags    = model.points[s.points[j]].flags & ~4u;
      p.position = sampleSpline(splineSegment(model, s, j).bezier(), .5);
      p.head     = model.points.size();
      s.points.insert(split, p.head);
      model.points.push_back(std::move(p));
    } else if (s.closed) {
      std::rotate(s.points.begin(), split, s.points.end());
      s.closed = false;
    } else {
      require(j >= 1 && j + 3 <= s.points.size(),
              "Breaking here would leave a one-point spline.");
      Spline tail;
      tail.points.assign(split, s.points.end());
      s.points.erase(split, s.points.end());
      model.splines.push_back(std::move(tail));
    }
  }

  void rebuild() {
    live.resize(model.points.size());
    for (const auto &s : model.splines) {
      const auto n = s.points.size();
      for (Index j = 0; j < n; ++j) {
        const auto i = s.points[j], h = head(i);
        live[i] = true;
        if (i == h || !owner.count(h)) owner[h] = i;
        if (j + 1 < n || s.closed)
          edges.insert(edge(h, head(s.points[(j + 1) % n])));
      }
    }
  }

  // Return the surviving occurrence or the new owner of a discarded copy.
  Id remap(Id id) const {
    const auto i = byId.at(id);
    if (live[i]) return id;
    const auto it = owner.find(head(i));
    return it == owner.end() ? -1 : model.points[it->second].id;
  }

  std::string splines(Index start, Index end) const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    for (Index k = start; k < end; ++k) {
      const auto &s = model.splines[k];
      if (k != start) out << nl;
      out << "<SPLINE>" << nl;
      for (auto i : s.points) {
        const auto &p = model.points[i];
        const auto h = head(i), own = owner.at(h);
        if (p.isSplineHook) {
          out << p.sourceRecord << nl;
          continue;
        }
        unsigned flags = p.flags;
        if (edit == Edit::Insert || edit == Edit::Break || edit == Edit::Delete)
          flags = (flags & ~4u) | (s.closed && i == s.points.back() ? 4u : 0u);
        if (i < original.points.size()) {
          const auto &source = doc.models.front().points[i];
          // Preserve shorthand, precision and untouched attachment chains.
          const bool keepAttachment =
              own == i ? source.attachedTo < 0 &&
                             source.position == model.points[h].position
                       : source.attachedTo >= 0 &&
                             live[byId.at(source.attachedTo)] &&
                             head(byId.at(source.attachedTo)) == h;
          if (flags == source.flags && keepAttachment &&
              source.bias == p.bias) {
            out << source.sourceRecord << nl;
            continue;
          }
        }
        out << flags << ' ' << (own == i ? 0 : 1) << ' ' << p.id;
        if (own == i) {
          for (double v : model.points[h].position) out << ' ' << v;
        } else
          out << ' ' << model.points[own].id;
        if (p.bias == ControlPoint{}.bias)
          out << " . .";
        else
          for (double v : p.bias) out << ' ' << v;
        out << nl;
      }
      out << "</SPLINE>";
    }
    return out.str();
  }

  bool bounded(const Heads &corners) const {
    for (Index i = 0; i < corners.size(); ++i)
      if (!edges.count(edge(corners[i], corners[(i + 1) % corners.size()])))
        return false;
    return true;
  }

  std::string patches() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << nl;
    Index removed    = 0;
    const auto write = [&](const Heads &corners, unsigned flags) {
      require(corners.size() >= 3 && corners.size() <= 5,
              "A patch needs three to five corners.");
      // New topology has no valid per-corner normal indices. Write the
      // short form, retaining the winding and orientation bit.
      out << (corners.size() == 5 ? 1u : 24u) + (flags & 32u);
      for (auto h : corners) out << ' ' << model.points[owner.at(h)].id;
      if (corners.size() == 3)
        out << ' ' << model.points[owner.at(corners.front())].id;
      out << nl;
    };
    for (const auto &patch : original.patches) {
      if (edit == Edit::Export) {
        out << patch.sourceRecord << nl;
        continue;
      }
      Heads corners;
      bool changed = false, drop = false;
      for (auto id : patch.points) {
        const auto i = byId.at(id);
        const auto h = head(i);
        changed |= !live[i] || original.points[i].head != h;
        if (!owner.count(h)) continue;
        if (corners.empty() || corners.back() != h) corners.push_back(h);
      }
      if (!corners.empty() && corners.front() == corners.back())
        corners.pop_back();
      const std::set<Index> unique(corners.begin(), corners.end());
      require(unique.size() == corners.size(),
              "Welding would make a self-intersecting patch.");
      if (edit == Edit::CreatePatch)
        require(unique != chosen, "The selected patch already exists.");
      if (edit == Edit::RemovePatches &&
          std::includes(chosen.begin(), chosen.end(), unique.begin(),
                        unique.end()))
        drop = true;
      if (edit == Edit::Delete && changed &&
          (corners.size() < 3 || !bounded(corners)))
        drop = true;
      if (edit == Edit::Insert || edit == Edit::Break) {
        for (Index i = 0; i < corners.size(); ++i) {
          if (edge(corners[i], corners[(i + 1) % corners.size()]) !=
              edge(selection[0], selection[1]))
            continue;
          if (edit == Edit::Break)
            drop = true;
          else {
            require(corners.size() < 5,
                    "Inserting here would create a six-sided patch.");
            corners.insert(corners.begin() + i + 1, model.points.size() - 1);
            changed = true;
          }
          break;
        }
      }
      if (drop)
        ++removed;
      else if (changed || patch.sourceRecord.empty())
        write(corners, patch.flags);
      else
        out << patch.sourceRecord << nl;
    }
    if (edit == Edit::RemovePatches)
      require(removed > 0, "Select all corners of at least one patch.");
    if (edit == Edit::CreatePatch) {
      require(selection.size() >= 3 && selection.size() <= 5,
              "Select three to five patch corners.");
      Heads loop = selection;
      if (!bounded(loop)) {
        // A box selection has no geometric order. Recover an unambiguous
        // cycle around the chosen welded heads, excluding reverse duplicates.
        Heads candidate = selection;
        std::sort(candidate.begin() + 1, candidate.end());
        bool found = false;
        do {
          if (candidate[1] > candidate.back() || !bounded(candidate)) continue;
          require(!found,
                  "Several loops are possible. Pick the corners in boundary "
                  "order.");
          loop  = candidate;
          found = true;
        } while (std::next_permutation(candidate.begin() + 1, candidate.end()));
        require(found, "The selected corners do not form a closed boundary.");
      }
      write(loop, 24);
    }
    return out.str();
  }

  void membership(const SourceNode &node) {
    require(node.children.empty(), "Unsupported nested assignment list.");
    std::istringstream in(doc.source.substr(
        node.contentBegin, node.contentEnd - node.contentBegin));
    in.imbue(std::locale::classic());
    std::set<Id> present;
    std::vector<Id> ids;
    std::set<Index> heads;
    bool changed   = false;
    const auto add = [&](Id id) {
      if (id >= 0 && present.insert(id).second) ids.push_back(id);
    };
    Id id;
    while (in >> id) {
      require(byId.count(id) != 0,
              "Assignment refers to an unknown control point.");
      heads.insert(head(byId.at(id)));
      const auto next = remap(id);
      changed |= next != id;
      add(next);
    }
    require(in.eof(), "Malformed assignment list.");
    if (edit == Edit::Insert && heads.count(selection[0]) &&
        heads.count(selection[1])) {
      add(model.points.back().id);
      changed = true;
    } else if (edit == Edit::Connect) {
      for (Index i = original.points.size(); i < model.points.size(); ++i)
        if (heads.count(head(i))) {
          add(model.points[i].id);
          changed = true;
        }
    }
    if (!changed) return;
    std::string content = nl;
    for (auto value : ids) content += std::to_string(value) + nl;
    changes.push_back({node.contentBegin, node.contentEnd, std::move(content)});
  }

  std::string run() {
    editSplines();
    rebuild();
    const SourceNode *mesh = nullptr;
    std::set<Index> lists;
    for (const auto &node : doc.nodes) {
      if (node.name == "MESH") {
        require(!mesh, "Topology editing requires one native mesh.");
        mesh = &node;
      }
      if (node.name == "GROUP" || node.name == "SEGMENT")
        for (auto i : node.children) {
          const auto &child = doc.nodes[i];
          if ((node.name == "GROUP" && child.name == "CPS") ||
              (node.name == "SEGMENT" && child.name == "NONSKINNEDCPS"))
            lists.insert(i);
        }
    }
    require(mesh, "Missing native mesh.");
    Index splinesSeen = 0;
    bool havePatches  = false;
    for (auto i : mesh->children) {
      const auto &node = doc.nodes[i];
      if (node.name == "SPLINE") {
        require(node.children.empty(), "Unsupported nested spline data.");
        const auto start = splinesSeen++;
        const auto end   = splinesSeen == original.splines.size()
                               ? model.splines.size()
                               : std::min(splinesSeen, model.splines.size());
        changes.push_back({node.begin, node.end, splines(start, end)});
      } else if (node.name == "PATCHES") {
        require(!havePatches && node.children.empty(),
                "Unsupported patch table.");
        havePatches = true;
        if (edit != Edit::Export)
          changes.push_back(
              {node.begin, node.end, "<PATCHES>" + patches() + "</PATCHES>"});
      } else if (edit != Edit::Export)
        require(false, "This mesh contains unsupported topology records.");
    }
    require(splinesSeen == original.splines.size(),
            "Unsupported spline layout.");
    if (!havePatches && edit != Edit::Export) {
      // Materialize inferred faces in the edited copy. An empty table is
      // significant when the last inferred face has been removed.
      require(
          std::all_of(original.patches.begin(), original.patches.end(),
                      [](const Patch &p) { return p.sourceRecord.empty(); }),
          "Unsupported patch layout.");
      if (!original.patches.empty() || edit == Edit::CreatePatch ||
          edit == Edit::RemovePatches)
        changes.push_back({mesh->contentEnd, mesh->contentEnd,
                           "<PATCHES>" + patches() + "</PATCHES>" + nl});
    }
    if (edit != Edit::Export)
      for (Index i = 0; i < doc.nodes.size(); ++i) {
        const auto &node = doc.nodes[i];
        if (node.name == "CPS" || node.name == "NONSKINNEDCPS") {
          require(lists.count(i) != 0,
                  "Unsupported control point reference list.");
          membership(node);
        }
      }
    auto result = rewrite(doc, std::move(changes));
    // The native reader can recover from a broken rig by dropping it. Treat
    // that fallback as a failure when producing an edited model.
    auto check        = parse(std::move(result));
    const auto &saved = check.models.front();
    require(saved.bones.size() == original.bones.size() &&
                saved.groups.size() == original.groups.size() &&
                saved.splines.size() == model.splines.size(),
            "The edited copy did not preserve the rig or geometry.");
    previewMesh(check, 0, 1);
    return std::move(check.source);
  }
};
}  // namespace

std::string editTopology(const Document &source, const Model &model,
                         TopologyEdit edit,
                         const std::vector<std::size_t> &orderedHeads) {
  return Editor(source, model, edit, orderedHeads).run();
}
}  // namespace otam
