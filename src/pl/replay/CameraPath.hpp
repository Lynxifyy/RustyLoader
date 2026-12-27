/**
 * @file CameraPath.hpp
 * @brief Keyframe spline for the replay cinematic camera.
 *
 * <p>A replay wraps the recorded packets with a camera that can be driven, not just orbit the
 * player. The path is a list of keyframes; between them the view glides on a Catmull-Rom spline,
 * so the motion is smooth and never "steps" at a keyframe the way linear tweening would. Yaw is
 * interpolated the short way around, so a 170&deg; -> -170&deg; pan passes through 180&deg;
 * instead of spinning 340&deg; the long way.
 *
 * <p>Pure math: no game symbols, no JNI, no timing. It is exercised by CameraPathTest on the build
 * host, and the Android build picks it up through the loader's CMake source list.
 */

#pragma once

#include <cstddef>
#include <vector>

namespace pl::replay {

/// One authored point on the camera path, in seconds and degrees.
struct CameraKeyframe {
  double time = 0.0;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double yawDeg = 0.0;
  double pitchDeg = 0.0;
  double fovDeg = 70.0;
};

/// A sampled view pose, ready to feed the player camera.
struct CameraPose {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double yawDeg = 0.0;
  double pitchDeg = 0.0;
  double fovDeg = 70.0;
};

/**
 * A time-sorted sequence of camera keyframes with smooth spline sampling.
 *
 * Sampling keeps the authored keyframes (they are hit exactly), interpolates between them with a
 * uniform Catmull-Rom spline, and clamps carries outside the path's time range. With two keyframes
 * the spline degenerates to plain linear interpolation; with one it returns that keyframe; with
 * none it returns a neutral pose.
 */
class CameraPath {
 public:
  /// Inserts a keyframe, keeping the list sorted by time. A duplicate time replaces the old one.
  void AddKeyframe(CameraKeyframe keyframe);
  /// Removes the keyframe at {@code index}; no-op when out of range.
  void RemoveKeyframe(std::size_t index);
  void Clear() { keyframes_.clear(); }
  std::size_t Size() const { return keyframes_.size(); }
  bool Empty() const { return keyframes_.empty(); }
  const CameraKeyframe &Keyframe(std::size_t index) const;
  CameraKeyframe &MutableKeyframe(std::size_t index);
  /// First-to-last keyframe time span; zero with fewer than two keyframes.
  double Duration() const;
  /// The pose at {@code time}, with extrapolation clamped to the path ends.
  CameraPose SampleAt(double time) const;
  /// Fills {@code out} with {@code count} samples spread uniformly over {@code [start, end]}.
  void SampleRange(std::vector<CameraPose> &out, double start, double end, std::size_t count) const;

 private:
  std::vector<CameraKeyframe> keyframes_;
};

}  // namespace pl::replay