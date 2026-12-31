#pragma once

#include <QByteArray>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <vector>

namespace action_points {

// Closed curves share the first anchor at both ends. Only the first occurrence
// is addressable. Each handle, including the closing handle, has its own ID.
using Ids = std::vector<QUuid>;

inline Ids create(int count) {
  Ids ids(count);
  for (auto &id : ids) id = QUuid::createUuid();
  return ids;
}

inline void subdivide(Ids &ids, int chunk) {
  if (ids.empty()) return;
  // The split replaces one handle with two handles and a new anchor.
  const auto handle = ids.begin() + (2 * chunk + 1);
  *handle           = QUuid::createUuid();
  ids.insert(handle, {QUuid::createUuid(), QUuid::createUuid()});
}

inline void reverse(Ids &ids, bool closed) {
  if (!ids.empty()) std::reverse(ids.begin() + int(closed), ids.end());
}

// Both PLI and .vact use the same compact, canonical representation.
inline QByteArray encode(const Ids &ids) {
  QByteArray data;
  for (const auto &id : ids) data.append(id.toRfc4122());
  return data.toBase64();
}

inline Ids decode(const QByteArray &text, int count) {
  if (count <= 0 || qint64(text.size()) != (16LL * count + 2) / 3 * 4)
    return {};
  const auto bytes = QByteArray::fromBase64(text);
  if (bytes.size() != 16LL * count || bytes.toBase64() != text) return {};
  QSet<QUuid> seen;
  Ids ids;
  ids.reserve(count);
  for (int i = 0; i < count; ++i) {
    const auto id = QUuid::fromRfc4122(bytes.mid(i * 16, 16));
    if (id.isNull() || seen.contains(id)) return {};
    seen.insert(id);
    ids.push_back(id);
  }
  return ids;
}

}  // namespace action_points
