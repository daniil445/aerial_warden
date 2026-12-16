#pragma once
#include <QJsonArray>
#include <QJsonObject>

namespace ai_metadata {
// Accept the array protocol and object envelopes without treating debug
// data as detections. Preserve raw packets separately for recording.
inline QJsonArray entries(const QJsonValue &value) {
    if (value.isArray()) return value.toArray();
    if (!value.isObject()) return {};
    const auto object=value.toObject();
    if (object.value("type").toString()=="debug") return {object};
    QJsonArray result=object.value("tracks").toArray();
    if (object.value("debug").isObject())
        result.append(QJsonObject{{"type","debug"},{"valid",false},{"debug",object.value("debug")}});
    return result;
}
}
