#pragma once
#include <QJsonObject>
#include <QMap>

namespace recording_telemetry {
struct Selection { QJsonObject packet; QString match; QString source; };
inline bool available(const QJsonObject &packet) {
    if (packet.contains("_video_widget")
        && !packet.value("_video_widget").toObject().value("available").toBool()) return false;
    return packet.contains("rgb") || packet.contains("st");
}
inline Selection select(quint64 timestamp, const QMap<quint64,QJsonObject> &exact,
                        const QJsonObject &atFrame, const QJsonObject &fallback) {
    const auto it=exact.constFind(timestamp);
    if (timestamp && it!=exact.cend() && available(it.value()))
        return {it.value(),"exact","UDP_rgb_ts"};
    if (available(atFrame)) return {atFrame,"latest_at_frame","UDP_snapshot_at_video_frame"};
    if (available(fallback)) return {fallback,"backfilled_available","UDP_backfilled_available"};
    return {{},"missing","UDP_unavailable"};
}
inline QJsonObject annotate(const Selection &selected, quint64 timestamp, qint64 index=-1, bool verified=false) {
    auto packet=selected.packet;
    const auto snapshot=packet.take("_video_widget").toObject();
    QJsonObject recording{{"telemetry_policy","full_state_v1"},{"telemetry_match",selected.match},
                          {"telemetry_source",selected.source}};
    recording.insert("rtp_timestamp",timestamp ? QJsonValue(qint64(timestamp)) : QJsonValue(QJsonValue::Null));
    const auto sourceTs=packet.value("rgb").toObject().value("ts");
    recording.insert("telemetry_timestamp",sourceTs.isDouble() ? sourceTs : QJsonValue(QJsonValue::Null));
    if (selected.match=="latest_at_frame") {
        recording.insert("telemetry_age_ms",snapshot.value("telemetry_age_ms"));
        recording.insert("snapshot_captured_at_utc",snapshot.value("captured_at_utc"));
    }
    if (index>=0) {
        recording.insert("frame_index",index);
        recording.insert("frame_count_verified",verified);
        if (!verified) recording.insert("alignment_warning","MP4 sample count mismatch or incomplete finalization");
    }
    packet.insert("_recording",recording);
    return packet;
}
}
