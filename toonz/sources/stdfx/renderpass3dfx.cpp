#include "stdfx.h"
#include "t3dsource.h"
#include "tnotanimatableparam.h"
#include "tfxparam.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
// These values are persisted in scenes and FX presets.
enum class Pass3D {
  Coverage          = 0,
  ProjectedDepth    = 1,
  AmbientVisibility = 2,
  ClassicWhite      = 3,
  StudioClay        = 4
};

template <class PIXEL>
void copyPassPixels(TRasterPT<PIXEL> raster,
                    const std::vector<otglb::ColorPixel> &pixels, int y0,
                    Pass3D pass) {
  using Channel        = typename PIXEL::Channel;
  const double maximum = PIXEL::maxChannelValue;
  const bool linear    = raster->isLinear();
  raster->lock();
  for (int y = 0; y < int(pixels.size() / raster->getLx()); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      auto p = pixels[std::size_t(y) * raster->getLx() + x];
      // Depth and visibility are data. Only the two looks use a display
      // transfer. Both conversions unpremultiply and preserve coverage.
      if (pass == Pass3D::Coverage)
        p.r = p.g = p.b = p.alpha;
      else if (pass == Pass3D::ClassicWhite && !linear)
        p = otglb::displayPixel(p);
      else if (pass == Pass3D::StudioClay)
        p = otglb::outputPixel(p, linear);
      raster->pixels(y + y0)[x] =
          PIXEL(otglb::displayChannel<Channel>(p.r, maximum),
                otglb::displayChannel<Channel>(p.g, maximum),
                otglb::displayChannel<Channel>(p.b, maximum),
                otglb::displayChannel<Channel>(p.alpha, maximum));
    }
  raster->unlock();
}
}  // namespace

class RenderPass3DFx final : public TStandardRasterFx {
  FX_PLUGIN_DECLARATION(RenderPass3DFx)
  T3DSourcePort m_source;
  TIntEnumParamP m_pass;
  TDoubleParamP m_black, m_white;
  TDoubleParamP m_radius{0.25}, m_strength{100.0}, m_bias{3.5};
  TIntEnumParamP m_quality{1, "Standard (24)"}, m_smoothing{1, "Low"};

  Pass3D pass() const { return static_cast<Pass3D>(m_pass->getValue()); }

