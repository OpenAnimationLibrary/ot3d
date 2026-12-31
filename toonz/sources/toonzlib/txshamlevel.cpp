#include "toonz/txshamlevel.h"
#include "amaction.h"
#include "ambones.h"
#include "amsculpt.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "tstream.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <zlib.h>
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <cstring>
#include <set>
#include <unordered_map>

DEFINE_CLASS_CODE(TXshAMLevel, 55)
PERSIST_IDENTIFIER(TXshAMLevel, "amModelLevel")

namespace {
std::shared_ptr<const otam::Mesh> buildMesh(
    const otam::Model &model, const std::vector<std::string> &warnings,
    const std::shared_ptr<const otam::VisibilityMask> &mask) {
  auto mesh = std::make_shared<otam::Mesh>(otam::previewMesh(model, warnings));
  if (mask) mask->applyOutput(model, *mesh);
  return mesh;
}

const int DefaultStyle = 1;
const otam::Color DefaultSurface{{0.65f, 0.65f, 0.65f}};

TPixel32 styleColor(const otam::Color &color, float opacity = 1.f) {
  return TPixel32(std::lround(color[0] * 255), std::lround(color[1] * 255),
                  std::lround(color[2] * 255), std::lround(opacity * 255));
}

std::string membershipKey(const otam::Group &group) {
  auto points = group.points;
  std::sort(points.begin(), points.end());
  points.erase(std::unique(points.begin(), points.end()), points.end());
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (auto id : points) {
    hash.addData(QByteArray::number(qulonglong(id)));
    hash.addData(",", 1);
  }
  return hash.result().toHex().toStdString();
}
TXshAMLevel::PointValue pointValue(const otam::ControlPoint &point) {
  return {point.position, point.bias};
}

bool validPointValue(const TXshAMLevel::PointValue &value) {
  const auto finite = [](double n) { return std::isfinite(n); };
  return std::all_of(value.position.begin(), value.position.end(), finite) &&
         std::all_of(value.bias.begin(), value.bias.end(), finite);
}

// Scene version 1 uses the original atlas and tightly packed premultiplied
// RGBA bytes, independent of the native byte order of Qt's ARGB32 format.
constexpr int PaintChunk = 48 * 1024;

QByteArray packPaint(const QImage &pixels) {
  const auto rgba =
      pixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
  if (rgba.isNull())
    throw std::runtime_error("Could not convert paint pixels.");
  const uLong bytes = uLong(rgba.width() * rgba.height() * 4);
  uLongf size       = compressBound(bytes);
  QByteArray packed(int(size), Qt::Uninitialized);
  if (compress2(reinterpret_cast<Bytef *>(packed.data()), &size,
                rgba.constBits(), bytes, Z_BEST_SPEED) != Z_OK)
    throw std::runtime_error("Could not compress paint pixels.");
  packed.resize(int(size));
  packed.squeeze();
  return packed;
}

QImage unpackPaint(const QByteArray &packed, int resolution) {
  QImage rgba(resolution, resolution, QImage::Format_RGBA8888_Premultiplied);
  if (rgba.isNull())
    throw std::runtime_error("Could not allocate paint pixels.");
  // Never trust an image size from the stream or let a decoder grow the buffer.
  z_stream stream{};
  stream.next_in =
      reinterpret_cast<Bytef *>(const_cast<char *>(packed.constData()));
  stream.avail_in  = uInt(packed.size());
  stream.next_out  = rgba.bits();
  stream.avail_out = uInt(resolution * resolution * 4);
  if (inflateInit(&stream) != Z_OK)
    throw std::runtime_error("Could not open paint data.");
  const int result = inflate(&stream, Z_FINISH);
  inflateEnd(&stream);
  if (result != Z_STREAM_END || stream.avail_in || stream.avail_out)
    throw std::runtime_error("Invalid A:M paint data.");
  return rgba.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// A short stroke on a 4K atlas usually changes only a handful of scanlines.
// Reuse hashes of byte-identical rows. Include each painted row's index so
// blank rows can be skipped without making a vertical move invisible.
QByteArray paintDigest(const QImage &pixels, const QImage *previous = nullptr,
                       std::vector<QByteArray> *cache = nullptr) {
  if (pixels.isNull()) throw std::runtime_error("Missing paint pixels.");
  const int bytes = pixels.width() * 4;
  const QByteArray zero(bytes, 0);
  std::vector<QByteArray> rows(pixels.height());
  const bool reuse = previous && cache && cache->size() == rows.size();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  bool blank = true;
  for (int y = 0; y < pixels.height(); ++y) {
    const auto *line = pixels.constScanLine(y);
    if (reuse && !std::memcmp(line, previous->constScanLine(y), bytes)) {
      rows[y] = (*cache)[y];
    } else if (std::memcmp(line, zero.constData(), bytes)) {
      const auto *row = reinterpret_cast<const QRgb *>(line);
      for (int x = 0; x < pixels.width(); ++x) {
        const QRgb p = row[x];
        if (std::max({qRed(p), qGreen(p), qBlue(p)}) > qAlpha(p))
          throw std::runtime_error("Invalid premultiplied A:M paint color.");
      }
      rows[y] = QCryptographicHash::hash(
          QByteArray::fromRawData(reinterpret_cast<const char *>(line), bytes),
          QCryptographicHash::Sha256);
    }
    if (rows[y].isEmpty()) continue;
    hash.addData(reinterpret_cast<const char *>(&y), sizeof(y));
    hash.addData(rows[y]);
    blank = false;
  }
  const auto digest = blank ? QByteArray{} : hash.result();
  if (cache) *cache = std::move(rows);
  return digest;
}

std::shared_ptr<const AMPaintSurface> makeSurface(
    const otam::Model &model, int resolution, const QByteArray &packed = {},
    std::vector<QByteArray> *cache = nullptr) {
  auto surface    = std::make_shared<AMPaintSurface>();
  surface->layout = otam::makePaintLayout(model, resolution);
  if (!packed.isEmpty()) {
    surface->pixels = unpackPaint(packed, resolution);
    surface->digest = paintDigest(surface->pixels, nullptr, cache);
    if (surface->digest.isEmpty())
      throw std::runtime_error("Unexpected empty A:M paint data.");
    return surface;
  }
  surface->pixels =
      QImage(resolution, resolution, QImage::Format_ARGB32_Premultiplied);
  if (surface->pixels.isNull())
    throw std::runtime_error("Could not allocate the paint surface.");
  surface->pixels.fill(Qt::transparent);
  return surface;
}
}  // namespace

AMModelRepairNeeded::AMModelRepairNeeded(const std::string &message,
                                         otam::MixedBiasRepair repair)
    : TException(message), repair(std::move(repair)) {}
AMModelRepairNeeded::~AMModelRepairNeeded() = default;

TXshAMLevel::TXshAMLevel(std::wstring name)
    : TXshLevel(m_classCode, name), m_palette(new TPalette) {
  m_type = AM_XSHLEVEL;
  m_palette->getStyle(DefaultStyle)->setMainColor(styleColor(DefaultSurface));
  m_palette->getStyle(DefaultStyle)->setName(L"Default Surface");
}
TXshAMLevel::~TXshAMLevel() = default;
void TXshAMLevel::setPath(const TFilePath &path, bool keepCached) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_path == path) return;
  m_path = path;
  if (keepCached) return;  // Re-encode the same physical source after Save As.
  discardPaintCacheLocked();
  m_document.reset();
  m_editableModel.reset();
  m_visibilityMask.reset();
  m_mesh.reset();
  m_renderMesh.reset();
  m_renderPalette.reset();
  m_colorOverrides.clear();
  m_actionSample = {};
  m_deformationSample = {};
  m_revision.clear();
  m_error.clear();
}
void TXshAMLevel::getFids(std::vector<TFrameId> &fids) const {
  if (!isEmpty()) fids.push_back(TFrameId(1));
}
void TXshAMLevel::loadData(TIStream &is) {
  std::string tag;
  while (is.matchTag(tag)) {
    if (tag == "name") {
      std::wstring name;
      is >> name;
      setName(name);
    } else if (tag == "path")
      is >> m_path;
    else if (tag == "surfacePalette") {
      m_palette->loadData(is);
      if (m_palette->getStyleCount() <= DefaultStyle)
        throw TException("A:M palette: missing default surface style");
    } else if (tag == "surfaceStyles") {
      std::string child;
      while (is.matchTag(child)) {
        if (child != "group")
          throw TException("A:M palette: expected a group binding");
        std::string key, token;
        int alpha                 = 255;
        const bool hasSourceAlpha = is.getTagParam("sourceAlpha", token);
        if (hasSourceAlpha) {
          const auto end    = token.data() + token.size();
          const auto parsed = std::from_chars(token.data(), end, alpha);
          if (parsed.ec != std::errc() || parsed.ptr != end || alpha < 0 ||
              alpha > 255)
            throw TException("A:M palette: invalid source alpha");
        }
        int id, red, green, blue;
        is >> key >> id >> red >> green >> blue;
        if (id <= DefaultStyle || id >= 4096 || red < 0 || red > 255 ||
            green < 0 || green > 255 || blue < 0 || blue > 255 ||
            m_groupStyles.size() >= 4094)
          throw TException("A:M palette: invalid group binding");
        const TPixel32 source(red, green, blue, alpha);
        m_groupStyles.emplace(key, SurfaceStyle{id, source, hasSourceAlpha});
        is.closeChild();
      }
    } else if (tag == "blankPaintSurface" || tag == "paintSurface") {
      if (m_paintResolution)
        throw TException("A:M level: duplicate paint surface");
      int version = 0;
      is >> version >> m_paintRevision >> m_paintResolution;
      if (version != 1 || m_paintRevision.size() != 64 ||
          m_paintRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos ||
          (m_paintResolution != 1024 && m_paintResolution != 2048 &&
           m_paintResolution != 4096))
        throw TException("A:M level: invalid paint surface");
      if (tag == "paintSurface") {
        const int limit =
            int(compressBound(m_paintResolution * m_paintResolution * 4));
        while (!is.eos()) {
          std::string encoded;
          is >> encoded;
          if (encoded.size() > PaintChunk / 3 * 4 || encoded.size() % 4)
            throw TException("A:M level: invalid paint data size");
          const auto decoded =
              QByteArray::fromBase64(QByteArray::fromStdString(encoded),
                                     QByteArray::AbortOnBase64DecodingErrors);
          if (decoded.isEmpty() ||
              decoded.size() > limit - m_paintData.size() ||
              (decoded.size() != PaintChunk && !is.eos()))
            throw TException("A:M level: invalid paint surface payload");
          m_paintData += decoded;
        }
        if (m_paintData.isEmpty())
          throw TException("A:M level: missing paint surface payload");
      }
    } else if (tag == "controlPointEdits") {
      if (!m_editRevision.empty())
        throw TException("A:M level: duplicate control point edits");
      is >> m_editRevision;
      if (m_editRevision.size() != 64 ||
          m_editRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos)
        throw TException("A:M level: invalid control point source revision");
      const auto readNumber = [&] {
        std::string token;
        is >> token;
        bool ok;
        const double n = QByteArray::fromStdString(token).toDouble(&ok);
        if (!ok || !std::isfinite(n))
          throw TException("A:M level: invalid control point value");
        return n;
      };
      std::string child;
      while (is.matchTag(child)) {
        if (child != "point" || m_pointEdits.size() >= otam::Limits().records)
          throw TException("A:M level: invalid control point edit record");
        std::string token;
        is >> token;
        otam::Id id       = 0;
        const auto end    = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, id);
        if (parsed.ec != std::errc() || parsed.ptr != end)
          throw TException("A:M level: invalid control point ID");
        PointValue value;
        for (auto &n : value.position) n = readNumber();
        for (auto &n : value.bias) n = readNumber();
        if (!m_pointEdits.emplace(id, value).second)
          throw TException("A:M level: duplicate control point ID");
        is.closeChild();
      }
    } else if (tag == "pointVisibility") {
      if (!m_visibilityRevision.empty())
        throw TException("A:M level: duplicate visibility block");
      int version = 0;
      is >> version >> m_visibilityRevision;
      if (version != 1 || m_visibilityRevision.size() != 64 ||
          m_visibilityRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos)
        throw TException("A:M level: invalid visibility block");
      std::string child;
      while (is.matchTag(child)) {
        auto *ids = child == "hidden"      ? &m_visibility.hidden
                    : child == "isolated"  ? &m_visibility.isolated
                    : child == "invisible" ? &m_visibility.invisible
                                           : nullptr;
        if (!ids || !ids->empty())
          throw TException("A:M level: invalid visibility set");
        while (!is.eos()) {
          std::string token;
          is >> token;
          otam::Id id       = 0;
          const auto end    = token.data() + token.size();
          const auto parsed = std::from_chars(token.data(), end, id);
          if (parsed.ec != std::errc() || parsed.ptr != end ||
              ids->size() >= otam::Limits().records || !ids->insert(id).second)
            throw TException("A:M level: invalid visibility point");
        }
        if (ids->empty()) throw TException("A:M level: empty visibility set");
        is.closeChild();
      }
    } else if (tag == "pointSelectionGroups") {
      if (!m_pointGroupRevision.empty())
        throw TException("A:M level: duplicate selection group block");
      is >> m_pointGroupRevision;
      if (m_pointGroupRevision.size() != 64 ||
          m_pointGroupRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos)
        throw TException("A:M level: invalid selection group revision");
      std::string child;
      std::size_t total = 0;
      while (is.matchTag(child)) {
        if (child != "group" || m_pointGroups.size() >= 1024)
          throw TException("A:M level: invalid selection group");
        std::wstring name;
        is >> name;
        if (name.empty() || name.size() > 80 || m_pointGroups.count(name))
          throw TException("A:M level: invalid selection group name");
        std::vector<otam::Id> ids;
        std::set<otam::Id> unique;
        while (!is.eos()) {
          if (++total > otam::Limits().records)
            throw TException("A:M level: selection group limit exceeded");
          std::string token;
          is >> token;
          otam::Id id       = 0;
          const auto end    = token.data() + token.size();
          const auto parsed = std::from_chars(token.data(), end, id);
          if (parsed.ec != std::errc() || parsed.ptr != end ||
              !unique.insert(id).second)
            throw TException("A:M level: invalid selection group point");
          ids.push_back(id);
        }
        if (ids.empty()) throw TException("A:M level: empty selection group");
        m_pointGroups.emplace(std::move(name), std::move(ids));
        is.closeChild();
      }
    } else
      throw TException("A:M level: unknown scene tag " + tag);
    is.closeChild();
  }
}
void TXshAMLevel::saveData(TOStream &os) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (needsPaintPackingLocked()) {
    try {
      m_paintData = packPaint(m_paintSurface->pixels);
    } catch (const std::exception &e) {
      throw TException(e.what());
    }
  }
  os.child("name") << getName();
  os.child("path") << m_path;
  if (!m_paintData.isEmpty()) {
    os.openChild("paintSurface");
    os << 1 << m_paintRevision << m_paintResolution;
    for (int i = 0; i < m_paintData.size(); i += PaintChunk)
      os << m_paintData.mid(i, PaintChunk).toBase64().toStdString();
    os.closeChild();
  } else if (m_paintResolution)
    os.child("blankPaintSurface") << 1 << m_paintRevision << m_paintResolution;
  os.openChild("surfacePalette");
  m_palette->saveData(os);
  os.closeChild();
  if (!m_groupStyles.empty()) {
    os.openChild("surfaceStyles");
    for (const auto &[key, binding] : m_groupStyles) {
      // Retain the RGB payload so older readers can ignore the new attribute.
      const auto &source = binding.sourceColor;
      std::map<std::string, std::string> attributes;
      if (binding.hasSourceAlpha)
        attributes["sourceAlpha"] = std::to_string(source.m);
      os.openChild("group", attributes);
      os << key << binding.id << int(source.r) << int(source.g)
         << int(source.b);
      os.closeChild();
    }
    os.closeChild();
  }
  if (!m_visibility.empty()) {
    os.openChild("pointVisibility");
    os << 1 << m_visibilityRevision;
    const auto writeSet = [&](const char *tag, const std::set<otam::Id> &ids) {
      if (ids.empty()) return;
      os.openChild(tag);
      for (auto id : ids) os << std::to_string(id);
      os.closeChild();
    };
    writeSet("hidden", m_visibility.hidden);
    writeSet("isolated", m_visibility.isolated);
    writeSet("invisible", m_visibility.invisible);
    os.closeChild();
  }
  if (!m_pointGroups.empty()) {
    os.openChild("pointSelectionGroups");
    os << m_pointGroupRevision;
    for (const auto &[name, ids] : m_pointGroups) {
      os.openChild("group");
      os << name;
      for (auto id : ids) os << std::to_string(id);
      os.closeChild();
    }
    os.closeChild();
  }
  if (!m_pointEdits.empty()) {
    os.openChild("controlPointEdits");
    os << m_editRevision;
    for (const auto &[id, value] : m_pointEdits) {
      os.openChild("point");
      os << std::to_string(id);
      for (auto n : value.position)
        os << QByteArray::number(n, 'g', 17).toStdString();
      for (auto n : value.bias)
        os << QByteArray::number(n, 'g', 17).toStdString();
      os.closeChild();
    }
    os.closeChild();
  }
}
void TXshAMLevel::load() {
  const TFilePath path =
      getScene() ? getScene()->decodeFilePath(m_path) : m_path;
  try {
    QFile file(QString::fromStdWString(path.getWideString()));
    if (!file.open(QIODevice::ReadOnly))
      throw std::runtime_error("cannot open model source");
    const qint64 budget = qint64(otam::Limits().bytes);
    if (file.size() <= 0 || file.size() > budget)
      throw std::runtime_error("model source exceeds size limit or is empty");
    const QByteArray bytes = file.read(budget + 1);
    if (bytes.size() > budget || file.error() != QFileDevice::NoError)
      throw std::runtime_error(
          "model source read failed or exceeded size limit");
    auto doc = std::make_shared<otam::Document>(
        otam::parse(std::string(bytes.constData(), std::size_t(bytes.size()))));
    if (doc->models.size() != 1)
      throw std::runtime_error(
          "multiple models require a project importer; source is unchanged");
    const auto revision =
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
            .toHex()
            .toStdString();
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto &source    = doc->models.front();
    auto model            = std::shared_ptr<const otam::Model>(doc, &source);
    auto warnings         = doc->warnings;
    if (m_paintResolution && m_paintRevision != revision) {
      warnings.push_back(
          "A:M source changed. Restore the original model to "
          "resume using its paint surface.");
      discardPaintCacheLocked();
    }
    const bool staleEdits = !m_pointEdits.empty() && m_editRevision != revision;
    if (staleEdits) {
      warnings.push_back(
          "A:M source changed. Control point edits are suspended until the "
          "original source is restored.");
    } else if (!m_pointEdits.empty()) {
      auto edited         = std::make_shared<otam::Model>(source);
      std::size_t applied = 0;
      for (std::size_t i = 0; i < edited->points.size(); ++i) {
        auto &point     = edited->points[i];
        const auto edit = m_pointEdits.find(point.id);
        if (edit == m_pointEdits.end()) continue;
        if ((point.head != i || point.isSplineHook) &&
            edit->second.position != point.position)
          throw std::runtime_error("an attached point cannot own a position");
        point.position = edit->second.position;
        point.bias     = edit->second.bias;
        ++applied;
      }
      if (applied != m_pointEdits.size())
        throw std::runtime_error("control point edit refers to an unknown ID");
      otam::updateSplineHooks(*edited);
      model = std::move(edited);
    }
    std::shared_ptr<const otam::VisibilityMask> mask;
    if (!m_visibility.empty()) {
      if (m_visibilityRevision == revision)
        mask = std::make_shared<otam::VisibilityMask>(*model, m_visibility);
      else
        warnings.push_back(
            "A:M source changed. Visibility edits are suspended.");
    }
    auto mesh = buildMesh(*model, warnings, mask);
    if (mesh->triangles.empty() && mesh->splines.empty())
      throw std::runtime_error("no renderable patches or splines");
    for (const auto &warning : mesh->warnings)
      qWarning().noquote() << "A:M model:" << QString::fromStdString(warning);
    refreshPalette(source, revision);
    m_visibilityMask = std::move(mask);
    m_editableModel = staleEdits ? nullptr : std::move(model);
    m_document = std::move(doc);
    m_mesh     = std::move(mesh);
    m_renderMesh = m_mesh;
    m_colorOverrides.clear();
    m_actionSample = {};
    m_deformationSample = {};
    updatePaletteColorsLocked();
    m_revision = revision;
    m_error.clear();
  } catch (std::exception &e) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Do not silently render stale geometry after a failed explicit reload.
    discardPaintCacheLocked();
    m_document.reset();
    m_editableModel.reset();
    m_visibilityMask.reset();
    m_mesh.reset();
    m_renderMesh.reset();
    m_renderPalette.reset();
    m_colorOverrides.clear();
    m_actionSample = {};
    m_deformationSample = {};
    m_revision.clear();
    m_error = "A:M model " + path.getQString().toStdString() + ": " + e.what();
    if (auto *mixedBias = dynamic_cast<otam::MixedBiasError *>(&e))
      throw AMModelRepairNeeded(m_error, std::move(mixedBias->repair));
    throw TException(m_error);
  }
}
std::shared_ptr<const otam::Document> TXshAMLevel::document() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_document;
}
std::shared_ptr<const otam::Model> TXshAMLevel::editableModel() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_editableModel;
}

