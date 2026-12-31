#pragma once

#include "sceneviewer.h"
#include "ampaintview.h"
#include <QSet>
#include <QString>
#include <map>
#include <memory>

class LiveRenderController;
class ModelProxyCache;
class QLabel;
class QOpenGLTexture;
namespace otam {
struct PaintTexture;
}
namespace otglb {
class LiveGpu;
struct LiveFrame;
struct RenderScene;
}  // namespace otglb

// Replacement behind the existing SceneViewer panel identifier. Inherited
// tablet input, 2D drawing, playback, rulers and Preview remain in SceneViewer.
class HybridSceneViewer final : public SceneViewer {
  Q_OBJECT

  QSet<QString> m_reportedDiagnostics;

  bool m_liveRender = false, m_liveDirty = true, m_liveFailed = false;
  bool m_livePaused     = false;
  bool m_liveSsao       = false;
  bool m_modelWireframe = true;
  std::unique_ptr<LiveRenderController> m_liveController;
  std::unique_ptr<otglb::LiveGpu> m_liveGpu;
  using PaintKey = std::weak_ptr<const otam::PaintTexture>;
  std::map<PaintKey, std::unique_ptr<QOpenGLTexture>, std::owner_less<PaintKey>>
      m_paintTextures;
  struct ModelPass;
  std::unique_ptr<ModelProxyCache> m_proxyCache;
  Stage::ModelProxies modelProxies(TXsheet *sheet, int row, int editingColumn);
  TRasterImageP captureModelProxy(int column, const QSize &size,
                                  const TAffine &view);
  QImage capture3DView(const QSize &size, bool drawings, bool wireframe);
  bool drawModels(const ModelPass &pass, const Stage::ModelProxies &proxies);
  struct RigidDraw;
  std::map<int, std::unique_ptr<RigidDraw>> m_rigidDraws;
  AMPaintView m_paintView;
  void bindPaint(const std::shared_ptr<const otam::PaintTexture> &paint);
  std::shared_ptr<const otglb::LiveFrame> m_liveFrame;
  std::shared_ptr<const otglb::RenderScene> m_editGeometry;
  TFx *m_editRoot = nullptr;
  QLabel *m_liveStatus;
  QMetaObject::Connection m_liveContextConnection;
  void invalidateLive(bool cancelPreparation = true);
  void setLiveStatus(const QString &message);
  bool drawLive();
  void releaseLiveGpu();
  void reportDiagnostic(const QString &message);

protected:
  void drawScene() override;
  void initializeGL() override;

public:
  explicit HybridSceneViewer(ImageUtils::FullScreenWidget *parent);
  ~HybridSceneViewer() override;
  AMPaintView &paintView() { return m_paintView; }
  bool isLiveRenderEnabled() const { return m_liveRender; }
  void setLiveRenderEnabled(bool enabled);
  bool isLiveSsaoEnabled() const { return m_liveSsao; }
  void setLiveSsaoEnabled(bool enabled);
  bool is3DWireframeEnabled() const { return m_modelWireframe; }
  void set3DWireframeEnabled(bool enabled) {
    m_modelWireframe = enabled;
    update();
  }
  void frame3DGroupWithCamera();
  bool canSave3DView() const;
  void save3DViewAsPng();

signals:
  void liveRenderToggled(bool enabled);
};
