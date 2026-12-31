#include "toonz/vectoraction.h"
#include "vectoractionslots.h"
#include "vectoractionmix.h"

#include "texception.h"
#include "tstroke.h"
#include "toutputproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toonz/txsheet.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSet>

#include <cmath>
#include <memory>

namespace {

constexpr double MaxOffset = 1e9;
constexpr double MaxTime   = 3e9;

bool validTime(double time) { return time >= 0 && time <= MaxTime; }

double canonicalTime(double time) { return std::round(time * 1e9) / 1e9; }

[[noreturn]] void invalidAction() {
  throw TException("Invalid or unsupported vector Action file.");
}

bool validOffset(const TPointD &offset) {
  return std::abs(offset.x) <= MaxOffset && std::abs(offset.y) <= MaxOffset;
}

double frameRate(const TXsheet *xsheet) {
  const auto *scene = xsheet ? xsheet->getScene() : nullptr;
  const double fps =
      scene ? scene->getProperties()->getOutputProperties()->getFrameRate()
            : 24.0;
  return std::isfinite(fps) && fps > 0 ? fps : 24.0;
}

int pointCount(const TStroke &stroke) {
  return stroke.getControlPointCount() * (stroke.isSelfLoop() ? -1 : 1);
}

bool validPoint(const VectorAction &action, VectorAction::Point point) {
  const auto [stroke, index] = point;
  if (stroke < 0 || stroke >= int(action.topology.size()) || index < 0)
    return false;
  const int count = action.topology[stroke];
  // A closed stroke stores its first point again at the end.
  return index < (count < 0 ? -count - 1 : count);
}

// Called under the image mutex. Use fixed byte order and exact coordinates.
// A changed prefix must never be accepted just because point counts agree.
QByteArray prefixDigest(const TVectorImageP &image, size_t count) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QSet<QByteArray> originals;
  const bool extended = image->getStrokeCount() > count;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    QByteArray buffer;
    QDataStream stream(&buffer, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_5_0);
    const auto &stroke = *image->getStroke(i);
    stream << qint32(pointCount(stroke));
    for (int j = 0; j < stroke.getControlPointCount(); ++j) {
      const auto p = stroke.getControlPoint(j);
      stream << double(p.x) << double(p.y) << double(p.thick);
    }
    if (stream.status() != QDataStream::Ok) return {};
    if (extended) {
      const auto key =
          QCryptographicHash::hash(buffer, QCryptographicHash::Sha256);
      if (i < count)
        originals.insert(key);
      else if (originals.contains(key))
        return {};  // An identical insertion could have displaced an original.
    }
    if (i < count) hash.addData(buffer);
  }
  return hash.result();
}

bool matchesTopology(const VectorAction &action, const TVectorImageP &image) {
  const auto count = action.topology.size();
  if (image->getStrokeCount() < count) return false;
  for (size_t i = 0; i < count; ++i)
    if (pointCount(*image->getStroke(i)) != action.topology[i]) return false;
  if (image->getStrokeCount() == count) return true;
  return count && !action.sourceDigest.isEmpty() &&
         prefixDigest(image, count) == action.sourceDigest;
}

// Caller holds the drawing mutex. Never substitute an index for a lost UUID.
std::vector<int> resolve(const VectorAction &action,
                         const TVectorImageP &image) {
  std::vector<int> indices(action.topology.size(), -1);
  if (action.strokeIds.empty()) {
    if (!matchesTopology(action, image)) return {};
    for (size_t i = 0; i < indices.size(); ++i) indices[i] = int(i);
    return indices;
  }
  return vector_action_detail::resolveSlots(
      action.strokeIds, action.topology, image->getStrokeCount(),
      [&](unsigned i) { return image->getStroke(i)->actionId(); },
      [&](int i) { return pointCount(*image->getStroke(i)); });
}

