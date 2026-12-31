#pragma once

#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QSaveFile>
#include <QSizeF>
#include <algorithm>

namespace OrbitStill {

// Express the output rectangle in physical Viewer pixels. Changing the
// aspect ratio reveals extra scene area without cropping or stretching it.
inline QSizeF extent(QSize viewport, QSize output) {
  if (viewport.isEmpty() || output.isEmpty()) return {};
  const double scale = std::max(double(viewport.width()) / output.width(),
                                double(viewport.height()) / output.height());
  return QSizeF(output) * scale;
}

// Resolve the final PNG name before asking about overwriting an existing file.
inline QString pngPath(QString path) {
  if (path.isEmpty()) return {};
  if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".png");
  const QFileInfo file(path);
  if (file.isSymLink() || file.isDir() ||
      file.suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive))
    return {};
  return file.absoluteFilePath();
}

// Reject blank captures before adding an opaque background.
inline bool hasArtwork(const QImage &image) {
  if (image.format() != QImage::Format_ARGB32_Premultiplied) return false;
  for (int y = 0; y < image.height(); ++y) {
    const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x)
      if (qAlpha(row[x])) return true;
  }
  return false;
}

inline bool save(const QString &path, QImage image, const QColor &background) {
  if (image.isNull() || path.isEmpty()) return false;
  if (background.alpha()) {
    QPainter painter(&image);
    if (!painter.isActive()) return false;
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
    painter.fillRect(image.rect(), background);
  }
  // Qt's PNG writer converts premultiplied pixels to straight alpha. A failed
  // encode or disk write must leave any previous image intact.
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") &&
         file.commit();
}

}  // namespace OrbitStill
