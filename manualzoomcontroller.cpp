#include "manualzoomcontroller.h"
#include <algorithm>

ManualZoomController::ManualZoomController(QObject *parent)
    : QObject(parent)
{
}

void ManualZoomController::setBlocked(bool blocked)
{
    m_blocked=blocked;
    if (blocked) release();
}

void ManualZoomController::press(const QString &camera,int direction,int speed)
{
    if (m_blocked) return;
    if ((camera!="rgb_cam" && camera!="ir_cam") || (direction!=-1 && direction!=1)
        || speed<1 || speed>8) {
        release();
        return;
    }
    if (m_camera==camera && m_direction==direction && m_speed==speed) return;
    release();
    // A Stop receiver can block or replace the command synchronously.
    if (m_blocked || active()) return;
    m_camera=camera;
    m_direction=direction;
    m_speed=speed;
    emit zoomSpeed(m_camera,direction*std::max(.01,(speed-1)/7.0));
}

void ManualZoomController::release()
{
    if (!active()) return;
    const QString camera=m_camera;
    m_camera.clear();
    m_direction=0;
    m_speed=0;
    emit zoomSpeed(camera,0.0);
}
