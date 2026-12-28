#include "ampaintstroke.h"

#include "ampaintsurface.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
using Face   = otam::Triangle;
using Points = std::array<otam::Vec3, 3>;

bool valid(QPointF p) {
  return std::abs(p.x()) <= 1e7 && std::abs(p.y()) <= 1e7;
}

struct Weights {
  double a, b, c;
  bool inside() const { return std::min({a, b, c}) >= -1e-9; }
  template <typename T>
  double sample(const T &points, int i) const {
    return a * points[0][i] + b * points[1][i] + c * points[2][i];
  }
  // Apply either the camera's reciprocal depth or its inverse, depending
  // on whether the sample travels from screen to texture or back.
  Weights project(const Points &v, bool inverse) const {
    const double x   = inverse ? a / v[0][2] : a * v[0][2];
    const double y   = inverse ? b / v[1][2] : b * v[1][2];
    const double z   = inverse ? c / v[2][2] : c * v[2][2];
    const double sum = x + y + z;
    return {x / sum, y / sum, z / sum};
  }
};

Weights barycentric(const Points &v, double x, double y) {
  const auto cross = [&](int i, int j) {
    return (v[j][0] - v[i][0]) * (y - v[i][1]) -
           (v[j][1] - v[i][1]) * (x - v[i][0]);
  };
  const double d = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) -
                   (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]);
  if (!(std::abs(d) > 1e-12)) return {-1, -1, -1};
  const double a = cross(1, 2) / d, b = cross(2, 0) / d;
  return {a, b, 1 - a - b};
}

struct Hit {
  const Face *face = nullptr;
  double depth     = -std::numeric_limits<double>::infinity();
  void test(const Face &f, double x, double y) {
    const auto w = barycentric(f.vertices, x, y);
    if (!w.inside()) return;
    const double z = w.sample(f.vertices, 2);
    if (std::isfinite(z) && z >= depth) {
      depth = z;
      face  = &f;
    }
  }
};

Hit pick(const otam::Mesh &mesh, QPointF p) {
  Hit hit;
  if (valid(p))
    for (const auto &f : mesh.triangles)
      if (f.opacity > 0) hit.test(f, p.x(), p.y());
  return hit;
}

// Clamp in floating point before converting coordinates. A near-plane
// clipped model can extend far outside the Viewer.
QRect bounds(const Points &v, const QRect &clip) {
  auto extent = [&](int axis, int from, int to) {
    const auto r = std::minmax({v[0][axis], v[1][axis], v[2][axis]});
    return std::pair<double, double>{
        std::max(double(from), std::floor(r.first)),
        std::min(double(to), std::floor(r.second))};
  };
  const auto x = extent(0, clip.left(), clip.right());
  const auto y = extent(1, clip.top(), clip.bottom());
  if (x.first > x.second || y.first > y.second) return {};
  return {QPoint(int(x.first), int(y.first)),
          QPoint(int(x.second), int(y.second))};
}

// Screen-space triangle barycentrics are affine. The corners of a screen
// rectangle bound the texture coordinates everywhere in it, provided the
// projective denominator stays positive.
QRect textureBounds(const Face &f, const Points &uv, const QRect &screen,
                    bool perspective, int size) {
  const auto box = bounds(uv, QRect(0, 0, size, size));
  double left = size, top = size, right = 0, bottom = 0;
  for (int x : {screen.left(), screen.right() + 1})
    for (int y : {screen.top(), screen.bottom() + 1}) {
      auto w = barycentric(f.vertices, x, y);
      if (perspective) {
        if (!(w.sample(f.vertices, 2) > 0)) return box;
        w = w.project(f.vertices, false);
      }
      const double u = std::clamp(w.sample(uv, 0), 0., double(size));
      const double v = std::clamp(w.sample(uv, 1), 0., double(size));
      left           = std::min(left, u);
      right          = std::max(right, u);
      top            = std::min(top, v);
      bottom         = std::max(bottom, v);
    }
  return box.intersected(
      QRect(QPoint(int(left), int(top)), QPoint(int(right), int(bottom))));
}

template <typename Visit>
void scan(const QRect &box, qint64 &budget, Visit visit) {
  if (box.isEmpty()) return;
  budget -= qint64(box.width()) * box.height();
  if (budget < 0)
    throw std::runtime_error("Projection too dense for Patch Painter.");
  for (int y = box.top(); y <= box.bottom(); ++y)
    for (int x = box.left(); x <= box.right(); ++x) visit(x, y);
}
}  // namespace

AMPaintStroke::AMPaintStroke(const otam::Mesh &screen,
                             const otam::PaintLayout &layout, bool perspective,
                             Tool tool, QColor color, bool lock,
                             double hardness, bool lockAlpha)
    : m_mesh(screen)
    , m_layout(layout)
    , m_perspective(perspective)
    , m_tool(tool)
    , m_color(color)
    , m_lock(lock)
    , m_hardness(tool == Tool::Brush && std::isfinite(hardness)
                     ? std::clamp(hardness, 0., 1.)
                     : 1.)
    , m_lockAlpha(tool == Tool::Brush && lockAlpha) {
  const int n = layout.resolution;
  if (n < 64 || n > 4096 || n % 64)
    throw std::runtime_error("Invalid paint surface size.");
  m_tiles.resize(n * n / (64 * 64));
}

