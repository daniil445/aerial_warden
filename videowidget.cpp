#include "videowidget.h"
#include "aimetadata.h"
#include "targetcoordinates.h"
#include <limits>
#include <chrono>
#include <QJsonArray>
#include <QJsonObject>

#include <QMouseEvent>
#include <QSettings>
#include <QDebug>
#include <QDateTime>
#include <QApplication>
#include <QWheelEvent>
#include <QFocusEvent>
#include <QHideEvent>
#include <algorithm>
#include <cmath>

VideoWidget::VideoWidget(QWidget *parent)
    : QOpenGLWidget(parent)
{
    m_precisionIcon.load(":/img/image/icons/precision_magnifier_generated.png");
    QSettings settings("config.ini", QSettings::IniFormat);
    m_objectNames = settings.value("obj_name").toStringList();
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive) stopMouseSteering();
    });
}

void VideoWidget::setDigitalZoom(double totalZoom, double nativeRatio, bool narrow)
{
    if (!std::isfinite(totalZoom) || !std::isfinite(nativeRatio)) return;
    totalZoom = qBound(1.0, totalZoom, 50.0);
    const double crop = totalZoom / qBound(1.0, nativeRatio, totalZoom);
    const bool changedSource = narrow != m_narrow;
    if (m_digitalZoom && !changedSource && qFuzzyCompare(totalZoom, m_totalZoom)
        && qFuzzyCompare(crop, m_cropZoom)) return;
    m_digitalZoom = true;
    m_totalZoom = totalZoom;
    m_cropZoom = crop;
    m_narrow = narrow;
    if (m_playbackMode) return;
    zoom = 1;
    if (changedSource) clearLiveFrames();
    else update();
}

void VideoWidget::clearLiveFrames()
{
    if (m_playbackMode) return;
    // Each new source has an independent RTP clock. Only the wide RGB
    // camera has matching image coordinates in the server RGB telemetry.
    m_frameQueue.clear();
    m_frame_time = d_frame_time = 0;
    curr_size = {};
    m_displayFrame = {};
    temp_image = {};
    main_obj = target_obj = {};
    target_angles_valid = target_pixels_valid = false;
    if (m_storage) m_storage->clear();
    emit update_list();
    update();
}

QRectF VideoWidget::sourceCrop(const QSize &frameSize) const
{
    const QSizeF full(frameSize);
    const QSizeF visible = full / (digitalZoomEnabled() ? m_cropZoom : 1.0);
    return QRectF(QPointF((full.width() - visible.width()) / 2,
                          (full.height() - visible.height()) / 2), visible);
}

QTransform VideoWidget::sourceToDisplay() const
{
    const QRectF crop = sourceCrop(curr_size);
    if (crop.isEmpty()) return {};
    QTransform transform;
    transform.scale(width() / crop.width(), height() / crop.height());
    transform.translate(-crop.x(), -crop.y());
    return transform;
}

QRect VideoWidget::projectionRect() const
{
    // Project through the fixed 1x lens onto a virtual, enlarged canvas.
    // This retains pixel precision for inverse projection at high zoom.
    if (!digitalZoomEnabled()) return rect();
    const int dx = qRound(width() * (m_totalZoom - 1.0) / 2);
    const int dy = qRound(height() * (m_totalZoom - 1.0) / 2);
    return rect().adjusted(-dx, -dy, dx, dy);
}

QPointF VideoWidget::visibleFieldOfView() const
{
    const bool rgb = objectName().contains("RGB");
    if (!digitalZoomEnabled())
        return cameraFieldOfView(zoom, curr_size.isEmpty() ? size() : curr_size, rgb);
    const QRect projection = projectionRect();
    const QPoint edge = QPoint(width(), 0) - projection.topLeft();
    return 2.0 * localToGlobal({}, edge, zoom, projection.size(), rgb, curr_size);
}

void VideoWidget::drawVideo(QPainter *painter, const QImage &frame) const
{
    if (frame.isNull()) return;
    painter->save();
    if (digitalZoomEnabled()) painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(QRectF(rect()), frame, sourceCrop(frame.size()));
    painter->restore();
}

