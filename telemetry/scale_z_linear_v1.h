#pragma once

// Port of the Python stepwise final-zoom telemetry compensation:
//   telemetry/compensation/stepwise_final_zoom_shifts.py  (StepwiseFinalZoomTelemetrySource)
//   telemetry/compensation/final_zoom_model.py            (FinalZoomModel.predict)
//   telemetry/compensation/linear_rollout.py              (LinearTelemetryRollout, mode 'first')
//   telemetry/compensation/zoom_calibration.py            (zoom_scales)
//   telemetry/compensation/interpolated.py                (InterpolatedFovCompensation.fov)
// with the calibration models/telemetry/scale_z_linear_v1/model.json.
//
// The function of the module is the camera shift in image pixels between two adjacent frames, computed from the
// platform angles and the zoom of the telemetry -- what the engines used to get ready-made as (dx, dy) from the caller.
// Pure std, no OpenCV. Every failure the Python code raises on is a std::domain_error / std::runtime_error here with
// the same message; nothing is replaced by a default.
//
// Conventions kept from Python: angles are the raw telemetry st.ang[0], st.ang[1] in degrees (the tilt sign of the
// calibration is applied inside); the zoom of a pair is that of its PREVIOUS frame (the zoom change inside a pair is not
// modelled); the shift of the first frame is (0, 0).

#include <array>
#include <string>

namespace phase_final {

struct ScaleZLinearV1Model {
  // [axis: x, y][zoom: 1, 50]: the scale of the shift of the projected box at zoom 1 and at zoom 50
  std::array<std::array<double, 2>, 2> endpoint_scales{};
  double tilt_sign = -1.0;
};

// Reads models/telemetry/scale_z_linear_v1/model.json. Throws std::runtime_error when the file is missing, is not
// schema 1 of the family "linear", does not use the interpolated FOV without smoothing, or has invalid scales.
ScaleZLinearV1Model load_scale_z_linear_v1(const std::string &model_json_path);

// (hfov, vfov) in degrees of the interpolated device FOV curve; the zoom is truncated to an int and clamped to 1..50
// like InterpolatedFovCompensation.fov().
std::array<double, 2> interpolated_fov(double zoom);

// zoom_scales(): the scales (x, y) linearly interpolated between the endpoint scales; zoom must be within 1..50.
std::array<double, 2> zoom_scales(const ScaleZLinearV1Model &model, double zoom);

// FinalZoomModel._zoom(): a zoom within 0.05 of an integer is that integer (round half to even), else unchanged.
double nominal_zoom(double zoom);

// The camera shift (dx, dy), in pixels of a width x height frame, from the previous camera state to the current one.
// prev_zoom is the zoom of the previous frame.
std::array<double, 2> stepwise_shift(const ScaleZLinearV1Model &model,
                                     const std::array<double, 2> &prev_pan_tilt_deg,
                                     const std::array<double, 2> &curr_pan_tilt_deg, double prev_zoom,
                                     int width, int height);

// Frame by frame: update() takes the telemetry of the next frame and returns its shift from the previous one.
class StepwiseFinalZoomShifts {
 public:
  StepwiseFinalZoomShifts(ScaleZLinearV1Model model, int width, int height);

  std::array<double, 2> update(const std::array<double, 2> &pan_tilt_deg, double zoom);
  void reset();

 private:
  ScaleZLinearV1Model model_;
  int width_;
  int height_;
  bool has_previous_ = false;
  std::array<double, 2> previous_pan_tilt_{};
  double previous_zoom_ = 0.0;
};

}  // namespace phase_final
