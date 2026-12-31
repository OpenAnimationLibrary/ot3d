// SPDX-License-Identifier: BSD-3-Clause
#include "decalpreview.h"

#include "tcolorstyles.h"
#include "tcurves.h"
#include "timageinfo.h"
#include "toonz/dpiscale.h"
#include "toonz/imagemanager.h"
#include "toonz/svglevelloader.h"
#include "toonz/tcamera.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsvglevel.h"
#include "tpixelutils.h"
#include "trastercm.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
using State = DecalExposure::State;

// Sample only the pixels needed for a panel-sized image. Holding a complete
// float image or an RGBA copy of every layer would be costly on large scenes.
template <class Pixel, class Convert>
QImage sample(const TRasterPT<Pixel> &src, const QSize &limit, Convert color) {
  const int w = std::min(src->getLx(), limit.width());
  const int h = std::min(src->getLy(), limit.height());
  QImage image(w, h, QImage::Format_ARGB32_Premultiplied);
  if (image.isNull()) return {};
  const double sx = double(src->getLx()) / w, sy = double(src->getLy()) / h;
  src->lock();
  for (int y = 0; y < h; ++y) {
    const auto *in = src->pixels(int((y + .5) * sy));
    auto *out      = reinterpret_cast<QRgb *>(image.scanLine(h - y - 1));
    for (int x = 0; x < w; ++x) {
      const TPixel32 p = color(in[int((x + .5) * sx)]);
      out[x]           = qRgba(p.r, p.g, p.b, p.m);
    }
  }
  src->unlock();
  return image;
}

QImage rasterArt(const TRasterP &raster, const TPaletteP &palette,
                 const QSize &limit) {
  const auto rgba = [](const auto &p) {
    return PixelConverter<TPixel32>::from(p);
  };
  if (TRaster32P r = raster) return sample(r, limit, rgba);
  if (TRaster64P r = raster) return sample(r, limit, rgba);
  if (TRasterGR8P r = raster) return sample(r, limit, rgba);
  if (TRasterGR16P r = raster)
    return sample(r, limit, [](TPixelGR16 p) {
      return toPixel32(TPixelGR8(p.value >> 8));
    });
  if (TRasterFP r = raster) {
    // Clamp only this SDR preview. EXR decoding already applied the level's
    // gamma. Preserve valid premultiplication even for overbright highlights.
    return sample(r, limit, [](TPixelF p) {
      auto byte = [](float v) {
        return std::isfinite(v) ? qRound(255.f * std::clamp(v, 0.f, 1.f)) : 0;
      };
      const int m = byte(p.m);
      return TPixel32(std::min(byte(p.r), m), std::min(byte(p.g), m),
                      std::min(byte(p.b), m), m);
    });
  }
  if (TRasterCM32P r = raster) {
    if (!palette) return {};
    std::vector<TPixel32> colors(TPixelCM32::getMaxInk() + 1,
                                 TPixel32::Transparent);
    const int count = std::min(palette->getStyleCount(), int(colors.size()));
    for (int i = 0; i < count; ++i)
      colors[i] = premultiply(palette->getStyle(i)->getAverageColor());
    return sample(r, limit, [&](TPixelCM32 p) {
      return blend(colors[p.getInk()], colors[p.getPaint()], p.getTone(),
                   TPixelCM32::getMaxTone());
    });
  }
  return {};
}

QPointF point(const TPointD &p) { return {p.x, p.y}; }

// Edges can run backwards and end inside a quadratic. Restrict each curve
// to its directed parameter interval using the tangent at the first endpoint.
void boundary(QPainterPath &path, const TRegion &region) {
  bool start = true;
  for (UINT i = 0; i < region.getEdgeCount(); ++i) {
    const auto *edge = region.getEdge(i);
    const auto *s    = edge->m_s;
    int first, last;
    double begin, end;
    if (!s || !s->getChunkCount() ||
        s->getChunkAndT(edge->m_w0, first, begin) ||
        s->getChunkAndT(edge->m_w1, last, end))
      continue;
    const int step = first <= last ? 1 : -1;
    for (int j = first;; j += step) {
      const auto *q  = s->getChunk(j);
      const double a = j == first ? begin : (step > 0 ? 0. : 1.);
      const double b = j == last ? end : (step > 0 ? 1. : 0.);
      const auto p   = q->getPoint(a);
      if (start)
        path.moveTo(point(p));
      else
        path.lineTo(point(p));
      start = false;
      path.quadTo(point(p + (.5 * (b - a)) * q->getSpeed(a)),
                  point(q->getPoint(b)));
      if (j == last) break;
    }
  }
  path.closeSubpath();
}