QJsonObject VideoWidget::recordingTelemetrySnapshot(quint64 videoTimestamp) const
{
    QMutexLocker locker(&m_recordingTelemetryMutex);
    QJsonObject result=m_recordingTelemetry;
    QJsonObject snapshot;
    snapshot.insert("source","VideoWidget");
    snapshot.insert("camera",m_recordingCamera);
    snapshot.insert("available",!m_recordingTelemetry.isEmpty());
    snapshot.insert("video_timestamp",qint64(videoTimestamp));
    snapshot.insert("captured_at_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (m_recordingTelemetryReceivedMs>=0)
        snapshot.insert("telemetry_age_ms",qint64(qMax<qint64>(0,now-m_recordingTelemetryReceivedMs)));
    result.insert("_video_widget",snapshot);
    return result;
}

QImage VideoWidget::renderFrameForRecording(const QImage &frame)
{
    if (frame.isNull() || size().isEmpty())
        return {};

    QImage result(size(), QImage::Format_RGB888);
    result.fill(Qt::black);
    QPainter painter(&result);
    drawVideo(&painter, frame);
    paint_overlay(&painter);
    if (m_storage)
        paint_ai_objs(&painter, m_storage->values());
    paintTarget(&painter);
    paintPreviewBorder(&painter);
    return result;
}

void VideoWidget::setPreviewOpacity(qreal opacity)
{
    opacity=std::isfinite(opacity) ? qBound(qreal(0),opacity,qreal(1)) : 1.0;
    if (qFuzzyCompare(m_previewOpacity,opacity)) return;
    m_previewOpacity=opacity;
    update();
}

QImage VideoWidget::renderFrameForDisplay(const QImage &frame)
{
    if (!m_previewMode || effectiveVideoOpacity()>=1.0)
        return renderFrameForRecording(frame);
    if (size().isEmpty()) return {};
    QImage result(size(),QImage::Format_RGB888);
    result.fill(Qt::black);
    QPainter painter(&result);
    paintPreviewComposite(&painter,frame);
    return result;
}

void VideoWidget::paintPreviewComposite(QPainter *painter,const QImage &frame)
{
    // Qt composes normal QOpenGLWidget textures without alpha blending. Its
    // AlwaysStackOnTop workaround would put the preview over the control panels.
    // Instead, blend a small preview canvas over the exact primary-video region;
    // the resulting opaque texture retains Qt's existing panel stacking order.
    painter->save();
    painter->setClipRect(rect());
    painter->fillRect(rect(),Qt::black);
    if (QWidget *surface=parentWidget()) {
        for (auto *video : surface->findChildren<VideoWidget*>(QString(),Qt::FindDirectChildrenOnly)) {
            if (video==this || video->isPreviewMode()) continue;
            const QPoint origin=video->mapTo(surface,QPoint())-mapTo(surface,QPoint());
            painter->save();
            painter->translate(origin);
            painter->setClipRect(video->rect(),Qt::IntersectClip);
            const QImage &background=video->clear_image ? video->temp_image : video->m_displayFrame;
            if (video->zoom != -1 && !background.isNull()) {
                video->drawVideo(painter, background);
                video->paintDisplayOverlays(painter);
            }
            else { video->paintMouseSteering(painter); video->paintPreviewBorder(painter); }
            painter->restore();
            break;
        }
    }
    // Only this preview-sized buffer is allocated, never a full primary frame.
    const qreal ratio=qMax(qreal(1),devicePixelRatioF());
    QImage layer(QSize(int(std::ceil(width()*ratio)),int(std::ceil(height()*ratio))),QImage::Format_RGB888);
    layer.setDevicePixelRatio(ratio);
    layer.fill(Qt::black);
    {
        QPainter canvas(&layer);
        drawVideo(&canvas, frame);
        if (zoom!=-1) paintDisplayOverlays(&canvas);
        else { paintMouseSteering(&canvas); paintPreviewBorder(&canvas); }
    }
    painter->setOpacity(effectiveVideoOpacity());
    painter->drawImage(rect(),layer);
    painter->restore();
}

void VideoWidget::updatePreviewUnderlays()
{
    if (m_previewMode || !parentWidget()) return;
    for (auto *video : parentWidget()->findChildren<VideoWidget*>(QString(),Qt::FindDirectChildrenOnly))
        if (video!=this && video->isPreviewMode() && video->effectiveVideoOpacity()<1.0)
            video->update();
}

void VideoWidget::initializeGL()
{
    initializeOpenGLFunctions();
    connect(this,&VideoWidget::imageClicked,this,&VideoWidget::onImageClicked, Qt::UniqueConnection);
    glClearColor(0, 0, 0, 1);
    statTimer.start();
}

void VideoWidget::mousePressEvent(QMouseEvent *event)
{
    if (m_interfaceEditing) { event->accept(); return; }
    if (m_previewMode) {
        m_previewClickPending = event->button()==Qt::LeftButton
                && event->buttons()==Qt::LeftButton;
        m_previewPressPosition = event->position();
        event->accept();
        return;
    }
    if (m_playbackMode) { event->accept(); return; }
    setFocus();
    if (event->button() == Qt::RightButton) {
        m_mouseSteering = true;
        m_mouseOrigin = m_mousePosition = event->position();
        m_mouseSectors = {};
        m_wheelRemainder = 0;
        setCursor(Qt::CrossCursor);
        emit mouseSteeringStarted();
        update();
        event->accept();
        return;
    }
    if (m_mouseSteering) { event->accept(); return; }
    if (event->button() == Qt::LeftButton) {
        m_targetClickGesture = false;
        if (enable_target_click) {
            const QString target = targetAtPosition(event->position());
            if (!target.isEmpty()) {
                m_targetClickGesture = true;
                emit targetSelectionRequested(target);
                event->accept();
                return;
            }
        }
        if(enable_click) emit imageClicked(event->pos());
    }
    if (event->button() == Qt::MiddleButton)test_search=!test_search;
    QOpenGLWidget::mousePressEvent(event);
}

void VideoWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_interfaceEditing) { event->accept(); return; }
    if (m_previewMode) {
        if (event->buttons()!=Qt::LeftButton
            || (event->position()-m_previewPressPosition).manhattanLength()>QApplication::startDragDistance())
            m_previewClickPending = false;
        event->accept();
        return;
    }
    if (m_playbackMode) { event->accept(); return; }
    if (m_mouseSteering) {
        if (!(event->buttons() & Qt::RightButton)) {
            stopMouseSteering();
        } else {
            m_mousePosition = event->position();
            const QPointF delta = m_mousePosition - m_mouseOrigin;
            // Ten independent steps per axis, each 10 logical pixels wide.
            const auto sector = [](double value) {
                return int(std::clamp(value / 10.0, -10.0, 10.0));
            };
            const QPoint sectors(sector(delta.x()), sector(delta.y()));
            if (sectors != m_mouseSectors) {
                m_mouseSectors = sectors;
                emit mouseSteeringStep(sectors);
            }
        }
        update();
        event->accept();
        return;
    }
    if (m_targetClickGesture && (event->buttons() & Qt::LeftButton)) {
        event->accept();
        return;
    }
    if (enable_click && (event->buttons() & Qt::LeftButton))
        emit imageClicked(event->pos());
    QOpenGLWidget::mouseMoveEvent(event);
}

void VideoWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_interfaceEditing) { event->accept(); return; }
    if (m_previewMode) {
        const bool activate = event->button()==Qt::LeftButton && m_previewClickPending
                && QRectF(rect()).contains(event->position())
                && (event->position()-m_previewPressPosition).manhattanLength()<=QApplication::startDragDistance();
        m_previewClickPending = false;
        if (activate) emit previewActivated();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) m_targetClickGesture = false;
    if (event->button() == Qt::RightButton && m_mouseSteering) {
        stopMouseSteering();
        event->accept();
        return;
    }
    QOpenGLWidget::mouseReleaseEvent(event);
}

void VideoWidget::wheelEvent(QWheelEvent *event)
{
    if (m_interfaceEditing) { event->accept(); return; }
    if (m_previewMode) { event->accept(); return; }
    if (m_playbackMode) { event->accept(); return; }
    if (m_mouseSteering && (event->buttons() & Qt::RightButton)) {
        m_wheelRemainder += event->angleDelta().y();
        const int steps = m_wheelRemainder / 120;
        m_wheelRemainder %= 120;
        if (steps) emit mouseZoomSteps(steps);
    }
    // Do not propagate the wheel to zoom controls outside the RMB gesture.
    event->accept();
}

void VideoWidget::stopMouseSteering()
{
    if (!m_mouseSteering) return;
    m_mouseSteering = false;
    m_mouseSectors = {};
    m_wheelRemainder = 0;
    unsetCursor();
    emit mouseSteeringStopped();
    update();
}

void VideoWidget::focusOutEvent(QFocusEvent *event)
{
    m_previewClickPending = false;
    m_targetClickGesture = false;
    stopMouseSteering();
    QOpenGLWidget::focusOutEvent(event);
}

void VideoWidget::hideEvent(QHideEvent *event)
{
    m_previewClickPending = false;
    m_targetClickGesture = false;
    stopMouseSteering();
    QOpenGLWidget::hideEvent(event);
}

bool VideoWidget::event(QEvent *event)
{
    if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::UngrabMouse) {
        m_previewClickPending = false;
        stopMouseSteering();
    }
    if (event->type()==QEvent::Move || event->type()==QEvent::Resize || event->type()==QEvent::ParentChange) {
        if (m_previewMode && effectiveVideoOpacity()<1.0) update();
        else updatePreviewUnderlays();
    }
    return QOpenGLWidget::event(event);
}

void VideoWidget::setPreviewMode(bool preview)
{
    if (m_previewMode == preview) return;
    stopMouseSteering();
    m_targetClickGesture = false;
    m_previewClickPending = false;
    m_previewMode = preview;
    m_previewBorder = preview;
    setToolTip(preview ? tr("Click to switch camera") : QString());
    if (preview) setCursor(Qt::PointingHandCursor);
    else unsetCursor();
    update();
    updatePreviewUnderlays();
}

void VideoWidget::setInterfaceEditing(bool editing)
{
    stopMouseSteering();
    m_targetClickGesture=false;
    m_previewClickPending=false;
    m_interfaceEditing=editing;
}

void VideoWidget::paintMouseSteering(QPainter* painter)
{
    if (!m_overlaysEnabled) return;
    if (!m_mouseSteering || !m_showMouseSteering) return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(QColor(255, 210, 70, 200), 1));
    painter->setBrush(QColor(255, 210, 70, 18));
    painter->drawRect(QRectF(m_mouseOrigin - QPointF(100, 100), QSizeF(200, 200)));
    painter->drawRect(QRectF(m_mouseOrigin - QPointF(10, 10), QSizeF(20, 20)));
    painter->drawLine(m_mouseOrigin, m_mousePosition);
    for (int i = -10; i <= 10; ++i) {
        painter->drawLine(m_mouseOrigin + QPointF(i * 10, -3), m_mouseOrigin + QPointF(i * 10, 3));
        painter->drawLine(m_mouseOrigin + QPointF(-3, i * 10), m_mouseOrigin + QPointF(3, i * 10));
    }
    painter->setBrush(QColor(255, 210, 70));
    painter->drawEllipse(m_mousePosition, 4, 4);
    painter->restore();
}

