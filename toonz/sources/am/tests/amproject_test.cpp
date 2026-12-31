#include "amproject.h"
#include "amfixture.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <cmath>

namespace {
void check(bool value, const char *reason) {
  if (!value) throw std::runtime_error(reason);
}
bool interpolationNotice(const otam::Project &p) {
  return p.warnings.size() == 1 &&
         p.warnings.front().find("interpolation") != std::string::npos;
}
std::string block(std::string s) {
  const auto start = s.find("<MODEL>");
  return s.substr(start, s.find("</MODEL>") + 8 - start);
}
void testBoneFile() {
  const auto model = otam::parse(amtest::rigidBoneSource()).models.front();
  const std::string source = R"AM(<ACTIONFILE>
ProductVersion=19.5
<ACTIONS><ACTION>
DefaultModel=Source Rig
<HasStride>Value=FALSE
StrideLength=0</HasStride>
<OBJECTSHORTCUT>MatchName=Bones
<OBJECTSHORTCUT>MatchName=main
<EMPTYDRIVER>MatchName=Transform
<EMPTYDRIVER>MatchName=Translate
<TRANSLATECHANNELDRIVER>MatchName=Y
<SPLINE>7 0 1
135 1:0 7</SPLINE>
</TRANSLATECHANNELDRIVER></EMPTYDRIVER></EMPTYDRIVER>
</OBJECTSHORTCUT></OBJECTSHORTCUT>
<FileInfo><Preview><DATA>ignored</DATA></Preview></FileInfo>
</ACTION></ACTIONS></ACTIONFILE>)AM";
  auto clip                = otam::readBoneAction(source, model, 24, 4);
  check(clip.defaultModel == "Source Rig" && clip.frames == 25 &&
            clip.interpolated && clip.channels.size() == 1 &&
            clip.channels.at("4:main") == 2 &&
            clip.animation.tracks.at("4:main").at(16).translation[1] == 4,
        "standalone bone Action");
  for (const auto &change : std::map<std::string, std::string>{
           {"MatchName=main", "MatchName=absent"},
           {"Value=FALSE", "Value=TRUE"},
           {"<FileInfo>",
            "<SPLINECONTAINERSHORTCUT></SPLINECONTAINERSHORTCUT><FileInfo>"},
           {"</ACTIONS>", "<ACTION></ACTION></ACTIONS>"},
           {"MatchName=Y", "MatchName=W"},
           {"1:0 7", "0 7"}}) {
    auto invalid = source;
    invalid.replace(invalid.find(change.first), change.first.size(),
                    change.second);
    try {
      otam::readBoneAction(invalid, model, 24, 4);
      throw std::logic_error("bad bone Action accepted");
    } catch (const std::runtime_error &) {
    }
  }
}
}  // namespace
int main(int argc, char **argv) {
  try {
    testBoneFile();
    if (argc == 2) {
      std::ifstream file(argv[1], std::ios::binary);
      auto p = otam::parseProject(
          std::string(std::istreambuf_iterator<char>(file), {}), 24, 5);
      check(p.models.size() == 3 && p.actions.size() == 1 &&
                interpolationNotice(p),
            "TipWalk assets");
      auto &rig = p.models.at(2);
      check(rig.name == "Tip-Rigged" && rig.frames == 25 &&
                rig.animation.tracks.size() == 18,
            "walk timing and tracks");
      for (auto &m : p.models) {
        auto doc = otam::parse(m.source);
        check(!otam::previewMesh(doc).triangles.empty(), "preview");
        if (&m != &rig) {
          check(m.animation.tracks.empty(), "static model");
          continue;
        }
        auto &model   = doc.models.at(0);
        const auto extracted =
            otam::readBoneAction(p.actions.front(), model, 24, 5);
        check(extracted.animation.tracks == rig.animation.tracks &&
                  extracted.frames == rig.frames &&
                  extracted.channels.size() == 18,
              "extracted Action differs from embedded bone motion");
        bool backpack = false;
        for (auto &b : model.bones) {
          const auto &keys = rig.animation.tracks.at(b.path);
          if (b.name == "Backpack")
            backpack = keys.at(5).rotation != keys.at(10).rotation;
          check(keys.at(5) == keys.at(29), "loop");
        }
        check(backpack && otam::applyBoneAnimation(model, rig.animation, 10),
              "moving backpack");
        check(otam::readBoneAnimation(otam::writeBoneAnimation(rig.animation))
                      .tracks.size() == 18,
              "persistence");
      }
      return 0;
    }
    auto rig = block(amtest::rigidBoneSource());
    rig.replace(rig.find("Regression"), 10, "Rig");
    auto source = "<PROJECT>\nProductVersion=19.5\n<OBJECTS>" +
                  block(amtest::source) + rig +
                  R"AM(</OBJECTS><ACTIONS><ACTION>
Name=Walk
DefaultModel=Regression
<OBJECTSHORTCUT>
MatchName=Bones
<OBJECTSHORTCUT>
MatchName=main
<EMPTYDRIVER>
MatchName=Transform
<EMPTYDRIVER>
MatchName=Translate
<TRANSLATECHANNELDRIVER>
MatchName=X
<SPLINE>
1 0 0
1 1:0 10
</SPLINE></TRANSLATECHANNELDRIVER></EMPTYDRIVER></EMPTYDRIVER>
</OBJECTSHORTCUT></OBJECTSHORTCUT></ACTION></ACTIONS>
<CHOREOGRAPHIES><CHOR><MODEL>Name=Ignore</MODEL></CHOR></CHOREOGRAPHIES>
<WINDOWPLACEMENTS><ACTIONWINDOW>
Name=Walk
ModelName=Rig
</ACTIONWINDOW></WINDOWPLACEMENTS></PROJECT>)AM";
    auto p = otam::parseProject(source, 24, 7);
    check(
        p.models.size() == 2 && p.actions.size() == 1 && interpolationNotice(p),
        "direct assets");
    check(p.models.front().animation.tracks.empty(), "wrong rig");
    auto &tracks = p.models.back().animation.tracks;
    check(
        tracks.size() == 1 && tracks.begin()->second.at(19).translation[0] == 5,
        "sampled translation");
    // Project Actions retain the original Name and inactive stride metadata.
    // The generated file must remain reloadable without the project.
    const std::string muscle = R"AM(<ACTION>
Name=Smile
DefaultModel=Rig
PlayRange=0 2:0
Frames=2:0
<HasStride>
Value=FALSE
StrideLength=0
</HasStride>
<SPLINECONTAINERSHORTCUT>
<COMPACTMUSCLECHANNELS>
1 1 0 0 0 0 2:0 12 0 0
</COMPACTMUSCLECHANNELS>
</SPLINECONTAINERSHORTCUT>
</ACTION>)AM";
    const auto projectWith   = [&](const std::string &actions) {
      auto input       = source;
      const auto start = input.find("<ACTION>");
      input.replace(start, input.find("</ACTIONS>") - start, actions);
      return input;
    };
    const auto only   = otam::parseProject(projectWith(muscle), 30, 9);
    const auto &bound = only.models.back();
    check(only.warnings.empty() && bound.muscle && bound.muscleIndex == 0 &&
              bound.frames == 61 && bound.animation.tracks.empty() &&
              !only.models.front().muscle &&
              only.actions.at(0).find(muscle) != std::string::npos,
          "project muscle Action was lost or changed");
    const auto loaded = otam::parseAction(only.actions.at(bound.muscleIndex));
    check(otam::writeAction(loaded) == otam::writeAction(*bound.muscle) &&
              otam::samplePositionOffset(loaded, 1, 1)[0] == 6,
          "reload or scene round trip lost project muscle keys");

    const auto late = otam::parseProject(projectWith(muscle), 30,
                                         std::numeric_limits<int>::max() - 30);
    check(!late.models.back().muscle && late.models.back().frames == 1 &&
              late.warnings.size() == 1,
          "muscle Action overflowed the Xsheet row range");
    auto shortClip = muscle;
    for (auto pos = shortClip.find("2:0"); pos != std::string::npos;
         pos      = shortClip.find("2:0"))
      shortClip.replace(pos, 3, "1.1125");
    check(otam::parseProject(projectWith(shortClip), 24, 9)
                      .models.back()
                      .frames == 2 &&
              otam::parseProject(projectWith(shortClip), 30, 9)
                      .models.back()
                      .frames == 3,
          "fractional muscle endpoint did not reach the following scene row");

    // A separate bone Action can come before or after the muscle Action.
    const auto start = source.find("<ACTION>");
    const auto walk  = source.substr(start, source.find("</ACTIONS>") - start);
    for (bool muscleFirst : {true, false}) {
      const auto both = otam::parseProject(
          projectWith(muscleFirst ? muscle + walk : walk + muscle), 24, 7);
      const auto &target = both.models.back();
      check(interpolationNotice(both) && target.frames == 49 && target.muscle &&
                target.muscleIndex == (muscleFirst ? 0 : 1) &&
                target.animation.tracks.size() == 1,
            "muscle and bone assignment order changed the exposure");
      auto pose = otam::parse(target.source).models.front();
      otam::applyAction(*target.muscle, pose, .5);
      check(otam::applyBoneAnimation(pose, target.animation, 19) &&
                std::abs(pose.points.front().position[0] - 7) < 1e-8,
            "muscle offsets and bone pose did not combine");
    }
    auto second = muscle;
    second.replace(second.find("12 0 0"), 6, "50 0 0");
    const auto two = otam::parseProject(projectWith(muscle + second), 24, 7);
    check(two.warnings.size() == 1 && two.actions.size() == 2 &&
              two.models.back().muscle &&
              otam::samplePositionOffset(*two.models.back().muscle, 1, 2)[0] ==
                  12,
          "additional muscle Action replaced the first clip");
    const auto modified = [&](std::string from, std::string to) {
      auto changed = muscle;
      changed.replace(changed.find(from), from.size(), to);
      return changed;
    };
    const auto mixedActionSource =
        modified("</ACTION>", walk.substr(walk.find("<OBJECTSHORTCUT>")));
    for (const auto &bad :
         {modified("FALSE", "TRUE"),
          modified("StrideLength=0", "StrideLength=2"),
          modified("DefaultModel=Rig", "DefaultModel=Gone"),
          modified("1 1 0 0", "9 1 0 0"), modified("1 1 0 0", "1 2 0 0"),
          modified("1 1 0 0", "3 1 0 0"), mixedActionSource}) {
      const auto skipped = otam::parseProject(projectWith(bad), 24, 0);
      check(skipped.warnings.size() == 1 && skipped.actions.size() == 1 &&
                !skipped.models.back().muscle &&
                skipped.models.back().animation.tracks.empty() &&
                skipped.models.back().frames == 1,
            "incompatible muscle Action partially applied or lost its file");
    }
    // A:M Technical Reference pp. 11, 214. One 24 fps frame is 5625 native
    // ticks, encoded as one 30th of a second plus a remainder of 1125.
    auto withKeys = [&](const std::string &keys, double fps = 24) {
      auto input                 = source;
      const std::string original = "1 0 0\n1 1:0 10";
      input.replace(input.find(original), original.size(), keys);
      return otam::parseProject(input, fps, 7);
    };
    auto x = [](const otam::Project &project, int row) {
      const auto &tracks = project.models.back().animation.tracks;
      check(tracks.size() == 1, "project Action failed to bind");
      return tracks.begin()->second.at(row).translation[0];
    };
    const std::string keys = "1 0 0\n37 1.1125 8\n1 1:1.1125 20";
    p                      = withKeys(keys);
    check(p.models.back().frames == 26 && x(p, 7) == 0 && x(p, 8) == 8 &&
              x(p, 20) == 14 && x(p, 32) == 20,
          "24 fps Action with tick remainders");
    check(interpolationNotice(p) &&
              p.actions.at(0).find(keys) != std::string::npos,
          "report interpolation fallback and preserve raw key flags");
    p = withKeys("1 0 0\n1 1.1125 10", 30);
    check(p.models.back().frames == 3 && x(p, 8) == 8 && x(p, 9) == 10,
          "keep time between destination rows and hold the endpoint");
    p = withKeys("1 0 0\n1 1.1124 4\n1 1.1126 8");
    check(x(p, 8) == 6, "neighboring ticks remain distinct");
    p = withKeys("1 0 0\n1 30000 100");
    check(p.models.back().frames == 24001 && x(p, 18007) == 75,
          "legacy project frame count at the duration limit");
    p = withKeys("1 0 2");
    check(p.warnings.empty() && x(p, 7) == 2,
          "single key needs no interpolation notice");
    for (const auto bad :
         {"0.4500", "1:30", "0:", "1.", "-1", "0.1.2", "1000:0.0001",
          "9999999999999999999999", "0:0.0000"}) {
      p = withKeys(std::string("1 0 0\n1 ") + bad + " 10");
      check(p.actions.size() == 1 && p.warnings.size() == 1 &&
                !interpolationNotice(p) &&
                p.models.back().animation.tracks.empty(),
            "invalid, excessive or duplicate time partially bound an Action");
    }
    // Quaternion channels use the same clock. Verify the shortest path
    // through the halfway row (Technical Reference pp. 138–139, 241–242).
    auto spin            = source;
    std::string rotation = "<QUATERNIONROTATEDRIVER>\n";
    for (char axis : std::string("XYZW")) {
      const int start = axis == 'W' ? 100 : 0;
      const int end   = axis == 'W' ? -80 : axis == 'Z' ? -60 : 0;
      rotation += std::string("<CHANNELDRIVER>\nMatchName=") + axis +
                  "\n<SPLINE>\n1 0 " + std::to_string(start) + "\n1 2.2250 " +
                  std::to_string(end) + "\n</SPLINE></CHANNELDRIVER>\n";
    }
    const auto begin = spin.find("<EMPTYDRIVER>\nMatchName=Translate");
    const auto end =
        spin.find("</EMPTYDRIVER>", begin) + sizeof("</EMPTYDRIVER>") - 1;
    spin.replace(begin, end - begin, rotation + "</QUATERNIONROTATEDRIVER>");
    p = otam::parseProject(spin, 24, 7);
    check(interpolationNotice(p) && p.models.back().frames == 3,
          "synchronized quaternion keys at 24 fps");
    const auto q =
        p.models.back().animation.tracks.begin()->second.at(8).rotation;
    check(std::abs(q[2] - std::sqrt(0.1)) < 1e-10 &&
              std::abs(q[3] - std::sqrt(0.9)) < 1e-10,
          "quaternion took the long path");
    // Unsynchronized translation must not introduce a quaternion key.
    auto independent = spin;
    independent.insert(independent.find("<QUATERNIONROTATEDRIVER>"),
                       "<EMPTYDRIVER>MatchName=Translate\n"
                       "<TRANSLATECHANNELDRIVER>MatchName=X\n<SPLINE>1 0 0\n1 "
                       "1.1125 9</SPLINE></TRANSLATECHANNELDRIVER>"
                       "<TRANSLATECHANNELDRIVER>MatchName=Y\n<SPLINE>1 2.2250 "
                       "4</SPLINE></TRANSLATECHANNELDRIVER>"
                       "</EMPTYDRIVER>");
    const auto combined = otam::parseProject(independent, 24, 7);
    const auto &mixed   = combined.models.back().animation.tracks.at("4:main");
    check(mixed.at(8).rotation == q &&
              mixed.at(8).translation == otam::Vec3{9, 4, 0} &&
              mixed.at(9).translation == mixed.at(8).translation,
          "independent axis times");
    // Two complete turns have identical orientation at both ends. A
    // quaternion conversion at source keys would lose the entire motion.
    const std::string turn = R"AM(<EULERROTATEDRIVER>