bool TXshAMLevel::hasPaintSurface() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_paintResolution != 0;
}

std::shared_ptr<const AMPaintSurface> TXshAMLevel::paintSurface() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return paintSurfaceLocked();
}

std::shared_ptr<const AMPaintSurface> TXshAMLevel::paintedSurface() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_paintData.isEmpty() && !needsPaintPackingLocked()) return {};
  return paintSurfaceLocked();
}

bool TXshAMLevel::needsPaintPackingLocked() const {
  return m_paintData.isEmpty() && m_paintSurface &&
         !m_paintSurface->digest.isEmpty();
}

void TXshAMLevel::discardPaintCacheLocked() {
  // A missing or changed source suspends access in paintSurfaceLocked().
  // Keep the latest edits so saving or restoring the MDL cannot lose them.
  if (!needsPaintPackingLocked()) m_paintSurface.reset();
  m_paintRowDigests.clear();
}

std::shared_ptr<const AMPaintSurface> TXshAMLevel::paintSurfaceLocked() const {
  if (!m_paintResolution || !m_document || m_paintRevision != m_revision)
    return {};
  if (!m_paintSurface)
    m_paintSurface = makeSurface(m_document->models.front(), m_paintResolution,
                                 m_paintData, &m_paintRowDigests);
  return m_paintSurface;
}

