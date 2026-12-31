#pragma once

#include "orbitstill.h"
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>

namespace ViewerTarget {

// The incoming framebuffer can belong to color calibration or a Qt widget.
// Restore it even if scene evaluation throws or the new buffer is incomplete.
class Scope {
  GLint m_framebuffer = 0, m_matrixMode = GL_MODELVIEW, m_program = 0;

public:
  Scope() {
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_framebuffer);
    glGetIntegerv(GL_MATRIX_MODE, &m_matrixMode);
    glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
  }
  ~Scope() {
    auto *gl = QOpenGLContext::currentContext()->functions();
    gl->glBindFramebuffer(GL_FRAMEBUFFER, GLuint(m_framebuffer));
    gl->glUseProgram(GLuint(m_program));
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(m_matrixMode);
    glPopClientAttrib();
    glPopAttrib();
  }
};

inline bool bind(QOpenGLFramebufferObject &target, const QSizeF &extent) {
  if (!target.isValid() || !target.bind() ||
      target.attachment() == QOpenGLFramebufferObject::NoAttachment)
    return false;
  glViewport(0, 0, target.width(), target.height());
  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  const double w = extent.width() * .5, h = extent.height() * .5;
  glOrtho(-w, w, -h, h, -4000, 4000);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
  return true;
}

template <class Draw>
QImage orbit(QSize viewport, QSize output, Draw draw) {
  const auto extent = OrbitStill::extent(viewport, output);
  if (extent.isEmpty()) return {};
  for (int i = 0; glGetError() != GL_NO_ERROR; ++i)
    if (i >= 7) return {};
  GLint limit[2] = {};
  glGetIntegerv(GL_MAX_VIEWPORT_DIMS, limit);
  if (output.width() > limit[0] || output.height() > limit[1]) return {};
  Scope scope;
  QOpenGLFramebufferObject target(
      output, QOpenGLFramebufferObject::CombinedDepthStencil);
  if (!bind(target, extent)) return {};
  auto *gl = QOpenGLContext::currentContext()->functions();
  gl->glUseProgram(0);
  // The 2D raster painter uploads to the current texture. Never write into
  // a patch paint texture that was bound before the export.
  gl->glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glDisable(GL_TEXTURE_2D);
  glDisable(GL_LIGHTING);
  glDisable(GL_ALPHA_TEST);
  glDisable(GL_CULL_FACE);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glDepthMask(GL_TRUE);
  glStencilMask(~GLuint(0));
  glClearStencil(0);
  glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  glDisable(GL_STENCIL_TEST);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_ALWAYS);
  // Match the subpixel offset in SceneViewer::resizeGL. The orbit matrix
  // itself is the same one used by SceneViewer::drawCameraStand.
  glTranslated(0.375, 0.375, 0);
  draw();
  if (!target.isBound() || glGetError() != GL_NO_ERROR) return {};
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glPixelStorei(GL_PACK_ROW_LENGTH, 0);
  glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_PACK_SKIP_ROWS, 0);
  // Flip GL's lower-left origin once. The two artwork passes both blend
  // premultiplied color onto the transparent background.
  auto image = target.toImage(true);
  if (glGetError() != GL_NO_ERROR) return {};
  return image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

}  // namespace ViewerTarget