MatchName=Rotate
ParentToBone=0 0 0 1
<CHANNELDRIVER>MatchName=Y
<SPLINE>5 0 0
5 1:0 720</SPLINE></CHANNELDRIVER>
</EULERROTATEDRIVER>)AM";
    auto euler             = source;
    euler.replace(begin, end - begin, turn);
    for (int fps : {24, 30}) {
      const auto two = otam::parseProject(euler, fps, 5);
      check(interpolationNotice(two) && two.models.back().frames == fps + 1,
            "Euler frame range");
      for (int row = 0; row <= fps; ++row) {
        const auto &key =
            two.models.back().animation.tracks.at("4:main").at(5 + row);
        const auto a = otam::rotation(key.rotation);
        const auto b = otam::rotation(0, 720. * row / fps, 0);
        for (int k = 0; k < 16; ++k)
          check(std::abs(a[k] - b[k]) < 1e-10, "unwrapped multi-turn sampling");
      }
    }
    auto compound = euler;
    compound.insert(
        compound.find("</EULERROTATEDRIVER>"),
        "<CHANNELDRIVER>MatchName=X\n<SPLINE>5 0 30</SPLINE></CHANNELDRIVER>"
        "<CHANNELDRIVER>MatchName=Z\n<SPLINE>5 0 0\n5 0:15 "
        "50</SPLINE></CHANNELDRIVER>");
    p                 = otam::parseProject(compound, 24, 7);
    const auto actual = otam::rotation(
        p.models.back().animation.tracks.at("4:main").at(11).rotation);
    const auto expected = otam::multiply(otam::rotation(30, 120, 0),
                                         otam::rotation(0, 0, 50. / 3));
    for (int k = 0; k < 16; ++k)
      check(std::abs(actual[k] - expected[k]) < 1e-10, "Euler order Z, X, Y");
    for (const auto &extra : {turn, rotation + "</QUATERNIONROTATEDRIVER>"}) {
      auto duplicate = euler;
      duplicate.insert(begin, extra);
      p = otam::parseProject(duplicate, 24, 7);
      check(p.models.back().animation.tracks.empty() && !p.warnings.empty(),
            "duplicate driver accepted");
    }
    euler.replace(euler.find("0 0 0 1", begin), 7, "0 0 1 0");
    p = otam::parseProject(euler, 24, 7);
    check(p.models.back().animation.tracks.empty() && !p.warnings.empty(),
          "mismatched Euler reference");
    spin.replace(spin.find("2.2250"), 6, "2.2251");
    p = otam::parseProject(spin, 24, 7);
    check(p.models.back().animation.tracks.empty() && p.warnings.size() == 1,
          "misaligned quaternion channel was rounded to another tick");

    source.replace(source.find("MatchName=main"), 14, "MatchName=absent");
    p = otam::parseProject(source, 30, 0);
    check(p.actions.size() == 1 && p.warnings.size() == 1 &&
              p.models.back().animation.tracks.empty(),
          "unmatched Action retained");
    try {
      otam::parseProject("<PROJECT><OBJECTS></PROJECT>", 24, 0);
    } catch (const std::runtime_error &) {
      return 0;
    }
    throw std::runtime_error("malformed source accepted");
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
