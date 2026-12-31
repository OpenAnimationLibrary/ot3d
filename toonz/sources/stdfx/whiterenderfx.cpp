#include "stdfx.h"
#include "t3draster.h"
#include "t3dsource.h"
#include "tfxparam.h"
#include "tnotanimatableparam.h"
#include "tparamset.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

class WhiteRenderFx final : public TStandardRasterFx, public T3DRenderSource {
  FX_PLUGIN_DECLARATION(WhiteRenderFx)
  T3DSourcePort m_source;
  TIntEnumParamP m_lighting;
  TPixelParamP m_tint{TPixel32(242, 242, 242)};
  TDoubleParamP m_strength{100.0};

public:
  WhiteRenderFx()
      : m_lighting(new TIntEnumParam(otglb::WhiteRender::Studio, "Studio")) {
    addInputPort("Source", m_source);
    m_lighting->addItem(otglb::WhiteRender::Scene, "Scene Lights");
    m_lighting->addItem(otglb::WhiteRender::Uniform, "Uniform");
    bindParam(this, "lighting", m_lighting);
    bindParam(this, "tint", m_tint);
    m_tint->enableMatte(false);
    bindParam(this, "strength", m_strength);
    m_strength->setValueRange(0.0, 100.0);
    enableComputeInFloat(true);
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderScene(
      double frame, const int *canceled,
      const otglb::LightingRig *lighting                   = nullptr,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::MaterialBindings *materials              = nullptr,
      const otam::InkBindings *ink                         = nullptr,
      const otam::NormalSmoothingStack *downstream = nullptr) const override {
    auto *source = m_source.source();
    if (!source || (canceled && *canceled)) return {};
    const double strength = m_strength->getValue(frame) / 100.0;
    if (!std::isfinite(strength))
      throw std::runtime_error("Invalid White Render strength");
    // The last enabled override on a branch wins. Do not ask a source to
    // allocate surface data for disabled effects or geometry-only queries.
    if (strength <= 0 || (settings && settings->m_flatRender) ||
        TWhiteRenderData::find(settings))
      return source->get3DRenderScene(frame, canceled, lighting, transforms,
                                      settings, materials, ink, downstream);
    otglb::WhiteRender style;
    style.lighting =
        static_cast<otglb::WhiteRender::Lighting>(m_lighting->getValue());
    style.strength          = float(std::min(strength, 1.0));
    const TPixelD tint      = m_tint->getValueD(frame);
    style.tint              = {{otglb::srgbToLinear(float(tint.r)),
                                otglb::srgbToLinear(float(tint.g)),
                                otglb::srgbToLinear(float(tint.b))}};
    TRenderSettings request = settings ? *settings : TRenderSettings();
    request.m_data.push_back(new TWhiteRenderData(style));
    return source->get3DRenderScene(frame, canceled, lighting, transforms,
                                    &request, materials, ink, downstream);
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderGeometry(
      double frame, const int *canceled,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::InkBindings *ink = nullptr) const override {
    auto *source = m_source.source();
    return source && !(canceled && *canceled)
               ? source->get3DRenderGeometry(frame, canceled, transforms,
                                             settings, ink)
               : nullptr;
  }

  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &info) override {
    bbox = TRectD();
    const auto scene =
        get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
    if (!scene || scene->empty()) return false;
    const auto &b = scene->bounds;
    bbox          = TRectD(b[0], b[1], b[2], b[3]);
    return !bbox.isEmpty();
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool tileIsLinear) const override {
    return tileIsLinear;
  }
  int getMemoryRequirement(const TRectD &rect, double,
                           const TRenderSettings &) override {
    if (rect.isEmpty()) return 0;
    const double mb = std::ceil(rect.getLx()) * std::ceil(rect.getLy()) *
                      256.0 / (1024.0 * 1024.0);
    return int(
        std::min<double>(std::numeric_limits<int>::max(), std::ceil(mb)));
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    tile.getRaster()->clear();
    try {
      const auto scene =
          get3DRenderScene(frame, info.m_isCanceled, nullptr, nullptr, &info);
      if (scene && !scene->empty()) ot3d::renderScene(*scene, tile, info);
    } catch (const std::exception &error) {
      throw TException(QString("White Render [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(error.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(WhiteRenderFx, "whiteRenderFx")
