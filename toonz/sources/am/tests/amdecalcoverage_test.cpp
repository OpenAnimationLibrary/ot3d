#include "amdecalcoverage.h"

#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

const std::string model = R"(<MODELFILE>
ProductVersion=19.5
<MATERIALS><DECAL>Name=BakedSurface</DECAL></MATERIALS>
<MODEL>
<UNKNOWN><STAMP>Name=BakedStamp</STAMP></UNKNOWN>
<MESH>
<SPLINE>
262145 0 1 0 1 0 . .
262145 0 2 1 1 0 . .
262145 0 3 2 1 0 . .
262145 0 4 2 0 0 . .
262145 0 5 1 0 0 . .
262145 0 6 0 0 0 . .
262145 1 7 2 . .
262145 1 8 7 . .
</SPLINE>
<PATCHES>
24 1 7 5 6
24 2 3 4 5
24 1 2 3 1
1 1 2 3 4 5
</PATCHES>
</MESH>
)";

otam::DecalCoverage inspect(std::string decals, std::string source = model) {
  source += "<DECALS>" + decals + "</DECALS></MODEL></MODELFILE>";
  const auto document = otam::parse(source);
  const auto result   = otam::inspectDecalCoverage(document);
  check(document.source == source, "inspection changed the model");
  return result;
}

std::string stamp(const std::string &rows, std::string name = "Planar") {
  return "<DECAL><STAMPS><STAMP>\r\n Name=" + name + "\r\n<DATA>\r\n" + rows +
         "</DATA></STAMP></STAMPS></DECAL>";
}

std::string record(const std::string &ids, bool five = false) {
  std::string line = (five ? "5 " : "0 ") + ids;
  for (int i = 0; i < (five ? 5 : 4); ++i) line += " 0 0 0 0.5 0 0 1 0 0";
  return line + "\r\n";
}
}  // namespace

int main() {
  try {
    using Mask = std::vector<bool>;
    auto c     = inspect("");
    check(!c.hasDecals && !c.hasBake && c.mapped == Mask(4, false),
          "empty decals section blocked automatic surface creation");
    c = inspect("<DECAL>Name=BakedSurface</DECAL>");
    check(c.hasDecals && c.hasBake && c.mapped == Mask(4, false),
          "unrecognized decal contents mistaken for a bare model");

    const auto sparse = stamp(record("4 3 8 5"));  // Reversed, rotated, alias.
    c                 = inspect(sparse);
    check(c.hasDecals && !c.hasBake && c.unresolved == 0 &&
              c.mapped == Mask({false, true, false, false}),
          "sparse stamp assigned by position instead of CP identity");

    c = inspect(sparse + stamp(record("1 2 3 4", true) + record("1 8 3 1") +
                                   record("1 2 5 6") + record("2 3 4 5"),
                               "BakedStamp"));
    check(c.hasBake && c.unresolved == 0 && c.mapped == Mask(4, true),
          "baked or collapsed patch missed in combined coverage");

    auto duplicate = model;
    duplicate.insert(duplicate.find("</PATCHES>"), "24 1 8 5 6\n");
    c = inspect(
        stamp(record("1 2 5 6") + record("1 2 3 99") + record("1 5 2 6") +
              "0 1 2 3 1 0 0 0\n" + record("2 3 4 5")),
        duplicate);
    check(c.unresolved == 4 &&
              c.mapped == Mask({false, true, false, false, false}),
          "ambiguous or malformed stamp altered coverage");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