bool TXshAMLevel::setPaintPixels(const QImage &pixels,
                                 const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || !m_paintResolution || m_revision != sourceRevision ||
      m_paintRevision != sourceRevision ||
      pixels.format() != QImage::Format_ARGB32_Premultiplied ||
      pixels.size() != QSize(m_paintResolution, m_paintResolution))
    return false;
  const auto current = paintSurfaceLocked();
  if (!current || current->pixels == pixels) return false;
  auto next    = std::make_shared<AMPaintSurface>(*current);
  next->pixels = pixels;
  next->digest = paintDigest(pixels, &current->pixels, &m_paintRowDigests);
  // Invalidate the old payload on commit. Serialize once on the next save.
  m_paintData.clear();
  m_paintSurface = std::move(next);
  return true;
}

bool TXshAMLevel::createPaintSurface(int resolution,
                                     const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || m_paintResolution || m_revision != sourceRevision)
    return false;
  // Bind to the authored topology, independent of poses and CP edits.
  auto surface      = makeSurface(m_document->models.front(), resolution);
  m_paintRevision   = sourceRevision;
  m_paintResolution = resolution;
  m_paintSurface    = std::move(surface);
  return true;
}

bool TXshAMLevel::removePaintSurface(const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_paintResolution || m_revision != sourceRevision ||
      m_paintRevision != sourceRevision)
    return false;
  m_paintSurface.reset();
  m_paintRowDigests.clear();
  m_paintData.clear();
  m_paintRevision.clear();
  m_paintResolution = 0;
  return true;
}