bool AMPaintStroke::hits(const otam::Mesh &screen, QPointF point) {
  return pick(screen, point).face != nullptr;
}

QRegion AMPaintStroke::takeDirty() {
  QRegion result;
  const int side = m_layout.resolution / 64;
  for (int i = 0; i < int(m_tiles.size()); ++i) {
    auto &tile = m_tiles[i];
    if (!tile || !tile->dirty) continue;
    result += QRect(i % side * 64, i / side * 64, 64, 64);
    tile->dirty = false;
  }
  return result;
}

// Composite against the pre-stroke value only at the greatest coverage.
// Repeated events on the same pixel must not build up paint or erasure.
bool AMPaintStroke::write(QImage &pixels, int x, int y, double opacity) {
  const bool erase = m_tool == Tool::Eraser;
  const int alpha  = qRound(opacity * (erase ? 255 : m_color.alpha()));
  if (!alpha || x < 0 || y < 0 || x >= pixels.width() || y >= pixels.height())
    return false;
  // Skip transparent texels before allocating coverage or detaching pixels.
  if (m_lockAlpha && !qAlpha(pixels.pixel(x, y))) return false;
  auto &tile = m_tiles[(y / 64) * (pixels.width() / 64) + x / 64];
  if (!tile) tile = std::make_unique<Tile>();
  const int i = (y % 64) * 64 + x % 64;
  if (alpha <= tile->coverage[i]) return false;
  auto &dst = reinterpret_cast<QRgb *>(pixels.scanLine(y))[x];
  if (!tile->coverage[i]) tile->original[i] = dst;
  tile->coverage[i] = uchar(alpha);
  const auto old    = tile->original[i];
  // Lock Alpha uses source-atop. Premultiply the new color by the original
  // paint alpha and round only once, even for very faint paint.
  const int dstWeight = (255 - alpha) * 255;
  const int srcWeight = alpha * (erase ? 0 : (m_lockAlpha ? qAlpha(old) : 255));
  auto blend          = [&](int a, int b) {
    constexpr int scale = 255 * 255;
    return (a * dstWeight + b * srcWeight + scale / 2) / scale;
  };
  const auto next = qRgba(
      blend(qRed(old), m_color.red()), blend(qGreen(old), m_color.green()),
      blend(qBlue(old), m_color.blue()), blend(qAlpha(old), 255));
  if (next == dst) return false;
  dst         = next;
  tile->dirty = true;
  return true;
}

