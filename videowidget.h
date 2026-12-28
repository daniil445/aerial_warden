#pragma once
#include <QWidget>
#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QImage>
#include <QJsonObject>
#include <QMutex>
#include <QRect>
#include <QQueue>
#include <QVector3D>
#include <QVector2D>
#include <QPainter>
#include <QFontMetricsF>
#include <QElapsedTimer>
#include "func_and_structure.h"
#include "rangereading.h"

namespace Ui {
class VideoWidget;
}

class VideoWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT

public:
    explicit VideoWidget(QWidget* parent = nullptr);
    QSize sourceSize() const { return curr_size; }
    void setDigitalZoom(double totalZoom, double nativeRatio = 1.0, bool narrow = false);
    void clearLiveFrames();
    void clearStationTelemetry();
    QString rangeText(int decimals = 3) const { return m_rangeReading.text(decimals, !m_playbackMode); }
    void clearRangeReading() { m_rangeReading = RangeReading(); }
    QString targetAtCrosshair() const;
    QString targetAtPosition(const QPointF &widgetPosition) const;
    void setTargetSelectionMargins(int x, int y) { m_selectionX=qBound(1,x,50); m_selectionY=qBound(1,y,50); update(); }
    void setTargetSelectionPreview(bool visible) { m_selectionPreview=visible; update(); }
    void setPredictionCirclesVisible(bool visible) { m_predictionCirclesVisible=visible; update(); }
    void setHideOtherDetectionsWhileFollowing(bool hide) { m_hideOtherDetectionsWhileFollowing=hide; update(); }
    void setPlaybackMode(bool enabled);
    void setPlaybackFrame(const QImage &image, const QJsonObject &packet);
    const QMap<QString, Detection> &playbackObjects() const { return m_playbackStorage; }
    void setPrecisionMode(bool enabled) { m_precisionMode = enabled; update(); }
    void setPreviewBorder(bool visible) { m_previewBorder = visible; update(); }
    void setPreviewMode(bool preview);
    bool isPreviewMode() const { return m_previewMode; }
    void setPreviewOpacity(qreal opacity);
    qreal previewOpacity() const { return m_previewOpacity; }
    qreal effectiveVideoOpacity() const { return m_previewMode ? m_previewOpacity : 1.0; }
    QImage renderFrameForDisplay(const QImage &frame);
    void setInterfaceEditing(bool editing);
    void setOverlaysEnabled(bool enabled) {
        if (m_overlaysEnabled == enabled) return;
        m_overlaysEnabled = enabled;
        update();
    }
    bool mouseSteeringActive() const { return m_mouseSteering; }
    QPoint mouseSteeringSectors() const { return m_mouseSectors; }
    void setMouseSteeringOverlayVisible(bool visible) { m_showMouseSteering = visible; update(); }
    QImage renderFrameForRecording(const QImage& frame);
    // May be called by the recorder's streaming thread; reads no GUI objects.
    QJsonObject recordingTelemetrySnapshot(quint64 videoTimestamp) const;
    QImage temp_image;

    bool motion_visible =true;
    bool motion_planes =true;
    bool motion_drones =true;
    bool motion_birds =true;
    bool motion_cars =true;
    bool motion_mans =true;
    bool show_aim =true;
    bool show_degree =true;
    bool show_text =true;
    bool enable_click=true; // Pointing by left-click/drag, independent of target capture.
    bool enable_target_click=true;

    bool test_verificated=false;
    bool test_search=false;

    bool clear_image=false;
    bool get_clear_frame=false;
signals:
    void previewActivated();
    void targetSelectionRequested(const QString &key);
    void update_list();
    void update_size(QSize size);
    void set_meta_f_z(quint64 frame, int zoom);
    void set_meta_a_p_g_m(QVector2D,QVector3D,QVector3D,QVector3D);
    void set_meta_d(double);
    void imageClicked(QPoint pos);
    void moveToCommand(QPointF);
    void moveTestToCommand(QPointF);
    void mouseSteeringStarted();
    void mouseSteeringStep(QPoint sectors);
    void mouseSteeringStopped();
    void mouseZoomSteps(int steps);

