#pragma once

#include <QImage>
#include <QRegion>
#include <stdexcept>

// Store a reversible difference only for touched texture tiles. In particular
// a small dab should not compress two full 4K images on every pen release.
class AMPaintDelta {
  QRegion m_region;
  QByteArray m_delta;
  int m_bytes = 0;
  QSize m_size;

public:
  AMPaintDelta(const QImage &before, const QImage &after, const QRegion &dirty)
      : m_region(dirty.intersected(after.rect())), m_size(after.size()) {
    if (m_region.isEmpty() ||
        after.format() != QImage::Format_ARGB32_Premultiplied ||
        (!before.isNull() &&
         (before.size() != m_size || before.format() != after.format())))
      throw std::runtime_error("Invalid paint history region.");
    for (const auto &r : m_region) m_bytes += 4 * r.width() * r.height();
    QByteArray bytes(m_bytes, Qt::Uninitialized);
    auto *out = bytes.data();
    for (const auto &r : m_region)
      for (int y = r.top(); y <= r.bottom(); ++y) {
        const auto *a = before.isNull() ? nullptr : before.constScanLine(y);
        const auto *b = after.constScanLine(y);
        for (int x = 4 * r.left(); x < 4 * (r.right() + 1); ++x)
          *out++ = char(b[x] ^ (a ? a[x] : 0));
      }
    m_delta = qCompress(bytes, 1);
    if (m_delta.isEmpty())
      throw std::runtime_error("Could not store paint undo.");
  }

  QImage toggle(const QImage &current) const {
    QImage result = current.isNull()
                        ? QImage(m_size, QImage::Format_ARGB32_Premultiplied)
                        : current.copy();
    if (current.isNull()) result.fill(Qt::transparent);
    const auto bytes = qUncompress(m_delta);
    if (result.size() != m_size ||
        result.format() != QImage::Format_ARGB32_Premultiplied ||
        bytes.size() != m_bytes)
      throw std::runtime_error("Could not restore paint undo.");
    const auto *in = bytes.constData();
    for (const auto &r : m_region)
      for (int y = r.top(); y <= r.bottom(); ++y) {
        auto *row = result.scanLine(y);
        for (int x = 4 * r.left(); x < 4 * (r.right() + 1); ++x)
          row[x] ^= uchar(*in++);
      }
    return result;
  }
  int size() const {
    return int(m_delta.size() + m_region.rectCount() * sizeof(QRect));
  }
};