// Resolve under the same lock as cloning. Playback need only visit keys.
VectorAction::PointMap resolvePoints(const VectorAction &action,
                                     const TVectorImageP &image,
                                     bool keyedOnly = false) {
  VectorAction::PointMap targets;
  const auto indices = resolve(action, image);
  if (keyedOnly) {
    for (const auto &[point, keys] : action.channels) {
      if (size_t(point.first) >= indices.size() || indices[point.first] < 0)
        continue;
      targets[point] = {indices[point.first], point.second};
    }
  } else {
    for (size_t i = 0; i < indices.size(); ++i) {
      if (indices[i] < 0) continue;
      for (int j = 0; validPoint(action, {int(i), j}); ++j)
        targets[{int(i), j}] = {indices[i], j};
    }
  }
  return targets;
}

void mixLayer(const TimedVectorAction &layer, const TVectorImageP &image,
              VectorAction::Offsets &offsets) {
  if (!layer.action || layer.seconds < 0 || layer.action->channels.empty())
    return;
  vector_action_detail::mixChannels(
      resolvePoints(*layer.action, image, true), layer.seconds, layer.playback,
      [&](VectorAction::Point point, double t) {
        return layer.action->sample(point, t);
      },
      offsets);
}

}  // namespace

VectorAction VectorAction::forDrawing(const TVectorImageP &image,
                                      bool assignIds) {
  VectorAction action;
  QMutexLocker lock(image->getMutex());
  QSet<QUuid> seen;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    auto *stroke = image->getStroke(i);
    action.topology.push_back(pointCount(*stroke));
    if (!assignIds) continue;
    const auto id =
        stroke->actionId().isNull() ? QUuid::createUuid() : stroke->actionId();
    if (seen.contains(id))
      throw TException("Duplicate vector stroke identity.");
    seen.insert(id);
    action.strokeIds.push_back(id);
  }
  for (size_t i = 0; i < action.strokeIds.size(); ++i)
    image->getStroke(i)->setActionId(action.strokeIds[i]);
  action.sourceDigest = prefixDigest(image, action.topology.size());
  return action;
}

std::vector<int> VectorAction::strokeIndices(const TVectorImageP &image) const {
  if (!image) return {};
  QMutexLocker lock(image->getMutex());
  return resolve(*this, image);
}

VectorAction::PointMap VectorAction::resolvedPoints(
    const TVectorImageP &image) const {
  if (!image) return {};
  QMutexLocker lock(image->getMutex());
  return resolvePoints(*this, image);
}

bool VectorAction::matches(const TVectorImageP &image) const {
  return !strokeIndices(image).empty();
}

QByteArray VectorAction::write() const {
  QJsonArray strokes, tracks;
  for (int count : topology) strokes.append(count);
  for (const auto &[point, keys] : channels) {
    QJsonArray entries;
    for (const auto &[time, offset] : keys)
      entries.append(QJsonArray{time, offset.x, offset.y});
    tracks.append(QJsonArray{point.first, point.second, entries});
  }
  QJsonObject object{{"format", "OT3D Vector Action"},
                     {"version", 1},
                     {"strokes", strokes},
                     {"tracks", tracks}};
  if (!strokeIds.empty()) {
    if (strokeIds.size() != topology.size()) invalidAction();
    QJsonArray ids;
    for (const auto &id : strokeIds) ids.append(id.toString());
    object.insert("version", 2);
    object.insert("strokeIds", ids);
  }
  if (!sourceDigest.isEmpty())
    object.insert("sourceDigest", QString::fromLatin1(sourceDigest.toHex()));
  const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
  if (bytes.size() > MaxBytes)
    throw TException("Vector Action exceeds the file size limit.");
  return bytes;
}

