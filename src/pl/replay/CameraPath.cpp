/**
 * @file CameraPath.cpp
 * @brief Implementation of the replay cinematic camera path.
 */

#include "pl/replay/CameraPath.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace pl::replay {
namespace {

/// Normalises an angle in degrees to (-180, 180], for shortest-way yaw interpolation.
double WrapDegrees(double degrees) {
  double wrapped = std::fmod(degrees + 180.0, 360.0);
  if (wrapped < 0.0) wrapped += 360.0;
  return wrapped - 180.0;
}

/// Hermite form of the uniform Catmull-Rom spline over [p1, p2] with neighbours p0 and p3.
/// The basis weights h00/h10/h01/h11 multiply the endpoints and the (half-difference) tangents,
/// so q(0) == p1 and q(1) == p2 exactly and the curve is C1-smooth at every interior control point.
double CatmullRom(double p0, double p1, double p2, double p3, double u) {
  const double u2 = u * u;
  const double u3 = u2 * u;
  const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;  // p1
  const double h10 = u3 - 2.0 * u2 + u;           // tangent m1
  const double h01 = -2.0 * u3 + 3.0 * u2;        // p2
  const double h11 = u3 - u2;                     // tangent m2
  const double m1 = 0.5 * (p2 - p0);
  const double m2 = 0.5 * (p3 - p1);
  return p1 * h00 + m1 * h10 + p2 * h01 + m2 * h11;
}

CameraPose MergeKeyframe(const CameraKeyframe &kf) {
  CameraPose pose;
  pose.x = kf.x;
  pose.y = kf.y;
  pose.z = kf.z;
  pose.yawDeg = kf.yawDeg;
  pose.pitchDeg = kf.pitchDeg;
  pose.fovDeg = kf.fovDeg;
  return pose;
}

/// Linear blend between two keyframes; a two-point path must be a straight glide, not a curve.
CameraPose LerpKeyframe(const CameraKeyframe &a, const CameraKeyframe &b, double u) {
  CameraPose pose;
  pose.x = a.x + (b.x - a.x) * u;
  pose.y = a.y + (b.y - a.y) * u;
  pose.z = a.z + (b.z - a.z) * u;
  const double yawDelta = WrapDegrees(b.yawDeg - a.yawDeg);
  pose.yawDeg = a.yawDeg + yawDelta * u;
  const double pitchDelta = WrapDegrees(b.pitchDeg - a.pitchDeg);
  pose.pitchDeg = a.pitchDeg + pitchDelta * u;
  pose.fovDeg = a.fovDeg + (b.fovDeg - a.fovDeg) * u;
  return pose;
}

}  // namespace

void CameraPath::AddKeyframe(CameraKeyframe keyframe) {
  // Keep the list sorted by time; a keyframe that lands on an existing time replaces it, so the
  // player can scrub a key in place rather than stacking duplicates on top of each other.
  auto it = std::lower_bound(
      keyframes_.begin(), keyframes_.end(), keyframe.time,
      [](const CameraKeyframe &lhs, double rhs) { return lhs.time < rhs; });
  if (it != keyframes_.end() && it->time == keyframe.time) {
    *it = keyframe;
    return;
  }
  keyframes_.insert(it, keyframe);
}

void CameraPath::RemoveKeyframe(std::size_t index) {
  if (index < keyframes_.size()) {
    keyframes_.erase(keyframes_.begin() + static_cast<std::ptrdiff_t>(index));
  }
}

const CameraKeyframe &CameraPath::Keyframe(std::size_t index) const {
  return keyframes_[index];
}

CameraKeyframe &CameraPath::MutableKeyframe(std::size_t index) {
  return keyframes_[index];
}

double CameraPath::Duration() const {
  if (keyframes_.size() < 2) return 0.0;
  return keyframes_.back().time - keyframes_.front().time;
}

CameraPose CameraPath::SampleAt(double time) const {
  if (keyframes_.empty()) return CameraPose{};
  if (keyframes_.size() == 1) return MergeKeyframe(keyframes_.front());
  const CameraKeyframe &first = keyframes_.front();
  const CameraKeyframe &last = keyframes_.back();
  if (time <= first.time) return MergeKeyframe(first);
  if (time >= last.time) return MergeKeyframe(last);

  // Find the segment [i, i+1] that contains `time`.
  std::size_t i = 0;
  for (std::size_t n = keyframes_.size() - 1; i < n; ++i) {
    if (time < keyframes_[i + 1].time) break;
  }
  const CameraKeyframe &k0 = keyframes_[i];
  const CameraKeyframe &k1 = keyframes_[i + 1];
  const double span = k1.time - k0.time;
  double u = span > 0.0 ? (time - k0.time) / span : 0.5;
  u = std::max(0.0, std::min(1.0, u));

  if (keyframes_.size() == 2) {
    return LerpKeyframe(k0, k1, u);
  }

  // Neighbours for the spline tangents: duplicate at the path ends, so the first and last segments
  // ease out of / into their endpoint instead of snapping a tangent to a non-existent neighbour.
  const CameraKeyframe &p0 = i > 0 ? keyframes_[i - 1] : k0;
  const CameraKeyframe &p3 = (i + 2 < keyframes_.size()) ? keyframes_[i + 2] : k1;

  CameraPose pose;
  pose.x = CatmullRom(p0.x, k0.x, k1.x, p3.x, u);
  pose.y = CatmullRom(p0.y, k0.y, k1.y, p3.y, u);
  pose.z = CatmullRom(p0.z, k0.z, k1.z, p3.z, u);
  pose.fovDeg = CatmullRom(p0.fovDeg, k0.fovDeg, k1.fovDeg, p3.fovDeg, u);
  // Yaw is periodic: unwrap the shorter arc before blending so a spin across ±180° pans through
  // the wrap instead of travelling the long way around.
  const double yaw0 = k0.yawDeg;
  const double yaw1 = k1.yawDeg + WrapDegrees(k1.yawDeg - k0.yawDeg);
  pose.yawDeg = CatmullRom(p0.yawDeg + WrapDegrees(k0.yawDeg - p0.yawDeg), yaw0, yaw1,
                           p3.yawDeg + WrapDegrees(k1.yawDeg - p3.yawDeg), u);
  const double pitch0 = k0.pitchDeg;
  const double pitch1 = k1.pitchDeg + WrapDegrees(k1.pitchDeg - k0.pitchDeg);
  pose.pitchDeg = CatmullRom(p0.pitchDeg + WrapDegrees(k0.pitchDeg - p0.pitchDeg), pitch0, pitch1,
                             p3.pitchDeg + WrapDegrees(k1.pitchDeg - p3.pitchDeg), u);
  pose.yawDeg = WrapDegrees(pose.yawDeg);
  return pose;
}

void CameraPath::SampleRange(std::vector<CameraPose> &out, double start, double end,
                             std::size_t count) const {
  out.clear();
  if (count == 0) return;
  if (count == 1) {
    out.push_back(SampleAt(start));
    return;
  }
  const double step = (end - start) / static_cast<double>(count - 1);
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    out.push_back(SampleAt(start + step * static_cast<double>(i)));
  }
}

}  // namespace pl::replay