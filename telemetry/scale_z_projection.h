#pragma once
#include "scale_z_linear_v1.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace phase_final {
// Absolute angle/pixel mapping uses the same 1px reference-box displacement
// as scale_z_linear_v1. Offsets use azimuth-right/elevation-up, not raw tilt.
struct ScaleZProjection { std::array<double,2> focal, scale; };
inline ScaleZProjection scale_z_projection(const ScaleZLinearV1Model &model, double zoom, int width, int height) {
    if (width<=0 || height<=0 || !std::isfinite(zoom)) throw std::domain_error("Invalid projection geometry");
    zoom=std::clamp(nominal_zoom(zoom),1.0,50.0);
    const auto fov=interpolated_fov(zoom);
    constexpr double radians=3.14159265358979323846/180.0;
    return {{{width*0.5/std::tan(fov[0]*0.5*radians),height*0.5/std::tan(fov[1]*0.5*radians)}},zoom_scales(model,zoom)};
}
inline double reference_box_displacement(double degrees,double focal,double scale) {
    constexpr double radians=3.14159265358979323846/180.0;
    if (!std::isfinite(degrees) || !std::isfinite(focal) || !std::isfinite(scale) || focal<=0 || scale<=0)
        throw std::domain_error("Invalid projection input");
    const double corner=std::atan(0.5/focal);
    // Saturate off-camera markers; never project through a tangent pole.
    const double limit=3.14159265358979323846*0.5-corner-1e-9;
    const double angle=std::clamp(degrees*radians,-limit,limit);
    return scale*focal*(std::tan(angle-corner)+std::tan(angle+corner))*0.5;
}
inline double reference_box_angle(double pixels,double focal,double scale) {
    if (!std::isfinite(pixels) || !std::isfinite(focal) || !std::isfinite(scale) || focal<=0 || scale<=0)
        throw std::domain_error("Invalid inverse projection input");
    const double a=0.5/focal, r=pixels/(scale*focal), b=1+a*a;
    return std::atan(2*r/(b+std::hypot(b,2*r*a)))*180.0/3.14159265358979323846;
}
inline std::array<double,2> calibrated_pixel_to_offset(const ScaleZLinearV1Model &model,double zoom,
                                                     int width,int height,double x,double y) {
    const auto p=scale_z_projection(model,zoom,width,height);
    return {reference_box_angle(x-width*0.5,p.focal[0],p.scale[0]),
            reference_box_angle(height*0.5-y,p.focal[1],p.scale[1])};
}
inline std::array<double,2> calibrated_offset_to_pixel(const ScaleZLinearV1Model &model,double zoom,
                                                     int width,int height,double azimuth,double elevation) {
    const auto p=scale_z_projection(model,zoom,width,height);
    return {width*0.5+reference_box_displacement(azimuth,p.focal[0],p.scale[0]),
            height*0.5-reference_box_displacement(elevation,p.focal[1],p.scale[1])};
}
}