bool TXshAMLevel::setControlPoint(otam::Id id, const PointValue &value,
                                  const std::string &sourceRevision) {
  return setControlPoints({{id, value}}, sourceRevision);
}

TXshAMLevel::PointGroups TXshAMLevel::pointGroups() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return !m_revision.empty() && m_pointGroupRevision == m_revision
             ? m_pointGroups
             : PointGroups{};
}

bool TXshAMLevel::setPointGroups(const PointGroups &groups,
                                 const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || m_revision.empty() || sourceRevision != m_revision ||
      groups.size() > 1024)
    return false;
  std::set<otam::Id> heads;
  const auto &points = m_editableModel->points;
  for (std::size_t i = 0; i < points.size(); ++i)
    if (points[i].head == i && !points[i].isSplineHook)
      heads.insert(points[i].id);
  std::size_t total = 0;
  for (const auto &[name, ids] : groups) {
    if (name.empty() || name.size() > 80 || ids.empty()) return false;
    std::set<otam::Id> unique;
    for (auto id : ids)
      if (++total > otam::Limits().records || !heads.count(id) ||
          !unique.insert(id).second)
        return false;
  }
  m_pointGroups        = groups;
  m_pointGroupRevision = groups.empty() ? std::string{} : m_revision;
  return true;
}

