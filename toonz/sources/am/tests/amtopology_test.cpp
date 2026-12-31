#include "amtopology.h"
#include "amfixture.h"
#include <algorithm>
#include <fstream>
#include <iterator>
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
}  // namespace

int main() {
  std::ifstream f(SCULPT_PAD_PATH, std::ios::binary);
  const std::string text(std::istreambuf_iterator<char>(f), {});
  const auto source = parse(text);
  const auto &m     = source.models[0];
  check(m.points.size() == 50 && m.patches.size() == 16,
        "Unexpected pad topology");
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
