#include "scale_z_linear_v1.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace phase_final {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

// ZOOM_T of interpolated.py: the position of the zoom level on the wide-to-tele focal curve, index 0 == zoom 1.
constexpr std::array<double, 50> kZoomT = {
    0.0,    0.22,   0.335,  0.41,   0.47,   0.52,   0.56,   0.60,   0.635,  0.665,
    0.695,  0.722,  0.747,  0.768,  0.788,  0.805,  0.818,  0.831,  0.842,  0.852,
    0.862,  0.8715, 0.881,  0.890,  0.8983, 0.907,  0.915,  0.9235, 0.931,  0.938,
    0.944,  0.95,   0.9550, 0.9603, 0.9643, 0.968,  0.9717, 0.975,  0.9778, 0.9805,
    0.983,  0.9853, 0.988,  0.990,  0.992,  0.9937, 0.9952, 0.997,  0.999,  1.0};

// numpy's % on floats: the result has the sign of the divisor
double py_mod(double a, double b) {
  double r = std::fmod(a, b);
  if (r != 0.0 && ((r < 0.0) != (b < 0.0))) r += b;
  return r;
}

// the angle step between two camera states in radians, wrapped into [-180, 180) degrees
double wrapped_step_rad(double first_deg, double current_deg) {
  return (py_mod(first_deg - current_deg + 180.0, 360.0) - 180.0) * kDegToRad;
}

// ---- the tiny JSON reading of model.json: a key, then the values after its colon
std::string read_file(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) throw std::runtime_error("scale_z_linear_v1: cannot open " + path);
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

std::size_t value_start(const std::string &text, const std::string &key, std::size_t from) {
  const std::string quoted = "\"" + key + "\"";
  const std::size_t at = text.find(quoted, from);
  if (at == std::string::npos) throw std::runtime_error("scale_z_linear_v1: key " + key + " not found in model.json");
  const std::size_t colon = text.find(':', at + quoted.size());
  if (colon == std::string::npos) throw std::runtime_error("scale_z_linear_v1: key " + key + " has no value");
  return colon + 1;
}

std::string string_value(const std::string &text, const std::string &key, std::size_t from) {
  std::size_t pos = value_start(text, key, from);
  pos = text.find('"', pos);
  const std::size_t end = pos == std::string::npos ? pos : text.find('"', pos + 1);
  if (end == std::string::npos) throw std::runtime_error("scale_z_linear_v1: key " + key + " is not a string");
  return text.substr(pos + 1, end - pos - 1);
}

std::vector<double> number_values(const std::string &text, const std::string &key, std::size_t count,
                                  std::size_t from) {
  std::size_t pos = value_start(text, key, from);
  std::vector<double> values;
  const char *base = text.c_str();
  while (values.size() < count) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\n' || text[pos] == '\r' || text[pos] == '\t' ||
                                 text[pos] == '[' || text[pos] == ']' || text[pos] == ','))
      ++pos;
    char *end = nullptr;
    const double value = std::strtod(base + pos, &end);
    if (end == base + pos) throw std::runtime_error("scale_z_linear_v1: key " + key + " has too few numbers");
    values.push_back(value);
    pos = static_cast<std::size_t>(end - base);
  }
  return values;
}

}  // namespace

ScaleZLinearV1Model load_scale_z_linear_v1(const std::string &model_json_path) {
  const std::string text = read_file(model_json_path);
  if (string_value(text, "family", 0) != "linear")
    throw std::runtime_error("Unsupported calibration schema");
  if (number_values(text, "schema_version", 1, 0)[0] != 1.0)
    throw std::runtime_error("Unsupported calibration schema");
  const std::size_t inference = text.find("\"inference\"");
  if (inference == std::string::npos) throw std::runtime_error("scale_z_linear_v1: no inference section");
  if (string_value(text, "algorithm", inference) != "interpolated")
    throw std::runtime_error("Unsupported calibration geometry");
  if (string_value(text, "smoothing", inference) != "none") throw std::runtime_error("Expected unsmoothed telemetry");

  ScaleZLinearV1Model model;
  const auto ends = number_values(text, "endpoint_scales", 4, 0);
  model.endpoint_scales = {{{ends[0], ends[1]}, {ends[2], ends[3]}}};
  for (const auto &row : model.endpoint_scales)
    for (double value : row)
      if (!std::isfinite(value) || value <= 0.0) throw std::runtime_error("Invalid endpoint scales");
  model.tilt_sign = number_values(text, "tilt_sign", 1, inference)[0];
  return model;
}

std::array<double, 2> interpolated_fov(double zoom) {
  const int level = std::max(1, std::min(50, static_cast<int>(zoom)));  // int(): truncation toward zero
  const double t = kZoomT[static_cast<std::size_t>(level - 1)];
  std::array<double, 2> result{};
  const double wide_tele[2][2] = {{66.0, 1.49}, {40.3, 0.84}};
  for (int axis = 0; axis < 2; ++axis) {
    const double wide_focal = 1.0 / std::tan(wide_tele[axis][0] / 2.0 * kDegToRad);
    const double tele_focal = 1.0 / std::tan(wide_tele[axis][1] / 2.0 * kDegToRad);
    const double focal = wide_focal + t * (tele_focal - wide_focal);
    result[static_cast<std::size_t>(axis)] = 2.0 * std::atan(1.0 / focal) * kRadToDeg;
  }
  return result;
}

