#include "amtopology.h"
#include "amfixture.h"
#include "ampaintsurface.h"
#include "amvisibility.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

using namespace otam;
using E     = TopologyEdit;
using Heads = std::vector<std::size_t>;
namespace {
void check(bool pass, const char *what) {
  if (!pass) throw std::runtime_error(what);
}
Document run(const Document &d, E edit, const Heads &selection) {
  return parse(editTopology(d, d.models.front(), edit, selection));
}
void reject(const Document &d, E edit, const Heads &selection) {
  try {
    run(d, edit, selection);
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("Unsupported edit was accepted.");
}
std::size_t find(const Model &model, Id id) {
  for (std::size_t i = 0; i < model.points.size(); ++i)
    if (model.points[i].id == id) return i;
  throw std::runtime_error("Missing control point");
}
std::string withoutTable(std::string text) {
  const auto start        = text.find("<PATCHES>");
  const std::string close = "</PATCHES>";
  text.erase(start, text.find(close) + close.size() - start);
  return text;
}

bool warned(const Document &doc, const std::string &word) {
  return std::any_of(doc.warnings.begin(), doc.warnings.end(),
                     [&](const auto &message) {
                       return message.find(word) != std::string::npos;
                     });
}

void discoverPad(const std::string &text, const Model &original) {
  const auto input = withoutTable(text);
  const auto doc   = parse(input);
  const auto &pad  = doc.models.front();
  const auto mesh  = previewMesh(doc, 0, 1);
  check(doc.source == input && pad.patches.size() == 16 &&
            mesh.triangles.size() == 32 && mesh.adjoiningPatches.size() == 24,
        "Missing inferred pad or changed source");
  std::set<std::pair<Id, Id>> directed;
  std::set<std::set<Id>> faces;
  for (const auto &patch : pad.patches) {
    const auto &ids = patch.points;
    check(ids.size() == 4 && patch.sourceRecord.empty(),
          "Wrong inferred patch form");
    for (int i = 0; i < 4; ++i)
      check(directed.emplace(ids[i], ids[(i + 1) % 4]).second,
            "Adjacent patches have inconsistent winding");
    faces.emplace(ids.begin(), ids.end());
  }
  for (const auto &patch : original.patches)
    check(faces.count(std::set<Id>(patch.points.begin(), patch.points.end())) ==
              1,
          "Wrong inferred pad boundary");
  const auto copy = run(doc, E::Export, {});
  check(copy.source.find("<PATCHES>") == std::string::npos,
        "Export introduced a patch table");
  for (std::size_t i = 0; i < pad.patches.size(); ++i)
    check(copy.models[0].patches.at(i).points == pad.patches[i].points,
          "Inferred patch identity changed after export");
  const auto hole = run(doc, E::RemovePatches, {0, 1, 6, 5});
  check(hole.models[0].patches.size() == 15 &&
            !hole.models[0].patches[0].sourceRecord.empty(),
        "Removal lost or rediscovered inferred faces");
  const auto edit        = run(doc, E::Insert, {16, 17});
  const auto &facesAfter = edit.models[0].patches;
  check(facesAfter.size() == 16 &&
            std::count_if(facesAfter.begin(), facesAfter.end(),
                          [](const auto &p) { return p.points.size() == 5; }) ==
                2,
        "Inserting on a shared inferred boundary lost faces");

  Limits limits;
  limits.triangles   = 4;
  const auto limited = parse(input, limits);
  check(limited.models.front().patches.empty() &&
            limited.models.front().splines.size() == pad.splines.size() &&
            warned(limited, "budget"),
        "Discovery retained a partial surface after reaching its limit");
}

void discoverLoops() {
  const auto quad   = withoutTable(amtest::rigidBoneSource());
  const auto doc    = parse(quad);
  const auto &model = doc.models.front();
  check(model.patches.size() == 1 &&
            model.patches[0].points == std::vector<Id>{1, 2, 4, 6} &&
            previewMesh(doc, 0, 1).patchGroups.at(0) ==
                std::vector<std::string>{"Red"} &&
            makePaintLayout(model).islands.size() == 1 &&
            VisibilityMask(model, {{1, 2, 4, 6}, {}, {}}).hiddenPatches.at(0),
        "Welded heads, grouping, visibility or paint lost on an inferred quad");
  const auto empty = run(doc, E::RemovePatches, {0, 1, 3, 5});
  check(empty.models[0].patches.empty() &&
            empty.source.find("<PATCHES>") != std::string::npos,
        "Last face reappeared despite an explicit empty table");
  reject(doc, E::CreatePatch, {0, 1, 3, 5});

  auto parallel = quad;
  parallel.insert(parallel.find("</MESH>"),
                  "<SPLINE>262145 1 9 3 . .\n262145 1 10 8 . .</SPLINE>");
  check(parse(parallel).models[0].patches.size() == 1,
        "A repeated edge through linked attachments duplicated a patch");

  auto split = quad;
  split.insert(split.find("</MESH>"),
               "<SPLINE>262145 1 9 1 . .\n262145 1 10 4 . .</SPLINE>");
  const auto diagonal   = parse(split);
  const auto &triangles = diagonal.models[0].patches;
  check(triangles.size() == 2 && warned(diagonal, "diagonal") &&
            previewMesh(diagonal, 0, 1).triangles.size() == 2,
        "Diagonal created an overlapping quad");
  for (const auto &patch : triangles)
    check(
        patch.points.size() == 4 && patch.points.front() == patch.points.back(),
        "Wrong inferred triangular record");
  split.insert(split.find("</MESH>"), "<PATCHES>24 6 4 2 1</PATCHES>");
  const auto explicitQuad = parse(split);
  check(explicitQuad.models[0].patches.size() == 1 &&
            explicitQuad.models[0].patches[0].sourceRecord == "24 6 4 2 1",
        "Discovery supplemented an authored table");

  auto shared = quad;
  shared.insert(shared.find("</MESH>"), R"AM(<SPLINE>
262145 1 9 1 . .
262145 1 10 2 . .
262145 1 11 4 . .
262145 1 12 6 . .
</SPLINE>)AM");
  check(parse(shared).models[0].patches.empty(),
        "Ignored common spline membership through attachments");
  const std::string last = "262145 1 8 1 . .";
  auto gap               = quad;
  gap.replace(gap.find(last), last.size(), "262145 0 8 -1 -1 0 . .");
  check(parse(gap).models[0].patches.empty(),
        "Coincident unwelded corners closed a boundary");
  auto hook              = quad;
  const std::string weld = "262145 1 3 2 . .";
  hook.replace(hook.find(weld), weld.size(), "262161 1 3 0.5 1");
  const auto hooked = parse(hook);
  check(hooked.models[0].patches.empty() && warned(hooked, "hook spans"),
        "Invented a connection across a partial hook span");
  auto five = quad;
  five.replace(five.find(last), last.size(),
               "262145 0 8 -1 0 0 . .\n262145 1 9 1 . .");
  check(parse(five).models[0].patches.empty(), "Inferred a five-point patch");
  five.replace(five.find("262145 1 9"), 6, "262149");
  check(parse(five).models[0].patches.size() == 1,
        "Lost a closing edge or inferred a single-spline triangle");
}

void boundDiscovery() {
  // A hundred strands share the same two ends. Every pair of strands
  // could become a quad, so count the search even before tessellation.
  std::string dense = R"AM(<MODELFILE>
ProductVersion=19.5
<MODEL><MESH><SPLINE>
262145 0 1 0 0 0 . .
262145 0 2 1 0 0 . .
262145 0 3 2 0 0 . .
</SPLINE>)AM";
  for (int i = 4; i < 300; i += 3) {
    dense += "<SPLINE>262145 1 " + std::to_string(i) + " 1 . .\n";
    dense += "262145 0 " + std::to_string(i + 1) + " 1 1 0 . .\n";
    dense += "262145 1 " + std::to_string(i + 2) + " 3 . .</SPLINE>";
  }
  dense += "</MESH></MODEL></MODELFILE>";
  Limits limits;
  limits.records = 300;
  const auto doc = parse(dense, limits);
  check(doc.models[0].patches.empty() && warned(doc, "budget") &&
            doc.models[0].splines.size() == 100,
        "Dense discovery exceeded the search budget");
}
}  // namespace