void VideoWidget::onImageClicked(QPoint p)
{
    if (digitalZoomEnabled() && curr_size.isEmpty()) return;
    const QRect projection = projectionRect();
    click_pos = localToGlobal(ptz_angle, p - projection.topLeft(), zoom, projection.size(),
                              objectName().contains("RGB"), curr_size);
        //emit moveTestToCommand(click_pos);
    qDebug()<<this->objectName()<<click_pos<<ptz_angle;
    emit moveToCommand(click_pos);
}

void VideoWidget::setFrame(quint64 time,const QImage& img)
{
    if (m_playbackMode) return;
    if (img.isNull()) return;
    ageDetections();
    d_frame_time=time;
    if(clear_image){
        temp_image=img;
        update();
    }
    frameCounter++;
    qint64 elapsed = statTimer.elapsed();
    if(elapsed >= 1000){
       fps = frameCounter * 1000.0 / elapsed;
       pps = metaCounter  * 1000.0 / elapsed;
       dps = paintCounter  * 1000.0 / elapsed;
       frameCounter = 0;
       metaCounter = 0;
       paintCounter = 0;
       statTimer.restart();
    }

    QueuedFrame qf;
    qf.frameId = time;
    // QImage is implicitly shared: the receiver already owns a safe deep copy.
    qf.image = img;
    if (curr_size != img.size() && !img.isNull()) {
        curr_size = img.size();
        emit update_size(curr_size);
    }
//    if(this->objectName()=="openGLWidget_RGB")qDebug()<<"setFrame "<<QString::number(time/100000.0,'d',3)<<m_frameQueue.length();
    QMutexLocker locker(&m_queueMutex);
    if (narrowActive()) {
        m_displayFrame = img;
        update();
        return;
    }
    if (digitalZoomEnabled() && m_displayFrame.isNull())
        m_displayFrame = img;
    m_frameQueue.enqueue(qf);

    if (m_frame_time != 0) {
        const qint64 telemetryLag = qint64(time) - qint64(m_frame_time);
//        qDebug() << objectName() << "Telemetry lag (latest video TS - telemetry TS):"
//                 << QString::number(telemetryLag/90000.0,'d',3) << "timestamp ticks"
//                 << "latest video TS:" << time << "telemetry TS:" << m_frame_time;
    }

    while(m_frameQueue.size() > MAX_QUEUE){
        // If telemetry has fallen behind the entire queue, keep playback moving
        // by displaying the oldest frame just before it leaves the queue.
        const QueuedFrame oldest = m_frameQueue.dequeue();
        if (!clear_image && m_frame_time != 0 && oldest.frameId > m_frame_time)
            m_displayFrame = oldest.image;
    }
    update();

}


QImage VideoWidget::findFrameById(quint64 frameId)
{
    QMutexLocker locker(&m_queueMutex);
    if (m_frameQueue.isEmpty())
        return {};

    // Until metadata arrives, displaying the freshest frame is preferable to
    // accumulating startup latency.
    if (frameId == 0) {
        QImage newest = m_frameQueue.back().image;
        m_frameQueue.clear();
        return newest;
    }

    // Pick the newest video frame that is not newer than the metadata.  Consume
    // all older candidates so playback cannot fall progressively behind.
    QImage candidate;
    while (!m_frameQueue.isEmpty() && m_frameQueue.head().frameId <= frameId)
        candidate = m_frameQueue.dequeue().image;

    return candidate;
}

