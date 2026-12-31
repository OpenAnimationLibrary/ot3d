#pragma once

#include "ammodel.h"

#include <map>
#include <string_view>

namespace otam {

// HashTime.h. Text times use [seconds:]frame[.ticks] at 30 frame units
// per second. Project Actions also accept legacy bare frame counts.
constexpr std::int64_t ActionTicksPerSecond = 135000;
enum class ActionTimeFormat { Compact, Project };
std::int64_t readActionTicks(std::string_view text, ActionTimeFormat format);

// Playback belongs to one column. The Action's own keys and duration never
// change when fitting a cycle to an exposure range.
struct ActionPlayback {
  // Source ticks. A crop out of -1 follows the Action duration.
  std::int64_t cropIn = 0, cropOut = -1;
  int span = 0;  // Scene frame intervals from start to end. 0 uses source time.
  int repeat    = 1;
  bool holdLast = true;

  bool operator==(const ActionPlayback &other) const {
    return cropIn == other.cropIn && cropOut == other.cropOut &&
           span == other.span && repeat == other.repeat &&
           holdLast == other.holdLast;
  }
  bool valid(double duration) const;
  // A negative result bypasses the Action. Editing an ordinary attachment can
  // extend its duration. Repeated clips share their keys across cycles.
  double sourceTime(double duration, double relativeFrame, double fps,
                    bool editing = false) const;
};

struct MuscleChannel {
  Id reference = 0;             // First CP occurrence in the target's spline.
  std::map<double, Vec3> keys;  // Action-local seconds to model-space offsets.
};

struct Action {
  std::string defaultModel;
  double duration = 0;                   // Seconds.
  std::map<Id, MuscleChannel> channels;  // Keyed by position-owning CP ID.
};

// A:M text ACTIONFILE containing one compact muscle action with position keys.
Action parseAction(std::string source);
std::string writeAction(const Action &action);
double canonicalActionTime(double seconds);
bool isActionTimeAt(double canonicalSeconds, double seconds);
void validateAction(const Action &action, const Model &model);
Vec3 samplePositionOffset(const Action &action, Id point, double seconds);
void applyAction(const Action &action, Model &model, double seconds);
// Offsets for attached occurrences are resolved to their shared position owner.
// Conflicting offsets for the same owner reject the entire edit.
void setPositionKeys(Action &action, const Model &model,
                     const std::map<Id, Vec3> &offsets, double seconds);
void setPositionKey(Action &action, const Model &model, Id point,
                    double seconds, const Vec3 &offset);

}  // namespace otam
