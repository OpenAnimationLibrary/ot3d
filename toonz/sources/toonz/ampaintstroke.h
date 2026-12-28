#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRegion>

#include <memory>
#include <vector>

namespace otam {
struct Mesh;
struct PaintLayout;
}  // namespace otam

// One gesture on a fixed Viewer projection. The mesh and layout must
// outlive the stroke. Camera vertices carry reciprocal depth in Z.
class AMPaintStroke {
public:
  enum class Tool { Brush, Eraser, Fill };
  AMPaintStroke(const otam::Mesh &screen, const otam::PaintLayout &layout,
                bool perspective, Tool tool, QColor color, bool lock,
                double hardness = 1., bool lockAlpha = false);
  static bool hits(const otam::Mesh &screen, QPointF point);
  bool add(QImage &pixels, QPointF point, double diameter, double opacity);
  QRegion takeDirty();

private:
  struct Tile {
    uchar coverage[64 * 64]{};
    QRgb original[64 * 64];
    bool dirty = false;
  };
  const otam::Mesh &m_mesh;
  const otam::PaintLayout &m_layout;
  const bool m_perspective;
  const Tool m_tool;
  const QColor m_color;
  const bool m_lock;
  const double m_hardness;
  const bool m_lockAlpha;
  std::vector<std::unique_ptr<Tile>> m_tiles;
  int m_patch    = -1;
  bool m_pressed = false;
  QPointF m_last;
  double m_radius = 0, m_opacity = 0;
  bool write(QImage &pixels, int x, int y, double opacity);
};