void VideoWidget::setMeta(const QJsonObject &obj)
{
    const auto aiTest = obj.value("ai_test").toObject();
    m_aiPoseTest = aiTest.value("enabled").toBool();
    m_aiTestAzimuth = aiTest.value("azimuth").toDouble();
    const bool rgbCamera=objectName().contains("RGB");
    metaCounter++;

    QJsonObject camera;
    if(this->objectName().contains("RGB")){
        camera =obj["rgb"].toObject();
    }else{
        camera =obj["ir"].toObject();
    }
    if (!narrowActive()) m_frame_time = camera["ts"].toInteger();
//    qDebug()<<"setMeta "<<QString::number(m_frame_time/90000.0,'d',3)<<obj;
//    qDebug()<<"setMeta  "<<debugFrameQueue().contains(QString::number(m_frame_time,'d',0))
//           <<QString::number(m_frame_time,'d',0)<<"|"<<debugFrameQueue()<<"||"
//          <<(debugFrameQueue().split(' ').last().toLongLong()-m_frame_time)/100000.0;

    zoom = digitalZoomEnabled() ? 1 : int(camera["zoom"].toDouble());
    QJsonObject station =obj["st"].toObject();

    QJsonArray st_ang=station["gyro"].toArray();
    if(st_ang.count()>2){
        st_angle.setX(st_ang[0].toDouble());
        st_angle.setY(st_ang[1].toDouble());
        st_angle.setZ(st_ang[2].toDouble());
    }

    QJsonArray ptz_ang=station["ang"].toArray();
    if(ptz_ang.count()>3){
        ptz_angle.setX(ptz_ang[0].toDouble());
        ptz_angle.setY((-ptz_ang[1].toDouble()>-90)?-ptz_ang[1].toDouble():360-ptz_ang[1].toDouble());
        ptz_speed.setX(ptz_ang[2].toDouble());
        ptz_speed.setY(-ptz_ang[3].toDouble());
    }

    QJsonArray pos=station["pos"].toArray();
    if(pos.count()>2){
        st_pos.setX(pos[0].toDouble());
        st_pos.setY(pos[1].toDouble());
        st_pos.setZ(pos[2].toDouble());
    }

    QJsonArray mag=station["mag"].toArray();
    if(mag.count()>2){
        st_mag.setX(mag[0].toDouble());
        st_mag.setY(mag[1].toDouble());
        st_mag.setZ(mag[2].toDouble());
    }

    QJsonObject dist = obj["laser"].toObject();
    st_dist =dist["distance"].toDouble();
    m_rangeReading.update(dist);

    emit set_meta_a_p_g_m(ptz_angle,st_pos,st_angle,st_mag);

    QJsonObject target = obj.value("target").toObject();
    const QString targetCamera=target.contains("camera") ? target.value("camera").toString() : QStringLiteral("rgb");
    if (narrowActive() || targetCamera != (rgbCamera ? QStringLiteral("rgb") : QStringLiteral("ir"))) target={};
    QJsonArray angle_coor=target["a_pos"].toArray();
    const auto validPair=[](const QJsonArray &values) {
        return values.size()==2 && values[0].isDouble() && values[1].isDouble()
            && std::isfinite(values[0].toDouble()) && std::isfinite(values[1].toDouble());
    };
    target_angles_valid=validPair(angle_coor);
    target_angle_offset = target_coordinates::offsets(target,ptz_angle,rgbCamera);

    if(angle_coor.count()==2) target_obj.angle_center = target_coordinates::displayAngles(target,ptz_angle,rgbCamera);
    QJsonArray pix_coor=target["f_pos"].toArray();
    target_pixels_valid=validPair(pix_coor);
    if(pix_coor.count()==2) target_obj.pixel_center = QPointF(pix_coor[0].toDouble(),pix_coor[1].toDouble());
    target_obj.classname=target["name"].toInt();
    target_obj.id=target["id"].toInt(-1);
//    qDebug()<<"setMetaTarget  "<<target<<target_obj.classname<<target_obj.id<<target_obj.pixel_center;


    QMutexLocker locker(&m_queueMutex);
    if (!narrowActive())
        work_with_storage(ai_metadata::entries(obj.value(rgbCamera ? "ai" : "ai_ir")));
    if (!m_playbackMode) {
        QMutexLocker snapshotLock(&m_recordingTelemetryMutex);
        m_recordingTelemetry=obj;
        m_recordingTelemetryReceivedMs=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        m_recordingCamera=objectName().contains("RGB") ? "rgb" : "ir";
    }
    emit update_list();
}

void VideoWidget::clearStationTelemetry()
{
    // Unlike a switch between lenses, a station change invalidates all metadata.
    clearRangeReading();
    st_dist = -1;
    st_angle = st_pos = st_mag = {};
    ptz_angle = ptz_speed = {};
    target_angle_offset = {};
    m_aiPoseTest = false;
    m_aiTestAzimuth = 0;
    QMutexLocker snapshotLock(&m_recordingTelemetryMutex);
    m_recordingTelemetry = {};
    m_recordingTelemetryReceivedMs = -1;
    m_recordingCamera.clear();
}

void VideoWidget::setPlaybackMode(bool enabled)
{
    if (m_playbackMode == enabled) return;
    stopMouseSteering();
    m_playbackMode = enabled;
    clearStationTelemetry();
    if (enabled) {
        m_liveStorage = m_storage;
        m_storage = &m_playbackStorage;
    } else {
        m_storage = m_liveStorage;
        if (m_digitalZoom) {
            zoom = 1;
            if (m_storage) m_storage->clear();
        }
    }
    m_playbackStorage.clear();
    m_frameQueue.clear(); m_displayFrame = {}; temp_image = {};
    m_frame_time = d_frame_time = 0;
    main_obj = {}; target_obj = {};
    target_angle_offset = {};
    target_angles_valid = target_pixels_valid = false;
    update();
}

void VideoWidget::setPlaybackFrame(const QImage &image, const QJsonObject &packet)
{
    if (!m_playbackMode) return;
    if (curr_size != image.size()) { curr_size = image.size(); emit update_size(curr_size); }
    m_frameQueue.clear();
    m_displayFrame = image;
    temp_image = image;
    m_playbackStorage.clear();
    QJsonObject local = packet;
    const bool rgb = objectName().contains("RGB");
    QJsonArray visible;
    for (const auto &entry : ai_metadata::entries(packet.value(rgb ? "ai" : "ai_ir"))) {
        if (!entry.isObject()) continue;
        auto object = entry.toObject();
        if (object.value("type").toString()=="debug") continue;
        if (!object.value("valid").toBool(true)) continue;
        if (object.contains("class_id")) object.insert("class", object.value("class_id"));
        visible.append(object);
    }
    local.insert(rgb ? "ai" : "ai_ir", visible);
    setMeta(local);
    // Recorded preview and overlays share the same metadata, even while paused.
    update();
}