otam::PointVisibility TXshAMLevel::pointVisibility() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_visibilityMask ? m_visibility : otam::PointVisibility{};
}

std::shared_ptr<const otam::VisibilityMask> TXshAMLevel::visibilityMask()
    const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_visibilityMask;
}

bool TXshAMLevel::setPointVisibility(const otam::PointVisibility &visibility,
                                     const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || m_revision.empty() || m_revision != sourceRevision ||
      (!m_visibility.empty() && m_visibilityRevision != m_revision) ||
      m_visibility == visibility)
    return false;

  auto updated  = visibility;
  auto revision = visibility.empty() ? std::string{} : sourceRevision;
  std::shared_ptr<const otam::VisibilityMask> mask;
  try {
    if (!visibility.empty())
      mask =
          std::make_shared<otam::VisibilityMask>(*m_editableModel, visibility);
    // Editor-only changes keep the immutable output geometry and pose cache.
    if (visibility.invisible != m_visibility.invisible) {
      auto mesh       = buildMesh(*m_editableModel, m_document->warnings, mask);
      auto renderMesh = meshWithColorsLocked(mesh, m_colorOverrides);
      m_mesh          = std::move(mesh);
      m_renderMesh    = std::move(renderMesh);
      m_actionSample  = {};
      m_deformationSample = {};
    }
  } catch (const std::runtime_error &) {
    return false;
  }
  m_visibilityMask     = std::move(mask);
  m_visibility         = std::move(updated);
  m_visibilityRevision = std::move(revision);
  return true;
}

