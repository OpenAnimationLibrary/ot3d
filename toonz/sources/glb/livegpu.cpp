#include "livegpu.h"

#include <QOpenGLContext>
#include <QPointer>
#include <QOpenGLFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QMatrix3x3>
#include <QVector3D>
#include <QVector2D>
#include <cmath>
#include <QVector4D>
#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>

namespace otglb {
namespace {
const char *vertexShader = R"GLSL(
#version 120
attribute vec4 position;
#ifdef LIVE_SSAO
attribute vec3 ambient;
varying vec3 A;
#endif
attribute vec3 normal, view;
attribute vec4 color;
attribute vec3 reflection;
attribute vec2 uv;
uniform mat4 imageToClip;
varying vec3 N, V, R;
varying vec4 C;
varying vec2 UV;
void main() {
  vec4 p = imageToClip * vec4(position.xy, 0.0, 1.0);
  gl_Position = vec4(p.xy * position.w, position.z * position.w, position.w);
  N = normal; V = view; C = color; R = reflection; UV = uv;
#ifdef LIVE_SSAO
  A = ambient;
#endif
}
)GLSL";
QString fragmentShader() {
  QString shader = R"GLSL(
#version 120
varying vec3 N, V, R;
varying vec4 C;
varying vec2 UV;
uniform vec4 colorScale;
uniform sampler2D image;

#ifdef LIVE_SSAO
uniform sampler2D positions, obscurance;
uniform vec2 texel;
uniform float strength;
uniform int smoothing, visibilityOnly;
varying vec3 A;

float visibility() {
  vec2 coord = gl_FragCoord.xy * texel;
  vec4 center = texture2D(positions, coord);
  vec4 raw = texture2D(obscurance, coord);
  if (center.w == 0.0) return 1.0;
  float occlusion = raw.w, weight = 1.0;
  if (smoothing > 0) {
    for (int y = -2; y <= 2; ++y) {
      for (int x = -2; x <= 2; ++x) {
        if ((x == 0 && y == 0) || abs(x) > smoothing || abs(y) > smoothing)
          continue;
        vec2 stepXY = vec2(float(x), float(y));
        vec2 p = coord + stepXY * texel;
        if (any(lessThan(p, vec2(0.0))) || any(greaterThanEqual(p, vec2(1.0))))
          continue;
        vec4 samplePos = texture2D(positions, p);
        if (samplePos.w == 0.0) continue;
        vec4 other = texture2D(obscurance, p);
        vec3 diff = (samplePos.xyz - center.xyz) / center.w;
        float n = max(0.0, dot(raw.xyz, other.xyz));
        float w = n*n*n*n / (1.0 + .17*dot(stepXY, stepXY) + .055*dot(diff, diff));
        weight += w;
        occlusion += w * other.w;
      }
    }
  }
  return mix(1.0, exp(-9.0 * occlusion / weight), strength);
}
#endif
vec3 linear(vec3 c) {
  return mix(c / 12.92, pow(max((c + 0.055) / 1.055, vec3(0.0)), vec3(2.4)), step(vec3(0.04045), c));
}
vec3 display(vec3 c) {
  c = max(c, vec3(0.0));
  return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
vec2 panorama(vec3 d) {
  return vec2(0.5 + atan(d.x, d.z) / 6.28318530718,
              0.5 + asin(clamp(d.y, -1.0, 1.0)) / 3.14159265359);
}
)GLSL";
  for (int i = 0; i < 4; ++i)
    shader +=
        QString(
            "uniform sampler2D environment%1;\nuniform mat3 "
            "rotation%1;\nuniform vec3 gain%1;\nuniform vec3 settings%1;\n")
            .arg(i);
  shader += R"GLSL(
void main() {
  vec3 n = normalize(N), v = normalize(V);
  if (dot(n, v) < 0.0) n = -n;
  vec3 reflected = reflect(-v, n);
  vec3 c = C.rgb;
#ifdef LIVE_SSAO
  float factor = visibility();
  if (visibilityOnly != 0) {
    gl_FragColor = vec4(vec3(factor), 1.0);
    return;
  }
  c = max(vec3(0.0), c - (1.0 - factor) * A);
#endif
  float alpha = C.a;
  if (UV.x >= 0.0) {
    vec4 t = texture2D(image, UV);
    alpha = t.a;
    c = alpha > 0.0 ? linear(t.rgb / alpha) : vec3(0.0);
  }
)GLSL";
  for (int i = 0; i < 4; ++i)
    shader += QString(R"GLSL(
  {
    float r = settings%1.x >= 0.0 ? settings%1.x : R.x;
    float b = settings%1.y >= 0.0 ? settings%1.y : R.y;
    r *= R.z * settings%1.z;
    if (r > 0.0) c = c * (1.0 - r * b) + r * gain%1 * texture2D(environment%1, panorama(normalize(rotation%1 * reflected))).rgb;
  }
)GLSL")
                  .arg(i);
  shader += R"GLSL(
  c = display(c);
  c = colorScale.rgb + (1.0 - colorScale.rgb) * c;
  alpha *= colorScale.a;
  gl_FragColor = vec4(linear(c) * alpha, alpha);
}
)GLSL";
  return shader;
}
const char *screenVertex   = R"GLSL(
#version 120
attribute vec2 position;
varying vec2 uv;
void main() { gl_Position = vec4(position, 0.0, 1.0); uv = position * 0.5 + 0.5; }
)GLSL";
const char *screenFragment = R"GLSL(
#version 120
uniform sampler2D image;
varying vec2 uv;
void main() {
  vec4 p = texture2D(image, uv);
  vec3 c = p.a > 0.0 ? max(p.rgb / p.a, vec3(0.0)) : vec3(0.0);
  c = mix(12.92 * c, 1.055 * pow(c, vec3(1.0/2.4)) - 0.055, step(vec3(0.0031308), c));
  gl_FragColor = vec4(c * p.a, p.a);
}
)GLSL";

