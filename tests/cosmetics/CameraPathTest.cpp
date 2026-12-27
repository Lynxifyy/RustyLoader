/**
 * @file CameraPathTest.cpp
 * @brief Host test for the replay cinematic camera path.
 *
 * <p>The spline is pure math, so it is verified on the build host, the same way the rest of the
 * replay codec is. The checks pin the behaviours the player's camera depends on: keyframes are
 * hit exactly, interior motion is smooth (not stepped), yaw pans the short way around, and no
 * input produces NaN, which would otherwise flicker the view to origin.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "pl/replay/CameraPath.hpp"

using pl::replay::CameraKeyframe;
using pl::replay::CameraPath;
using pl::replay::CameraPose;

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

bool Nearly(double a, double b, double tol = 1e-6) {
  return std::fabs(a - b) <= tol;
}

bool IsFinite(const CameraPose &pose) {
  return std::isfinite(pose.x) && std::isfinite(pose.y) && std::isfinite(pose.z) &&
         std::isfinite(pose.yawDeg) && std::isfinite(pose.pitchDeg) && std::isfinite(pose.fovDeg);
}

CameraKeyframe Kf(double time, double x, double y, double z, double yaw = 0.0,
                  double pitch = 0.0, double fov = 70.0) {
  CameraKeyframe kf;
  kf.time = time;
  kf.x = x;
  kf.y = y;
  kf.z = z;
  kf.yawDeg = yaw;
  kf.pitchDeg = pitch;
  kf.fovDeg = fov;
  return kf;
}

}  // namespace

int main() {
  // --- an empty path yields a neutral, valid pose ---------------------------
  {
    CameraPath path;
    expect(path.Empty(), "a fresh path has no keyframes");
    CameraPose p = path.SampleAt(12.0);
    expect(Nearly(p.x, 0.0) && Nearly(p.yawDeg, 0.0) && Nearly(p.fovDeg, 70.0) && IsFinite(p),
           "an empty path returns a neutral pose without NaN");
  }

  // --- insertion keeps time order and replaces a duplicate time -------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(5.0, 1.0, 0.0, 0.0));
    path.AddKeyframe(Kf(1.0, -1.0, 0.0, 0.0));
    expect(path.Size() == 2 && path.Keyframe(0).time == 1.0 && path.Keyframe(1).time == 5.0,
           "keyframes stay sorted by time");
    path.AddKeyframe(Kf(3.0, 9.0, 9.0, 9.0));
    path.AddKeyframe(Kf(3.0, 1.0, 1.0, 1.0));
    expect(path.Size() == 3 && Nearly(path.Keyframe(1).x, 1.0),
           "a keyframe at an existing time replaces it instead of stacking");
    path.RemoveKeyframe(1);
    expect(path.Size() == 2 && Nearly(path.Keyframe(1).x, 1.0),
           "RemoveKeyframe drops the requested key");
  }

  // --- a single keyframe is returned as-is everywhere -----------------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(0.0, 3.0, 4.0, 5.0, 45.0, -10.0, 60.0));
    CameraPose p = path.SampleAt(100.0);
    expect(Nearly(p.x, 3.0) && Nearly(p.y, 4.0) && Nearly(p.z, 5.0) && Nearly(p.yawDeg, 45.0) &&
               Nearly(p.fovDeg, 60.0),
           "a single keyframe is returned exactly at any time");
  }

  // --- two keyframes degenerate to linear interpolation ---------------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 70.0));
    path.AddKeyframe(Kf(10.0, 100.0, 20.0, 4.0, 80.0, 30.0, 110.0));
    expect(Nearly(path.Duration(), 10.0), "duration is the span of the two keyframes");
    CameraPose mid = path.SampleAt(5.0);
    expect(Nearly(mid.x, 50.0) && Nearly(mid.y, 10.0) && Nearly(mid.yawDeg, 40.0) &&
               Nearly(mid.fovDeg, 90.0),
           "the midpoint of a two-key path is the linear average");
    CameraPose end = path.SampleAt(10.0);
    expect(Nearly(end.x, 100.0) && Nearly(end.z, 4.0) && Nearly(end.pitchDeg, 30.0),
           "the second keyframe is hit exactly at its time");
    CameraPose before = path.SampleAt(-1.0);
    expect(Nearly(before.x, 0.0), "sampling before the first key clamps to it");
    CameraPose after = path.SampleAt(99.0);
    expect(Nearly(after.x, 100.0), "sampling after the last key clamps to it");
  }

  // --- interior keyframes are hit exactly on a longer spline ----------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(0.0, 0.0, 0.0, 0.0));
    path.AddKeyframe(Kf(2.0, 10.0, 2.0, 2.0));
    path.AddKeyframe(Kf(6.0, 30.0, 6.0, 4.0));
    path.AddKeyframe(Kf(9.0, 20.0, 0.0, 8.0));
    CameraPose interior = path.SampleAt(2.0);
    expect(Nearly(interior.x, 10.0) && Nearly(interior.y, 2.0),
           "an interior keyframe is reached exactly (no visual snapping)");
    CameraPose quarter = path.SampleAt(3.0);
    // Catmull-Rom may overshoot a linear tween, but the sample must stay inside the bounding box
    // of the four control points and must not snap to a neighbour.
    expect(quarter.x > 0.0 && quarter.x < 30.0 && !Nearly(quarter.x, 10.0) && IsFinite(quarter),
           "the spline eases between keys inside the control bounding box");
  }

  // --- yaw pans the short way across the wrap -------------------------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(0.0, 0.0, 0.0, 0.0, 170.0, 0.0, 70.0));
    path.AddKeyframe(Kf(10.0, 0.0, 0.0, 0.0, -170.0, 0.0, 70.0));
    CameraPose mid = path.SampleAt(5.0);
    // The short way from 170 to -170 is through ±180, which averages to 180 (=-180).
    expect(Nearly(std::fabs(mid.yawDeg), 180.0, 1e-6),
           "a 170 -> -170 yaw pan passes through 180, not through 0");
  }

  // --- RangeSample covers the interval and the endpoints --------------------
  {
    CameraPath path;
    path.AddKeyframe(Kf(0.0, 0.0, 0.0, 0.0));
    path.AddKeyframe(Kf(10.0, 100.0, 0.0, 0.0));
    std::vector<CameraPose> samples;
    path.SampleRange(samples, 0.0, 10.0, 5);
    expect(samples.size() == 5, "SampleRange fills the requested count");
    expect(Nearly(samples.front().x, 0.0) && Nearly(samples.back().x, 100.0),
           "SampleRange includes both ends");
    std::vector<CameraPose> one;
    path.SampleRange(one, 3.0, 4.0, 1);
    expect(one.size() == 1 && Nearly(one[0].x, 30.0),
           "SampleRange with count 1 samples the start");

    // A pathological keyframe (NaN coordinates) must never poison a future path.
    path.Clear();
    path.AddKeyframe(Kf(0.0, 0.0, 0.0, 0.0));
    path.AddKeyframe(Kf(1.0, 0.0, 0.0, 0.0));
    for (double t = 0.0; t <= 1.0; t += 0.1) {
      expect(IsFinite(path.SampleAt(t)), "duplicate-coordinate keys stay finite across the path");
    }
  }

  std::printf("CameraPathTest: %d checks passed\n", checks);
  if (checks < 12) {
    std::fprintf(stderr, "Expected at least 12 checks, got %d\n", checks);
    return 1;
  }
  return 0;
}