bool TXshAMLevel::setControlPoints(const PointValues &values,
                                   const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || sourceRevision != m_revision || values.empty())
    return false;

  const auto &source = m_document->models.front();
  if (values.size() > source.points.size()) return false;
  std::unordered_map<otam::Id, const PointValue *> requested;
  requested.reserve(values.size());
  for (const auto &[id, value] : values)
    if (!validPointValue(value) || !requested.emplace(id, &value).second)
      return false;

  std::vector<std::pair<std::size_t, const PointValue *>> changed;
  changed.reserve(values.size());
  for (std::size_t i = 0; i < source.points.size() && !requested.empty(); ++i) {
    const auto &point = source.points[i];
    const auto it     = requested.find(point.id);
    if (it == requested.end()) continue;
    const auto &value = *it->second;
    if (point.head != i && point.position != value.position) return false;
    if (point.isSplineHook &&
        m_editableModel->points[i].position != value.position)
      return false;
    if (!(pointValue(m_editableModel->points[i]) == value))
      changed.emplace_back(i, &value);
    requested.erase(it);
  }
  if (!requested.empty() || changed.empty()) return false;

  auto model = std::make_shared<otam::Model>(*m_editableModel);
  std::map<otam::Id, PointValue> replacements;
  for (const auto &[i, value] : changed) {
    auto &point    = model->points[i];
    point.position = value->position;
    point.bias     = value->bias;
    const PointValue stored{
        point.isSplineHook ? source.points[i].position : value->position,
        value->bias};
    if (!(pointValue(source.points[i]) == stored))
      replacements.emplace(point.id, stored);
  }
  auto editRevision = m_revision;
  auto overrides    = paletteColorOverridesLocked(
         m_renderPalette ? *m_renderPalette : *m_palette);
  std::shared_ptr<const otam::Mesh> mesh, renderMesh;
  try {
    otam::updateSplineHooks(*model);
    mesh       = buildMesh(*model, m_document->warnings, m_visibilityMask);
    renderMesh = meshWithColorsLocked(mesh, overrides);
  } catch (const std::runtime_error &e) {
    qWarning().noquote() << "A:M control point edits:" << e.what();
    return false;
  }

  // Publish the model, serialized edits and render snapshot together.
  for (const auto &change : changed)
    m_pointEdits.erase(source.points[change.first].id);
  m_pointEdits.merge(replacements);
  if (m_pointEdits.empty()) editRevision.clear();
  m_editRevision   = std::move(editRevision);
  m_editableModel = std::move(model);
  m_mesh          = std::move(mesh);
  m_renderMesh     = std::move(renderMesh);
  m_colorOverrides = std::move(overrides);
  m_actionSample   = {};
  m_deformationSample = {};
  return true;
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::mesh() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_mesh;
}
std::string TXshAMLevel::revision() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_revision;
}
std::string TXshAMLevel::error() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_error;
}

void TXshAMLevel::refreshPalette(const otam::Model &model,
                                 const std::string &revision) {
  m_palette->setPaletteName(getName());
  auto *page = m_palette->getPage(0);
  if (!page) page = m_palette->addPage(L"Surfaces");
  m_palette->getStyle(DefaultStyle)->setName(L"Default Surface");
  if (!m_palette->getStylePage(DefaultStyle)) page->addStyle(DefaultStyle);

  // Match unique control-point memberships across renames and source
  // reordering. When several groups have the same membership, also use their
  // names. Identical duplicates are only safe to match within the same file
  // revision.
  std::vector<std::string> keys(model.groups.size());
  std::map<std::string, int> counts;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    if (!model.groups[i].hasColor) continue;
    keys[i] = membershipKey(model.groups[i]);
    ++counts[keys[i]];
  }
  std::map<std::string, int> namedCounts;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    if (keys[i].empty()) continue;
    if (counts[keys[i]] > 1)
      keys[i] += ":" + QCryptographicHash::hash(
                           QByteArray::fromStdString(model.groups[i].name),
                           QCryptographicHash::Sha256)
                           .toHex()
                           .toStdString();
    ++namedCounts[keys[i]];
  }

  auto previous = std::move(m_groupStyles);
  m_groupStyles.clear();
  m_styleByGroup.assign(model.groups.size(), -1);
  std::set<int> usedStyles;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    auto &key         = keys[i];
    const auto &group = model.groups[i];
    if (key.empty()) continue;
    if (namedCounts[key] > 1) key += ":" + revision + ":" + std::to_string(i);
    const auto source = styleColor(group.color, group.opacity);
    auto old          = previous.find(key);
    int id            = -1;
    if (old != previous.end() && old->second.id < m_palette->getStyleCount() &&
        !usedStyles.count(old->second.id)) {
      id          = old->second.id;
      auto *style = m_palette->getStyle(id);
      if (!style->hasMainColor() || !m_palette->getStylePage(id)) {
        m_palette->setStyle(id, source);
      } else if (m_palette->getKeyframeCount(id) == 0) {
        // Refresh RGB and alpha independently. Without a previous source
        // alpha, keep the scene's existing palette value on the first load.
        const auto &before = old->second.sourceColor;
        const auto current = style->getMainColor();
        auto updated       = current;
        if (current.r == before.r && current.g == before.g &&
            current.b == before.b)
          updated = source;
        const bool followAlpha =
            old->second.hasSourceAlpha && current.m == before.m;
        updated.m = followAlpha ? source.m : current.m;
        if (updated != current) style->setMainColor(updated);
      }
    } else {
      id = m_palette->addStyle(source);
    }
    if (id < 0)
      continue;  // The palette's style limit leaves the source surface intact.
    if (!m_palette->getStylePage(id)) page->addStyle(id);
    const auto name = QString::fromStdString(group.name);
    m_palette->getStyle(id)->setName(
        name.isEmpty()
            ? QStringLiteral("Group %1").arg(qulonglong(i + 1)).toStdWString()
            : name.toStdWString());
    m_groupStyles.emplace(key, SurfaceStyle{id, source});
    m_styleByGroup[i] = id;
    usedStyles.insert(id);
  }

  // Hide orphaned bindings without recycling style IDs that undo commands
  // or the palette UI could still refer to.
  for (const auto &[key, binding] : previous) {
    if (usedStyles.count(binding.id) ||
        binding.id >= m_palette->getStyleCount())
      continue;
    if (auto *oldPage = m_palette->getStylePage(binding.id))
      oldPage->removeStyle(oldPage->search(binding.id));
  }
}