void VideoWidget::work_with_storage(QJsonArray ai){
    if (!m_storage || curr_size.isEmpty() || size().isEmpty()) return;
    QPointF coef = QPointF(width()  / double(curr_size.width()), height() / double(curr_size.height()));
    for (const QJsonValue& var : ai){
        if (!var.isObject()) continue;
        const auto entry = var.toObject();
        if (entry.value("type").toString()=="debug") continue;
        if (!entry.value("valid").toBool(true)) continue;
        const QJsonArray rect = entry.value("box").toArray();
        if (rect.size()!=4) continue;
        bool validBox=true;
        for (const auto &coordinate : rect) {
            const double value=coordinate.toDouble();
            if (!coordinate.isDouble() || !std::isfinite(value)
                || value<std::numeric_limits<int>::min()+1.0 || value>std::numeric_limits<int>::max()-1.0)
                validBox=false;
        }
        if (!validBox) continue;
        const int id=entry.value("id").toInt(-1);
        if (id<0) continue;
        const int x=qRound(rect[0].toDouble()), y=qRound(rect[1].toDouble());
        const int w=qRound(rect[2].toDouble()), h=qRound(rect[3].toDouble());
        if (w<=0 || h<=0 || qint64(x)+w>std::numeric_limits<int>::max()
            || qint64(y)+h>std::numeric_limits<int>::max()) continue;
        const QRect box=QRect(x,y,w,h).intersected(QRect(QPoint(0,0),curr_size));
        if (box.isEmpty()) continue;
        Detection ai_obj;
        ai_obj.classname=entry.value("class_id").toInt(entry.value("class").toInt(-1));
        if (ai_obj.classname<0 || ai_obj.classname>4) ai_obj.classname=-1;
        ai_obj.id=id;
        ai_obj.prec=entry.value("conf").toDouble();
        if (!std::isfinite(ai_obj.prec)) ai_obj.prec=0;
        ai_obj.box=box;
//        if(ai_obj.classname!=-1){
            ai_obj.display_coef=coef;
            ai_obj.angle_center=localToGlobal(ptz_angle,ai_obj.get_center(),zoom,curr_size, this->objectName().contains("RGB"));
//        }
        update_storage(ai_obj);
    }
}

void VideoWidget::ageDetections()
{
    bool removed=false;
    for (auto *objects : {m_storage}) {
        if (!objects) continue;
        for (auto it=objects->begin();it!=objects->end();) {
            if (++it.value().old>=DETECTION_RETENTION_FRAMES) {
                it=objects->erase(it); removed=true;
            } else ++it;
        }
    }
    if (removed) emit update_list();
}

void VideoWidget::update_storage(Detection obj){
    // Track identity survives a change of class label.
    for (auto it=m_storage->begin(); it!=m_storage->end();) {
        if (it.value().id==obj.id) it=m_storage->erase(it);
        else ++it;
    }
    const QString label = obj.classname < 0 ? QStringLiteral("move")
        : m_objectNames.value(obj.classname, obj.get_name().section(' ', 0, 0));
    obj.old=0;
    m_storage->insert(label+" "+QString::number(obj.id),obj);
}
QString VideoWidget::targetAtCrosshair() const
{
    if (!m_storage || curr_size.isEmpty() || !m_overlaysEnabled) return {};
    const QRectF crop = sourceCrop(curr_size);
    QString best;
    double bestDistance=std::numeric_limits<double>::infinity();
    for (auto it=m_storage->cbegin();it!=m_storage->cend();++it) {
        const auto &det=it.value();
        if (!selectableDetection(det)) continue;
        const QPointF delta = QRectF(det.box).center() - crop.center();
        if (qAbs(delta.x()) > crop.width() * m_selectionX / 100.0
            || qAbs(delta.y()) > crop.height() * m_selectionY / 100.0) continue;
        const double distance=delta.x()*delta.x()+delta.y()*delta.y();
        if (distance<bestDistance) { best=it.key(); bestDistance=distance; }
    }
    return best;
}

bool VideoWidget::selectableDetection(const Detection &det) const
{
    if (narrowActive() || det.id<0 || det.old>=DETECTION_RETENTION_FRAMES || det.box.isEmpty()
        || !det.box.intersects(QRect(QPoint(0,0),curr_size))) return false;
    if (m_hideOtherDetectionsWhileFollowing && target_obj.id>=0 && det.id!=target_obj.id) return false;
    // Match the object visibility switches used by paint_ai_objs.
    return !((det.classname==-1 && !motion_visible) || (det.classname==0 && !motion_planes)
        || (det.classname==1 && !motion_birds) || (det.classname==2 && !motion_drones)
        || (det.classname==3 && !motion_cars) || (det.classname==4 && !motion_mans));
}

