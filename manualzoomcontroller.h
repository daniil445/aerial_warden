#pragma once

#include <QObject>
#include <QString>

// Owns one manual, button-held zoom command. The caller releases it whenever
// the window, camera or input mode changes; unblocking never resumes a move.
class ManualZoomController : public QObject
{
    Q_OBJECT
public:
    explicit ManualZoomController(QObject *parent=nullptr);
    void setBlocked(bool blocked);
    void press(const QString &camera,int direction,int speed);
    void release();
    bool active() const { return !m_camera.isEmpty(); }

signals:
    void zoomSpeed(const QString &camera,double speed);

private:
    QString m_camera;
    int m_direction=0;
    int m_speed=0;
    bool m_blocked=false;
};