bool TXshAMLevel::updatePaletteColorsLocked() {
  if (!m_mesh) return false;
  const bool wasAnimated = bool(m_renderPalette);
  if (m_palette->isAnimated()) {
    m_renderPalette = m_palette->clone();
    // The clone can start at the UI's current frame with an edited style.
    // Reset its frame so the first render always evaluates the saved keys.
    m_renderPalette->setFrame(-1);
    return true;
  }
  m_renderPalette.reset();
  return updateRenderMeshLocked(*m_palette) || wasAnimated;
}

std::map<int, TPixel32> TXshAMLevel::paletteColorOverridesLocked(
    const TPalette &palette) const {
  std::map<int, TPixel32> overrides;
  auto resolve = [&](int id, const TPixel32 &source) {
    if (id >= palette.getStyleCount() || !palette.getStylePage(id)) return;
    const auto *style = palette.getStyle(id);
    if (!style->hasMainColor()) return;
    const auto color = style->getMainColor();
    if (color != source) overrides.emplace(id, color);
  };
  resolve(DefaultStyle, styleColor(DefaultSurface));
  for (const auto &[key, binding] : m_groupStyles)
    resolve(binding.id, binding.sourceColor);
  return overrides;
}

bool TXshAMLevel::updateRenderMeshLocked(const TPalette &palette,
                                         bool deferPalette) const {
  auto overrides = paletteColorOverridesLocked(palette);
  if (overrides == m_colorOverrides) return false;
  if (deferPalette && !overrides.empty())
    m_renderMesh.reset();
  else
    m_renderMesh = meshWithColorsLocked(m_mesh, overrides);
  m_colorOverrides = std::move(overrides);
  return true;
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::meshWithColorsLocked(
    const std::shared_ptr<const otam::Mesh> &mesh,
    const std::map<int, TPixel32> &overrides) const {
  if (overrides.empty()) return mesh;
  auto colored = std::make_shared<otam::Mesh>(*mesh);
  for (std::size_t i = 0; i < colored->splineStyles.size(); ++i) {
    const auto found = overrides.find(m_styleByGroup.at(i));
    if (found == overrides.end()) continue;
    const auto &p            = found->second;
    colored->splineStyles[i] = {
        {{p.r / 255.f, p.g / 255.f, p.b / 255.f}}, p.m / 255.f, true};
  }
  for (auto &triangle : colored->triangles) {
    const int style = triangle.colorGroup < 0
                          ? DefaultStyle
                          : m_styleByGroup.at(triangle.colorGroup);
    auto color      = overrides.find(style);
    if (color != overrides.end()) {
      const auto p     = color->second;
      triangle.color   = {{p.r / 255.f, p.g / 255.f, p.b / 255.f}};
      triangle.opacity = p.m / 255.f;
    }
  }
  return colored;
}

void TXshAMLevel::sampleActionLocked(
    const std::shared_ptr<const otam::Action> &action, double seconds) const {
  // Cache one immutable pose and its geometry. A renderer can hold either
  // snapshot after the scene changes or this cache is replaced.
  seconds = std::min(seconds, action->duration);
  if (m_actionSample.action.lock() == action &&
      m_actionSample.seconds == seconds)
    return;
  ActionSample sample;
  sample.action  = action;
  sample.seconds = seconds;
  try {
    auto model = std::make_shared<otam::Model>(*m_editableModel);
    otam::applyAction(*action, *model, seconds);
    otam::updateSplineHooks(*model);
    sample.mesh  = buildMesh(*model, m_document->warnings, m_visibilityMask);
    sample.model = std::move(model);
  } catch (const std::runtime_error &e) {
    sample.warning = std::string("A:M action skipped: ") + e.what();
  }
  m_actionSample = std::move(sample);
}

std::shared_ptr<const otam::Model> TXshAMLevel::actionModel(
    const std::shared_ptr<const otam::Action> &action, double seconds) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || !action || action->channels.empty() || seconds < 0)
    return m_editableModel;
  sampleActionLocked(action, seconds);
  return m_actionSample.model ? m_actionSample.model : m_editableModel;
}

