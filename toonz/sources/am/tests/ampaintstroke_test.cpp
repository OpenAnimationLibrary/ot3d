#include "../../toonz/ampaintstroke.h"
#include "amfixture.h"
#include "ampaintsurface.h"

#include <stdexcept>

namespace {
using Tool = AMPaintStroke::Tool;

void check(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

// Two triangles per square. The first square runs from (0,0) to (128,128).
void square(otam::Mesh &mesh, size_t patch, double left, double z,
            double rightZ) {
  otam::Triangle face{};
  face.patch = patch;
  const otam::Vec3 a{{left, 0, z}}, b{{left + 128, 0, rightZ}},
      c{{left + 128, 128, rightZ}}, d{{left, 128, z}};
  face.vertices = {{a, b, c}};
  face.patchUV  = {{{0, 0}, {1, 0}, {1, 1}}};
  mesh.triangles.push_back(face);
  face.vertices = {{a, c, d}};
  face.patchUV  = {{{0, 0}, {1, 1}, {0, 1}}};
  mesh.triangles.push_back(face);
}
}  // namespace

void checkViewerPaintStroke() {
  auto document = otam::parse(amtest::source);
  auto &patches = document.models.front().patches;
  patches.push_back(patches.front());
  const auto layout = otam::makePaintLayout(document.models.front(), 1024);
  QImage pixels(1024, 1024, QImage::Format_ARGB32_Premultiplied);
  pixels.fill(Qt::transparent);
  const auto blank = pixels;
  const QColor ink(255, 0, 0);
  otam::Mesh mesh;
  square(mesh, 0, 0, 2, 2);
  square(mesh, 1, 0, 1, 1);
  const QPointF center(64, 64);
  const QPointF outside(-10, 50);
  AMPaintStroke miss(mesh, layout, false, Tool::Brush, ink, false);
  check(!AMPaintStroke::hits(mesh, outside) &&
            !miss.add(pixels, outside, 8, 1) &&
            !miss.add(pixels, center, 8, 1) && pixels == blank,
        "a press outside the model started a paint stroke");

  AMPaintStroke tap(mesh, layout, false, Tool::Brush, ink, false);
  check(AMPaintStroke::hits(mesh, center) && tap.add(pixels, center, 8, .5) &&
            pixels.pixel(256, 256) == qRgba(128, 0, 0, 128) &&
            !pixels.pixel(768, 256),
        "a translucent tap missed its patch or painted through the model");
  const auto dirty = tap.takeDirty();
  check(dirty.contains(QPoint(256, 256)) && !dirty.contains(QPoint(768, 256)) &&
            tap.takeDirty().isEmpty(),
        "wrong Viewer paint upload region");
  check(!tap.add(pixels, center, 8, .5) && !tap.add(pixels, center, 8, .2) &&
            pixels.pixel(256, 256) == qRgba(128, 0, 0, 128),
        "overlapping samples built up opacity within a stroke");
  check(tap.add(pixels, center, 8, 1) && pixels.pixel(256, 256) == ink.rgb(),
        "stronger pressure did not replace prior coverage");
  AMPaintStroke eraser(mesh, layout, false, Tool::Eraser, Qt::transparent,
                       false, 0., true);
  check(eraser.add(pixels, center, 8, .5) &&
            pixels.pixel(256, 256) == qRgba(127, 0, 0, 127) &&
            eraser.add(pixels, center, 8, 1) && pixels == blank,
        "pressure erasure lost premultiplied alpha");

  pixels = blank;
  AMPaintStroke empty(mesh, layout, false, Tool::Brush, ink, false, 1., true);
  check(!empty.add(pixels, center, 32, 1) && empty.takeDirty().isEmpty() &&
            pixels.constBits() == blank.constBits(),
        "Lock Alpha modified an unpainted surface");
  pixels.setPixel(256, 256, qRgba(0, 128, 0, 128));
  pixels.setPixel(257, 256, qRgb(0, 0, 255));
  AMPaintStroke recolor(mesh, layout, false, Tool::Brush, ink, false, 1., true);
  check(recolor.add(pixels, center, 32, .5) &&
            pixels.pixel(256, 256) == qRgba(64, 64, 0, 128) &&
            pixels.pixel(257, 256) == qRgb(128, 0, 127) &&
            !recolor.add(pixels, center, 32, .5) &&
            recolor.add(pixels, center, 32, 1) &&
            pixels.pixel(256, 256) == qRgba(128, 0, 0, 128) &&
            pixels.pixel(257, 256) == ink.rgb() && !pixels.pixel(258, 256),
        "Lock Alpha failed to preserve the original paint coverage");

  pixels = blank;
  // The center, inner ramp and outer ramp of a 50% hardness round dab.
  AMPaintStroke soft(mesh, layout, false, Tool::Brush, ink, false, .5);
  check(soft.add(pixels, center, 32, 1) &&
            pixels.pixel(256, 256) == qRgba(236, 0, 0, 236) &&
            qAlpha(pixels.pixel(288, 256)) == 199 &&
            qAlpha(pixels.pixel(312, 256)) == 81 && !pixels.pixel(322, 256) &&
            !pixels.pixel(768, 256) && !soft.add(pixels, center, 32, 1),
        "soft dab lost its hardness profile or accumulated opacity");
  pixels = blank;
  AMPaintStroke sweep(mesh, layout, false, Tool::Brush, ink, false, 0.);
  check(sweep.add(pixels, {32, 64}, 16, .25) &&
            sweep.add(pixels, {96, 64}, 48, .75) &&
            qAlpha(pixels.pixel(256, 256)) == 115 &&
            qAlpha(pixels.pixel(256, 288)) == 85 &&
            qAlpha(pixels.pixel(256, 312)) == 24 && !pixels.pixel(256, 322),
        "soft pressure drag lost its interpolated size, opacity or falloff");

  pixels = blank;
  AMPaintStroke fill(mesh, layout, false, Tool::Fill, QColor(0, 255, 0, 120),
                     false, 0., true);
  check(fill.add(pixels, center, 1, 1) &&
            pixels.pixel(2, 2) == qRgba(0, 120, 0, 120) &&
            pixels.pixel(509, 509) == qRgba(0, 120, 0, 120) &&
            !pixels.pixel(510, 510) && !pixels.pixel(768, 256) &&
            !fill.add(pixels, center, 1, 1),
        "Fill did not respect patch bounds or palette alpha");

  otam::Mesh perspective;
  square(perspective, 0, 0, 1, 3);
  pixels = blank;
  AMPaintStroke camera(perspective, layout, true, Tool::Brush, ink, false);
  // Screen midpoint has weighted U=V=.75, not .5, at a 3:1 depth ratio.
  check(camera.add(pixels, center, 1, 1) &&
            pixels.pixel(382, 382) == ink.rgb() && !pixels.pixel(256, 256),
        "paint ignored reciprocal depth");

  otam::Mesh adjacent;
  square(adjacent, 0, -128, -1, -1);
  square(adjacent, 1, 0, -1, -1);
  for (bool lock : {false, true}) {
    pixels = blank;
    AMPaintStroke line(adjacent, layout, false, Tool::Brush, ink, lock);
    check(line.add(pixels, {-96, 64}, 2, .25) &&
              line.add(pixels, {96, 64}, 24, 1),
          "pressure drag produced no mark");
    check(!pixels.pixel(130, 277) && pixels.pixel(450, 277) &&
              qAlpha(pixels.pixel(130, 256)) < qAlpha(pixels.pixel(450, 256)),
          "stroke width and opacity did not interpolate");
    check(bool(pixels.pixel(768, 256)) != lock, "patch lock failed at a seam");
    for (int x = 130; x < 510; ++x)
      check(pixels.pixel(x, 256) != 0,
            "high-resolution texture has stroke gaps");
  }
}
