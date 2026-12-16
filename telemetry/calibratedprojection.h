#pragma once
#include "scale_z_projection.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QtMath>

namespace calibrated_projection {
// Formulas are vendored from AI_Agent/telemetry without changes.
// Only loading the embedded resource belongs to this Qt adapter.
inline const phase_final::ScaleZLinearV1Model &model() {
    static const auto value=[] {
        QFile file(":/telemetry/model.json");
        if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open RGB telemetry calibration");
        const auto obj=QJsonDocument::fromJson(file.readAll()).object();
        const auto inference=obj["inference"].toObject();
        const auto endpoints=obj["endpoint_scales"].toArray();
        if (obj["family"]!="linear" || obj["schema_version"].toInt()!=1
            || inference["algorithm"]!="interpolated" || inference["smoothing"]!="none"
            || inference["tilt_sign"].toDouble()!=-1.0 || endpoints.size()!=2)
            qFatal("Unsupported RGB telemetry calibration");
        phase_final::ScaleZLinearV1Model result;
        result.tilt_sign=inference["tilt_sign"].toDouble();
        for (int axis=0;axis<2;++axis) {
            const auto row=endpoints[axis].toArray();
            if (row.size()!=2) qFatal("Invalid RGB telemetry scales");
            for (int end=0;end<2;++end) {
                const double scale=row[end].toDouble();
                if (!std::isfinite(scale) || scale<=0) qFatal("Invalid RGB telemetry scale");
                result.endpoint_scales[axis][end]=scale;
            }
        }
        return result;
    }();
    return value;
}
}