std::array<double, 2> zoom_scales(const ScaleZLinearV1Model &model, double zoom) {
  if (!(zoom >= 1.0 && zoom <= 50.0)) throw std::domain_error("Zoom must be in 1..50");
  const double u = (zoom - 1.0) / 49.0;
  return {model.endpoint_scales[0][0] * (1.0 - u) + model.endpoint_scales[0][1] * u,
          model.endpoint_scales[1][0] * (1.0 - u) + model.endpoint_scales[1][1] * u};
}

double nominal_zoom(double zoom) {
  const double rounded = std::nearbyint(zoom);  // round half to even, like Python's round()
  return std::fabs(zoom - rounded) <= 0.05 ? rounded : zoom;
}

std::array<double, 2> stepwise_shift(const ScaleZLinearV1Model &model,
                                     const std::array<double, 2> &prev_pan_tilt_deg,
                                     const std::array<double, 2> &curr_pan_tilt_deg, double prev_zoom,
                                     int width, int height) {
  if (width <= 0 || height <= 0) throw std::domain_error("Invalid image size");
  if (!std::isfinite(prev_zoom) || !std::isfinite(prev_pan_tilt_deg[0]) || !std::isfinite(prev_pan_tilt_deg[1]) ||
      !std::isfinite(curr_pan_tilt_deg[0]) || !std::isfinite(curr_pan_tilt_deg[1]))
    throw std::domain_error("Nonfinite input");

  const double zoom = nominal_zoom(prev_zoom);
  const auto fov = interpolated_fov(zoom);
  const auto scales = zoom_scales(model, zoom);
  if (!std::isfinite(scales[0]) || !std::isfinite(scales[1]) || scales[0] <= 0.0 || scales[1] <= 0.0)
    throw std::domain_error("Expected two positive scales");

  // the reference box of the stepwise source: (w/2 - .5, h/2 - .5, 1, 1)
  const double origin[2] = {width / 2.0, height / 2.0};
  const double focal[2] = {origin[0] / std::tan(fov[0] * kDegToRad / 2.0), origin[1] / std::tan(fov[1] * kDegToRad / 2.0)};
  const double box[4] = {width / 2.0 - 0.5, height / 2.0 - 0.5, 1.0, 1.0};
  const double bounds[2][2] = {{box[0], box[1]}, {box[0] + box[2], box[1] + box[3]}};

  // raw st.ang[0:2] with the tilt of the calibration's sign; the camera moves from the first state to the second
  const double pan0 = prev_pan_tilt_deg[0], tilt0 = prev_pan_tilt_deg[1] * model.tilt_sign;
  const double pan1 = curr_pan_tilt_deg[0], tilt1 = curr_pan_tilt_deg[1] * model.tilt_sign;
  const double delta[2] = {wrapped_step_rad(pan0, pan1), -wrapped_step_rad(tilt0, tilt1)};

  double projected[2][2];
  for (int corner = 0; corner < 2; ++corner) {
    for (int axis = 0; axis < 2; ++axis) {
      const double angle = std::atan((bounds[corner][axis] - origin[axis]) / focal[axis]) + delta[axis];
      if (std::fabs(angle) >= kPi / 2.0) throw std::domain_error("Projection crosses the camera horizon");
      projected[corner][axis] = origin[axis] + focal[axis] * std::tan(angle);
    }
  }

  // first row of 'first' mode is the initial box itself; the second is the scaled projection
  double scaled[2][2];
  for (int corner = 0; corner < 2; ++corner)
    for (int axis = 0; axis < 2; ++axis)
      scaled[corner][axis] = bounds[corner][axis] + (projected[corner][axis] - bounds[corner][axis]) * scales[static_cast<std::size_t>(axis)];
  const double widths[2] = {scaled[1][0] - scaled[0][0], scaled[1][1] - scaled[0][1]};
  if (!std::isfinite(scaled[0][0]) || !std::isfinite(scaled[0][1]) || !std::isfinite(scaled[1][0]) ||
      !std::isfinite(scaled[1][1]) || widths[0] <= 0.0 || widths[1] <= 0.0)
    throw std::domain_error("Invalid projected bbox");

  const double centre[2] = {scaled[0][0] + widths[0] / 2.0, scaled[0][1] + widths[1] / 2.0};
  const double initial_centre[2] = {box[0] + box[2] / 2.0, box[1] + box[3] / 2.0};
  return {centre[0] - initial_centre[0], centre[1] - initial_centre[1]};
}

StepwiseFinalZoomShifts::StepwiseFinalZoomShifts(ScaleZLinearV1Model model, int width, int height)
    : model_(std::move(model)), width_(width), height_(height) {}

std::array<double, 2> StepwiseFinalZoomShifts::update(const std::array<double, 2> &pan_tilt_deg, double zoom) {
  std::array<double, 2> shift{0.0, 0.0};
  if (has_previous_)
    shift = stepwise_shift(model_, previous_pan_tilt_, pan_tilt_deg, previous_zoom_, width_, height_);
  previous_pan_tilt_ = pan_tilt_deg;
  previous_zoom_ = zoom;
  has_previous_ = true;
  return shift;
}

void StepwiseFinalZoomShifts::reset() { has_previous_ = false; }

}  // namespace phase_final