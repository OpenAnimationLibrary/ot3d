#include "modelproxyfx.h"
#include "toonz/amlevelrender.h"
#include "toonz/stage.h"
#include "toonz/tcamera.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "ttile.h"
#include <QUuid>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <list>
#include <mutex>

TDimension modelProxyResolution(const TDimension &camera) {
  if (camera.lx <= 0 || camera.ly <= 0) return {};
  const double scale = std::min(1., 1024. / std::max(camera.lx, camera.ly));
  return TDimension(std::max(1, int(std::round(camera.lx * scale))),
                    std::max(1, int(std::round(camera.ly * scale))));
}

namespace {
// Retain only finished pixels and weak model identities between render jobs.
// In particular, a bounds query must not pin a posed mesh in the cache.
struct ProxyFrame {
  const std::string id = QUuid::createUuid().toString().toStdString();
  std::once_flag once;
  std::atomic<bool> ready{false};
  TRaster32P pixels;
};

struct ProxyRequest {
  std::shared_ptr<ProxyFrame> frame;
  std::once_flag prepare;
  std::function<TRaster32P()> capture;
  TDimension size;
  TAffine pixelToStage;
};

struct Entry {
  NativeModelProxyKey source;
  TDimension size;
  TAffine pixelToStage;
  std::shared_ptr<ProxyFrame> frame;
  std::weak_ptr<ProxyRequest> request;
  int cost;
};

// Reserve space before scheduling the work. Clones, tiles and concurrent
// renders share the same first capture. Eviction never invalidates a job.
class ProxyCache {
  std::mutex m_mutex;
  std::list<Entry> m_recent;
  int m_bytes = 0;

public:
  std::shared_ptr<ProxyRequest> get(TXsheet *sheet, int column, double frame,
                                    bool preview) {
    auto source = nativeModelProxyKey(sheet, column, frame, preview);
    if (source.geometry.expired()) return {};
    auto *tree       = sheet->getStageObjectTree();
    const auto id    = preview ? tree->getCurrentPreviewCameraId()
                               : tree->getCurrentCameraId();
    auto *camera     = sheet->getStageObject(id)->getCamera();
    const auto field = camera->getSize();
    const auto size  = modelProxyResolution(camera->getRes());
    if (size.lx <= 0 || size.ly <= 0 || !(field.lx > 0 && field.ly > 0))
      return {};
    const auto &a        = source.camera.imageToStage;
    const auto placement = TAffine(a[0], a[1], a[3], a[4], a[5], a[7]) *
                           TScale(Stage::inch * field.lx / size.lx,
                                  Stage::inch * field.ly / size.ly);
    auto request = acquire(std::move(source), size, placement);
    // Keep scene evaluation out of the shared cache lock. A previous
    // bounds-only request can have expired without producing any pixels.
    std::call_once(request->prepare, [&] {
      if (!request->frame->ready)
        request->capture =
            prepareNativeModelProxy(sheet, column, frame, preview, size);
    });
    return request;
  }

private:
  std::shared_ptr<ProxyRequest> acquire(NativeModelProxyKey source,
                                        TDimension size,
                                        const TAffine &placement) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it =
        std::find_if(m_recent.begin(), m_recent.end(), [&](const Entry &e) {
          return e.size == size && e.pixelToStage == placement &&
                 e.source == source;
        });
    if (it != m_recent.end()) {
      m_recent.splice(m_recent.begin(), m_recent, it);
      if (auto live = it->request.lock()) return live;
    } else {
      const int cost = std::max(65536, size.lx * size.ly * 4);
      m_recent.push_front({std::move(source),
                           size,
                           placement,
                           std::make_shared<ProxyFrame>(),
                           {},
                           cost});
      m_bytes += cost;
      while (m_bytes > 128 * 1024 * 1024) {
        m_bytes -= m_recent.back().cost;
        m_recent.pop_back();
      }
    }
    auto request             = std::make_shared<ProxyRequest>();
    request->frame           = m_recent.front().frame;
    request->size            = size;
    request->pixelToStage    = placement;
    m_recent.front().request = request;
    return request;
  }
};

class ModelProxyFx final : public TRasterFx {
  FX_DECLARATION(ModelProxyFx)
  std::shared_ptr<ProxyRequest> m_request;

public:
  ModelProxyFx() { enableComputeInFloat(true); }
  explicit ModelProxyFx(std::shared_ptr<ProxyRequest> request)
      : ModelProxyFx() {
    m_request = std::move(request);
  }
  TFx *clone(bool recursive = true) const override {
    auto *copy      = static_cast<ModelProxyFx *>(TFx::clone(recursive));
    copy->m_request = m_request;
    return copy;
  }
  std::string getPluginId() const override { return {}; }
  std::string getAlias(double, const TRenderSettings &info) const override {
    return "modelProxy[" + (m_request ? m_request->frame->id : std::string()) +
           "," + info.toString() + "]";
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool doGetBBox(double, TRectD &box, const TRenderSettings &) override {
    if (!m_request) return false;
    const auto size = m_request->size;
    box             = m_request->pixelToStage *
          TRectD(-0.5 * size.lx, -0.5 * size.ly, 0.5 * size.lx, 0.5 * size.ly);
    return !box.isEmpty();
  }
  void doCompute(TTile &tile, double, const TRenderSettings &info) override {
    tile.getRaster()->clear();
    if (!m_request || (info.m_isCanceled && *info.m_isCanceled)) return;
    auto &frame = *m_request->frame;
    try {
      std::call_once(frame.once, [&] {
        if (m_request->capture) frame.pixels = m_request->capture();
        frame.ready        = true;
        m_request->capture = {};
      });
    } catch (const std::exception &ex) {
      throw TException(ex.what());
    }
    if (!frame.pixels || (info.m_isCanceled && *info.m_isCanceled)) return;
    TTile in(frame.pixels,
             TPointD(-0.5 * m_request->size.lx, -0.5 * m_request->size.ly));
    TRenderSettings settings(info);
    settings.m_affine = info.m_affine * m_request->pixelToStage;
    TRasterFx::applyAffine(tile, in, settings);
  }
};
FX_IDENTIFIER_IS_HIDDEN(ModelProxyFx, "modelProxy")
}  // namespace

TRasterFx *makeModelProxyFx(TXsheet *sheet, int column, double frame,
                            bool previewCamera) {
  static ProxyCache cache;
  auto request = cache.get(sheet, column, frame, previewCamera);
  return request ? new ModelProxyFx(std::move(request)) : nullptr;
}
