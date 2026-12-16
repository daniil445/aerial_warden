#pragma once
#include <QtGlobal>
#include <chrono>
#include <optional>

// One instance per stream, called on one thread. Compare the latest decoded
// frame and latest metadata packet; their RTP timestamps need not match.
class FrameTelemetryTiming {
public:
    struct Sample {
        std::optional<quint32> frameTimestamp;
        std::optional<quint32> telemetryTimestamp;
        qint64 frameNs;
        qint64 telemetryNs;

        // Signed modular frameTS - metadataTS. Zero is a valid RTP timestamp.
        std::optional<qint64> timestampDeltaTicks() const {
            if (!frameTimestamp || !telemetryTimestamp) return std::nullopt;
            const quint32 difference = *frameTimestamp - *telemetryTimestamp;
            return difference <= 0x7fffffffu ? qint64(difference)
                : qint64(difference) - 0x100000000LL;
        }
    };

    static qint64 nowNs() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::optional<Sample> recordFrame(std::optional<quint32> timestamp, qint64 arrivalNs) {
        if (arrivalNs < 0 || arrivalNs < m_frameNs) return std::nullopt;
        m_frameTimestamp = timestamp;
        m_frameNs = arrivalNs;
        return sample();
    }
    std::optional<Sample> recordTelemetry(std::optional<quint32> timestamp, qint64 arrivalNs) {
        if (arrivalNs < 0 || arrivalNs < m_telemetryNs) return std::nullopt;
        m_telemetryTimestamp = timestamp;
        m_telemetryNs = arrivalNs;
        return sample();
    }
    void clear() {
        m_frameTimestamp.reset();
        m_telemetryTimestamp.reset();
        m_frameNs = m_telemetryNs = -1;
    }

private:
    std::optional<quint32> m_frameTimestamp, m_telemetryTimestamp;
    qint64 m_frameNs = -1, m_telemetryNs = -1;

    std::optional<Sample> sample() const {
        if (m_frameNs < 0 || m_telemetryNs < 0) return std::nullopt;
        return Sample{m_frameTimestamp, m_telemetryTimestamp, m_frameNs, m_telemetryNs};
    }
};
