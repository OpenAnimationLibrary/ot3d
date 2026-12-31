#include "ampaintdialog.h"

#include "amdecalcoverage.h"
#include "ampaintsurface.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace {
constexpr int side     = 448;
constexpr int tileSide = 64;
using Vertices         = std::array<otam::Vec3, 3>;

// Each visible pixel has one nearest sample for display, and a list of
// all texture pixels projecting into it. The reverse mapping avoids holes
// when the texture is much larger than the model on screen.
struct Hit {
  int texel = -1, patch = -1, first = -1;
  QRgb base       = 0;
  double depth    = -std::numeric_limits<double>::infinity();
  double minDepth = 0;
};

// Both projections are orthographic. Walk pixel centers and provide the
// same interpolation for position, depth and shading in either direction.
template <typename Visit>
void raster(const Vertices &a, int size, double &budget, Visit visit) {
  const auto cross = [&](int i, int j, double x, double y) {
    return (a[j][0] - a[i][0]) * (y - a[i][1]) -
           (a[j][1] - a[i][1]) * (x - a[i][0]);
  };
  const double area = cross(0, 1, a[2][0], a[2][1]);
  if (std::abs(area) < 1e-10) return;
  const auto bounds = [&](int k) {
    const auto r = std::minmax({a[0][k], a[1][k], a[2][k]});
    return std::make_pair(std::max(0, int(r.first)),
                          std::min(size - 1, int(r.second)));
  };
  const auto x = bounds(0), y = bounds(1);
  budget -= double(x.second - x.first + 1) * (y.second - y.first + 1);
  if (budget < 0)
    throw std::runtime_error("Projection too dense for Patch Painter.");
  for (int j = y.first; j <= y.second; ++j)
    for (int i = x.first; i <= x.second; ++i) {
      const double u = cross(1, 2, i + .5, j + .5) / area;
      const double v = cross(2, 0, i + .5, j + .5) / area;
      const double w = 1 - u - v;
      if (std::min({u, v, w}) < -1e-9) continue;
      const auto value = [&](const Vertices &b, int k) {
        return u * b[0][k] + v * b[1][k] + w * b[2][k];
      };
      visit(j * size + i, value);
    }
}

struct SavedTile {
  int x, y;
  QImage pixels;
};
using Stroke = std::vector<SavedTile>;

class PaintCanvas final : public QWidget {
  const otam::Mesh &m_mesh;
  const otam::PaintLayout &m_layout;
  const int m_size;
  QImage m_image;
  std::vector<Hit> m_hits;
  std::vector<int> m_next;
  std::vector<bool> m_saved;
  std::deque<Stroke> m_undo, m_redo;
  Stroke m_stroke;
  std::size_t m_tiles = 0;
  int m_start         = -1;
  QPointF m_last;
  QLabel *m_atlas;
  QImage m_grid;
  QString m_notice;
  QPushButton *m_back, *m_forward;

  QRect modelRect() const {
    const int d = std::min(width(), height());
    return QRect((width() - d) / 2, (height() - d) / 2, d, d);
  }

  QPointF toModel(const QPointF &p) const {
    const auto r = modelRect();
    return (p - r.topLeft()) * (double(side) / r.width());
  }

  void write(int index, QRgb color) {
    auto *pixels = reinterpret_cast<QRgb *>(m_image.bits());
    if (pixels[index] == color) return;
    const int x    = index % m_size / tileSide * tileSide,
              y    = index / m_size / tileSide * tileSide;
    const int tile = (y * m_size + x * tileSide) / (tileSide * tileSide);
    if (!m_saved[tile]) {
      auto copy = m_image.copy(x, y, tileSide, tileSide);
      if (copy.isNull()) return;
      m_stroke.push_back({x, y, std::move(copy)});
      m_saved[tile] = true;
    }
    pixels[index] = color;
  }

  void refresh() {
    m_back->setEnabled(m_start < 0 && !m_undo.empty());
    m_forward->setEnabled(m_start < 0 && !m_redo.empty());
    update();
  }

  void finish() {
    if (m_start < 0) return;
    m_start = -1;
    if (!m_stroke.empty()) {
      m_redo.clear();
      m_tiles += m_stroke.size();
      m_undo.push_back(std::move(m_stroke));
      m_stroke.clear();
      // Bound session history to 64 MiB of changed tiles.
      while (m_tiles >
             64 * 1024 * 1024 / (tileSide * tileSide * sizeof(QRgb))) {
        m_tiles -= m_undo.front().size();
        m_undo.pop_front();
      }
    }
    refresh();
  }

