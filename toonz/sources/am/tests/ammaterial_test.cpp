#include "ammaterial.h"
#include "amfixture.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
void near(double a, double b) {
  check(std::abs(a - b) < 1e-6, "numeric mismatch");
}
std::string material(const std::string &attributes) {
  return "<MATERIALFILE>\nProductVersion=19.5\n<MATERIALS><MATERIAL>\n"
         "Name=Fixture\n<ATTRIBUTE>\n" +
         attributes +
         "\n</ATTRIBUTE><FileInfo><Preview><DATA>ignored</DATA></Preview>"
         "</FileInfo></MATERIAL></MATERIALS></MATERIALFILE>";
}
void testGroupShading() {
  auto text = amtest::source;
  text.insert(
      text.find("<CPS>"),
      "Ambiance=70\nAmbianceBlend=100\nAmbianceColor=32 206 230\n"
      "SpecularSize=14\nSpecularIntensity=32\nSpecularColor=255 255 255\n"
      "DiffuseFalloff=150\nReflectivity=20\nReflectiveBlend=0\n"
      "<ReflectivityFalloff>Value=12</ReflectivityFalloff>\n");
  text.insert(text.find("</GROUPS>"),
              "<GROUP>\nName=Second\nAmbiance=Not Set\nSpecularIntensity=0\n"
              "<CPS>1 2 4 6</CPS></GROUP>\n"
              "<GROUP>\nName=Partial\nAmbiance=1\n<CPS>1 2</CPS></GROUP>\n");
  const auto doc  = otam::parse(text);
  const auto mesh = otam::previewMesh(doc);
  check(doc.source == text && mesh.patchShading.size() == 1 &&
            bool(mesh.patchShading[0]),
        "group constants missing");
  const auto *group = mesh.patchShading[0].get();
  otam::MaterialBinding binding;
  near(otam::resolveMaterial(binding, nullptr, group).surface.ambiance, 0);
  binding.inheritUnset = true;
  const auto native    = otam::resolveMaterial(binding, nullptr, group);
  const auto &s        = native.surface;
  near(s.ambiance, .7);
  near(s.ambianceBlend, 1);
  near(s.ambianceColor.value()[1], 206. / 255);
  near(s.specularColor.value()[0], 1);
  near(s.specularSize, .14);
  near(s.specularIntensity, 0);
  near(s.diffuseFalloff, 1.5);
  near(s.reflectivity, .2);
  near(s.reflectivityFalloff, 12);
  near(s.reflectiveBlend, 0);
  binding.material =
      otam::parseMaterial(material("Ambiance=40\nSpecularSize=35"));
  const auto model = otam::resolveMaterial(binding, &native, group);
  near(model.surface.ambiance, .7);
  near(model.surface.specularSize, .14);
  binding.overrideSpecular = true;
  near(otam::resolveMaterial(binding, nullptr, group).surface.specularSize,
       .35);
  binding.overrideSpecular = false;
  binding.group            = "Red";
  const auto named         = otam::resolveMaterial(binding, &model, group);
  near(named.surface.ambiance, .4);
  near(named.surface.specularSize, .35);
  near(otam::resolveMaterial(binding, nullptr, group).surface.specularSize,
       .35);
  binding.material = otam::parseMaterial(material("SpecularSize=Not Set"));
  const auto top   = otam::resolveMaterial(binding, &named, group);
  near(top.surface.specularSize, .35);
  near(top.surface.ambiance, .4);
  auto bad = amtest::source;
  bad.insert(bad.find("<CPS>"),
             "SpecularColor=-1 0 0\nAmbiance=20\n"
             "Reflectivity=40\nReflectivity=50\n"
             "<SpecularSize><CHANNEL/></SpecularSize>\n");
  const auto parsed   = otam::parse(bad);
  const auto &partial = parsed.models[0].groups[0].shading;
  check(partial && !partial->specularColor &&
            !partial->numbers.count("Reflectivity") &&
            !partial->numbers.count("SpecularSize") && !parsed.warnings.empty(),
        "invalid and animated group shading must be skipped");
  near(partial->numbers.at("Ambiance"), .2);
}
void testTransparentEffects() {
  otam::MaterialBinding model;
  model.material = otam::parseMaterial(
      material("Refraction=1.5\nTransparency=30\nDensity=2"));
  check(model.unsupportedBeforeComposition().size() == 2,
        "legacy material bypassed validation");
  model.inheritUnset       = true;
  model.previewUnsupported = true;
  check(model.unsupportedBeforeComposition().empty(),
        "diagnostics ran before group override");
  const auto base = otam::resolveMaterial(model);
  otam::MaterialBinding group;
  group.inheritUnset = true;
  group.group        = "Red";
  group.material     = otam::parseMaterial(material("Transparency=0"));
  const auto opaque  = otam::resolveMaterial(group, &base);
  std::set<std::string_view> omitted;
  opaque.checkTransparentEffects(float(1 - opaque.surface.transparency),
                                 omitted);
  check(omitted.empty(), "opaque group reported transparent effects");
  group.material   = otam::parseMaterial(material("SpecularSize=25"));
  const auto glass = otam::resolveMaterial(group, &base);
  for (int i = 0; i < 100; ++i) glass.checkTransparentEffects(.7f, omitted);
  check(omitted.size() == 2 && omitted.count("raytraced Refraction") &&
            omitted.count("volumetric Density"),
        "inherited preview settings or bounded diagnostics lost");
  // The group owns Density in strict mode, while Refraction remains preview.
  group.material    = otam::parseMaterial(material("Density=1"));
  const auto strict = otam::resolveMaterial(group, &base);
  strict.checkTransparentEffects(1, omitted);
  bool rejected = false;
  try {
    strict.checkTransparentEffects(.5f, omitted);
  } catch (const std::runtime_error &e) {
    rejected = std::string(e.what()).find("Density") != std::string::npos;
  }
  check(rejected, "strict group density inherited the model's preview mode");
}
void testInheritance() {
  // Technical Reference pp. 14–15, 71. A shine-only file on a group
  // must not turn glass opaque or erase a whole-model ambiance setting.
  auto text = amtest::source;
  text.insert(text.find("<CPS>"), "Transparency=78\n");
  const auto mesh = otam::previewMesh(otam::parse(text));
  const auto &t   = mesh.triangles.front();
  otam::MaterialBinding model;
  model.inheritUnset = true;
  model.material     = otam::parseMaterial(material(
          "DiffuseColor=0 0 255\nTransparency=40\nAmbiance=30\n"
              "AmbianceColor=0 255 0\nSpecularIntensity=70\nReflectiveBlend=80"));
  const auto base    = otam::resolveMaterial(model);
  otam::MaterialBinding group;
  group.group        = "Red";
  group.inheritUnset = true;
  group.material     = otam::parseMaterial(
          material("SpecularSize=25\nDiffuseColor=Not "
                       "Set\n<Reflectivity>Value=50</Reflectivity>"));
  const auto shine = otam::resolveMaterial(group, &base);
  auto color       = t.color;
  auto opacity     = t.opacity;
  shine.apply(mesh, t, color, opacity);
  check(color == t.color, "model material hid the group color");
  near(opacity, .22);
  near(shine.surface.specularSize, .25);
  near(shine.surface.specularIntensity, .7);
  near(shine.surface.ambiance, .3);
  near(shine.surface.ambianceColor.value()[1], 1);
  near(shine.surface.reflectiveBlend, .8);
  near(shine.surface.reflectivity, .5);
  opacity = .35f;
  shine.apply(mesh, t, color, opacity);
  near(opacity, .35);  // A keyed palette style owns its evaluated alpha.

  const auto unpainted = otam::previewMesh(otam::parse(amtest::source));
  color                = unpainted.triangles.front().color;
  opacity              = 1;
  shine.apply(unpainted, unpainted.triangles.front(), color, opacity);
  near(opacity, .6);  // An unset group property leaves the model file active.
  auto clear       = group;
  clear.material   = otam::parseMaterial(material(
        "Transparency=0\nDiffuseColor=0 255 0\nAmbiance=0\nReflectiveBlend=0"));
  const auto solid = otam::resolveMaterial(clear, &shine);
  const auto again = otam::resolveMaterial(group, &solid);
  again.apply(mesh, t, color, opacity);
  near(color[1], 1);
  near(opacity, 1);
  near(again.surface.ambiance, 0);
  near(again.surface.reflectiveBlend, 0);

  // A group without a diffuse style can still set transparency explicitly.
  text = amtest::source;
  text.replace(text.find("DiffuseColor"),
               std::string("DiffuseColor=255 0 0").size(), "Transparency=0");
  const auto projected =
      otam::projected(otam::previewMesh(otam::parse(text)), 0, 0, 0);
  color   = projected.triangles.front().color;
  opacity = 1;
  shine.apply(projected, projected.triangles.front(), color, opacity);
  near(color[2], 1);
  near(opacity, 1);

  auto legacy         = group;
  legacy.inheritUnset = false;
  const auto replace  = otam::resolveMaterial(legacy, &base);
  opacity             = t.opacity;
  replace.apply(mesh, t, color, opacity);
  near(opacity, 1);
  near(replace.surface.ambiance, 0);
  check(
      otam::materialOrder({group, model, clear, model, legacy, group, model}) ==
          std::vector<std::size_t>{1, 3, 0, 2, 4, 6, 5},
      "material scope precedence or legacy order changed");
}
void reject(const std::string &source) {
  try {
    otam::parseMaterial(source);
  } catch (const std::runtime_error &) {
    return;
  }
  throw std::runtime_error("invalid material accepted");
}
void testDiffuseFalloff() {
  // Technical Reference p. 16. 300% is a typical value, not an upper limit.
  const otam::Vec3 n{{0, 0, 1}};
  const otam::Color white{{1, 1, 1}};
  const auto light = otam::SurfaceLight{};
  for (double percent : {0., 100., 200., 300., 450.}) {
    const auto source = material("DiffuseFalloff=" + std::to_string(percent));
    const auto s      = otam::parseMaterial(source).surface;
    near(s.diffuseFalloff, percent / 100);
    near(otam::shadeSurface(s, white, n, n, {light}, 0, 1)[0],
         percent > 100 ? 100 / percent : 1);
  }
  reject(material("DiffuseFalloff=-1"));
  reject(material("DiffuseFalloff=inf"));
  reject(material("DiffuseFalloff=1e500"));
}
void testUnsetAttributes() {
  // Technical Reference pp. 14–15. Both record forms leave the property unset.
  const auto source = material(
      "DiffuseFalloff= Not Set \nAmbiance=25\nRefraction=Not Set\n"
      "Glow=Not Set\nRoughness=Not Set\nRadiance=Not Set\n"
      "<SpecularIntensity>Value=Not Set</SpecularIntensity>\n"
      "<Transparency>Value=Not Set</Transparency>");
  const auto m = otam::parseMaterial(source);
  check(m.source == source && m.unsupported.empty() && !m.surface.glow,
        "unset attributes changed the source or activated an effect");
  near(m.surface.diffuseFalloff, 1);
  near(m.surface.specularIntensity, 1);
  near(m.surface.refraction, 1);
  near(m.surface.radiance, 1);
  near(m.surface.transparency, 0);
  near(m.surface.ambiance, .25);
  reject(material("Transparency=Not Set!"));
  reject(material("Glow=Unknown"));
  reject(material("Ambiance=Not Set\n<Ambiance>Value=25</Ambiance>"));
}
}  // namespace
int main() {
  try {
    testDiffuseFalloff();
    testUnsetAttributes();
    auto m = otam::parseMaterial(material(
        "DiffuseColor=64 32 255\nAmbianceColor=0 255 0\nAmbiance=25\n"
        "AmbianceBlend=50\nDiffuseFalloff=75\nSpecularColor=255 255 255\n"
        "SpecularSize=150\nSpecularIntensity=200\nTransparency=60\n"
        "<Reflectivity>\nValue=40\n</Reflectivity>\nRefraction=1.5\nDensity=2\n"
        "Roughness=14\nRoughnessScale=50\nTranslucency=30\nGlow=TRUE\nRadiance="
        "110"));
    check(m.name == "Fixture" && m.version == "19.5", "material identity");
    near((*m.surface.diffuse)[0], 64.0 / 255);
    const auto reflection = otam::parseMaterial(material(
        "Reflectivity=75\nReflectivityFalloff=250\nReflectiveBlend=40"));
    near(reflection.surface.reflectivity, .75);
    near(reflection.surface.reflectivityFalloff, 250);
    near(reflection.surface.reflectiveBlend, .4);
    near(m.surface.specularSize, 1.5);
    near(m.surface.transparency, .6);
    near(m.surface.refraction, 1.5);
    near(m.surface.density, 2);
    near(m.surface.roughness, .14);
    check(m.unsupported.size() == 6 && m.deferred.size() == 1,
          "unsupported surface effects not identified");
    check(!m.source.empty(), "source not retained");
    const auto empty = otam::parseMaterial(material(""));
    check(empty.unsupported.empty() && !empty.surface.diffuse,
          "unset color inheritance");
    check(!otam::parseMaterial(material("SpecularColor=Not Set"))
               .surface.specularColor,
          "explicit unset color");
    reject(material("Transparency=101"));
    reject(material("Ambiance=nan"));
    reject(material("DiffuseColor=1 2"));
    reject(material("DiffuseColor=256 0 0"));
    reject(material("Refraction=0"));
    reject(material("Ambiance=20\nAmbiance=30"));
    reject(material("<Transparency><CHANNEL>0 50</CHANNEL></Transparency>"));
    testGroupShading();
    testInheritance();
    testTransparentEffects();
    auto procedural = material("");
    procedural.insert(procedural.find("<ATTRIBUTE>"), "<CHECKER>");
    procedural.insert(procedural.find("<FileInfo>"), "</CHECKER>");
    reject(procedural);
    reject(material("") + "<MATERIALFILE/>");
    reject("[MATERIALFILE]\nProductVersion=8.52\n[ENDMATERIALFILE]");
    auto unknown = otam::parseMaterial(material("FutureShader=TRUE"));
    check(unknown.unsupported.size() == 1,
          "unknown attribute silently discarded");
    otam::Limits limits;
    limits.bytes = 10;
    bool limited = false;
    try {
      otam::parseMaterial(material(""), limits);
    } catch (const std::runtime_error &) {
      limited = true;
    }
    check(limited, "material size limit ignored");
    const otam::Vec3 n{{0, 0, 1}}, v{{0, 0, 1}};
    const otam::Color white{{1, 1, 1}};
    otam::Surface s;
    otam::SurfaceLight light;
    near(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0], 1);
    near(otam::shadeSurface(s, white, n, v, {}, 0, 1)[0], 0);
    s.ambiance = .25;
    near(otam::shadeSurface(s, white, n, v, {}, 0, 0)[0], .25);
    s.ambianceBlend = 1;
    near(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0], 1);
    s.ambiance     = 0;
    s.specularSize = .25;
    near(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0], 2);
    s.specularSize  = 0;
    light.direction = {{std::sqrt(.75), 0, .5}};
    near(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0], .5);
    s.diffuseFalloff = .25;
    near(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0], 1);
    s.diffuseFalloff  = 1;
    s.specularSize    = .1;
    const auto narrow = otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0];
    s.specularSize    = 1;
    check(otam::shadeSurface(s, white, n, v, {light}, 0, 1)[0] > narrow,
          "specular size does not widen highlight");
    // Highlights follow the view and direct-light geometry, independent of
    // ambient energy. They retain intensity/color scaling in linear light.
    otam::Surface shiny;
    shiny.specularSize  = .1;
    shiny.specularColor = white;
    const otam::Color black{{0, 0, 0}};
    otam::SurfaceLight key;
    auto peak = otam::shadeSurface(shiny, black, n, v, {key}, 0, 1);
    near(peak[0], 1);
    const otam::Vec3 angledView{{std::sqrt(.75), 0, .5}};
    const auto offAxis =
        otam::shadeSurface(shiny, black, n, angledView, {key}, 0, 1);
    check(offAxis[0] < peak[0] * .1, "camera angle did not move highlight");
    key.direction = {{-std::sqrt(.75), 0, .5}};
    // Opposing light/view tangents produce the half-vector normal.
    near(otam::shadeSurface(shiny, black, n, angledView, {key}, 0, 1)[0], .5);
    shiny.specularIntensity = .4;
    near(otam::shadeSurface(shiny, black, n, angledView, {key}, 0, 1)[0], .2);
    key.intensity = .5;
    near(otam::shadeSurface(shiny, black, n, angledView, {key}, 0, 1)[0], .1);
    near(otam::shadeSurface(shiny, black, n, angledView, {key}, 0, .5)[0], .05);
    near(otam::shadeSurface(shiny, black, n, v, {}, 1, 1)[0], 0);
    key.direction = {{0, 0, -1}};
    near(otam::shadeSurface(shiny, black, n, v, {key}, 0, 1)[0], 0);
    key.direction = {{0, 0, 1}};
    key.intensity = 1;
    key.color     = {{1, 0, 0}};
    peak          = otam::shadeSurface(shiny, black, n, v, {key}, 0, 1);
    near(peak[0], .4);
    near(peak[1], 0);
    near(peak[2], 0);
    key.color        = {{0, 0, 1}};
    const auto mixed = otam::shadeSurface(shiny, black, n, v,
                                          {key, otam::SurfaceLight{}}, 0, 1);
    near(mixed[0], .4);
    near(mixed[2], .8);
    auto subtract      = key;
    subtract.intensity = -.5;
    const auto dimmed  = otam::shadeSurface(
         shiny, black, n, v, {subtract, key, otam::SurfaceLight{}}, 0, 1);
    near(dimmed[0], .4);
    near(dimmed[2], .6);
    subtract.intensity = -3;
    shiny.ambiance     = .25;
    const auto darkened =
        otam::shadeSurface(shiny, white, n, v, {key, subtract}, 0, 1);
    near(darkened[0], .25);
    near(darkened[2], .25);
    shiny.specularSize = 0;
    near(otam::shadeSurface(shiny, black, n, v, {key}, 0, 1)[2], 0);
    check(otam::parseMaterial(material("Reflectivity=60\nSpecularSize=25"))
              .unsupported.empty(),
          "deferred reflections blocked direct-light shine");
    // At 60 degrees the reflection/view dot is .5 and the half vector's
    // normal component is cos(30 degrees). Use a preview exponent of two.
    otam::Surface gloss;
    gloss.specularColor = white;
    gloss.specularSize  = 1;
    otam::SurfaceLight direct;
    near(otam::shadeSurface(gloss, black, n, angledView, {direct}, 0, 1)[0],
         .75);
    gloss.phong = true;
    near(otam::shadeSurface(gloss, black, n, angledView, {direct}, 0, 1)[0],
         .25);
    direct.direction = angledView;
    near(otam::shadeSurface(gloss, black, n, angledView, {direct}, 0, 1)[0], 0);
    direct.direction[0] *= -1;
    near(otam::shadeSurface(gloss, black, n, angledView, {direct}, 0, 1)[0],
         .5);
    gloss.specularSize = 0;
    near(otam::shadeSurface(gloss, black, n, angledView, {direct}, 0, 1)[0], 0);
    std::cout << "A:M material parser, diagnostics and local shading passed\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
