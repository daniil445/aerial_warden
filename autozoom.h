#pragma once
#include <cmath>

// Coverage is bounding-box width / source-frame width, in percent.
inline int autoZoomDirection(double coverage, double target, double zoom)
{
    if (!std::isfinite(coverage) || !std::isfinite(target) || !std::isfinite(zoom)
            || coverage <= 0 || coverage > 100 || target < 1 || target > 80
            || zoom < 1 || zoom > 50) return 0;
    if (coverage < target * 0.9 && zoom < 50) return 1;
    if (coverage > target * 1.1 && zoom > 1) return -1;
    return 0;
}
