// SPDX-License-Identifier: BSD-3-Clause
#include "../../toonzlib/svgrender.h"

#include <QGuiApplication>
#include <iostream>

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  QSvgRenderer svg(QByteArray(R"(<svg xmlns="http://www.w3.org/2000/svg"
    width="32" height="16" viewBox="10 20 32 16">
    <rect x="10" y="20" width="8" height="4" fill="#ff0000" fill-opacity=".5"/>
    <rect x="34" y="32" width="8" height="4" fill="#0000ff"/>
    <rect x="26" y="20" width=".125" height="16" fill="#00ff00"/>
    </svg>)"));
  const auto natural = SvgRender::naturalSize(svg);
  const auto field   = SvgRender::previewSize(natural);
  if (natural != QSize(32, 16) || field != QSize(64, 32) ||
      !SvgRender::fits(SvgRender::previewSize({100000, 120000})) ||
      SvgRender::fits({8192, 8192}) || SvgRender::fits({0, 20}) ||
      !SvgRender::render(svg, field, {16385, 1}, {}).isNull()) {
    std::cerr << "Incorrect dimensions or unbounded tile allocation\n";
    return 1;
  }

  // A line narrower than a preview pixel spans two complete output pixels.
  const auto full =
      SvgRender::render(svg, field, {512, 256}, {8, 0, 0, 8, 256, 128});
  if (full.isNull() || full.pixel(460, 220) != qRgb(0, 0, 255) ||
      qAlpha(full.pixel(30, 30)) < 126 || qAlpha(full.pixel(30, 30)) > 129 ||
      qRed(full.pixel(30, 30)) != qAlpha(full.pixel(30, 30)) ||
      full.pixel(256, 128) != qRgb(0, 255, 0) ||
      full.pixel(257, 128) != qRgb(0, 255, 0) || full.pixel(255, 128) != 0 ||
      full.pixel(258, 128) != 0) {
    std::cerr << "Lost orientation, premultiplied alpha or vector detail\n";
    return 1;
  }

  for (int y : {0, 128}) {
    for (int x : {0, 256}) {
      const auto tile = SvgRender::render(svg, field, {256, 128},
                                          {8, 0, 0, 8, 256. - x, 128. - y});
      if (tile != full.copy(x, 128 - y, 256, 128)) {
        std::cerr << "Translating the output tile introduced a seam\n";
        return 1;
      }
    }
  }

  const auto rotated =
      SvgRender::render(svg, field, {256, 512}, {0, 8, -8, 0, 128, 256});
  if (rotated.isNull() || rotated.pixel(220, 51) != qRgb(0, 0, 255) ||
      qAlpha(rotated.pixel(30, 481)) != qAlpha(full.pixel(30, 30))) {
    std::cerr << "Incorrect Y-up rotation\n";
    return 1;
  }
  return 0;
}