  otglb::AmbientOcclusion ambientSettings(double frame) const {
    otglb::AmbientOcclusion ao;
    // The shared renderer validates the sampled values, including animation.
    ao.radius         = m_radius->getValue(frame);
    ao.strength       = m_strength->getValue(frame) / 100;
    ao.bias           = m_bias->getValue(frame) / 100;
    ao.taps           = 12 << std::clamp(m_quality->getValue(), 0, 2);
    ao.smoothing      = m_smoothing->getValue();
    ao.studio         = pass() == Pass3D::StudioClay;
    ao.visibilityOnly = !ao.studio;
    return ao;
  }

public:
  RenderPass3DFx()
      : m_pass(int(Pass3D::Coverage), "Coverage")
      , m_black(-10.0)
      , m_white(0.0) {
    addInputPort("Source", m_source);
    m_pass->addItem(int(Pass3D::ProjectedDepth), "Projected Depth");
    m_pass->addItem(int(Pass3D::AmbientVisibility),
                    "Ambient Visibility (Linear)");
    m_pass->addItem(int(Pass3D::ClassicWhite), "Classic White");
    m_pass->addItem(int(Pass3D::StudioClay), "Studio Clay");
    m_quality->addItem(0, "Draft (12)");
    m_quality->addItem(2, "High (48)");
    m_smoothing->addItem(0, "Off");
    m_smoothing->addItem(2, "High");
    bindParam(this, "pass", m_pass);
    bindParam(this, "depthBlack", m_black);
    bindParam(this, "depthWhite", m_white);
    bindParam(this, "radius", m_radius);
    bindParam(this, "strength", m_strength);
    bindParam(this, "quality", m_quality);
    bindParam(this, "bias", m_bias);
    bindParam(this, "smoothing", m_smoothing);
    m_radius->setValueRange(0, 10000, 0.01);
    m_strength->setValueRange(0, 100);
    m_bias->setValueRange(0, 99, 0.1);
    enableComputeInFloat(true);
  }
  std::string getAlias(double frame,
                       const TRenderSettings &info) const override {
    const auto base = TStandardRasterFx::getAlias(frame, info);
    if (pass() < Pass3D::AmbientVisibility) return base;
    // Small scene-unit radii can differ below the base alias precision.
    std::ostringstream out;
    out << base << std::setprecision(17) << ':' << m_radius->getValue(frame)
        << ':' << m_strength->getValue(frame) << ':' << m_bias->getValue(frame);
    return out.str();
  }
  bool doGetBBox(double frame, TRectD &bbox,
                 const TRenderSettings &info) override {
    bbox         = TRectD();
    auto *source = m_source.source();
    if (!source) return false;
    try {
      auto scene =
          source->get3DRenderGeometry(frame, info.m_isCanceled, nullptr, &info);
      if (!scene || scene->empty()) return false;
      auto &b = scene->bounds;
      bbox    = TRectD(b[0], b[1], b[2], b[3]);
      return !bbox.isEmpty();
    } catch (const std::exception &) {
      bbox = TRectD(-500, -500, 500, 500);
      return true;
    }
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool linear) const override {
    return linear;
  }
  int getMemoryRequirement(const TRectD &rect, double,
                           const TRenderSettings &) override {
    if (rect.isEmpty()) return 0;
    const double w = std::ceil(rect.getLx()), h = std::ceil(rect.getLy());
    double bytes = w * h * 144.0;
    if (pass() >= Pass3D::AmbientVisibility) {
      // One output band and a padded sub-tile for visibility and filtering.
      const double rows = std::min(h, 128.0);
      bytes             = w * rows * sizeof(otglb::ColorPixel) +
              (std::min(w, 512.0) + 200) * (rows + 200) * 352.0;
    }
    const double mb = bytes / (1024.0 * 1024.0);
    return int(
        std::min(double(std::numeric_limits<int>::max()), std::ceil(mb)));
  }
  void doCompute(TTile &tile, double frame,
                 const TRenderSettings &info) override {
    tile.getRaster()->clear();
    try {
      auto *source = m_source.source();
      if (!source) return;
      const auto merged = source->get3DRenderScene(frame, info.m_isCanceled,
                                                   nullptr, nullptr, &info);
      if (!merged || merged->empty()) return;
      auto raster = tile.getRaster();
      if (!raster->getLx() || !raster->getLy()) return;
      otglb::RenderTile request;
      const auto mode = pass();
      if (mode == Pass3D::ProjectedDepth) {
        request.depthPass  = true;
        request.depthBlack = m_black->getValue(frame);
        request.depthWhite = m_white->getValue(frame);
      } else if (mode >= Pass3D::AmbientVisibility) {
        request.ambientVisibility = ambientSettings(frame);
      }
      request.width  = raster->getLx();
      request.x      = tile.m_pos.x;
      const auto &a  = info.m_affine;
      request.affine = {{a.a11, a.a12, a.a13, a.a21, a.a22, a.a23}};
      const int band =
          std::max(1, std::min(128, 2 * 1024 * 1024 / request.width));
      for (int y = 0; y < raster->getLy(); y += band) {
        request.y      = tile.m_pos.y + y;
        request.height = std::min(band, raster->getLy() - y);
        const auto pixels =
            otglb::renderTile(*merged, request, info.m_isCanceled);
        if (pixels.empty()) {
          raster->clear();
          return;
        }
        if (TRasterFP r = raster)
          copyPassPixels<TPixelF>(r, pixels, y, mode);
        else if (TRaster64P r = raster)
          copyPassPixels<TPixel64>(r, pixels, y, mode);
        else if (TRaster32P r = raster)
          copyPassPixels<TPixel32>(r, pixels, y, mode);
        else
          throw std::runtime_error(
              "Unsupported 3D Render Pass output pixel type.");
      }
    } catch (const std::exception &error) {
      throw TException(QString("3D Render Pass [%1]: %2")
                           .arg(QString::fromStdWString(getFxId()),
                                QString::fromUtf8(error.what()))
                           .toStdWString());
    }
  }
};

FX_PLUGIN_IDENTIFIER(RenderPass3DFx, "renderPass3DFx")
