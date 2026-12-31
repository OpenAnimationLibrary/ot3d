#pragma once
#include "ammodel.h"
#include "amcage.h"
#include "ammaterial.h"
#include "amink.h"
#include "glbrenderer.h"
#include "tpixel.h"
#include "traster.h"
#include "trasterfx.h"
#include "toonz/tstageobjectid.h"
#include <functional>
#include <memory>

#undef DVAPI
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif
class TXsheet;
class TCamera;

// Model-space editor and rasterizer share the column and camera transforms.
struct AMModelCamera {
  otam::Matrix pose         = otam::translation(0, 0, 1000);
  otam::Matrix imageToStage = otam::identity();
  bool orthographic         = false;
};
// Snapshot navigation once on the UI thread. Only the output format (size,
// resolution) comes from the scene camera. The viewport is in device pixels.
DVAPI AMModelCamera cameraFrom3DView(const TCamera &output, TDimension viewport,
                                     TPointD pan, double zoom, double phi,
                                     double theta, double roll);
DVAPI AMModelCamera amModelCamera(TXsheet *xsheet, double frame,
                                  bool preview = false);
DVAPI otam::Matrix amModelPlacement(TXsheet *xsheet, int column, double frame);
// Plastic joints use stage units in the model's local XY plane.
DVAPI otam::Matrix amPlasticPlacement(TXsheet *xsheet, int column,
                                      double frame);

// Convert a zero-based scene frame to signed seconds relative to the action's
// start. A negative sample uses the unanimated model.
DVAPI double amActionTime(TXsheet *xsheet, int startRow, double frame);
struct AMActionBinding;
DVAPI double amPlaybackTime(TXsheet *xsheet, const AMActionBinding &binding,
                            double frame, bool editing = false);
DVAPI std::shared_ptr<const otam::Model> amModelAt(TXsheet *xsheet, int column,
                                                   double frame);
// The Sculpt Tool works on the same post-rig CPs as the native Viewer mesh.
DVAPI std::shared_ptr<const otam::Model> amSculptModelAt(TXsheet *xsheet,
                                                         int column,
                                                         double frame);

// Shared by the interactive Viewer and the final-render tree. A snapshot owns
// all geometry and can safely outlive a source reload or scene changes.
DVAPI std::shared_ptr<const otam::Mesh> prepareAMLevelGeometry(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool previewCamera = false);
DVAPI TRasterFx *makeAMLevelRenderFx(
    std::shared_ptr<const otam::Mesh> geometry);

// Interactive columns and immutable render-tree snapshots share this contract.
DVAPI bool isAMModelColumn(TFx *fx);
DVAPI bool isNativeModelColumn(TFx *fx);
DVAPI std::shared_ptr<const otam::Mesh> prepareNativeModelGeometry(
    TXsheet *xsheet, int column, double frame, bool projectToCamera,
    bool applyPlastic = true, bool applyNativeBones = true);

// Source dependencies of one camera-view proxy at a fixed column and row.
// Weak ownership keeps an evicted model or paint atlas out of the cache.
struct NativeModelProxyKey {
  std::weak_ptr<const void> geometry, paint, action, animation, sculpt;
  otam::Matrix placement{};
  AMModelCamera camera;
  double actionTime = 0, poseFrame = 0;
  std::vector<otam::PlasticBone> plasticBones;

  DVAPI bool operator==(const NativeModelProxyKey &other) const;
};
// UI thread. An empty geometry handle denotes a blank or unavailable source.
DVAPI NativeModelProxyKey nativeModelProxyKey(TXsheet *sheet, int column,
                                              double frame,
                                              bool previewCamera = false);

// Shared camera resolution for on-demand Viewer and render proxies.
DVAPI TDimension modelProxyResolution(const TDimension &camera);
constexpr int NativeModelProxyMaxSide   = 8192;
constexpr int NativeModelProxyMaxPixels = 33554432;
// Prepare on the scene thread. The returned callable owns immutable inputs
// and can run without an Xsheet, Viewer or OpenGL context. A blank cell
// returns an empty callable. Pixels cover the selected camera's entire frame
// in bottom-up, premultiplied display RGBA, before column filters and FX.
DVAPI std::function<TRaster32P()> prepareNativeModelProxy(
    TXsheet *sheet, int column, double frame, bool previewCamera,
    const TDimension &resolution);
DVAPI TRaster32P renderNativeModelProxy(TXsheet *sheet, int column,
                                        double frame, bool previewCamera,
                                        const TDimension &resolution);

// Convert a camera-image point to a new model's position in table space.
DVAPI otam::Vec3 nativeModelDropPosition(TXsheet *xsheet, int frame,
                                         const TPointD &imagePoint, bool snap,
                                         double halfExtent);
DVAPI TRasterFx *makeNativeModelRenderFx(TXsheet *xsheet, int column,
                                         double frame, bool previewCamera);
DVAPI TRasterFx *makeNativeModelRenderFx(TXsheet *xsheet, int column,
                                         double frame,
                                         const AMModelCamera &view);
DVAPI TRasterFx *makeAMLevelRenderFx(TXsheet *xsheet, int column, double frame,
                                     bool previewCamera = false);
DVAPI TRasterFx *makeSpatialDrawingFx(TRasterFx *input,
                                      const otam::Matrix &placement,
                                      const AMModelCamera &camera);
DVAPI bool setAMLevelColorFilter(TRasterFx *fx, const TPixel32 &color);

// Shared by native A:M, native GLB and GLB Model FX. The request exists only
// while resolving the typed 3D branch and never edits the source materials.
class DVAPI TWhiteRenderData final : public TRasterFxRenderData {
  otglb::WhiteRender m_style;

public:
  explicit TWhiteRenderData(const otglb::WhiteRender &style);
  ~TWhiteRenderData() override;
  static std::optional<otglb::WhiteRender> find(
      const TRenderSettings *settings);
  bool operator==(const TRasterFxRenderData &other) const override;
  std::string toString() const override;
  float typeIndex() const override { return 6.f; }
};

// Passed upstream with the existing native 3D scene request.
class DVAPI TAMCageRenderData final : public TRasterFxRenderData {
  otam::DistortionCage m_cage;
  double m_frame, m_strength;
  std::string m_alias;

public:
  TAMCageRenderData(const std::string &source, double frame, double strength);
  ~TAMCageRenderData() override;
  bool apply(const otam::Model &rest, otam::Model &pose) const;
  bool operator==(const TRasterFxRenderData &other) const override;
  std::string toString() const override { return m_alias; }
  float typeIndex() const override { return 5.f; }
};

// The FX settings can query the live column for its stable native bone paths.
DVAPI std::shared_ptr<const otam::Model> amCageSourceModel(TFx *fx, int row);

class TLevelColumnFx;
DVAPI std::shared_ptr<const otglb::RenderScene>
prepareNativeModelColumnRenderScene(
    TLevelColumnFx *column, double frame, const int *canceled,
    const otglb::LightingRig *lighting                   = nullptr,
    const std::vector<otglb::ModelTransform> *transforms = nullptr,
    const TRenderSettings *settings                      = nullptr,
    const otam::MaterialBindings *materials              = nullptr,
    const otam::InkBindings *ink                         = nullptr,
    const otam::NormalSmoothingStack *smoothing          = nullptr);