  void swapStroke(std::deque<Stroke> &from, std::deque<Stroke> &to) {
    if (from.empty() || m_start >= 0) return;
    auto &stroke = from.back();
    if (&from == &m_undo)
      m_tiles -= stroke.size();
    else
      m_tiles += stroke.size();
    for (auto &tile : stroke)
      for (int j = 0; j < tileSide; j++) {
        auto *src = reinterpret_cast<QRgb *>(tile.pixels.scanLine(j));
        auto *dst =
            reinterpret_cast<QRgb *>(m_image.scanLine(tile.y + j)) + tile.x;
        std::swap_ranges(src, src + tileSide, dst);
      }
    to.push_back(std::move(stroke));
    from.pop_back();
    refresh();
  }

  Vertices coords(const otam::Triangle &face) const {
    const auto uv = otam::atlasUV(m_layout, face);
    Vertices texture{};
    for (int i = 0; i < 3; ++i) {
      for (const auto n : uv[i])
        if (!(n >= 0 && n < 1))
          throw std::runtime_error("Invalid paint surface coordinates.");
      texture[i] = {{uv[i][0] * m_size, uv[i][1] * m_size, 0}};
    }
    return texture;
  }

  void project(int angle) {
    const auto rotation = angle == 6 ? otam::rotation(22, -35, 0)
                          : angle < 4
                              ? otam::rotation(0, -90 * angle, 0)
                              : otam::rotation(angle == 4 ? 90 : -90, 0, 0);
    auto model          = otam::transformed(m_mesh, rotation);
    double x0 = std::numeric_limits<double>::max(), y0 = x0, x1 = -x0, y1 = -x0;
    for (const auto &face : model.triangles)
      for (const auto &v : face.vertices) {
        x0 = std::min(x0, v[0]);
        x1 = std::max(x1, v[0]);
        y0 = std::min(y0, v[1]);
        y1 = std::max(y1, v[1]);
      }
    const double span = std::max(x1 - x0, y1 - y0);
    if (!(span > 0)) return;
    const double scale = (side - 32) / span;
    double budget      = 96000000;
    for (auto &face : model.triangles) {
      for (auto &v : face.vertices) {
        v[0] = side * .5 + scale * (v[0] - (x0 + x1) * .5);
        v[1] = side * .5 - scale * (v[1] - (y0 + y1) * .5);
        if (!(v[0] >= 0 && v[0] < side && v[1] >= 0 && v[1] < side))
          throw std::runtime_error("Invalid model projection.");
      }
      const auto uv       = coords(face);
      const auto &p       = face.vertices;
      const auto minDepth = std::min({p[0][2], p[1][2], p[2][2]});
      raster(p, side, budget, [&](int i, auto value) {
        auto &hit    = m_hits[i];
        const auto z = value(p, 2);
        if (z < hit.depth) return;
        const int x = int(value(uv, 0)), y = int(value(uv, 1));
        if (x < 0 || x >= m_size || y < 0 || y >= m_size) return;
        // Neutral two-sided preview light. The actual paint stays unlit.
        double light = 1;
        if (face.hasNormals) {
          const auto &n = face.normals;
          light = .58 + .52 * std::abs(-.3 * value(n, 0) + .4 * value(n, 1) +
                                       .866 * value(n, 2));
        }
        const auto channel = [&](int k) {
          return std::clamp(face.color[k] * light, 0., 1.);
        };
        const auto base = QColor::fromRgbF(channel(0), channel(1), channel(2));
        hit = {y * m_size + x, int(face.patch), -1, base.rgb(), z, minDepth};
      });
    }
    for (const auto &face : model.triangles) {
      raster(coords(face), m_size, budget, [&](int index, auto value) {
        if (m_next[index] != -2) return;
        const auto &p = face.vertices;
        const int x = int(value(p, 0)), y = int(value(p, 1));
        if (x < 0 || x >= side || y < 0 || y >= side) return;
        auto &hit = m_hits[y * side + x];
        // A folded patch can also hide another part of itself.
        if (hit.patch != int(face.patch) ||
            value(p, 2) < hit.minDepth - span * 1e-9)
          return;
        m_next[index] = hit.first;
        hit.first     = index;
      });
    }
  }