VectorAction VectorAction::read(const QByteArray &bytes) {
  if (bytes.size() > MaxBytes) invalidAction();
  const auto object  = QJsonDocument::fromJson(bytes).object();
  const auto strokes = object.value("strokes");
  const auto tracks  = object.value("tracks");
  const auto version = object.value("version").toInt();
  if (object.value("format") != QJsonValue("OT3D Vector Action") ||
      (version != 1 && version != 2) || !strokes.isArray() || !tracks.isArray())
    invalidAction();

  VectorAction action;
  if (object.contains("sourceDigest")) {
    const auto hex = object.value("sourceDigest").toString().toLatin1();
    if (hex.size() != 64) invalidAction();
    action.sourceDigest = QByteArray::fromHex(hex);
    if (action.sourceDigest.toHex() != hex) invalidAction();
  }
  for (const auto value : strokes.toArray()) {
    const int count = value.toInt();
    if (!count || count < -MaxBytes || count > MaxBytes) invalidAction();
    action.topology.push_back(count);
  }
  if (version == 2) {
    const auto ids = object.value("strokeIds").toArray();
    if (ids.isEmpty() || ids.size() != strokes.toArray().size())
      invalidAction();
    QSet<QUuid> seen;
    for (const auto value : ids) {
      const QUuid id(value.toString());
      if (id.isNull() || seen.contains(id)) invalidAction();
      seen.insert(id);
      action.strokeIds.push_back(id);
    }
  } else if (object.contains("strokeIds")) {
    invalidAction();
  }
  for (const auto value : tracks.toArray()) {
    const auto track = value.toArray();
    if (track.size() != 3 || !track.at(2).isArray()) invalidAction();
    const Point point(track.at(0).toInt(-1), track.at(1).toInt(-1));
    if (!validPoint(action, point)) invalidAction();
    Keys keys;
    for (const auto entry : track.at(2).toArray()) {
      const auto key = entry.toArray();
      if (key.size() != 3 || !key.at(0).isDouble() || !key.at(1).isDouble() ||
          !key.at(2).isDouble())
        invalidAction();
      const double time = key.at(0).toDouble();
      const TPointD offset(key.at(1).toDouble(), key.at(2).toDouble());
      if (!validTime(time) || !validOffset(offset) ||
          !keys.emplace(canonicalTime(time), offset).second)
        invalidAction();
    }
    if (keys.empty() || !action.channels.emplace(point, std::move(keys)).second)
      invalidAction();
  }
  return action;
}

TPointD VectorAction::sample(Point point, double seconds) const {
  const auto channel = channels.find(point);
  if (channel == channels.end() || channel->second.empty()) return {};
  const auto &keys = channel->second;
  const auto next  = keys.lower_bound(seconds);
  if (next == keys.begin()) return next->second;
  const auto previous = std::prev(next);
  if (next == keys.end()) return previous->second;
  const double t =
      (seconds - previous->first) / (next->first - previous->first);
  return previous->second * (1 - t) + next->second * t;
}

void VectorAction::setKeys(double seconds, const Offsets &offsets) {
  if (!validTime(seconds)) invalidAction();
  seconds = canonicalTime(seconds);
  for (const auto &[point, offset] : offsets)
    if (!validPoint(*this, point) || !validOffset(offset)) invalidAction();
  for (const auto &[point, offset] : offsets) {
    auto &keys = channels[point];
    if (keys.empty() && seconds > 0) keys.emplace(0, TPointD());
    keys[seconds] = offset;
  }
}

void VectorAction::replaceKeys(Point point, Keys keys) {
  if (!validPoint(*this, point)) invalidAction();
  for (const auto &[time, offset] : keys)
    if (!validTime(time) || !validOffset(offset)) invalidAction();
  if (keys.empty())
    channels.erase(point);
  else
    channels[point] = std::move(keys);
}

double vectorActionTime(const TXsheet *xsheet, int startRow, double frame) {
  // Round to nanoseconds so revisiting a key lands on its stored time.
  return canonicalTime((frame - startRow) / frameRate(xsheet));
}

double vectorActionFrame(const TXsheet *xsheet, int startRow, double seconds) {
  return startRow + seconds * frameRate(xsheet);
}