bool AMPaintStroke::add(QImage &pixels, QPointF point, double diameter,
                        double opacity) {
  const auto size = m_layout.resolution;
  if (!valid(point) || !std::isfinite(diameter) || !std::isfinite(opacity) ||
      pixels.format() != QImage::Format_ARGB32_Premultiplied ||
      pixels.size() != QSize(size, size))
    return false;
  const double radius = std::clamp(diameter * .5, .71, 512.);
  // Match FullColorBrushTool::applyClassicToonzBrushSettings. Scale the
  // opacity once, including the texel directly under the cursor.
  const double h2       = m_hardness * m_hardness;
  const double hardness = .5 + .5 * h2;
  opacity               = std::clamp(opacity, 0., 1.) * (.9 + .1 * h2);
  qint64 budget       = 96000000;
  bool changed        = false;
  if (!m_pressed) {
    m_pressed        = true;
    const auto *face = pick(m_mesh, point).face;
    if (!face) return false;
    m_patch   = int(face->patch);
    m_last    = point;
    m_radius  = radius;
    m_opacity = opacity;
    if (m_tool == Tool::Fill) {
      const auto &corners = m_layout.islands.at(m_patch).uv;
      const auto uv       = [&](size_t i) {
        return otam::Vec3{{corners[i][0] * size, corners[i][1] * size, 0}};
      };
      for (size_t i = 2; i < corners.size(); ++i) {
        const Points tri{{uv(0), uv(i - 1), uv(i)}};
        scan(bounds(tri, pixels.rect()), budget, [&](int x, int y) {
          if (barycentric(tri, x + .5, y + .5).inside())
            changed |= write(pixels, x, y, opacity);
        });
      }
      return changed;
    }
  } else if (m_patch < 0 || m_tool == Tool::Fill)
    return false;

  const auto seed = [&](const Face &f, QPointF p, double power) {
    auto w = barycentric(f.vertices, p.x(), p.y());
    if (m_perspective) w = w.project(f.vertices, false);
    const auto uv  = otam::atlasUV(m_layout, f);
    const double u = w.sample(uv, 0), v = w.sample(uv, 1);
    if (u >= 0 && u < 1 && v >= 0 && v < 1)
      changed |= write(pixels, int(u * size), int(v * size), power);
  };
  const auto delta    = point - m_last;
  const double length = QPointF::dotProduct(delta, delta);
  // The classic round dab in mypainthelpers.hpp uses two linear ramps
  // in squared distance. Apply them in screen space before UV projection.
  const auto dab = [&](QPointF offset, double r, double power) {
    const double d2 = QPointF::dotProduct(offset, offset);
    if (d2 > r * r) return 0.;
    if (hardness == 1.) return power;
    const double d = d2 / (r * r);
    return power * (d < hardness ? 1. - d * (1. - hardness) / hardness
                                 : (1. - d) * hardness / (1. - hardness));
  };
  const auto coverage = [&](QPointF p) {
    const auto offset = p - m_last;
    const double t =
        length ? std::clamp(QPointF::dotProduct(offset, delta) / length, 0., 1.)
               : 1.;
    const double power =
        dab(offset - delta * t, m_radius + t * (radius - m_radius),
            m_opacity + t * (opacity - m_opacity));
    // A sudden pressure increase during a tiny move still deposits the
    // entire circular dab, including the half behind the cursor.
    return std::max(power, dab(p - point, radius, opacity));
  };
  // Bound scratch memory even for long drags. Depth includes all faces
  // when locked, so a different patch can still obscure the starting one.
  const int steps = int(std::sqrt(length) / 512) + 1;
  if (steps > 64)
    throw std::runtime_error("Patch Painter stroke exceeds the Viewer.");
  for (int step = 0; step < steps; ++step) {
    const auto a   = m_last + delta * (double(step) / steps),
               b   = m_last + delta * (double(step + 1) / steps);
    const double r = std::max(radius, m_radius);
    const auto box =
        QRectF(a, b).normalized().adjusted(-r, -r, r, r).toAlignedRect();
    std::vector<Hit> depth(size_t(box.width()) * box.height());
    const auto hit = [&](int x, int y) -> Hit & {
      return depth[(y - box.top()) * box.width() + x - box.left()];
    };
    std::vector<const Face *> faces;
    Hit center;
    for (const auto &f : m_mesh.triangles) {
      if (!(f.opacity > 0)) continue;
      const auto clip = bounds(f.vertices, box);
      if (clip.isEmpty()) continue;
      if (step + 1 == steps) center.test(f, point.x(), point.y());
      faces.push_back(&f);
      scan(clip, budget,
           [&](int x, int y) { hit(x, y).test(f, x + .5, y + .5); });
    }
    // At high zoom, a small dot can fall between texture pixel centers.
    // Seed the actual texel sampled by the Viewer under each brush pixel.
    if (center.face && (!m_lock || int(center.face->patch) == m_patch))
      seed(*center.face, point, opacity);
    std::vector<bool> visiblePatch(m_layout.islands.size());
    scan(box, budget, [&](int x, int y) {
      const auto *f = hit(x, y).face;
      if (!f || (m_lock && int(f->patch) != m_patch)) return;
      visiblePatch.at(f->patch) = true;
      const auto power          = coverage(QPointF(x + .5, y + .5));
      if (power) seed(*f, QPointF(x + .5, y + .5), power);
    });
    // Inverse-map texel centers as well. Otherwise a dense texture would
    // reveal a dotted grid when viewed more closely or from a new angle.
    for (const auto *f : faces) {
      if (!visiblePatch.at(f->patch)) continue;
      const auto uv = otam::atlasUV(m_layout, *f);
      Points tri{};
      for (int i = 0; i < 3; ++i)
        tri[i] = {{uv[i][0] * size, uv[i][1] * size, 0}};
      const auto &v = f->vertices;
      scan(textureBounds(*f, tri, box, m_perspective, size), budget,
           [&](int x, int y) {
             auto w = barycentric(tri, x + .5, y + .5);
             if (!w.inside()) return;
             if (m_perspective) w = w.project(v, true);
             const QPointF p(w.sample(v, 0), w.sample(v, 1));
             if (!valid(p)) return;
             const int sx = int(std::floor(p.x())), sy = int(std::floor(p.y()));
             if (!box.contains(sx, sy)) return;
             const auto power = coverage(p);
             if (!power) return;
             const auto *front = hit(sx, sy).face;
             // A seam texel projects onto the shared edge. Its nearest
             // pixel center can lie on the adjacent patch or in empty space.
             if (!front || front->patch != f->patch) {
               const auto visible = [&](int i, int j) {
                 if (!box.contains(i, j)) return false;
                 const auto *face = hit(i, j).face;
                 return face && face->patch == f->patch;
               };
               if (!visible(sx - 1, sy) && !visible(sx + 1, sy) &&
                   !visible(sx, sy - 1) && !visible(sx, sy + 1))
                 return;
             }
             if (front && front != f) {
               const auto &other = front->vertices;
               const auto test   = barycentric(other, p.x(), p.y());
               if (test.inside() &&
                   test.sample(other, 2) > w.sample(v, 2) + 1e-9)
                 return;
             }
             changed |= write(pixels, x, y, power);
           });
    }
  }
  m_last    = point;
  m_radius  = radius;
  m_opacity = opacity;
  return changed;
}
