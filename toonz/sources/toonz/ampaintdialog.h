#pragma once

#include <functional>

class QColor;
class QImage;
class QWidget;
class QRegion;
class TXshAMLevel;
namespace otam {
struct Document;
struct Mesh;
struct PaintLayout;
}  // namespace otam

bool commitAMPaint(TXshAMLevel *level, const QImage &pixels,
                   const QRegion &dirty);
void openAMPaintDialog(QWidget *parent, TXshAMLevel *level);

// Inspect the model and a proposed or saved layout. Zero means no change.
int chooseAMPaintSurface(QWidget *parent, const otam::Document &document,
                         const otam::Mesh &mesh, int savedResolution);

// Work on an isolated raster copy until the artist applies the session.
bool editAMPaintSurface(QWidget *parent, const otam::Mesh &mesh,
                        const otam::PaintLayout &layout, QImage &pixels,
                        QColor initialColor,
                        const otam::Document *document              = nullptr,
                        bool *showSolid                             = nullptr,
                        const std::function<QImage()> &decalArtwork = {});
