#pragma once

#include "tgeometry.h"
#include "tvectorimage.h"
#include "toonz/vectoractionplayback.h"

#include <QByteArray>
#include <QUuid>

#include <map>
#include <utility>
#include <vector>

#undef DVAPI
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

class TXsheet;

struct VectorAction {
  using Point   = std::pair<int, int>;  // Action stroke and point slots.
  using Keys  = std::map<double, TPointD>;
  using Offsets = std::map<Point, TPointD>;

  static constexpr int MaxBytes = 16 * 1024 * 1024;

  // Ordered control point counts. A negative count denotes a closed stroke.
  std::vector<int> topology;
  std::map<Point, Keys> channels;

  // Optional evidence for append-only playback of an unchanged prefix.
  QByteArray sourceDigest;

  // Version 2 channels use immutable slots. Missing targets retain their keys.
  std::vector<QUuid> strokeIds;
  // v3 keeps both slot numbers stable. Explicit overrides allow recovery
  // across split/join without moving the channels in the Function Editor.
  using Target = std::pair<QUuid, QUuid>;
  std::vector<std::vector<QUuid>> pointIds;
  std::map<Point, Target> remaps;
  DVAPI void remap(Point channel, Point destination,
                   const TVectorImageP &image);
  DVAPI static VectorAction forDrawing(const TVectorImageP &image,
                                       bool assignIds = true);
  DVAPI std::vector<int> strokeIndices(const TVectorImageP &image) const;
  DVAPI bool matches(const TVectorImageP &image) const;
  DVAPI QByteArray write() const;
  DVAPI static VectorAction read(const QByteArray &bytes);
  using TimedAction = TimedVectorAction;
  using PointMap    = std::map<Point, Point>;
  DVAPI PointMap resolvedPoints(const TVectorImageP &image) const;
  DVAPI static Offsets keysForMovement(const TVectorImageP &image,
                                       const std::vector<TimedAction> &actions,
                                       int active, const Offsets &deltas);
  DVAPI static TVectorImageP poseStack(const TVectorImageP &image,
                                       const std::vector<TimedAction> &actions);
  DVAPI TPointD sample(Point point, double seconds) const;
  DVAPI TVectorImageP pose(const TVectorImageP &image, double seconds) const;
  DVAPI void setKeys(double seconds, const Offsets &offsets);
  DVAPI void replaceKeys(Point point, Keys keys);
};

DVAPI double vectorActionTime(const TXsheet *xsheet, int startRow,
                              double frame);
DVAPI double vectorActionFrame(const TXsheet *xsheet, int startRow,
                               double seconds);
DVAPI TVectorImageP offsetVectorDrawing(const TVectorImageP &image,
                                        const VectorAction::Offsets &offsets);