QColor styleColor(const TPaletteP &palette, int index) {
  if (index <= 0 || index >= palette->getStyleCount()) return Qt::transparent;
  auto *style = palette->getStyle(index);
  if (!style->isEnabled()) return Qt::transparent;
  const auto c = style->getAverageColor();
  return {c.r, c.g, c.b, c.m};
}

void paintRegion(QPainter &p, const TRegion &region, const TPaletteP &palette) {
  const auto fill = styleColor(palette, region.getStyle());
  if (fill.alpha()) {
    QPainterPath path;
    boundary(path, region);
    for (UINT i = 0; i < region.getSubregionCount(); ++i)
      boundary(path, *region.getSubregion(i));
    p.fillPath(path, fill);
  }
  for (UINT i = 0; i < region.getSubregionCount(); ++i)
    paintRegion(p, *region.getSubregion(i), palette);
}

// A software swatch of the posed drawing, with the evaluated palette's
// average colors and pressure per curve. No GL context or style changes.
QImage vectorArt(const TVectorImageP &vi, const TPaletteP &palette,
                 const QSize &size, double scale,
                 const TPointD &center = TPointD()) {
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  if (!vi || !palette || image.isNull()) return {};
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.translate(.5 * size.width(), .5 * size.height());
  p.scale(scale, -scale);
  p.translate(-center.x, -center.y);
  QMutexLocker lock(vi->getMutex());
  for (UINT i = 0; i < vi->getStrokeCount();) {
    for (UINT j = 0; j < vi->getRegionCount(); ++j)
      if (vi->sameGroupStrokeAndRegion(i, j))
        paintRegion(p, *vi->getRegion(j), palette);
    const UINT first = i;
    do {
      const auto *stroke = vi->getStroke(i++);
      const QColor color = styleColor(palette, stroke->getStyle());
      if (!color.alpha()) continue;
      QPainterPath ink;
      ink.setFillRule(Qt::WindingFill);
      QPainterPathStroker brush;
      brush.setCapStyle(Qt::RoundCap);
      for (int j = 0; j < stroke->getChunkCount(); ++j) {
        const auto *q     = stroke->getChunk(j);
        const auto radius = q->getThickPoint(.5).thick;
        if (!(radius > 0)) continue;
        QPainterPath path(point(q->getP0()));
        path.quadTo(point(q->getP1()), point(q->getP2()));
        if (path.isEmpty())
          ink.addEllipse(point(q->getP0()), radius, radius);
        else {
          brush.setWidth(2 * radius);
          ink.addPath(brush.createStroke(path));
        }
      }
      p.fillPath(ink, color);
    } while (i < vi->getStrokeCount() && vi->sameGroup(first, i));
  }
  p.end();
  return image;
}
}  // namespace

