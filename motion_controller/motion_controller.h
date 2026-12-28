#ifndef MOTION_CONTROLLER_H
#define MOTION_CONTROLLER_H

#include <QWidget>
#include <QDebug>
#include <QThread>
#include <QTimer>
#include <QMessageBox>
#include <QVector2D>
#include <QVector3D>
#include <QSettings>

namespace Ui {
class motion_controller;
}

class motion_controller : public QWidget
{
    Q_OBJECT
public:
    explicit motion_controller(QWidget *parent = nullptr);
    ~motion_controller();
    double x_speed = 0;
    double y_speed = 0;
    QPointF mouseSpeedLimits() const;
    QPointF joystickSpeedLimits() const;
    void setPrecisionMode(bool enabled);
    void restorePreferences(QSettings &settings);
    void savePreferences(QSettings &settings) const;
    bool clickFollowEnabled() const;
    bool clickMovementEnabled() const;
    bool stabilizationEnabled() const;
    void clearStationTelemetry();

signals:
    void preferencesChanged();
    void sig_homing_xy();
    void sig_upd_axis_status(int);
    void sig_move_xy_to(double,double);
    void sig_move_to(int,double);
    void moveCommand(QString cmd, double speed, bool pressed);
    void moveToCommand(double pos_x, double pos_y, double speed_x, double speed_y);
    void update_speed_x_y(double,double);
    void send_zoom(int);
    void change_cam(int);
    void clickFollowChanged(bool enabled);
    void clickMovementChanged(bool enabled);
    void update_stabilization_click(int);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
public slots:
    void keyPressEvent(QKeyEvent* event);
    void keyReleaseEvent(QKeyEvent* event);
    void update_aim(QVector2D,QVector3D,QVector3D,QVector3D);
    void update_zoom(double zoom);
private:
    void recomputeSpeeds();
    void appendPosition(const QString &name, double x, double y);
    bool m_havePosition = false;
    bool m_precisionEnabled = false;
    Ui::motion_controller *ui;
    QTimer *upd_tmr;

    double cam_zoom=1;

    double aim_x=0;
    double aim_y=0;

    bool connected=false;
};

#endif // MOTION_CONTROLLER_H