int main() {
  std::ifstream f(SCULPT_PAD_PATH, std::ios::binary);
  const std::string text(std::istreambuf_iterator<char>(f), {});
  const auto source = parse(text);
  const auto &m     = source.models[0];
  check(m.points.size() == 50 && m.patches.size() == 16,
        "Unexpected pad topology");
  discoverPad(text, m);
  discoverLoops();
  boundDiscovery();
  auto changed                  = m;
  changed.points[0].position[2] = 1.25;
  changed.points[25].bias[2]    = .75;
  auto exported = parse(editTopology(source, changed, E::Export, {}));
  check(exported.models[0].points[0].position == changed.points[0].position &&
            exported.models[0].points[25].bias == changed.points[25].bias,
        "Rest edits lost");

  auto inserted     = run(source, E::Insert, {16, 17});
  const auto &added = inserted.models[0];
  const auto fresh  = find(added, 51);
  check(added.points.size() == 51 &&
            added.points[fresh].position ==
                sampleSpline(splineSegment(m, m.splines[3], 1).bezier(), .5),
        "Wrong insertion");
  check(added.bones.size() == 1 && added.boneByHead.at(fresh) == 0 &&
            added.groups[0].points.back() == 51,
        "Assignment inheritance failed");
  check(std::count_if(
            added.patches.begin(), added.patches.end(),
            [](const auto &patch) { return patch.points.size() == 5; }) == 2,
        "Shared boundary not rebuilt");
  reject(inserted, E::Insert, {find(added, 17), fresh});
  auto restored     = run(inserted, E::Delete, {fresh});
  const auto &again = restored.models.front();
  check(again.points.size() == 50 &&
            again.groups[0].points == m.groups[0].points &&
            again.boneByHead == m.boneByHead,
        "Delete did not restore assignments");
  for (std::size_t i = 0; i < m.patches.size(); ++i)
    check(again.patches[i].points == m.patches[i].points,
          "Patch order changed");
  const auto hole = run(source, E::RemovePatches, {0, 1, 6, 5});
  check(hole.models[0].patches.size() == 15, "Wrong patch count");
  const auto repaired = run(hole, E::CreatePatch, {0, 1, 5, 6});
  check(repaired.models[0].patches.size() == 16, "Could not reconstruct loop");
  reject(source, E::CreatePatch, {0, 1, 6, 5});
  reject(source, E::CreatePatch, {0, 3, 6});
  reject(source, E::Break, {0, 1});
  reject(source, E::Weld, {0, 1});
  reject(source, E::Weld, {0, 16});
  reject(source, E::Delete, {900});
  reject(source, E::Insert, {0, 8});
  const auto split = run(source, E::Break, {1, 2});
  check(split.models[0].splines.size() == 11 &&
            split.models[0].patches.size() == 15,
        "Broken span retained a face");
  const auto connected = run(source, E::Connect, {0, 6});
  check(connected.models[0].splines.size() == 11 &&
            connected.models[0].points.back().head == 6,
        "New strand missing");
  const auto joined = run(source, E::Weld, {0, 7});
  check(joined.models[0].points[7].head == 0,
        "Weld did not redirect the second point");
  check(source.source == text && m.points.size() == 50,
        "Edit modified the input");

  const std::string loop = R"AM(<MODELFILE>
ProductVersion=19.5
<MODEL><MESH>
<SPLINE>
262145 0 1 0 0 0 . .
262145 0 2 1 0 0 . .
262145 0 3 1 1 0 . .
262149 0 4 0 1 0 . .
</SPLINE>
</MESH></MODEL>
)AM";
  const auto closed   = parse(loop + "<FileInfo>test</FileInfo>\nFileInfoPos=" +
                              std::to_string(loop.size()) + "\n</MODELFILE>");
  const auto filled   = run(closed, E::CreatePatch, {0, 1, 2, 3});
  const auto midpoint = run(filled, E::Insert, {3, 0});
  check(midpoint.models[0].splines[0].closed &&
            midpoint.models[0].patches[0].points.back() == 5,
        "Closing segment lost");
  check(midpoint.source.find("FileInfoPos=" +
                             std::to_string(midpoint.source.find(
                                 "<FileInfo>"))) != std::string::npos,
        "Obsolete file information offset");
  const auto opened = run(filled, E::Break, {3, 0});
  check(!opened.models[0].splines[0].closed && opened.models[0].patches.empty(),
        "Breaking loop left a closed face");
  reject(closed, E::Delete, {0, 1, 2, 3});
  const auto rigged = parse(amtest::rigidBoneSource());
  const auto cut    = run(rigged, E::Delete, {0});
  check(cut.models[0].bones.size() == 2 && cut.models[0].patches.empty() &&
            cut.models[0].points.size() == 4,
        "Dropped strand left a dangling reference");
  auto unsafe = text;
  unsafe.insert(unsafe.find("</MODEL>"), "<DECALS><DECAL>5</DECAL></DECALS>");
  reject(parse(unsafe), E::Delete, {0});
}
