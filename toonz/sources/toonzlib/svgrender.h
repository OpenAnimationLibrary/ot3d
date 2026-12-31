// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <QImage>
#include <QPainter>
#include <QSvgRenderer>

#include <algorithm>
#include <climits>
#include <cmath>

// Qt-only rendering shared by the ImageManager preview and output tiles.
// Create a renderer per request. Qt SVG renderers keep mutable painter state.
namespace SvgRender {

// Limit temporary ARGB allocations. A large projected image is drawn directly
// into each output tile, never into an intermediate full-scene bitmap.
constexpr qint64 maxPixels = 16LL * 1024 * 1024;
constexpr int maxSide      = 16384;

inline bool fits(const QSize &size) {
  return !size.isEmpty() && size.width() <= maxSide &&
         size.height() <= maxSide &&
         qint64(size.width()) * size.height() <= maxPixels;
}

inline QSize naturalSize(const QSvgRenderer &renderer) {
  const auto size = renderer.defaultSize();
  if (!size.isEmpty()) return size;
  const auto box = renderer.viewBoxF();
  if (box.isEmpty() || !std::isfinite(box.width()) ||
      !std::isfinite(box.height()) || box.width() > INT_MAX ||
      box.height() > INT_MAX)
    return {};
  return {std::max(1, qRound(box.width())), std::max(1, qRound(box.height()))};
}

inline QSize previewSize(const QSize &natural) {
  if (natural.isEmpty()) return {};
  const double w = natural.width(), h = natural.height();
  const double scale = std::min(
      {2., maxSide / std::max(w, h), std::sqrt(double(maxPixels) / (w * h))});
  return {std::max(1, int(w * scale)), std::max(1, int(h * scale))};
}

// Map a centered Y-up field into the bottom-left coordinate system of the
// destination tile. Qt SVG and QImage both have Y down. Apply each reflection
// once, including for rotations and negative scales.
inline QImage render(QSvgRenderer &renderer, const QSize &field,
                     const QSize &tile, const QTransform &placement) {
  if (!renderer.isValid() || field.isEmpty() || !fits(tile)) return {};
  QImage image(tile, QImage::Format_ARGB32_Premultiplied);
  if (image.isNull()) return {};
  image.fill(Qt::transparent);
  QPainter painter(&image);
  painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                         QPainter::SmoothPixmapTransform);
  painter.setTransform(QTransform(
      placement.m11(), -placement.m12(), -placement.m21(), placement.m22(),
      placement.dx(), tile.height() - placement.dy()));
  const QRectF bounds(-field.width() * .5, -field.height() * .5, field.width(),
                      field.height());
  painter.setClipRect(bounds);
  renderer.render(&painter, bounds);
  painter.end();
  return image;
}

}  // namespace SvgRender