  // Full-patch fill acts on the authored island, including the parts that
  // are hidden in this view. Adjacent packed islands keep their own pixels.
  void fill() {
    const auto &island = m_layout.islands[m_start];
    const auto point   = [&](int i) {
      return otam::Vec3{
          {island.uv[i][0] * m_size, island.uv[i][1] * m_size, 0}};
    };
    double budget = 96000000;
    for (int i = 2; i < int(island.uv.size()); ++i)
      raster(
          {point(0), point(i - 1), point(i)}, m_size, budget,
          [&](int index, auto) { write(index, tool == 2 ? color.rgb() : 0); });
  }

  void line(const QPointF &end) {
    // A 1 px tap right at a grid corner still covers the nearest center.
    const double r = std::max(.71, diameter * .5 * side / modelRect().width());
    const auto delta  = end - m_last;
    const auto length = QPointF::dotProduct(delta, delta);
    const auto box    = QRectF(m_last, end)
                         .normalized()
                         .adjusted(-r, -r, r, r)
                         .toAlignedRect()
                         .intersected(QRect(0, 0, side, side));
    const auto ink = tool == 0 ? color.rgb() : 0;
    for (int y = box.top(); y <= box.bottom(); ++y)
      for (int x = box.left(); x <= box.right(); ++x) {
        const auto &hit = m_hits[y * side + x];
        if (hit.patch < 0 || (locked && hit.patch != m_start)) continue;
        const auto p = QPointF(x + .5, y + .5) - m_last;
        const double t =
            length ? std::clamp(QPointF::dotProduct(p, delta) / length, 0., 1.)
                   : 0.;
        const auto d = p - delta * t;
        if (QPointF::dotProduct(d, d) > r * r) continue;
        write(hit.texel, ink);
        for (int i = hit.first; i >= 0; i = m_next[i]) write(i, ink);
      }
    m_last = end;
    update();
  }

protected:
  void mousePressEvent(QMouseEvent *e) override {
    if (e->button() != Qt::LeftButton || m_start >= 0 ||
        !modelRect().contains(e->pos()))
      return;
    m_last      = toModel(e->localPos());
    const int x = int(m_last.x()), y = int(m_last.y());
    if (x < 0 || x >= side || y < 0 || y >= side) return;
    m_start = m_hits[y * side + x].patch;
    if (m_start < 0) return;
    std::fill(m_saved.begin(), m_saved.end(), false);
    if (tool >= 2)
      fill();
    else
      line(m_last);
    refresh();
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    if (!(e->buttons() & Qt::LeftButton))
      finish();
    else if (m_start >= 0 && tool < 2)
      line(toModel(e->localPos()));
  }
  void mouseReleaseEvent(QMouseEvent *e) override {
    if (m_start < 0 || e->button() != Qt::LeftButton) return;
    if (tool < 2) line(toModel(e->localPos()));
    finish();
  }
  void paintEvent(QPaintEvent *) override {
    const auto *pixels = reinterpret_cast<const QRgb *>(m_image.constBits());
    QImage preview(side, side, QImage::Format_RGB32);
    auto *out             = reinterpret_cast<QRgb *>(preview.bits());
    const QRgb background = palette().base().color().rgb();
    for (const auto &hit : m_hits)
      *out++ = hit.texel < 0 ? background : hit.base;
    QImage ink(side, side, QImage::Format_ARGB32_Premultiplied);
    auto *layer = reinterpret_cast<QRgb *>(ink.bits());
    for (const auto &hit : m_hits)
      *layer++ = hit.texel < 0 ? 0 : pixels[hit.texel];
    QPainter(&preview).drawImage(0, 0, ink);
    QPainter painter(this);
    painter.fillRect(rect(), palette().base());
    painter.drawImage(modelRect(), preview);
    if (!m_notice.isEmpty()) {
      painter.setPen(palette().text().color());
      painter.drawText(rect().adjusted(12, 12, -12, -12),
                       Qt::AlignCenter | Qt::TextWordWrap, m_notice);
    }
    QImage atlas = m_grid;
    QPainter brush(&atlas);
    brush.drawImage(atlas.rect(), m_image);
    brush.end();
    m_atlas->setPixmap(QPixmap::fromImage(atlas));
  }

public:
  int tool = 0, diameter = 12;
  bool locked = false;
  QColor color;