// Only compile these programs when an AO branch is present. All passes
// remain in GPU memory. The camera may be orthographic or perspective.
const char *positionVertex   = R"GLSL(
#version 120
attribute vec4 position, world;
uniform mat4 imageToClip;
uniform float pixelScale;
varying vec4 point;
void main() {
  vec4 p = imageToClip * vec4(position.xy, 0.0, 1.0);
  gl_Position = vec4(p.xy * position.w, position.z * position.w, position.w);
  point = vec4(world.xyz, world.w / pixelScale);
}
)GLSL";
const char *positionFragment = R"GLSL(
#version 120
varying vec4 point;
void main() { gl_FragColor = point; }
)GLSL";

const char *occlusionFragment = R"GLSL(
#version 120
uniform sampler2D positions;
uniform vec2 texel;
uniform float radius, bias;
uniform int taps;
varying vec2 uv;
vec4 point(vec2 coord) {
  if (any(lessThan(coord, vec2(0.0))) || any(greaterThanEqual(coord, vec2(1.0))))
    return vec4(0.0);
  return texture2D(positions, coord);
}
// Choose the shorter valid difference across silhouettes and depth edges.
vec3 tangent(vec3 center, vec2 delta) {
  vec4 a = point(uv - delta), b = point(uv + delta);
  if (a.w == 0.0 && b.w == 0.0) return vec3(0.0);
  vec3 left = center - a.xyz, right = b.xyz - center;
  return (b.w == 0.0 || (a.w != 0.0 && dot(left,left) < dot(right,right)))
           ? left : right;
}
void main() {
  vec4 p = point(uv);
  gl_FragColor = vec4(0.0);
  if (p.w == 0.0 || radius <= 0.0) return;
  vec3 n = cross(tangent(p.xyz, vec2(texel.x, 0.0)),
                 tangent(p.xyz, vec2(0.0, texel.y)));
  if (dot(n,n) < 1e-30) return;
  n = sign(p.w) * normalize(n);
  // Deterministic rotation in screen space with a golden-angle spiral.
  float phase = 6.28318531 * fract(52.982 * fract(dot(gl_FragCoord.xy,
                                                     vec2(.06711056,.00583715))));
  float reach = min(96.0, radius / abs(p.w));
  float sum = 0.0;
  vec2 ray = vec2(cos(phase),sin(phase));
  for (int i = 0; i < 48; ++i) {
    if (i >= taps) break;
    vec2 offset = floor(ray * reach * ((float(i)+.5)/float(taps)) + .5);
    ray = mat2(-.73736888,.67549029,-.67549029,-.73736888) * ray;
    vec4 q = point(uv + texel * offset);
    if (q.w == 0.0) continue;
    vec3 delta = q.xyz - p.xyz;
    float d2 = dot(delta,delta);
    if (d2 <= 1e-16 || d2 >= radius * radius) continue;
    float f = 1.0 - d2 / (radius * radius);
    sum += max(0.0, dot(n, delta) * inversesqrt(d2) - bias) * f * f;
  }
  gl_FragColor = vec4(n, sum / float(taps));
}
)GLSL";

