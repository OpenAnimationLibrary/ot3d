#include "stdfx.h"
#include "t3draster.h"
#include "t3dsource.h"
#include "tfxparam.h"
#include "tnotanimatableparam.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

class SsaoFx final : public TStandardRasterFx, public T3DRenderSource {
  FX_PLUGIN_DECLARATION(SsaoFx)
  T3DSourcePort m_source;
  TDoubleParamP m_radius{.25}, m_strength{100.}, m_bias{3.5};
  TIntEnumParamP m_quality{1, "Standard (24)"}, m_smoothing{1, "Low"},
      m_output{0, "Combined"};

public:
  SsaoFx() {
    addInputPort("Source", m_source);
    m_quality->addItem(0, "Draft (12)");
    m_quality->addItem(2, "High (48)");
    m_smoothing->addItem(0, "Off");
    m_smoothing->addItem(2, "High");
    m_output->addItem(1, "Visibility Only");
    bindParam(this, "strength", m_strength);
    bindParam(this, "radius", m_radius);
    bindParam(this, "quality", m_quality);
    bindParam(this, "output", m_output);
    bindParam(this, "bias", m_bias);
    bindParam(this, "smoothing", m_smoothing);
    m_strength->setValueRange(0, 100);
    m_radius->setValueRange(0, 10000, .01);
    m_bias->setValueRange(0, 99, .1);
    enableComputeInFloat(true);
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderScene(
      double frame, const int *canceled,
      const otglb::LightingRig *lighting                   = nullptr,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::MaterialBindings *materials              = nullptr,
      const otam::InkBindings *ink                         = nullptr,
      const otam::NormalSmoothingStack *smoothing = nullptr) const override {
    const auto *source = m_source.source();
    if (!source || (canceled && *canceled)) return {};
    auto child = source->get3DRenderScene(frame, canceled, lighting, transforms,
                                          settings, materials, ink, smoothing);
    if (!child || child->empty() || (settings && settings->m_flatRender))
      return child;
    otglb::AmbientOcclusion ao;
    ao.strength       = m_strength->getValue(frame) / 100;
    ao.radius         = m_radius->getValue(frame);
    ao.bias           = m_bias->getValue(frame) / 100;
    ao.taps           = 12 << std::clamp(m_quality->getValue(), 0, 2);
    ao.smoothing      = m_smoothing->getValue();
    ao.visibilityOnly = m_output->getValue() == 1;
    if (!ao.visibilityOnly && (ao.strength == 0 || ao.radius == 0))
      return child;
    // Use a lightweight group so two consumers of the same cached pose can
    // request different looks without copying the projected triangle array.
    auto scene              = std::make_shared<otglb::RenderScene>();
    scene->bounds           = child->bounds;
    scene->linearSampling   = child->linearSampling;
    scene->materialGroups   = child->materialGroups;
    scene->splineGroups     = child->splineGroups;
    scene->worldCenter      = child->worldCenter;
    scene->worldBounds      = child->worldBounds;
    scene->warnings         = child->warnings;
    scene->ambientOcclusion = ao;
    scene->layers.push_back({std::move(child)});
    return scene;
  }

  std::shared_ptr<const otglb::RenderScene> get3DRenderGeometry(
      double frame, const int *canceled,
      const std::vector<otglb::ModelTransform> *transforms = nullptr,
      const TRenderSettings *settings                      = nullptr,
      const otam::InkBindings *ink = nullptr) const override {
    const auto *source = m_source.source();
    if (!source || (canceled && *canceled)) return {};
    return source->get3DRenderGeometry(frame, canceled, transforms, settings,
                                       ink);
  }

  std::string getAlias(double frame,
                       const TRenderSettings &info) const override {
    std::ostringstream out;
    out << TStandardRasterFx::getAlias(frame, info) << std::setprecision(17)
        << ':' << m_radius->getValue(frame) << ':'
        << m_strength->getValue(frame) << ':' << m_bias->getValue(frame);
    return out.str();
  }

  bool doGetBBox(double frame, TRectD &box,
                 const TRenderSettings &info) override {
    box = TRectD();
    const auto scene =
        get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
    if (!scene || scene->empty()) return false;
    const auto &b = scene->bounds;
    box           = TRectD(b[0], b[1], b[2], b[3]);
    return !box.isEmpty();
  }

  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool tileIsLinear) const override {
    return tileIsLinear;
  }

  int getMemoryRequirement(const TRectD &rect, double,
                           const TRenderSettings &) override {
    if (rect.isEmpty()) return 0;
    const double width  = std::min(std::ceil(rect.getLx()), 512.0) + 200;
    const double height = std::min(std::ceil(rect.getLy()), 128.0) + 200;
    return int(std::ceil(width * height * 352 / (1024 * 1024)));
  }

  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    tile.getRaster()->clear();
    try {
      const auto scene =
          get3DRenderScene(frame, info.m_isCanceled, nullptr, nullptr, &info);
      if (scene && !scene->empty()) ot3d::renderScene(*scene, tile, info);
    } catch (const std::exception &error) {
      throw TException(QString("Screen Space Ambient Occlusion [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(error.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(SsaoFx, "ssaoFx")
