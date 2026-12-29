#pragma once

#include "toonz/amlevelrender.h"
#include "toonz/stagevisitor.h"
#include "toonz/stage.h"
#include "toonz/tcamera.h"

#include <QCache>
#include <QPair>
#include <QSize>
#include <algorithm>
#include <cmath>

// One Viewer owns one bounded cache across all columns. Camera pixels are
// independent of Viewer pan, zoom, tablet events and Preview shrink.
class ModelProxyCache {
  struct Entry {
    NativeModelProxyKey source;
    Stage::ModelProxy proxy;
    QSize size;
  };
  QCache<QPair<quint64, int>, Entry> m_frames;

public:
  explicit ModelProxyCache(int maxBytes = 128 * 1024 * 1024)
      : m_frames(maxBytes) {}

  void clear() { m_frames.clear(); }

  template <class Capture>
  Stage::ModelProxy frame(quint64 id, int row,
                          const NativeModelProxyKey &source,
                          const TCamera &camera, const TAffine &cameraAff,
                          Capture capture) {
    const auto res  = camera.getRes();
    const auto size = camera.getSize();
    if (!id || source.geometry.expired() || res.lx <= 0 || res.ly <= 0 ||
        !(size.lx > 0 && size.ly > 0))
      return {};

    const double scale = std::min(1., 1024. / std::max(res.lx, res.ly));
    const QSize pixels(std::max(1, int(std::round(res.lx * scale))),
                       std::max(1, int(std::round(res.ly * scale))));
    const auto placement =
        cameraAff * TScale(Stage::inch * size.lx / pixels.width(),
                           Stage::inch * size.ly / pixels.height());
    if (!std::isfinite(placement.det()) || std::abs(placement.det()) < 1e-12)
      return {};

    const auto key = qMakePair(id, row);
    if (const auto *entry = m_frames.object(key)) {
      if (entry->size == pixels && entry->proxy.pixelToStage == placement &&
          entry->source == source)
        return entry->proxy;
      m_frames.remove(key);
    }
    Stage::ModelProxy proxy{capture(pixels, placement.inv()), placement};
    if (proxy.image) {
      const int cost = pixels.width() * pixels.height() * 4 +
                       int(sizeof(Entry) + source.plasticBones.size() *
                                               sizeof(otam::PlasticBone));
      m_frames.insert(key, new Entry{source, proxy, pixels}, cost);
    }
    return proxy;
  }
};