QString VideoWidget::targetAtPosition(const QPointF &widgetPosition) const
{
    if (!m_storage || curr_size.isEmpty() || size().isEmpty() || !m_overlaysEnabled
        || !QRectF(rect()).contains(widgetPosition)) return {};
    const QPointF sourcePosition = sourceToDisplay().inverted().map(widgetPosition);
    QString best;
    double bestDistance=std::numeric_limits<double>::infinity();
    for (auto it=m_storage->cbegin();it!=m_storage->cend();++it) {
        const auto &det=it.value();
        if (!selectableDetection(det) || !QRectF(det.box).contains(sourcePosition)) continue;
        const QPointF delta=QPointF(det.box.center())-sourcePosition;
        const double distance=delta.x()*delta.x()+delta.y()*delta.y();
        if (distance<bestDistance) { best=it.key(); bestDistance=distance; }
    }
    return best;
}

void VideoWidget::update_focus(Detection focus)
{
    main_obj=focus;
}

void VideoWidget::paintPreviewBorder(QPainter *painter)
{
    if (!m_previewBorder) return;
    painter->save();
    painter->setPen(QPen(QColor("#58A6FF"), 2));
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
    painter->restore();
}

void VideoWidget::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);
    QPainter painter(this);
    const bool fadedPreview=m_previewMode && effectiveVideoOpacity()<1.0;
    if (zoom == -1 || (digitalZoomEnabled() && curr_size.isEmpty())) {
        if (fadedPreview) paintPreviewComposite(&painter,{});
        else { paintMouseSteering(&painter); paintPreviewBorder(&painter); }
        updatePreviewUnderlays();
        return;
    }
    const QImage *frame=nullptr;
    if(clear_image){
        frame=&temp_image;
    }else{
        QImage candidate = findFrameById(m_frame_time);
        if (!candidate.isNull())
            m_displayFrame = candidate;
        frame=&m_displayFrame;
    }
    if (fadedPreview) paintPreviewComposite(&painter,*frame);
    else drawVideo(&painter, *frame);

    paintCounter++;
    if(this->objectName().contains("RGB")){
        emit set_meta_f_z(narrowActive() ? d_frame_time : m_frame_time, zoom);
        emit set_meta_a_p_g_m(ptz_angle,st_pos,st_angle,st_mag);
        emit set_meta_d(st_dist);
    }
//    paintCounter++;
    if (!fadedPreview) paintDisplayOverlays(&painter);
    if (get_clear_frame){
        getTimeNs(2);
        get_clear_frame=false;
    }
    updatePreviewUnderlays();
}

void VideoWidget::paintDisplayOverlays(QPainter *painter)
{
    paint_overlay(painter);
    if (m_selectionPreview) {
        painter->save();
        painter->setPen(QPen(QColor("#FFCC55"),2,Qt::DashLine));
        painter->setBrush(QColor(255,204,85,20));
        const double dx=width()*m_selectionX/100.0, dy=height()*m_selectionY/100.0;
        painter->drawRect(QRectF(width()/2.0-dx,height()/2.0-dy,2*dx,2*dy));
        painter->restore();
    }
    if (m_storage) paint_ai_objs(painter,m_storage->values());
    paintTarget(painter);
    paintMouseSteering(painter);
    paintPreviewBorder(painter);
}

void VideoWidget::paint_overlay(QPainter* painter)
{
    if (!m_overlaysEnabled) return;
    if(show_aim){
        draw_aim(painter,QPoint(rect().width() /2,rect().height()/2));
        draw_test_marker(painter, QPoint(0,0));
        draw_test_marker(painter, click_pos);
        drawMotionVector(painter,ptz_speed);
    }

    if(show_text)draw_text(painter);
    if(show_degree && !size().isEmpty()){
        const QPointF fov = visibleFieldOfView();
        if (std::isfinite(fov.x()) && fov.x() > 0)
            draw_azimuth_scale(painter,ptz_angle.x(),fov.x());
        if (std::isfinite(fov.y()) && fov.y() > 0)
            drawPitchScale(painter,ptz_angle.y(),fov.y());
    }
    if (m_precisionMode && !m_precisionIcon.isNull())
        painter->drawImage(QRect(width()/2-24, height()/2+84, 48, 48), m_precisionIcon);
}

void VideoWidget::draw_text(QPainter * painter)
{
    QFont font("Consolas", 12);
    QFont fontMin("Consolas", 8);
    font.setStyleHint(QFont::Monospace);
    font.setWeight(QFont::Bold);
    painter->setFont(font);
    painter->setPen(QPen(green_overlay, 2));
    if (digitalZoomEnabled()) {
        drawOverlayText(painter, 10, 30, QString("ZOOM :%1 x").arg(m_totalZoom, 0, 'f', 2));
        if (objectName().contains("RGB"))
            drawOverlayText(painter, 10, 50, narrowActive() ? tr("RGB узкоугольная") : tr("RGB широкоугольная"));
    } else {
        drawOverlayText(painter, 10, 30, QString("ZOOM :%1 x").arg(zoom, 3));
        drawOverlayText(painter, 10, 50, QString("FOCUS:%1 mm").arg(zoom*6, 3));
    }
    if (m_aiPoseTest)
        drawOverlayText(painter, 10, 75, QString("AI TEST AZ: %1° (+3°/s)").arg(qRound(m_aiTestAzimuth)));
    painter->setFont(fontMin);
    drawOverlayText(painter, 10, 120, QString("FPS: %1").arg(fps, 3,'d',1));
    drawOverlayText(painter, 10, 136, QString("PPS: %1").arg(pps, 3,'d',1));
    drawOverlayText(painter, 10, 152, QString("DPS: %1").arg(dps, 3,'d',1));

    const quint64 timestamp = narrowActive() ? d_frame_time : m_frame_time;
    drawOverlayText(painter, 10, 180, QString("TS : %1").arg(timestamp/100000.0, 9,'d',3));

    drawOverlayText(painter, QRect(0, height()/2+45, width(), painter->fontMetrics().height()+4),
                      Qt::AlignCenter, rangeText(1));

}