QImage DecalPreview::compose(const TXsheet &sheet, const DecalLayers &layers,
                             double localFrame, const QSize &bounds,
                             std::vector<State> *states, bool fitField) {
  if (states) states->assign(layers.size(), State::Blank);
  if (bounds.isEmpty() || bounds.width() > 2048 || bounds.height() > 2048)
    return {};

  // Measure complete source fields at their native DPI, never the bounding
  // boxes of painted pixels. Keep the field stable when a layer is muted.
  std::vector<DecalExposure> sources(layers.size());
  QSizeF field(0, 0);
  for (size_t i = 0; i < layers.size(); ++i) {
    auto &src         = sources[i];
    const auto &layer = layers[i];
    try {
      src = layer.source.resolve(sheet, layer.sourceFrame(localFrame));
      // A gap must hide this layer without zooming the remaining art. Use
      // the column's first drawing solely for sizing, never as a hold.
      auto measure = src;
      if (src.state == State::Blank && src.column >= 0) {
        auto *track = sheet.getColumn(src.column)->getCellColumn();
        if (track) measure = layer.source.resolve(sheet, track->getFirstRow());
      }
      if (measure.state != State::Ready) continue;
      auto *level = measure.cell.getSimpleLevel();
      if (level->getType() == PLI_XSHLEVEL) continue;
      const auto &fid = measure.cell.m_frameId;
      auto *info      = level->getFrameInfo(fid, false);
      const auto dimensions =
          info ? TDimension(info->m_lx, info->m_ly) : level->getResolution();
      const auto dpi = getDpiAffine(level, fid, true);
      const QSizeF extent(dpi.a11 * dimensions.lx, dpi.a22 * dimensions.ly);
      if (!extent.isEmpty() && std::isfinite(extent.width()) &&
          std::isfinite(extent.height()))
        field = field.expandedTo(extent);
    } catch (...) {
      src.state = State::MissingDrawing;
    }
  }
  // Native vectors have no pixel canvas. Use the camera field for an
  // all-vector stack, so animated strokes move in a fixed frame.
  const bool hasRasterField = !field.isEmpty();
  if (!hasRasterField) {
    if (auto *camera = sheet.getStageObjectTree()->getCurrentCamera()) {
      const auto rect = camera->getStageRect();
      field           = QSizeF(rect.getLx(), rect.getLy());
    }
  }
  QSize size = bounds;
  if (fitField && !field.isEmpty())
    size = field.scaled(bounds, Qt::KeepAspectRatio)
               .toSize()
               .expandedTo(QSize(1, 1))
               .boundedTo(bounds);
  QImage result(size, QImage::Format_ARGB32_Premultiplied);
  if (result.isNull()) return {};
  result.fill(Qt::transparent);
  const double scale = field.isEmpty()
                           ? 1.
                           : std::min(size.width() / field.width(),
                                      size.height() / field.height());
  const TAffine view =
      TTranslation(.5 * size.width(), .5 * size.height()) * TScale(scale);
  QPainter painter(&result);
  painter.setRenderHint(QPainter::SmoothPixmapTransform);
  for (size_t i = layers.size(); i-- > 0;) {
    const auto &layer = layers[i];
    if (!layer.enabled || layer.opacity <= 0) continue;
    auto &src = sources[i];
    if (src.state == State::Ready) {
      try {
        auto *level     = src.cell.getSimpleLevel();
        const auto &fid = src.cell.m_frameId;
        QImage art;
        QRectF dest(result.rect());
        if (auto *svg = dynamic_cast<TXshSvgLevel *>(level)) {
          auto tile = SvgLevel::renderTile(
              *svg, fid, TDimension(size.width(), size.height()),
              view * getDpiAffine(level, fid, true));
          if (tile) art = rasterArt(tile, {}, size);
        } else {
          // Release the native image before decoding the next layer.
          auto drawing = layer.read(sheet, localFrame);
          src.state    = drawing.state;
          if (drawing.image && drawing.image->getType() == TImage::VECTOR)
            art = vectorArt(TVectorImageP(drawing.image), drawing.palette, size,
                            scale);
          else if (auto raster =
                       drawing.image ? drawing.image->raster() : TRasterP()) {
            const auto dpi = getDpiAffine(level, fid, true);
            QSizeF extent(dpi.a11 * raster->getLx(), dpi.a22 * raster->getLy());
            // Some in-memory builders supply dimensions only on decode.
            dest.setSize(hasRasterField
                             ? extent * scale
                             : extent.scaled(size, Qt::KeepAspectRatio));
            dest.moveCenter(QPointF(.5 * size.width(), .5 * size.height()));
            art = rasterArt(raster, drawing.palette, size * 2);
          }
        }
        if (art.isNull()) {
          if (src.state == State::Ready) src.state = State::MissingDrawing;
        } else {
          painter.setOpacity(layer.opacity / 100.);
          painter.drawImage(dest, art);
        }
      } catch (...) {
        src.state = State::MissingDrawing;
      }
    }
    if (states) (*states)[i] = src.state;
  }
  painter.end();
  return result;
}

QImage DecalPreview::referenceDrawing(TXshSimpleLevel &level,
                                      const TFrameId &fid,
                                      const QSize &bounds) {
  if (bounds.isEmpty() || bounds.width() > 2048 || bounds.height() > 2048 ||
      !level.isFid(fid))
    return {};
  const auto flags = ImageManager::dontPutInCache |
                     ImageManager::is64bitEnabled |
                     ImageManager::isFloatEnabled;
  auto image = level.getFullsampledFrame(fid, flags);
  if (!image) return {};
  TPaletteP palette;
  if (auto *source = image->getPalette()) {
    QMutexLocker lock(source->mutex());
    palette = source->clone();
    if (palette && palette->isAnimated())
      palette->setFrame(level.fid2index(fid));
  }
  if (TVectorImageP vi = image) {
    TRectD box;
    {
      QMutexLocker lock(vi->getMutex());
      box = vi->getBBox();
    }
    if (box.isEmpty() || !std::isfinite(box.getLx()) ||
        !std::isfinite(box.getLy()))
      return {};
    box = box.enlarge(std::max(box.getLx(), box.getLy()) * .05 + .1);
    const auto size = QSizeF(box.getLx(), box.getLy())
                          .scaled(bounds, Qt::KeepAspectRatio)
                          .toSize()
                          .expandedTo(QSize(1, 1))
                          .boundedTo(bounds);
    const double scale =
        std::min(size.width() / box.getLx(), size.height() / box.getLy());
    return vectorArt(vi, palette, size, scale,
                     (box.getP00() + box.getP11()) * .5);
  }
  if (auto raster = image->raster()) {
    const auto size = QSize(raster->getLx(), raster->getLy())
                          .scaled(bounds, Qt::KeepAspectRatio)
                          .expandedTo(QSize(1, 1))
                          .boundedTo(bounds);
    return rasterArt(raster, palette, size);
  }
  return {};
}