  PaintCanvas(const otam::Mesh &mesh, const otam::PaintLayout &layout,
              const QImage &image, QLabel *atlas, QPushButton *back,
              QPushButton *forward)
      : m_mesh(mesh)
      , m_layout(layout)
      , m_size(layout.resolution)
      , m_image(image.copy())
      , m_hits(side * side)
      , m_next(m_size * m_size, -2)
      , m_saved(m_size * m_size / (tileSide * tileSide))
      , m_atlas(atlas)
      , m_grid(208, 208, QImage::Format_RGB32)
      , m_back(back)
      , m_forward(forward) {
    if (m_image.isNull())
      throw std::runtime_error("Could not allocate paint layer.");
    setObjectName("AMModelPaintCanvas");
    setAccessibleName(QObject::tr("Model painting canvas"));
    setCursor(Qt::CrossCursor);
    setMinimumSize(240, 240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_grid.fill(palette().base().color());
    QPainter p(&m_grid);
    p.setPen(palette().mid().color());
    for (const auto &island : layout.islands) {
      QPolygonF poly;
      for (const auto &uv : island.uv)
        poly << QPointF(m_grid.width() * uv[0], m_grid.height() * uv[1]);
      p.drawPolygon(poly);
    }
    p.end();
    connect(back, &QPushButton::clicked, this,
            [this] { swapStroke(m_undo, m_redo); });
    connect(forward, &QPushButton::clicked, this,
            [this] { swapStroke(m_redo, m_undo); });
    changeView(0);
    refresh();
  }
  QSize sizeHint() const override { return QSize(side, side); }
  bool save(QImage &target) {
    finish();
    if (m_image == target) return false;
    target = m_image;
    return true;
  }
  // Each v1 quad is an axis-aligned rectangle with its corner UVs on
  // texel centers. Walk it once, independent of the current projection, so
  // hidden faces are included and translucent art never doubles on a seam.
  void stamp(const otam::DecalStamp &stamp, const QImage &art) {
    if (stamp.quads.empty() || art.isNull() ||
        art.format() != QImage::Format_ARGB32_Premultiplied)
      return;
    finish();
    m_start = int(stamp.quads.front().patch);
    std::fill(m_saved.begin(), m_saved.end(), false);
    for (const auto &quad : stamp.quads) {
      if (quad.patch >= m_layout.islands.size()) continue;
      const auto &uv = m_layout.islands[quad.patch].uv;
      if (uv.size() != 4) continue;
      const int x0 = int(uv[0][0] * m_size), y0 = int(uv[0][1] * m_size);
      const int x1 = int(uv[2][0] * m_size), y1 = int(uv[2][1] * m_size);
      if (x0 < 0 || y0 < 0 || x1 >= m_size || y1 >= m_size || x0 >= x1 ||
          y0 >= y1)
        continue;
      for (int y = y0; y <= y1; ++y) {
        const auto *row =
            reinterpret_cast<const QRgb *>(m_image.constScanLine(y));
        for (int x = x0; x <= x1; ++x) {
          const auto pos = quad.sample(double(x - x0) / (x1 - x0),
                                       double(y - y0) / (y1 - y0));
          // Cubic evaluation can put a boundary a few ulps outside the
          // image. Keep exact edges filled while clipping off-image art.
          constexpr double epsilon = 1e-10;
          if (!(pos[0] >= -epsilon && pos[0] <= 1 + epsilon &&
                pos[1] >= -epsilon && pos[1] <= 1 + epsilon))
            continue;
          const auto src = art.pixel(
              std::clamp(int(pos[0] * art.width()), 0, art.width() - 1),
              std::clamp(int(pos[1] * art.height()), 0, art.height() - 1));
          if (!qAlpha(src)) continue;
          const auto dst   = row[x];
          const auto blend = [&](int a, int b) {
            return a + (b * (255 - qAlpha(src)) + 127) / 255;
          };
          write(y * m_size + x, qRgba(blend(qRed(src), qRed(dst)),
                                      blend(qGreen(src), qGreen(dst)),
                                      blend(qBlue(src), qBlue(dst)),
                                      blend(qAlpha(src), qAlpha(dst))));
        }
      }
    }
    finish();
  }
  void changeView(int i) {
    finish();
    m_notice.clear();
    std::fill(m_hits.begin(), m_hits.end(), Hit{});
    std::fill(m_next.begin(), m_next.end(), -2);
    try {
      project(i);
      if (std::none_of(m_hits.begin(), m_hits.end(),
                       [](const Hit &h) { return h.patch >= 0; }))
        m_notice = QObject::tr("No visible patches. Choose another view.");
    } catch (const std::exception &e) {
      std::fill(m_hits.begin(), m_hits.end(), Hit{});
      m_notice = QObject::tr("Cannot paint this view. %1")
                     .arg(QString::fromUtf8(e.what()));
    }
    setAccessibleDescription(m_notice);
    update();
  }
};
}  // namespace