QMatrix4x4 placement(const std::array<double, 6> &affine) {
  QMatrix4x4 a;
  a(0, 0) = affine[0];
  a(0, 1) = affine[1];
  a(0, 3) = affine[2];
  a(1, 0) = affine[3];
  a(1, 1) = affine[4];
  a(1, 3) = affine[5];
  return a;
}
// Qt's surrounding viewer uses compatibility GL. Preserve all vertex attribute
// pointers as well as bindings; an enabled array alone is insufficient.
class State {
  QOpenGLFunctions *f;
  GLint program, buffer, framebuffer, active, viewport[4], blendSrc, blendDst;
  GLint blendSrcAlpha, blendDstAlpha, blendEquation, blendEquationAlpha,
      depthFunc;
  GLboolean depth, blend, cull, scissor, depthMask, colorMask[4];
  GLfloat clearColor[4], depthRange[2], clearDepth;
  struct Attribute {
    GLint enabled, size, type, normalized, stride, buffer;
    void *pointer;
  } attrs[7];
  GLint textures[7];
  bool hasSrgb   = false;
  GLboolean srgb = GL_FALSE;

public:
  explicit State(QOpenGLFunctions *functions) : f(functions) {
    auto *context = QOpenGLContext::currentContext();
    hasSrgb =
        context->format().majorVersion() >= 3 ||
        context->hasExtension(QByteArrayLiteral("GL_ARB_framebuffer_sRGB")) ||
        context->hasExtension(QByteArrayLiteral("GL_EXT_framebuffer_sRGB"));
    if (hasSrgb) {
      srgb = f->glIsEnabled(0x8DB9);
      f->glDisable(0x8DB9);
    }
    f->glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
    f->glGetFloatv(GL_DEPTH_RANGE, depthRange);
    f->glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
    f->glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    f->glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
    f->glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
    f->glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    f->glGetIntegerv(GL_VIEWPORT, viewport);
    f->glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrc);
    f->glGetIntegerv(GL_BLEND_DST_RGB, &blendDst);
    f->glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
    f->glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);
    f->glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEquation);
    f->glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEquationAlpha);
    f->glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    depth   = f->glIsEnabled(GL_DEPTH_TEST);
    blend   = f->glIsEnabled(GL_BLEND);
    cull    = f->glIsEnabled(GL_CULL_FACE);
    scissor = f->glIsEnabled(GL_SCISSOR_TEST);
    f->glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    f->glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    for (int i = 0; i < 7; ++i) {
      f->glActiveTexture(GL_TEXTURE0 + i);
      f->glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
    }
    for (int i = 0; i < 7; ++i) {
      auto &a = attrs[i];
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,
                             &a.normalized);
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
      f->glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,
                             &a.buffer);
      f->glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER,
                                   &a.pointer);
    }
  }
  ~State() {
    for (int i = 0; i < 7; ++i) {
      const auto &a = attrs[i];
      f->glBindBuffer(GL_ARRAY_BUFFER, a.buffer);
      f->glVertexAttribPointer(i, a.size, a.type, a.normalized, a.stride,
                               a.pointer);
      if (a.enabled)
        f->glEnableVertexAttribArray(i);
      else
        f->glDisableVertexAttribArray(i);
    }
    for (int i = 0; i < 7; ++i) {
      f->glActiveTexture(GL_TEXTURE0 + i);
      f->glBindTexture(GL_TEXTURE_2D, textures[i]);
    }
    f->glActiveTexture(active);
    f->glBindBuffer(GL_ARRAY_BUFFER, buffer);
    f->glUseProgram(program);
    f->glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    f->glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    auto toggle = [&](GLenum cap, GLboolean value) {
      if (value)
        f->glEnable(cap);
      else
        f->glDisable(cap);
    };
    toggle(GL_DEPTH_TEST, depth);
    toggle(GL_BLEND, blend);
    toggle(GL_CULL_FACE, cull);
    toggle(GL_SCISSOR_TEST, scissor);
    if (hasSrgb) toggle(0x8DB9, srgb);
    f->glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    f->glDepthRangef(depthRange[0], depthRange[1]);
    f->glClearDepthf(clearDepth);
    f->glDepthMask(depthMask);
    f->glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    f->glDepthFunc(depthFunc);
    f->glBlendFuncSeparate(blendSrc, blendDst, blendSrcAlpha, blendDstAlpha);
    f->glBlendEquationSeparate(blendEquation, blendEquationAlpha);
  }
  void restoreScissor() {
    if (scissor) f->glEnable(GL_SCISSOR_TEST);
  }
  GLuint target() const { return GLuint(framebuffer); }
};
}  // namespace
class LiveGpu::Imp {
public:
  QPointer<QOpenGLContext> context;
  std::unique_ptr<QOpenGLShaderProgram> shader, screen;
  std::unique_ptr<QOpenGLFramebufferObject> target;
  std::unique_ptr<QOpenGLShaderProgram> writePositions, evaluateOcclusion,
      shadeOccluded;
  std::unique_ptr<QOpenGLFramebufferObject> positions, obscurance;
  std::vector<GLuint> occlusionBuffers;
  std::shared_ptr<const LiveFrame> frame;
  std::vector<GLuint> buffers, textures;
  std::vector<std::array<GLuint, 5>> maps;
  GLuint quad             = 0;
  std::size_t uploadCount = 0, environmentUploadCount = 0;
  std::map<std::shared_ptr<const EnvironmentMap>, GLuint,
           std::owner_less<std::shared_ptr<const EnvironmentMap>>>
      environmentCache;
  QOpenGLFunctions *f = nullptr;
  void clearFrame(bool all = false) {
    if (all) {
      for (const auto &item : environmentCache)
        f->glDeleteTextures(1, &item.second);
      environmentCache.clear();
    }
    if (!buffers.empty())
      f->glDeleteBuffers(GLsizei(buffers.size()), buffers.data());
    if (!textures.empty())
      f->glDeleteTextures(GLsizei(textures.size()), textures.data());
    if (!occlusionBuffers.empty())
      f->glDeleteBuffers(GLsizei(occlusionBuffers.size()),
                         occlusionBuffers.data());
    occlusionBuffers.clear();
    buffers.clear();
    textures.clear();
    maps.clear();
    frame.reset();
  }
  GLuint texture(int w, int h, const void *pixels, bool transient = true) {
    GLint limit = 0;
    f->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (w <= 0 || h <= 0 || w > limit || h > limit)
      throw std::runtime_error("Live Render texture exceeds GPU limits");
    GLuint id;
    f->glGenTextures(1, &id);
    if (transient) textures.push_back(id);
    f->glBindTexture(GL_TEXTURE_2D, id);
    const GLint filtering = transient ? GL_NEAREST : GL_LINEAR;
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filtering);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filtering);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                       transient ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    f->glTexImage2D(GL_TEXTURE_2D, 0, 0x8814, w, h, 0, GL_RGBA, GL_FLOAT,
                    pixels);  // RGBA32F retains environment HDR.
    if (f->glGetError() != GL_NO_ERROR)
      throw std::runtime_error(
          "Live Render could not upload a floating-point texture");
    return id;
  }
  void upload(const std::shared_ptr<const LiveFrame> &value) {
    clearFrame();
    std::map<const EnvironmentMap *, GLuint> cache;
    std::size_t bytes = 0;
    for (const auto &b : value->batches) {
      bytes += b.vertices.size() * sizeof(LiveVertex);
      bytes += b.occlusionVertices.size() * sizeof(LiveOcclusionVertex);
      if (b.occlusion && (b.occlusionVertices.size() != b.vertices.size() ||
                          b.opaqueVertices != b.vertices.size()))
        throw std::runtime_error("Live SSAO attributes do not match geometry");
      for (const auto &l : b.reflections)
        if (!cache.count(l.map.get())) {
          bytes += std::size_t(l.map->width()) * l.map->height() * 16;
          cache[l.map.get()] = 0;
        }
      if (b.texture) bytes += b.texture->size() * sizeof(ColorPixel);
    }
    if (bytes > 384ull * 1024 * 1024)
      throw std::runtime_error(
          "Live Render exceeds its 384 MiB resource budget");
    for (auto i = environmentCache.begin(); i != environmentCache.end();) {
      if (!cache.count(i->first.get())) {
        f->glDeleteTextures(1, &i->second);
        i = environmentCache.erase(i);
      } else
        ++i;
    }
    for (const auto &b : value->batches) {
      GLuint id;
      f->glGenBuffers(1, &id);
      buffers.push_back(id);
      occlusionBuffers.push_back(0);
      if (b.occlusion) {
        auto &buffer = occlusionBuffers.back();
        f->glGenBuffers(1, &buffer);
        f->glBindBuffer(GL_ARRAY_BUFFER, buffer);
        f->glBufferData(GL_ARRAY_BUFFER,
                        GLsizeiptr(b.occlusionVertices.size() *
                                   sizeof(LiveOcclusionVertex)),
                        b.occlusionVertices.data(), GL_STATIC_DRAW);
      }
      f->glBindBuffer(GL_ARRAY_BUFFER, id);
      f->glBufferData(GL_ARRAY_BUFFER,
                      GLsizeiptr(b.vertices.size() * sizeof(LiveVertex)),
                      b.vertices.data(), GL_STATIC_DRAW);
      if (f->glGetError() != GL_NO_ERROR)
        throw std::runtime_error("Live Render could not upload geometry");
      std::array<GLuint, 5> ids{};
      for (std::size_t i = 0; i < b.reflections.size(); ++i) {
        const auto &m = *b.reflections[i].map;
        auto &cached  = environmentCache[b.reflections[i].map];
        if (!cached) {
          std::vector<ColorPixel> pixels;
          pixels.reserve(m.pixels().size());
          for (const auto &p : m.pixels())
            pixels.push_back({p[0], p[1], p[2], 1});
          cached = texture(m.width(), m.height(), pixels.data(), false);
          ++environmentUploadCount;
        }
        ids[i] = cached;
      }
      if (b.texture)
        ids[4] = texture(b.textureWidth, b.textureHeight, b.texture->data());
      maps.push_back(ids);
    }
    frame = value;
    ++uploadCount;
  }

  void drawQuad() {
    f->glBindBuffer(GL_ARRAY_BUFFER, quad);
    f->glEnableVertexAttribArray(0);
    f->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    for (int k = 1; k < 7; ++k) f->glDisableVertexAttribArray(k);
    f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }

  void renderOcclusion(const LiveOcclusionGroup &group,
                       const QMatrix4x4 &imageToClip, int width, int height) {
    const auto &settings = group.settings;
    if (!group.count || group.first >= frame->batches.size() ||
        group.count > frame->batches.size() - group.first)
      throw std::runtime_error("Invalid Live SSAO group");
    if (std::size_t(width) * height > 8ull * 1024 * 1024)
      throw std::runtime_error("Live SSAO exceeds 8 megapixels. Use Preview");
    if (!positions || positions->size() != QSize(width, height)) {
      positions.reset();
      obscurance.reset();
      f->glActiveTexture(GL_TEXTURE0);
      QOpenGLFramebufferObjectFormat format;
      format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
      format.setInternalTextureFormat(0x8814);  // RGBA32F
      positions.reset(new QOpenGLFramebufferObject(width, height, format));
      format.setAttachment(QOpenGLFramebufferObject::NoAttachment);
      format.setInternalTextureFormat(0x881A);  // RGBA16F
      obscurance.reset(new QOpenGLFramebufferObject(width, height, format));
      for (auto *buffer : {positions.get(), obscurance.get()}) {
        if (!buffer->isValid())
          throw std::runtime_error(
              "Cannot allocate Live SSAO buffers. Use Preview");
        f->glBindTexture(GL_TEXTURE_2D, buffer->texture());
        f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      }
      f->glBindTexture(GL_TEXTURE_2D, 0);
    }
    const auto m      = imageToClip * placement(group.affine);
    const double det  = double(m(0, 0)) * m(1, 1) - double(m(0, 1)) * m(1, 0);
    const float scale = float(
        std::copysign(std::sqrt(std::abs(det) * width * height) / 2, det));
    if (!std::isfinite(scale) || scale == 0)
      throw std::runtime_error("Invalid Live SSAO image transform");
    if (!positions->bind() || !writePositions->bind())
      throw std::runtime_error("Live SSAO position pass failed. Use Preview");
    f->glDisable(GL_BLEND);
    f->glDepthMask(GL_TRUE);
    f->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    writePositions->setUniformValue("pixelScale", scale);
    for (auto i = group.first; i < group.first + group.count; ++i) {
      const auto &b = frame->batches[i];
      if (b.occlusion.get() != &group)
        throw std::runtime_error("Inconsistent Live SSAO group");
      writePositions->setUniformValue("imageToClip",
                                      imageToClip * placement(b.affine));
      f->glBindBuffer(GL_ARRAY_BUFFER, buffers[i]);
      f->glEnableVertexAttribArray(0);
      f->glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(LiveVertex),
                               nullptr);
      f->glBindBuffer(GL_ARRAY_BUFFER, occlusionBuffers[i]);
      f->glEnableVertexAttribArray(1);
      f->glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE,
                               sizeof(LiveOcclusionVertex), nullptr);
      f->glDrawArrays(GL_TRIANGLES, 0, GLsizei(b.opaqueVertices));
    }
    if (!obscurance->bind() || !evaluateOcclusion->bind())
      throw std::runtime_error("Live SSAO evaluation failed. Use Preview");
    f->glDisable(GL_DEPTH_TEST);
    f->glActiveTexture(GL_TEXTURE5);
    f->glBindTexture(GL_TEXTURE_2D, positions->texture());
    const QVector2D texel(1.f / width, 1.f / height);
    evaluateOcclusion->setUniformValue("positions", 5);
    evaluateOcclusion->setUniformValue("texel", texel);
    evaluateOcclusion->setUniformValue("radius", float(settings.radius));
    evaluateOcclusion->setUniformValue("bias", float(settings.bias));
    evaluateOcclusion->setUniformValue("taps", settings.taps);
    drawQuad();
    if (!target->bind() || !shadeOccluded->bind())
      throw std::runtime_error("Live SSAO shading failed. Use Preview");
    f->glEnable(GL_BLEND);
    f->glEnable(GL_DEPTH_TEST);
    f->glActiveTexture(GL_TEXTURE6);
    f->glBindTexture(GL_TEXTURE_2D, obscurance->texture());
    shadeOccluded->setUniformValue("positions", 5);
    shadeOccluded->setUniformValue("obscurance", 6);
    shadeOccluded->setUniformValue("texel", texel);
    shadeOccluded->setUniformValue("strength", float(settings.strength));
    shadeOccluded->setUniformValue("smoothing", settings.smoothing);
    shadeOccluded->setUniformValue("visibilityOnly",
                                   int(settings.visibilityOnly));
    if (f->glGetError() != GL_NO_ERROR)
      throw std::runtime_error(
          "Live SSAO requires float render targets. Use Preview");
  }
};
LiveGpu::LiveGpu() : m_imp(new Imp) {}
LiveGpu::~LiveGpu() { release(); }
void LiveGpu::release() {
  if (!m_imp->context && !m_imp->shader) return;
  if (QOpenGLContext::currentContext() == m_imp->context) {
    m_imp->clearFrame(true);
    if (m_imp->quad) m_imp->f->glDeleteBuffers(1, &m_imp->quad);
    m_imp->target.reset();
    m_imp->shader.reset();
    m_imp->screen.reset();
  }
  // The viewer releases before context destruction. A lost context has already
  // reclaimed its GL objects; never delete names through a replacement context.
  else {
    m_imp->target.reset();
    m_imp->shader.reset();
    m_imp->screen.reset();
  }
  m_imp.reset(new Imp);
}
std::size_t LiveGpu::uploads() const { return m_imp->uploadCount; }
std::size_t LiveGpu::environmentUploads() const {
  return m_imp->environmentUploadCount;
}
bool LiveGpu::draw(const std::shared_ptr<const LiveFrame> &frame,
                   const QMatrix4x4 &imageToClip, int width, int height,
                   QString &error) {
  if (!frame || width <= 0 || height <= 0) return false;
  auto *context = QOpenGLContext::currentContext();
  if (!context) {
    error = "Live Render has no graphics context";
    return false;
  }
  if (m_imp->context != context && m_imp->shader) release();
  auto &p   = *m_imp;
  p.context = context;
  p.f       = context->functions();
  State state(p.f);
  try {
    auto compile = [](QOpenGLShaderProgram &s, const char *v,
                      const QByteArray &f, bool positions = false) {
      if (!s.addShaderFromSourceCode(QOpenGLShader::Vertex, v) ||
          !s.addShaderFromSourceCode(QOpenGLShader::Fragment, f))
        throw std::runtime_error(s.log().toStdString());
      const char *names[] = {"position",   positions ? "world" : "normal",
                             "view",       "color",
                             "reflection", "uv",
                             "ambient"};
      for (int i = 0; i < 7; ++i) s.bindAttributeLocation(names[i], i);
      if (!s.link()) throw std::runtime_error(s.log().toStdString());
    };
    if (!p.shader) {
      if (context->isOpenGLES())
        throw std::runtime_error("Live Render requires desktop OpenGL");
      if (!context->hasExtension(QByteArrayLiteral("GL_ARB_texture_float")) &&
          context->format().majorVersion() < 3)
        throw std::runtime_error(
            "Live Render requires floating-point textures");
      p.shader.reset(new QOpenGLShaderProgram);
      p.screen.reset(new QOpenGLShaderProgram);
      compile(*p.shader, vertexShader, fragmentShader().toUtf8());
      compile(*p.screen, screenVertex, screenFragment);
      const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
      p.f->glGenBuffers(1, &p.quad);
      p.f->glBindBuffer(GL_ARRAY_BUFFER, p.quad);
      p.f->glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    }
    p.f->glActiveTexture(GL_TEXTURE0);
    if (p.frame != frame) p.upload(frame);
    if (!p.target || p.target->size() != QSize(width, height)) {
      if (std::size_t(width) * height > 16 * 1024 * 1024)
        throw std::runtime_error("Live Render viewport exceeds 16 megapixels");
      QOpenGLFramebufferObjectFormat format;
      format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
      format.setInternalTextureFormat(0x8814);  // RGBA32F
      p.target.reset(new QOpenGLFramebufferObject(width, height, format));
      if (!p.target->isValid())
        throw std::runtime_error(
            "Live Render cannot allocate a floating-point framebuffer");
    }
    const bool withOcclusion =
        std::any_of(frame->batches.begin(), frame->batches.end(),
                    [](const LiveBatch &b) { return bool(b.occlusion); });
    if (withOcclusion && !p.shadeOccluded) {
      p.writePositions.reset(new QOpenGLShaderProgram);
      p.evaluateOcclusion.reset(new QOpenGLShaderProgram);
      p.shadeOccluded.reset(new QOpenGLShaderProgram);
      compile(*p.writePositions, positionVertex, positionFragment, true);
      compile(*p.evaluateOcclusion, screenVertex, occlusionFragment);
      const auto enable = [](QByteArray source) {
        return source.replace("#version 120",
                              "#version 120\n#define LIVE_SSAO 1");
      };
      compile(*p.shadeOccluded, enable(vertexShader).constData(),
              enable(fragmentShader().toUtf8()));
    }
    if (!withOcclusion) {
      p.positions.reset();
      p.obscurance.reset();
    }
    p.target->bind();
    p.f->glViewport(0, 0, width, height);
    p.f->glDisable(GL_SCISSOR_TEST);
    p.f->glDisable(GL_CULL_FACE);
    p.f->glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    p.f->glClearColor(0, 0, 0, 0);
    p.f->glClear(GL_COLOR_BUFFER_BIT);
    p.f->glEnable(GL_BLEND);
    p.f->glBlendEquation(GL_FUNC_ADD);
    p.f->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    p.f->glDepthRangef(0, 1);
    p.f->glClearDepthf(1);
    p.f->glEnable(GL_DEPTH_TEST);
    p.f->glDepthFunc(GL_LEQUAL);
    for (std::size_t i = 0; i < frame->batches.size(); ++i) {
      const auto &b = frame->batches[i];
      p.f->glDepthMask(GL_TRUE);

      if (b.occlusion && b.occlusion->first == i)
        p.renderOcclusion(*b.occlusion, imageToClip, width, height);
      if (!b.occlusion || b.occlusion->first == i)
        p.f->glClear(GL_DEPTH_BUFFER_BIT);
      auto &shader = b.occlusion ? p.shadeOccluded : p.shader;
      shader->bind();
      shader->setUniformValue("imageToClip", imageToClip * placement(b.affine));
      shader->setUniformValue("colorScale",
                              QVector4D(b.colorScale[0], b.colorScale[1],
                                        b.colorScale[2], b.colorScale[3]));
      for (int k = 0; k < 4; ++k) {
        p.f->glActiveTexture(GL_TEXTURE0 + k);
        p.f->glBindTexture(GL_TEXTURE_2D, p.maps[i][k]);
        auto uniform = [&](const char *name) {
          return QString("%1%2").arg(name).arg(k).toLatin1();
        };
        shader->setUniformValue(uniform("environment").constData(), k);
        const bool enabled = std::size_t(k) < b.reflections.size();
        QMatrix3x3 rotation;
        QVector3D gain, settings(0, 0, 0);
        if (enabled) {
          const auto &l = b.reflections[k];
          for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
              rotation(r, c) = float(l.worldToMap[r * 3 + c]);
          gain     = QVector3D(l.gain[0], l.gain[1], l.gain[2]);
          settings = QVector3D(l.overrideMaterial ? float(l.reflectivity) : -1,
                               l.overrideMaterial ? float(l.blend) : -1, 1);
        }
        shader->setUniformValue(uniform("rotation").constData(), rotation);
        shader->setUniformValue(uniform("gain").constData(), gain);
        shader->setUniformValue(uniform("settings").constData(), settings);
      }
      p.f->glActiveTexture(GL_TEXTURE4);
      p.f->glBindTexture(GL_TEXTURE_2D, p.maps[i][4]);
      shader->setUniformValue("image", 4);
      p.f->glBindBuffer(GL_ARRAY_BUFFER, p.buffers[i]);
      const int sizes[]           = {4, 3, 3, 4, 3, 2};
      const std::size_t offsets[] = {
          offsetof(LiveVertex, position),   offsetof(LiveVertex, normal),
          offsetof(LiveVertex, view),       offsetof(LiveVertex, color),
          offsetof(LiveVertex, reflection), offsetof(LiveVertex, uv)};
      for (int k = 0; k < 6; ++k) {
        p.f->glEnableVertexAttribArray(k);
        p.f->glVertexAttribPointer(k, sizes[k], GL_FLOAT, GL_FALSE,
                                   sizeof(LiveVertex),
                                   reinterpret_cast<void *>(offsets[k]));
      }
      if (b.occlusion) {
        p.f->glBindBuffer(GL_ARRAY_BUFFER, p.occlusionBuffers[i]);
        p.f->glEnableVertexAttribArray(6);
        p.f->glVertexAttribPointer(
            6, 3, GL_FLOAT, GL_FALSE, sizeof(LiveOcclusionVertex),
            reinterpret_cast<void *>(offsetof(LiveOcclusionVertex, ambient)));
      } else
        p.f->glDisableVertexAttribArray(6);
      // Wireframe is retained by the surrounding viewer's compatibility state.
      p.f->glDrawArrays(GL_TRIANGLES, 0, GLsizei(b.opaqueVertices));
      p.f->glDepthMask(GL_FALSE);
      p.f->glDrawArrays(GL_TRIANGLES, GLint(b.opaqueVertices),
                        GLsizei(b.vertices.size() - b.opaqueVertices));
    }
    p.f->glBindFramebuffer(GL_FRAMEBUFFER, state.target());
    p.f->glViewport(0, 0, width, height);
    p.f->glDisable(GL_DEPTH_TEST);
    state.restoreScissor();
    p.screen->bind();
    p.f->glActiveTexture(GL_TEXTURE0);
    p.f->glBindTexture(GL_TEXTURE_2D, p.target->texture());
    p.screen->setUniformValue("image", 0);
    p.drawQuad();
    return true;
  } catch (const std::exception &e) {
    error = QString::fromUtf8(e.what());
    p.clearFrame(true);
    if (p.quad) p.f->glDeleteBuffers(1, &p.quad);
    p.quad = 0;
    p.shader.reset();
    p.screen.reset();
    p.target.reset();
    p.positions.reset();
    p.obscurance.reset();
    p.writePositions.reset();
    p.evaluateOcclusion.reset();
    p.shadeOccluded.reset();
    return false;
  }
}
}  // namespace otglb
