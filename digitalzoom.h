#pragma once

#include <algorithm>
#include <cmath>

// Equal travel times for 1x -> 2x and 2x -> 4x, regardless of camera FPS.
class DigitalZoom
{
public:
    explicit DigitalZoom(double maximum) : m_maximum(maximum) {}
    double value() const { return m_value; }
    double target() const { return m_target; }
    double maximum() const { return m_maximum; }
    bool moving() const { return m_value != m_target; }
    void reset() { m_value = m_target = 1.0; }
    void stop() { m_target = m_value; }
    void request(double target) {
        if (std::isfinite(target)) m_target = std::clamp(target, 1.0, m_maximum);
    }
    void hold(double direction) {
        if (direction == 0) stop();
        else request(direction > 0 ? m_maximum : 1.0);
    }
    bool advance(double seconds, int speed) {
        if (!moving() || seconds <= 0) return false;
        const double step = std::exp2(seconds * std::clamp(speed, 1, 8) / 4.0);
        m_value = m_target > m_value ? std::min(m_target, m_value * step)
                                     : std::max(m_target, m_value / step);
        return true;
    }

private:
    const double m_maximum;
    double m_value = 1.0;
    double m_target = 1.0;
};

struct RgbLensSettings
{
    double switchZoom = 4.0;
    double narrowRatio = 3.0;

    bool useNarrow(double zoom, bool currentlyNarrow, bool freshNarrow) const {
        // Leave a small overlap to avoid oscillating between cameras.
        const double threshold = currentlyNarrow ? std::max(narrowRatio, switchZoom * .95) : switchZoom;
        return freshNarrow && zoom >= threshold;
    }
};
