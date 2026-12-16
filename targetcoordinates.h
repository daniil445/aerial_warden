#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QPointF>
#include <QVector2D>
#include <cmath>
#include "func_and_structure.h"

namespace target_coordinates {
inline double delta(double value) { return std::remainder(value,360.0); }
// Interpret only for display. The packet and recording retain native values.
// Mode 0 / missing: legacy offsets. Mode 1: absolute up-positive.
// Mode 2: unmodified engine output relative to its actual input convention.
inline QPointF offsets(const QJsonObject &target,const QVector2D &camera,bool rgb) {
    const auto a=target.value("a_pos").toArray();
    if (a.size()!=2 || !a[0].isDouble() || !a[1].isDouble()) return {};
    double x=a[0].toDouble(),y=a[1].toDouble();
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    const int mode=target.value("coordinate_mode").toInt(0);
    if (mode==0) return {x,y};
    const auto pose=target.value("camera_pose").toArray();
    double baseX=pose.size()==2 ? pose[0].toDouble() : camera.x();
    double baseY=pose.size()==2 ? pose[1].toDouble() : camera.y();
    if (mode==2) {
        const auto raw=target.value("input").toObject().value("meta").toObject().value("ang").toArray();
        if (raw.size()>=2) { baseX=raw[0].toDouble(); baseY=raw[1].toDouble(); }
        else if (rgb) baseY=-baseY;
    }
    return {delta(x-baseX),delta(y-baseY)};
}
inline QPointF displayAngles(const QJsonObject &target,const QVector2D &camera,bool rgb) {
    return QPointF(camera.x(),camera.y())+offsets(target,camera,rgb);
}
// Project the native target offset directly, without adding/subtracting
// the current camera pose. Calibration uses the decoded source resolution.
inline QPoint pixels(const QPointF &offset,int zoom,const QSize &view,const QSize &source,bool rgb) {
    return globalToLocal({},offset,zoom,view,rgb,source);
}
}