namespace {

TVectorImageP deformDrawing(TVectorImageP result,
                            const VectorAction::Offsets &offsets) {
  result->findRegions();
  std::vector<int> changed;
  std::vector<TStroke *> oldStrokes;
  std::vector<std::unique_ptr<TStroke>> oldCopies;
  for (const auto &[point, offset] : offsets) {
    const auto [stroke, index] = point;
    auto *curve                = result->getStroke(stroke);
    if (changed.empty() || changed.back() != stroke) {
      changed.push_back(stroke);
      oldCopies.push_back(std::make_unique<TStroke>(*curve));
      oldStrokes.push_back(oldCopies.back().get());
    }
    const TPointD position =
        static_cast<TPointD>(curve->getControlPoint(index)) + offset;
    curve->setControlPoint(index, position);
    if (index == 0 && curve->isSelfLoop())
      curve->setControlPoint(curve->getControlPointCount() - 1, position);
  }
  result->notifyChangedStrokes(changed, oldStrokes, false);
  return result;
}

}  // namespace

TVectorImageP VectorAction::poseStack(const TVectorImageP &image,
                                      const std::vector<TimedAction> &actions) {
  if (!image) return image;
  Offsets offsets;
  TVectorImageP copy;
  {
    // Resolve and clone under one lock so an edit cannot move a target
    // between reading its UUID and applying the accumulated offset.
    QMutexLocker lock(image->getMutex());
    for (const auto &layer : actions) mixLayer(layer, image, offsets);
    if (offsets.empty()) return image;
    copy = image->clone();
  }
  return deformDrawing(copy, offsets);
}

VectorAction::Offsets VectorAction::keysForMovement(
    const TVectorImageP &image, const std::vector<TimedAction> &actions,
    int active, const Offsets &deltas) {
  if (!image || active < 0 || active >= int(actions.size())) return {};
  const auto &layer = actions[active];
  if (!layer.action || layer.seconds < 0 || !layer.playback.enabled(false))
    return {};
  QMutexLocker lock(image->getMutex());
  Offsets lower;
  if (layer.playback.retained() != 1)
    for (int i = 0; i < active; ++i) mixLayer(actions[i], image, lower);

  // Later Blend and Replace layers can attenuate just some of the targets.
  std::map<Point, double> retention;
  for (const auto &entry : deltas) retention[entry.first] = 1;
  for (size_t i = active + 1; i < actions.size(); ++i) {
    const auto &above = actions[i];
    if (!above.action || above.seconds < 0 || above.playback.retained() == 1)
      continue;
    for (const auto &entry : resolvePoints(*above.action, image, true)) {
      auto it = retention.find(entry.second);
      if (it != retention.end()) it->second *= above.playback.retained();
    }
  }
  Offsets keys;
  for (const auto &[key, point] : resolvePoints(*layer.action, image)) {
    const auto delta = deltas.find(point);
    if (delta == deltas.end()) continue;
    if (retention.at(point) == 0)
      throw TException(QObject::tr("A later Action replaces a selected point. "
                                   "Solo the active layer before editing it.")
                           .toStdWString());
    keys[key] = vector_action_detail::movementKey(
        layer.playback, layer.action->sample(key, layer.seconds),
        layer.action->channels.count(key) != 0, lower[point],
        retention.at(point), delta->second);
  }
  if (keys.size() != deltas.size())
    throw TException(
        QObject::tr("A selected Action point is no longer available.")
            .toStdWString());
  return keys;
}

TVectorImageP VectorAction::pose(const TVectorImageP &image,
                                 double seconds) const {
  return poseStack(image, {{this, seconds}});
}

TVectorImageP offsetVectorDrawing(const TVectorImageP &image,
                                  const VectorAction::Offsets &offsets) {
  if (!image || offsets.empty()) return image;
  TVectorImageP copy;
  {
    QMutexLocker lock(image->getMutex());
    copy = image->clone();
  }
  return deformDrawing(copy, offsets);
}