public slots:
    void setFrame(quint64 name,const QImage& img);
    void setMeta(const QJsonObject& obj);
    void update_focus(Detection);
    void link_storages(QMap<QString, Detection>* storage)
    {
        m_storage = storage;
    }

protected:
    void paintGL() override;
    void initializeGL() override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event)override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool event(QEvent *event) override;
private slots:
    void onImageClicked(QPoint p);
private:
    static constexpr int DETECTION_RETENTION_FRAMES = 30;
    void ageDetections();
    void paintPreviewBorder(QPainter *painter);
    void paintDisplayOverlays(QPainter *painter);
    void paintPreviewComposite(QPainter *painter,const QImage &frame);
    void drawVideo(QPainter *painter, const QImage &frame) const;
    QRectF sourceCrop(const QSize &frameSize) const;
    QTransform sourceToDisplay() const;
    QRect projectionRect() const;
    QPointF visibleFieldOfView() const;
    bool digitalZoomEnabled() const { return m_digitalZoom && !m_playbackMode; }
    bool narrowActive() const { return digitalZoomEnabled() && m_narrow; }
    bool m_digitalZoom = false;
    bool m_narrow = false;
    double m_totalZoom = 1.0;
    double m_cropZoom = 1.0;
    void updatePreviewUnderlays();
    bool m_previewBorder = false;
    bool m_previewMode = false;
    qreal m_previewOpacity = 1.0;
    bool m_interfaceEditing = false;
    bool m_previewClickPending = false;
    QPointF m_previewPressPosition;
    int m_selectionX=25, m_selectionY=25;
    bool m_selectionPreview=false;
    void stopMouseSteering();
    void paintMouseSteering(QPainter* painter);
    bool selectableDetection(const Detection &det) const;
    bool m_targetClickGesture = false;
    bool m_mouseSteering = false;
    bool m_overlaysEnabled = true;
    bool m_predictionCirclesVisible = true;
    bool m_hideOtherDetectionsWhileFollowing = false;
    bool m_precisionMode = false;
    QImage m_precisionIcon;
    bool m_showMouseSteering = true;
    QPointF m_mouseOrigin;
    QPointF m_mousePosition;
    QPoint m_mouseSectors;
    int m_wheelRemainder = 0;
    QMap<QString, Detection>* m_storage = nullptr;
    bool m_playbackMode = false;
    QMap<QString, Detection> m_playbackStorage;
    QMap<QString, Detection> *m_liveStorage = nullptr;

    mutable QMutex m_recordingTelemetryMutex;
    QJsonObject m_recordingTelemetry;
    qint64 m_recordingTelemetryReceivedMs = -1;
    QString m_recordingCamera;
    QMutex m_queueMutex;
    static constexpr int MAX_QUEUE = 8;
    // QQueue<QueuedMeta> m_metaQueue;
    QQueue<QueuedFrame> m_frameQueue;
    QImage m_displayFrame;
    QString debugFrameQueue()
    {
        QMutexLocker locker(&m_queueMutex);
        QStringList ids;
        for (const QueuedFrame& frame : m_frameQueue)
        {
            ids << QString::number(frame.frameId);
        }
        return ids.join(" ");
    }
    quint64 d_frame_time=0;
    quint64 m_frame_time=0;
    QSize curr_size;
    int save_frame_count=30;
    int zoom=-1;


    QVector3D st_angle=QVector3D(0,0,0);
    QVector2D ptz_angle=QVector2D(0,0);
    QVector2D ptz_speed=QVector2D(0,0);
    QVector3D st_pos=QVector3D(0,0,0);
    QVector3D st_mag=QVector3D(0,0,0);
    QPointF click_pos;
    double st_dist=-1;
    RangeReading m_rangeReading;

    QElapsedTimer statTimer;
    int frameCounter = 0;
    int metaCounter = 0;
    int paintCounter = 0;
    double fps = 0;
    double pps = 0;
    double dps = 0;

    QStringList m_objectNames;
    Detection main_obj;
    Detection target_obj;
      QPointF target_angle_offset;
    bool target_angles_valid = false, target_pixels_valid = false;
    QColor green_overlay=QColor(0, 0xdd, 0, 0xaa);
    QColor red_overlay=QColor(0xdd, 0, 0, 0xaa);
    QColor purple_overlay=QColor(0xbb, 0x55, 0xff, 0xff);
    bool m_aiPoseTest = false;
    double m_aiTestAzimuth = 0.0;
    QColor gray_overlay=QColor(0xdd, 0xdd, 0xdd, 0xff);
    void paint_overlay(QPainter *);
    void paint_ai_objs(QPainter *,QVector<Detection>);
    void paintTarget(QPainter *);
    void draw_aim(QPainter *painter,QPoint,QPointF coef=QPointF(1,1),QColor col=QColor(0, 0xdd, 0, 0xaa));
    // void draw_azimuth_scale(QPainter*, double);
    // void drawPitchScale(QPainter*, double);
    void draw_text(QPainter *painter);
    void work_with_storage(QJsonArray ai);
    void update_storage(Detection ogj);
    QImage findFrameById(quint64 frameId);

    inline void draw_degree( QPainter* painter, const QVector2D& camera_angle, const QPointF& p1_deg, const QPointF& p2_deg, const QPointF& fov, const QSize& size, const bool type, QColor col = QColor(0xdd,0,0xdd,0xaa))
    {
        QPoint p1 = globalToLocal(camera_angle, p1_deg, zoom, size, type,curr_size);
        QPoint p2 =  globalToLocal( camera_angle, p2_deg, zoom, size, type,curr_size);
        painter->save();
        painter->setPen(QPen(col,2));
        painter->drawLine(p1.x(),p1.y(),p2.x(),p1.y());
        painter->drawLine(p2.x(),p1.y(),p2.x(),p2.y());
        painter->restore();
    }
    void draw_test_marker(QPainter* painter, QPointF marker_angle, QColor col=QColor(0xdd, 0, 0xdd, 0xaa)){
        const QRect projection = projectionRect();
        const QPoint p = projection.topLeft() + globalToLocal(ptz_angle, marker_angle, zoom,
            projection.size(), objectName().contains("RGB"), curr_size);
        if(p.x() < -100 || p.x() > width()+100) return;
        if(p.y() < -100 || p.y() > height()+100) return;
        painter->save();
        painter->setPen(QPen(col,2));
        int r = 25;
        int r2 = 12;
        int r3 = 5;
        painter->drawLine( p.x()-r3, p.y(), p.x()+r3, p.y());
        painter->drawLine( p.x(), p.y()-r3, p.x(),p.y()+r3);

        painter->drawLine( p.x()-r, p.y(), p.x()-r2, p.y());
        painter->drawLine( p.x()+r2, p.y(), p.x()+r, p.y());

        painter->drawLine( p.x(), p.y()-r, p.x(),p.y()-r2);
        painter->drawLine( p.x(), p.y()+r, p.x(),p.y()+r2);

        // painter->drawEllipse(p,6,6);
        drawOverlayText(painter,  p.x()+10, p.y()-10, QString("%1 %2") .arg(marker_angle.x(),0,'f',2).arg(marker_angle.y(),0,'f',2));
        painter->restore();
    }
    void drawMotionVector(QPainter* painter, QVector2D speed, QColor col=QColor(0xdd, 0xdd, 0, 0xaa)){
        if (abs(speed.x())<1 && abs(speed.y())<1) return;
        if (qFuzzyIsNull(speed.x()) && qFuzzyIsNull(-speed.y())) return;
        QPoint center(width()/2, height()/2);
        const double maxLen = 100.0;
        double len = std::hypot(speed.x(), speed.y());
        double nx = speed.x();
        double ny = speed.y();
        if (len > 0.0001){
            nx /= len;
            ny /= len;
        }
        double drawLen = std::min(len * 5.0, maxLen);
        QPoint end(center.x() + nx * drawLen, center.y() - ny * drawLen);
        painter->setPen(QPen(col, 1));
        painter->drawLine(center, end);
        double angle = atan2(center.y() - end.y(),end.x() - center.x());
        const double head = 12;
        QPointF p1(end.x() - head*cos(angle - M_PI/6),end.y() + head*sin(angle - M_PI/6));
        QPointF p2(end.x() - head*cos(angle + M_PI/6),end.y() + head*sin(angle + M_PI/6));
        painter->drawLine(end, p1.toPoint());
        painter->drawLine(end, p2.toPoint());
        drawOverlayText(painter, end + QPoint(10, -10),QString("%1 %2").arg(speed.x(),0,'f',1).arg(speed.y(),0,'f',1));
    }

    void drawVector(QPainter* painter, QPoint start, QPoint stop, QPointF coef, QColor col=QColor(0x00, 0xdd, 0, 0xaa)){
//        qDebug()<<"len"<<abs((start-stop).manhattanLength());
        if (abs((start-stop).manhattanLength())<5) return;
        painter->setPen(QPen(col, 1));
        start= QPointF(start.x()*coef.x(),start.y()*coef.y()).toPoint();
        stop= QPointF(stop.x()*coef.x(),stop.y()*coef.y()).toPoint();
        painter->drawLine(start, stop);
        double angle = atan2(start.y() - stop.y(),stop.x() - start.x());
        const double head = 12;
        QPointF p1(stop.x() - head*cos(angle - M_PI/6),stop.y() + head*sin(angle - M_PI/6));
        QPointF p2(stop.x() - head*cos(angle + M_PI/6),stop.y() + head*sin(angle + M_PI/6));
        painter->drawLine(stop, p1.toPoint());
        painter->drawLine(stop, p2.toPoint());
//        drawOverlayText(painter, stop + QPoint(10, -10),QString("%1 %2").arg(stop.x()-start.x(),0,'f',1).arg(stop.y()-start.y(),0,'f',1));
    }

    static void drawOverlayText(QPainter *painter, const QPointF &baseline, const QString &text)
    {
        if (text.isEmpty()) return;
        const QRectF textBounds = QFontMetricsF(painter->font()).boundingRect(text).translated(baseline);
        painter->fillRect(textBounds.adjusted(-3, -2, 3, 2), QColor(0, 0, 0, 150));
        painter->drawText(baseline, text);
    }

    static void drawOverlayText(QPainter *painter, qreal x, qreal y, const QString &text)
    {
        drawOverlayText(painter, QPointF(x, y), text);
    }

    static void drawOverlayText(QPainter *painter, const QRect &bounds, int flags, const QString &text)
    {
        if (text.isEmpty()) return;
        const QRect textBounds = painter->boundingRect(bounds, flags, text);
        painter->fillRect(textBounds.adjusted(-3, -2, 3, 2), QColor(0, 0, 0, 150));
        painter->drawText(bounds, flags, text);
    }

    void draw_azimuth_scale(QPainter *painter,double headingDeg,double hfov)
    {
        const int y=12;
        const int scaleWidth=width()*0.8;
        const int centerX=width()/2;
        const int leftX=centerX-scaleWidth/2;
        const double halfFov=hfov*0.5;

        painter->setPen(QPen(green_overlay,2));
        painter->drawLine(leftX,y,leftX+scaleWidth,y);

        QFontMetrics fm(painter->font());
        double step;
        if(hfov>40.0)      step=10;
        else if(hfov>20.0) step=5;
        else if(hfov>8.0)  step=2;
        else if(hfov>3.0)  step=1;
        else               step=0.5;

        double first=qFloor((headingDeg-halfFov)/step)*step;
        for(double deg=first;deg<=headingDeg+halfFov;deg+=step)
        {
            double delta=deg-headingDeg;
            while(delta>180.0) delta-=360.0;
            while(delta<-180.0) delta+=360.0;
            double x=centerX+delta/hfov*scaleWidth;
            bool major=qAbs(std::fmod(deg,step*5.0))<0.001;
            int tickHeight=major?15:8;
            painter->drawLine(x,y,x,y+tickHeight);
            if(!major)
                continue;
            int normDeg=((int)qRound(deg)%360+360)%360;
            QString text;
            switch(normDeg)
            {
            case 0:   text="N";  break;
            case 45:  text="NE"; break;
            case 90:  text="E";  break;
            case 135: text="SE"; break;
            case 180: text="S";  break;
            case 225: text="SW"; break;
            case 270: text="W";  break;
            case 315: text="NW"; break;
            default:
                text=QString::number(normDeg);
            }
            int tw=fm.horizontalAdvance(text);
            drawOverlayText(painter,  x-tw/2, y+tickHeight+fm.height(), text);
        }
        double zeroDelta = std::fmod(-headingDeg, 360.0);
        if (zeroDelta > 180.0) zeroDelta -= 360.0;
        if (zeroDelta < -180.0) zeroDelta += 360.0;
        if (qAbs(zeroDelta) <= halfFov) {
            const int zeroX = qRound(centerX + zeroDelta / hfov * scaleWidth);
            painter->setPen(QPen(red_overlay,3));
            painter->drawLine(zeroX,y-12,zeroX,y+22);
        }
        painter->setPen(QPen(purple_overlay,3));
        painter->drawLine(centerX,y-10,centerX,y+15);
        painter->setPen(QPen(gray_overlay,3));
        const double normalizedHeading = std::fmod(std::fmod(headingDeg, 360.0) + 360.0, 360.0);
        const int headingSeconds = qRound(normalizedHeading * 3600.0) % (360 * 3600);
        const QString heading = QString("%1°  %2'  %3''").arg(headingSeconds / 3600)
                .arg((headingSeconds / 60) % 60).arg(headingSeconds % 60);
        const int headingWidth = fm.horizontalAdvance(heading) + 12;
        const QRect headingRect(centerX-headingWidth/2, y+24, headingWidth, fm.height()+6);
        drawOverlayText(painter, headingRect, Qt::AlignCenter, heading);
    }

    void drawPitchScale(QPainter *painter,double pitchDeg,double vfov)
    {
        QFontMetrics fm(painter->font());
        const int x=width()-14;
        const int scaleHeight=height()*0.8;
        const int centerY=height()/2;
        const int topY=centerY-scaleHeight/2;
        const double halfFov=vfov*0.5;
        painter->setPen(QPen(green_overlay,2));
        painter->drawLine(x,topY,x,topY+scaleHeight);
        while(pitchDeg>180.0) pitchDeg-=360.0;
        while(pitchDeg<-180.0) pitchDeg+=360.0;
        double step;
        if(vfov>25.0)      step=10.0;
        else if(vfov>12.0) step=5.0;
        else if(vfov>5.0)  step=2.0;
        else if(vfov>2.0)  step=1.0;
        else               step=0.5;
        double first=qFloor((pitchDeg-halfFov)/step)*step;
        for(double deg=first;deg<=pitchDeg+halfFov;deg+=step)
        {
            if(deg<-90.0||deg>90.0)
                continue;
            double delta=deg-pitchDeg;
            double yNorm= tan(qDegreesToRadians(delta))/tan(qDegreesToRadians(halfFov));
            int y=centerY-yNorm*scaleHeight*0.5;
            bool major=qAbs(std::fmod(deg,step*5.0))<0.001;
            int tick=major?15:8;
            painter->drawLine(x-tick,y,x,y);
            if(!major)
                continue;
            const QString text=QString::number(qRound(deg));
            drawOverlayText(painter, QRect(x-tick-65, y-fm.height()/2, 60, fm.height()),
                              Qt::AlignRight | Qt::AlignVCenter, text);
        }
        if (qAbs(pitchDeg) <= halfFov) {
            const double zeroNorm = tan(qDegreesToRadians(-pitchDeg)) / tan(qDegreesToRadians(halfFov));
            const int zeroY = qRound(centerY - zeroNorm * scaleHeight * 0.5);
            painter->setPen(QPen(red_overlay,3));
            painter->drawLine(x-22,zeroY,x+12,zeroY);
        }
        painter->setPen(QPen(purple_overlay,3));
        painter->drawLine(x-15,centerY,x+10,centerY);
        painter->setPen(QPen(gray_overlay,3));
        const int pitchSeconds = qRound(qAbs(pitchDeg) * 3600.0);
        const QString pitchDegrees = (pitchDeg < 0 && pitchSeconds != 0 ? QStringLiteral("-") : QString())
                + QString::number(pitchSeconds / 3600);
        const QString pitch = QString("%1°  %2'  %3''").arg(pitchDegrees)
                .arg((pitchSeconds / 60) % 60).arg(pitchSeconds % 60);
        const int textWidth = fm.horizontalAdvance(pitch) + 12;
        const QRect pitchRect(x-24-textWidth, centerY-(fm.height()+6)/2,
                              textWidth, fm.height()+6);
        drawOverlayText(painter, pitchRect, Qt::AlignCenter, pitch);
    }
};
