#include "amsculpt.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace otam {
namespace {
// Even a 64-bit CP ID plus three max_digits10 doubles fits in 128 bytes.
// Bound edits before committing so the scene writer can always fit them.
constexpr std::size_t maxRecords = Limits{}.bytes / 128;
constexpr double maxOffset       = 2e9;
constexpr double maxBiasDelta    = 200;  // Full span of BiasHandle::point().

void countRecords(std::size_t &count, std::size_t added) {
  if (added > maxRecords - count)
    throw std::runtime_error("A:M sculpt key data exceeds the scene limit");
  count += added;
}

template <class Values>
void validate(const Values &values, double limit) {
  for (const auto &[id, delta] : values) {
    if (id < 0 || std::any_of(delta.begin(), delta.end(), [limit](double v) {
          return !std::isfinite(v) || std::abs(v) > limit;
        }))
      throw std::runtime_error("Invalid A:M sculpt control point delta");
  }
}

void validatePose(const SculptPose &pose) {
  validate(pose.offsets, maxOffset);
  validate(pose.bias, maxBiasDelta);
}

template <class Values>
Values interpolate(const Values &a, const Values &b, double t) {
  Values result;
  auto i = a.begin(), j = b.begin();
  while (i != a.end() || j != b.end()) {
    const bool first = j == b.end() || (i != a.end() && i->first < j->first);
    const Id id      = first ? i->first : j->first;
    typename Values::mapped_type from{}, to{}, value{};
    if (i != a.end() && i->first == id) from = (i++)->second;
    if (j != b.end() && j->first == id) to = (j++)->second;
    for (std::size_t k = 0; k < value.size(); ++k) {
      const auto bounds = std::minmax(from[k], to[k]);
      value[k] = std::clamp((1 - t) * from[k] + t * to[k], bounds.first,
                            bounds.second);
    }
    if (value != typename Values::mapped_type{})
      result.emplace_hint(result.end(), id, value);
  }
  return result;
}

template <class Values>
void readValues(std::istream &in, std::size_t count, Values &values) {
  for (std::size_t i = 0; i < count; ++i) {
    Id id;
    typename Values::mapped_type value;
    in >> id;
    for (auto &v : value) in >> v;
    if (!in || !values.emplace(id, value).second)
      throw std::runtime_error("Invalid or repeated A:M sculpt control point");
  }
}

template <class Values>
void writeValues(std::ostream &out, const Values &values) {
  for (const auto &[id, value] : values) {
    out << id;
    for (double v : value) out << ' ' << v;
    out << '\n';
  }
}
}  // namespace

void setSculptKey(SculptAction &action, int row, const SculptPose &pose) {
  if (row < 0) throw std::runtime_error("Invalid A:M sculpt key row");
  std::size_t records = 1;
  countRecords(records, pose.offsets.size());
  countRecords(records, pose.bias.size());
  validatePose(pose);
  // Only count unchanged keys. Their values were validated on load or edit.
  for (const auto &[other, key] : action.keys) {
    if (other == row) continue;
    countRecords(records, 1 + key.offsets.size() + key.bias.size());
  }
  action.keys.insert_or_assign(row, SculptPose(pose));
}

SculptPose sampleSculpt(const SculptAction &action, double frame) {
  const auto &keys = action.keys;
  if (keys.empty() || !std::isfinite(frame)) return {};
  if (frame <= keys.begin()->first) return keys.begin()->second;
  if (frame >= keys.rbegin()->first) return keys.rbegin()->second;
  const auto after  = keys.upper_bound(int(std::floor(frame)));
  const auto before = std::prev(after);
  if (frame == before->first) return before->second;
  const double t = (frame - before->first) / (after->first - before->first);
  return {interpolate(before->second.offsets, after->second.offsets, t),
          interpolate(before->second.bias, after->second.bias, t)};
}

bool applySculpt(Model &model, const SculptPose &pose) {
  if (pose.offsets.empty() && pose.bias.empty()) {
    updateSplineHooks(model);
    return false;
  }
  validatePose(pose);
  // Stage just the edited components. Avoid copying topology, patch records
  // and spline source strings on each brush update.
  std::vector<std::pair<double *, double>> edits;
  edits.reserve(3 * pose.offsets.size() + 2 * pose.bias.size());
  const auto add = [&](double &component, double delta) {
    if (!std::isfinite(component + delta))
      throw std::runtime_error("Non-finite A:M sculpt result");
    if (delta != 0) edits.emplace_back(&component, component + delta);
  };
  std::size_t matched = 0;
  for (std::size_t i = 0; i < model.points.size(); ++i) {
    auto &point       = model.points[i];
    const auto offset = pose.offsets.find(point.id);
    if (offset != pose.offsets.end()) {
      if (point.head != i || point.isSplineHook)
        throw std::runtime_error("A:M sculpt target does not own a position");
      for (int k = 0; k < 3; ++k) add(point.position[k], offset->second[k]);
      ++matched;
    }
    const auto bias = pose.bias.find(point.id);
    if (bias != pose.bias.end()) {
      add(point.bias[2], bias->second[0]);
      add(point.bias[5], bias->second[1]);
      ++matched;
    }
  }
  if (matched != pose.offsets.size() + pose.bias.size())
    throw std::runtime_error("A:M sculpt control point is missing");
  for (const auto &[component, value] : edits) *component = value;
  updateSplineHooks(model);
  return !edits.empty();
}

SculptAction readSculptAction(const std::string &source) {
  if (source.size() > Limits{}.bytes)
    throw std::runtime_error("A:M sculpt action exceeds the scene limit");
  std::istringstream in(source);
  in.imbue(std::locale::classic());
  int version;
  std::size_t keys;
  if (!(in >> version >> keys) || version != 1 || !keys || keys > maxRecords)
    throw std::runtime_error("Invalid A:M sculpt action header");

  SculptAction result;
  std::size_t records = keys;
  for (std::size_t i = 0; i < keys; ++i) {
    int row;
    std::size_t offsets, bias;
    if (!(in >> row >> offsets >> bias) || row < 0 || result.keys.count(row))
      throw std::runtime_error("Invalid or repeated A:M sculpt key row");
    countRecords(records, offsets);
    countRecords(records, bias);
    auto &key = result.keys[row];
    readValues(in, offsets, key.offsets);
    readValues(in, bias, key.bias);
    validatePose(key);
  }
  in >> std::ws;
  if (!in.eof()) throw std::runtime_error("Trailing A:M sculpt action data");
  return result;
}

std::string writeSculptAction(const SculptAction &action) {
  if (action.keys.empty()) throw std::runtime_error("Empty A:M sculpt action");
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(std::numeric_limits<double>::max_digits10);
  std::size_t records = 0;
  countRecords(records, action.keys.size());
  out << "1 " << action.keys.size() << '\n';
  for (const auto &[row, key] : action.keys) {
    if (row < 0) throw std::runtime_error("Invalid A:M sculpt key row");
    countRecords(records, key.offsets.size());
    countRecords(records, key.bias.size());
    validatePose(key);
    out << row << ' ' << key.offsets.size() << ' ' << key.bias.size() << '\n';
    writeValues(out, key.offsets);
    writeValues(out, key.bias);
  }
  return out.str();
}

}  // namespace otam