void VideoWidget::draw_aim(QPainter * painter,QPoint aim,QPointF coef, QColor color)
{
    painter->setPen(QPen(color, 2));
    aim= QPointF(aim.x()*coef.x(),aim.y()*coef.y()).toPoint();
    int cross_size=30;
    int r2 = 15;
    int r3 = 5;

    painter->drawLine( aim.x()-cross_size, aim.y(),  aim.x()-r2, aim.y());
    painter->drawLine( aim.x()+r2, aim.y(), aim.x()+cross_size, aim.y());

    painter->drawLine( aim.x(), aim.y()-cross_size, aim.x(),aim.y()-r2);
    painter->drawLine( aim.x(), aim.y()+cross_size, aim.x(),aim.y()+r2);

    painter->drawLine(QPoint(aim.x()-r3,aim.y()),QPoint(aim.x()+r3,aim.y()));
    painter->drawLine(QPoint(aim.x(),aim.y()-r3),QPoint(aim.x(),aim.y()+r3));
}

void VideoWidget::paint_ai_objs(QPainter * painter, QVector<Detection> objects)
{
    if (!m_overlaysEnabled || narrowActive() || curr_size.isEmpty()) return;
    const QTransform transform = sourceToDisplay();
    for (const Detection& det : objects)
    {
        if (m_hideOtherDetectionsWhileFollowing && target_obj.id>=0 && det.id!=target_obj.id) continue;
        if(det.classname==-1&& !motion_visible)continue;
        if(det.classname==0 && !motion_planes)continue;
        if(det.classname==1 && !motion_birds)continue;
        if(det.classname==2 && !motion_drones)continue;
        if(det.classname==3 && !motion_cars)continue;
        if(det.classname==4 && !motion_mans)continue;
        if(det.old>=DETECTION_RETENTION_FRAMES)continue;

        const QRectF r = transform.mapRect(QRectF(det.box));
        if (!r.intersects(QRectF(rect()))) continue;
        QColor color;
        if(det.classname==0)color=Qt::red;
        else if(det.classname==1)color=Qt::black;
        else if(det.classname==2)color=Qt::green;
        else if(det.classname==3)color=Qt::white;
        else if(det.classname==4)color=Qt::blue;
        else if(det.classname==-1)color=Qt::yellow;
        else color=Qt::gray;
        double pen_size=1;
        if(target_obj.id!=-1 && det.id==target_obj.id) pen_size=4;
        painter->setPen(QPen(color,pen_size));

        painter->drawRect(r);

        QString label = QString("%1 %2 (p:%3)").arg(det.classname==-1?"move":m_objectNames.value(det.classname)).arg(det.id).arg(det.prec, 0, 'f', 2);
        QFontMetrics fm = painter->fontMetrics();
        int textHeight = fm.height();
        drawOverlayText(painter, r.bottomLeft() + QPointF(0, textHeight), label);
    }
}

void VideoWidget::paintTarget(QPainter *painter)
{
    if (!m_overlaysEnabled || narrowActive() || !m_predictionCirclesVisible || target_obj.id<0 || curr_size.isEmpty() || size().isEmpty()) return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setBrush(Qt::NoBrush);
    if (target_pixels_valid) {
        const QPointF p = sourceToDisplay().map(target_obj.pixel_center);
        painter->setPen(QPen(QColor(255,50,50,220),2));
        painter->drawEllipse(p,30,30);
        painter->drawLine(p+QPointF(-4,0),p+QPointF(4,0));
        painter->drawLine(p+QPointF(0,-4),p+QPointF(0,4));
        drawOverlayText(painter,p+QPointF(34,28),QString("f_pos (%1, %2) px")
            .arg(target_obj.pixel_center.x(),0,'f',0).arg(target_obj.pixel_center.y(),0,'f',0));
    }
    if (target_angles_valid) {
        const bool rgb=objectName().contains("RGB");
        const QRect projection = projectionRect();
        const QPoint p = projection.topLeft() + target_coordinates::pixels(target_angle_offset, zoom, projection.size(), curr_size, rgb);
        const QPoint source=target_coordinates::pixels(target_angle_offset,zoom,curr_size,curr_size,rgb);
        painter->setPen(QPen(QColor(50,230,80,220),2));
        painter->drawEllipse(QPointF(p),22,22);
        painter->drawLine(p+QPoint(-4,0),p+QPoint(4,0));
        painter->drawLine(p+QPoint(0,-4),p+QPoint(0,4));
        drawOverlayText(painter,p+QPoint(27,-12),QString("a_pos -> (%1, %2) px").arg(source.x()).arg(source.y()));
    }
    painter->restore();
}