bool editAMPaintSurface(QWidget *parent, const otam::Mesh &mesh,
                        const otam::PaintLayout &layout, QImage &pixels,
                        QColor initialColor, const otam::Document *document,
                        bool *showSolid,
                        const std::function<QImage()> &decalArtwork) {
  if (pixels.size() != QSize(layout.resolution, layout.resolution) ||
      pixels.format() != QImage::Format_ARGB32_Premultiplied ||
      (layout.resolution != 1024 && layout.resolution != 2048 &&
       layout.resolution != 4096))
    return false;
  QDialog dialog(parent);
  dialog.setWindowTitle(QObject::tr("Patch Painter"));
  auto *grid = new QGridLayout(&dialog);
  for (int i = 0; i < 3; ++i) grid->setColumnStretch(i, 1);
  auto *tool = new QComboBox;
  tool->setObjectName("AMPaintTool");
  tool->setAccessibleName(QObject::tr("Painting tool"));
  tool->setToolTip(QObject::tr(
      "Brush and Eraser affect visible areas. Patch Fill and Clear Patch "
      "affect the entire patch, including hidden areas."));
  tool->addItems({QObject::tr("Brush"), QObject::tr("Eraser"),
                  QObject::tr("Patch Fill"), QObject::tr("Clear Patch")});
  auto *view = new QComboBox;
  view->setObjectName("AMPaintView");
  view->setAccessibleName(QObject::tr("Model view"));
  view->setToolTip(QObject::tr(
      "Choose which side to paint without moving the model in the scene."));
  view->addItems({QObject::tr("Front"), QObject::tr("Right"),
                  QObject::tr("Back"), QObject::tr("Left"), QObject::tr("Top"),
                  QObject::tr("Bottom"), QObject::tr("Oblique")});
  auto *size = new QSpinBox;
  size->setObjectName("AMPaintSize");
  size->setAccessibleName(QObject::tr("Brush and eraser size"));
  size->setToolTip(QObject::tr(
      "Set the brush or eraser diameter in pixels on the painting canvas."));
  size->setRange(1, 128);
  size->setSuffix(QObject::tr(" px"));
  size->setValue(12);
  auto *color = new QPushButton(QObject::tr("Color..."));
  auto *lock  = new QCheckBox(QObject::tr("Lock to starting patch"));
  lock->setObjectName("AMPaintLock");
  auto *back    = new QPushButton(QObject::tr("Undo"));
  auto *forward = new QPushButton(QObject::tr("Redo"));
  back->setObjectName("AMPaintUndo");
  forward->setObjectName("AMPaintRedo");
  back->setShortcut(QKeySequence::Undo);
  forward->setShortcut(QKeySequence::Redo);
  auto *atlas = new QLabel;
  atlas->setObjectName("AMPaintTexture");
  atlas->setAccessibleName(QObject::tr("Painted texture preview"));
  atlas->setFixedSize(208, 208);
  auto *canvas = new PaintCanvas(mesh, layout, pixels, atlas, back, forward);
  const auto syncColor = [&](QColor c) {
    canvas->color = c;
    color->setAccessibleDescription(
        QObject::tr("Current color %1").arg(c.name()));
    QPixmap sample(26, 20);
    sample.fill(c);
    color->setIconSize(sample.size());
    color->setIcon(QIcon(sample));
  };
  syncColor(initialColor.isValid() ? QColor(initialColor.rgb())
                                   : QColor(Qt::black));
  QObject::connect(color, &QPushButton::clicked, &dialog, [&] {
    const auto c = QColorDialog::getColor(canvas->color, &dialog,
                                          QObject::tr("Paint Color"));
    if (c.isValid()) syncColor(c);
  });
  QObject::connect(tool, qOverload<int>(&QComboBox::currentIndexChanged),
                   &dialog, [&](int i) {
                     canvas->tool = i;
                     size->setEnabled(i < 2);
                     lock->setEnabled(i < 2);
                     color->setEnabled(i == 0 || i == 2);
                   });
  QObject::connect(view, qOverload<int>(&QComboBox::currentIndexChanged),
                   &dialog, [&](int i) { canvas->changeView(i); });
  QObject::connect(size, qOverload<int>(&QSpinBox::valueChanged), &dialog,
                   [&](int n) { canvas->diameter = n; });
  QObject::connect(lock, &QCheckBox::toggled, &dialog,
                   [&](bool on) { canvas->locked = on; });
  grid->addWidget(view, 0, 0);
  grid->addWidget(tool, 0, 1);
  grid->addWidget(size, 0, 2);
  grid->addWidget(color, 0, 3);
  grid->addWidget(canvas, 1, 0, 6, 3);
  grid->addWidget(
      new QLabel(QObject::tr("Texture (%1 × %1)").arg(layout.resolution)), 1,
      3);
  grid->addWidget(atlas, 2, 3, Qt::AlignCenter);
  grid->addWidget(lock, 3, 3);
  if (document) {
    auto *mapping = new QPushButton(QObject::tr("Mapping..."));
    QObject::connect(mapping, &QPushButton::clicked, &dialog, [&] {
      chooseAMPaintSurface(&dialog, *document, mesh, layout.resolution);
    });
    grid->addWidget(mapping, 4, 3);
  }
  auto *history = new QHBoxLayout;
  history->addWidget(back);
  history->addWidget(forward);
  grid->addLayout(history, 5, 3);
  std::vector<otam::DecalStamp> stamps;
  if (document && decalArtwork) otam::inspectDecalCoverage(*document, &stamps);
  if (!stamps.empty()) {
    auto *picker = new QComboBox;
    picker->setObjectName("AMPaintStamp");
    picker->setAccessibleName(QObject::tr("A:M decal stamp"));
    picker->setToolTip(QObject::tr(
        "Choose a stamp from the model. Only unambiguous four-sided patches "
        "can receive color."));
    picker->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (int i = 0; i < int(stamps.size()); ++i) {
      const auto &stamp = stamps[i];
      picker->addItem(QObject::tr("%1. %2 / %3 (%4 quads, %5 skipped)")
                          .arg(QString::number(i + 1),
                               QString::fromStdString(stamp.decal),
                               QString::fromStdString(stamp.name),
                               QString::number(stamp.quads.size()),
                               QString::number(stamp.skipped)));
    }
    auto *applyStamp = new QPushButton(QObject::tr("Stamp Artwork"));
    applyStamp->setObjectName("AMPaintStampArtwork");
    applyStamp->setToolTip(QObject::tr(
        "Paint the current Decal Manager artwork onto this level, including "
        "hidden patches. The result is shared by all exposures and does not "
        "follow changes to the source."));
    const auto select = [applyStamp, &stamps](int i) {
      applyStamp->setEnabled(i >= 0 && !stamps[i].quads.empty());
    };
    QObject::connect(picker, qOverload<int>(&QComboBox::currentIndexChanged),
                     &dialog, select);
    select(0);
    QObject::connect(applyStamp, &QPushButton::clicked, &dialog, [&, picker] {
      const auto art = decalArtwork();
      if (art.isNull()) {
        QMessageBox::warning(
            &dialog, QObject::tr("Patch Painter"),
            QObject::tr("No complete artwork is available. Check the current "
                        "frame and source layers in Decal Manager."));
        return;
      }
      canvas->stamp(stamps[picker->currentIndex()], art);
    });
    auto *controls = new QVBoxLayout;
    controls->addWidget(picker);
    controls->addWidget(applyStamp);
    grid->addLayout(controls, 6, 3, Qt::AlignTop);
  }
  grid->setRowStretch(6, 1);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
  auto *apply   = buttons->addButton(QObject::tr("Apply Paint"),
                                     QDialogButtonBox::AcceptRole);
  apply->setObjectName("AMPaintApply");
  apply->setDefault(true);
  QCheckBox *solid = nullptr;
  if (showSolid) {
    solid = new QCheckBox(QObject::tr("Turn off 3D Wireframe on Apply"));
    solid->setObjectName("AMPaintShowSolid");
    solid->setChecked(true);
    grid->addWidget(solid, 7, 0, 1, 3);
  }
  grid->addWidget(buttons, 7, 3);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  dialog.resize(704, 536);
  if (dialog.exec() != QDialog::Accepted) return false;
  if (showSolid) *showSolid = solid->isChecked();
  return canvas->save(pixels);
}