bool TXshAMLevel::updatePaletteColors() {
  std::lock_guard<std::mutex> lock(m_mutex);
  return updatePaletteColorsLocked();
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::renderMesh(int frame) const {
  return renderMesh(frame, {}, 0);
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::renderMesh(
    int frame, const std::shared_ptr<const otam::Action> &action,
    double seconds, const std::vector<otam::PlasticBone> &bones,
    const std::shared_ptr<const otam::BoneAnimation> &animation,
    double boneFrame, AMLevelCagePose *cagePose, const AMSculptBinding *binding,
    std::shared_ptr<const otam::Model> *posedModel, bool deferPalette) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  deferPalette = deferPalette && cagePose && m_editableModel;
  if (m_renderPalette && m_renderPalette->getFrame() != frame) {
    m_renderPalette->setFrame(frame);
    updateRenderMeshLocked(*m_renderPalette, deferPalette);
  }
  // A Viewer request can follow a queued sample at the very same frame.
  if (!deferPalette && !m_renderMesh && m_mesh)
    m_renderMesh = meshWithColorsLocked(m_mesh, m_colorOverrides);
  if (!m_editableModel) return m_renderMesh;
  const auto base = deferPalette ? m_mesh : m_renderMesh;

  const bool sampleAction = action && !action->channels.empty() && seconds >= 0;
  if (sampleAction) sampleActionLocked(action, seconds);
  const auto pose = sampleAction && m_actionSample.model ? m_actionSample.model
                                                         : m_editableModel;
  if (posedModel) *posedModel = pose;
  const auto sculpt = binding && binding->level.getPointer() == this &&
                              binding->revision == m_revision
                          ? binding->action
                          : nullptr;
  if (cagePose) {
    cagePose->visibility   = m_visibilityMask;
    cagePose->rest         = m_editableModel;
    cagePose->actionPose   = pose;
    cagePose->animation    = animation;
    cagePose->plasticBones = bones;
    cagePose->boneFrame    = boneFrame;
    cagePose->sculpt.reset();
    cagePose->paletteColors.clear();
    const auto storeColor = [&](int group, int style) {
      const auto color = m_colorOverrides.find(style);
      if (color != m_colorOverrides.end())
        cagePose->paletteColors.emplace(group, color->second);
    };
    if (!m_colorOverrides.empty()) {
      storeColor(-1, DefaultStyle);
      for (int i = 0; i < int(m_styleByGroup.size()); ++i)
        storeColor(i, m_styleByGroup[i]);
    }
  }
  if (animation || !bones.empty() || sculpt) {
    const double poseFrame = animation || sculpt ? boneFrame : 0;
    if (m_deformationSample.pose.lock() != pose ||
        m_deformationSample.plasticBones != bones ||
        m_deformationSample.animation != animation ||
        m_deformationSample.sculptAction != sculpt ||
        m_deformationSample.frame != poseFrame) {
      DeformationSample sample;
      sample.pose         = pose;
      sample.plasticBones = bones;
      sample.animation    = animation;
      sample.sculptAction = sculpt;
      sample.frame        = poseFrame;
      auto posed          = std::make_shared<otam::Model>(*pose);
      bool moved =
          animation && otam::applyBoneAnimation(*posed, *animation, poseFrame);
      moved |= otam::applyPlasticBones(*m_editableModel, *posed, bones);
      auto warnings = m_document->warnings;
      if (sculpt) {
        try {
          auto correction = std::make_shared<const otam::SculptPose>(
              otam::sampleSculpt(*sculpt, poseFrame));
          moved |= otam::applySculpt(*posed, *correction);
          sample.sculpt = std::move(correction);
        } catch (const std::runtime_error &error) {
          // A bad scene target must not discard the underlying rig.
          warnings.push_back(std::string("A:M sculpt skipped: ") +
                             error.what());
          moved = true;
        }
      }
      if (moved) {
        if (!sample.sculpt) otam::updateSplineHooks(*posed);
        sample.mesh  = buildMesh(*posed, warnings, m_visibilityMask);
        sample.model = std::move(posed);
      }
      m_deformationSample = std::move(sample);
    }
    if (cagePose) cagePose->sculpt = m_deformationSample.sculpt;
    if (m_deformationSample.mesh) {
      if (posedModel) *posedModel = m_deformationSample.model;
      auto mesh = deferPalette ? m_deformationSample.mesh
                               : meshWithColorsLocked(m_deformationSample.mesh,
                                                      m_colorOverrides);
      if (!sampleAction || m_actionSample.warning.empty()) return mesh;
      auto fallback = std::make_shared<otam::Mesh>(*mesh);
      fallback->warnings.push_back(m_actionSample.warning);
      return fallback;
    }
  }

  if (!sampleAction) return base;
  if (!m_actionSample.mesh) {
    auto fallback = std::make_shared<otam::Mesh>(*base);
    fallback->warnings.push_back(m_actionSample.warning);
    return fallback;
  }
  if (deferPalette) return m_actionSample.mesh;
  return meshWithColorsLocked(m_actionSample.mesh, m_colorOverrides);
}

std::map<int, TPixel32> TXshAMLevel::sourceStyleColors() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::map<int, TPixel32> colors{{DefaultStyle, styleColor(DefaultSurface)}};
  for (const auto &[key, binding] : m_groupStyles)
    colors.emplace(binding.id, binding.sourceColor);
  return colors;
}
