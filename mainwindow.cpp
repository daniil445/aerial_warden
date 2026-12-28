#include "mainwindow.h"
#include "aimetadata.h"
#include "recordingtelemetry.h"
#include "ui_mainwindow.h"
#include "ui_interface_settings.h"
#include <QDialog>
#include <QFormLayout>
#include <QSpinBox>
#include "joystickcontroller.h"
#include "manualzoomcontroller.h"
#include "skyscandialog.h"
#include "aisettingsdialog.h"
#include "recordingplayer.h"
#include "interfacelayoutcontroller.h"
#include <QCheckBox>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QGraphicsOpacityEffect>
#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QPointer>
#include <QSettings>
#include <QShortcut>
#include <QThread>
#include <QSignalBlocker>
#include <QTimer>
#include <QStatusBar>
#include <QCloseEvent>
#include <QEventLoop>
#include <QComboBox>
#include <QPushButton>
#include <QPainter>
#include <QPixmap>
#include <RtspReceiver.h>

namespace {
QIcon recordingIcon(bool showDot)
{
    QPixmap image(160, 48);
    image.setDevicePixelRatio(2.0);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    if (showDot) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#F85149"));
        painter.drawEllipse(QRectF(2, 6, 12, 12));
    }
    QFont font("Segoe UI", 12, QFont::Bold);
    painter.setFont(font);
    painter.setPen(QColor("#E6EDF3"));
    painter.drawText(QRect(22, 0, 58, 24), Qt::AlignVCenter | Qt::AlignLeft, "REC");
    painter.end();
    // Provide the same colors for the disabled state during finalization.
    QIcon icon;
    for (QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled, QIcon::Active, QIcon::Selected})
        icon.addPixmap(image, mode, QIcon::Off);
    return icon;
}

QString formatFrameTimestamp(quint64 timestamp)
{
    return QString::number(timestamp / 100000.0, 'f', 3);
}

QRect freeVideoArea(const QRect &available,const QSize &source,const QList<QRect> &panels)
{
    QVector<int> xs{available.left(),available.right()+1},ys{available.top(),available.bottom()+1};
    QList<QRect> blocked;
    for (const QRect &panel : panels) {
        const QRect r=panel.adjusted(-2,-2,2,2).intersected(available);
        if (r.isEmpty()) continue;
        blocked.append(r);
        xs << r.left() << r.right()+1; ys << r.top() << r.bottom()+1;
    }
    std::sort(xs.begin(),xs.end()); xs.erase(std::unique(xs.begin(),xs.end()),xs.end());
    std::sort(ys.begin(),ys.end()); ys.erase(std::unique(ys.begin(),ys.end()),ys.end());
    QRect best;
    qint64 bestArea=0;
    for (int x=0;x<xs.size();++x) for (int right=x+1;right<xs.size();++right)
    for (int y=0;y<ys.size();++y) for (int bottom=y+1;bottom<ys.size();++bottom) {
        const QRect r(xs[x],ys[y],xs[right]-xs[x],ys[bottom]-ys[y]);
        if (std::any_of(blocked.cbegin(),blocked.cend(),[&r](const QRect &p){return r.intersects(p);})) continue;
        const QSize fitted=source.scaled(r.size(),Qt::KeepAspectRatio);
        const qint64 area=qint64(fitted.width())*fitted.height();
        if (area>bestArea) { bestArea=area; best=r; }
    }
    return best;
}
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    m_defaultControlPanelTop=ui->widget_cam_zoom->y();
    for (QWidget *panel : {static_cast<QWidget*>(ui->widget_cam_zoom),static_cast<QWidget*>(ui->distance),
                          static_cast<QWidget*>(ui->control_box)}) {
        panel->ensurePolished();
        if (panel->layout()) panel->layout()->activate();
        panel->resize(panel->size().expandedTo(panel->minimumSizeHint()));
    }
    ui->openGLWidget_IR->setOverlaysEnabled(false);
    ui->openGLWidget_IR->setPreviewMode(true);
    ui->openGLWidget_RGB->setMinimumSize(0, 0);
    ui->openGLWidget_RGB->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->display_widget->setMinimumSize(0, 0);
    QPalette videoBackground = ui->display_widget->palette();
    videoBackground.setColor(QPalette::Window, Qt::black);
    ui->display_widget->setPalette(videoBackground);
    ui->display_widget->setAutoFillBackground(true);
    connect(ui->openGLWidget_RGB, &VideoWidget::update_size, this,
            [this](QSize) { scheduleInterfaceLayout(); });
    connect(ui->openGLWidget_IR, &VideoWidget::update_size, this,
            [this](QSize) { scheduleInterfaceLayout(); });
    ui->openGLWidget_RGB->installEventFilter(this);
    ui->openGLWidget_IR->installEventFilter(this);
    ui->widget_cam_zoom->installEventFilter(this);
    ui->distance->installEventFilter(this);
    ui->control_box->installEventFilter(this);
    ui->left_box->installEventFilter(this);
    ui->bottom_box->installEventFilter(this);
    ui->display_widget->installEventFilter(this);
    scheduleInterfaceLayout();
    auto *interfaceDialog = new QDialog(this);
    interfaceUi = new Ui::InterfaceSettings;
    interfaceUi->setupUi(interfaceDialog);
    interfaceDialog->setProperty("targetSelectionSettings",true);
    interfaceDialog->installEventFilter(this);
    auto *selectionForm=new QFormLayout;
    auto *selectionX=new QSpinBox(interfaceDialog);
    auto *selectionY=new QSpinBox(interfaceDialog);
    selectionX->setObjectName("target_selection_x");
    selectionY->setObjectName("target_selection_y");
    QSettings selectionSettings("config.ini",QSettings::IniFormat);
    for (auto *field : {selectionX,selectionY}) {
        field->setRange(1,50);
        field->setSuffix(" %");
        field->setValue(selectionSettings.value("interface/"+field->objectName(),25).toInt());
        field->setToolTip(tr("Distance from the center to each boundary, as a percentage of the frame dimension"));
    }
    selectionForm->addRow(tr("Target selection: horizontal margin"),selectionX);
    selectionForm->addRow(tr("Target selection: vertical margin"),selectionY);
    interfaceUi->settingsLayout->insertLayout(interfaceUi->settingsLayout->indexOf(interfaceUi->buttonBox),selectionForm);
    auto applySelection=[this,selectionX,selectionY]() {
        for (auto *video : {ui->openGLWidget_RGB, ui->openGLWidget_IR})
            video->setTargetSelectionMargins(selectionX->value(),selectionY->value());
        QSettings conf("config.ini",QSettings::IniFormat);
        conf.setValue("interface/target_selection_x",selectionX->value());
        conf.setValue("interface/target_selection_y",selectionY->value());
    };
    connect(selectionX,&QSpinBox::valueChanged,this,[applySelection](int){applySelection();});
    connect(selectionY,&QSpinBox::valueChanged,this,[applySelection](int){applySelection();});
    applySelection();
    connect(interfaceUi->cb_ai_pose_test, &QPushButton::clicked, this, [this](bool enabled) {
        if (enabled) stopAutoZoom();
        sender->sendUserUpdate(QJsonObject{{"ai_test", QJsonObject{{"azimuth_ramp", enabled}}}});
    });
    connect(interfaceUi->cb_limit_video_area, &QPushButton::toggled, this,
            [this](bool) { scheduleInterfaceLayout(); });
    connect(ui->actionInterfaceSettings, &QAction::triggered, this, [interfaceDialog]() {
        interfaceDialog->show();
        interfaceDialog->raise();
        interfaceDialog->activateWindow();
    });
    connect(ui->openGLWidget_IR, &VideoWidget::previewActivated,
            this, [this]() { setPrimaryCamera(true); });
    connect(ui->openGLWidget_RGB, &VideoWidget::previewActivated,
            this, [this]() { setPrimaryCamera(false); });

    //// Video
    for (auto *video : {ui->openGLWidget_RGB, ui->openGLWidget_IR}) {
        connect(interfaceUi->cb_show_moves, &QPushButton::toggled, video, [video](bool val) {video->motion_visible=val;});
        connect(interfaceUi->cb_show_planes, &QPushButton::toggled, video, [video](bool val) {video->motion_planes=val;});
        connect(interfaceUi->cb_show_drones, &QPushButton::toggled, video, [video](bool val) {video->motion_drones=val;});
        connect(interfaceUi->cb_show_birds, &QPushButton::toggled, video, [video](bool val) {video->motion_birds=val;});
        connect(interfaceUi->cb_show_cars, &QPushButton::toggled, video, [video](bool val) {video->motion_cars=val;});
        connect(interfaceUi->cb_show_mans, &QPushButton::toggled, video, [video](bool val) {video->motion_mans=val;});
        connect(interfaceUi->cb_show_aim, &QPushButton::toggled, video, [video](bool val) {video->show_aim=val;});
        connect(interfaceUi->cb_show_degree, &QPushButton::toggled, video, [video](bool val) {video->show_degree=val;});
        connect(interfaceUi->cb_show_text, &QPushButton::toggled, video, [video](bool val) {video->show_text=val;});
    }
    connect(interfaceUi->cb_show_mouse_steering, &QPushButton::toggled, this, [this](bool visible) {
        ui->openGLWidget_RGB->setMouseSteeringOverlayVisible(visible);
        ui->openGLWidget_IR->setMouseSteeringOverlayVisible(visible);
    });
    connect(interfaceUi->cb_show_prediction_circles,&QCheckBox::toggled,this,[this](bool visible) {
        ui->openGLWidget_RGB->setPredictionCirclesVisible(visible);
        ui->openGLWidget_IR->setPredictionCirclesVisible(visible);
    });
    connect(interfaceUi->cb_hide_other_detections,&QCheckBox::toggled,this,[this](bool hide) {
        ui->openGLWidget_RGB->setHideOtherDetectionsWhileFollowing(hide);
        ui->openGLWidget_IR->setHideOtherDetectionsWhileFollowing(hide);
    });
    connect(ui->controls, &motion_controller::clickMovementChanged, this, [this](bool enabled) {
        ui->openGLWidget_RGB->enable_click=enabled;
        ui->openGLWidget_IR->enable_click=enabled;
    });
    connect(ui->controls, &motion_controller::clickFollowChanged, this, [this](bool enabled) {
        ui->openGLWidget_RGB->enable_target_click=enabled;
        ui->openGLWidget_IR->enable_target_click=enabled;
    });
    connect(ui->controls, &motion_controller::update_stabilization_click, [=](bool val) {sender->sendCmd("move_stab",val);});



    dialog_sett = new conn_settings(this);
    connect(dialog_sett, &conn_settings::connect_to, this, &MainWindow::try_to_connect);
    connect(ui->actionSettings, &QAction::triggered, dialog_sett, &QWidget::show);
    connect(ui->actionInitialize_rotator, &QAction::triggered,[=]() {sender->sendCmd("init");});

    rtcp_receiver_RGB = new RtspReceiver(this);
    rtcp_receiver_narrow = new RtspReceiver(this);
    rtcp_receiver_IR = new RtspReceiver(this);
    ui->openGLWidget_RGB->setDigitalZoom(1.0);
    ui->openGLWidget_IR->setDigitalZoom(1.0);
    connect(rtcp_receiver_RGB, &RtspReceiver::frameReady, this, [this](quint64 ts, const QImage &frame) {
        receiveRgbFrame(false, ts, frame);
    });
    connect(rtcp_receiver_narrow, &RtspReceiver::frameReady, this, [this](quint64 ts, const QImage &frame) {
        receiveRgbFrame(true, ts, frame);
    });
    connect(rtcp_receiver_IR, &RtspReceiver::frameReady, this, [this](quint64 ts, const QImage &frame) {
        if (frame.isNull() || m_playbackMode || m_shutdownStarted) return;
        m_irFramesReceived = qMin(2, m_irFramesReceived + 1);
        m_irFrameAge.restart();
        ui->openGLWidget_IR->setFrame(ts, frame);
    });
    connect(rtcp_receiver_RGB, &QThread::finished, this, [this]() {
        if (rtcp_receiver_RGB->isRunning()) return;
        m_rgbFramesReceived = 0;
        m_wideFrame = {};
    });
    connect(rtcp_receiver_narrow, &QThread::finished, this, [this]() {
        if (rtcp_receiver_narrow->isRunning()) return;
        m_narrowFrame = {};
        if (m_usingNarrow && !m_playbackMode && !m_shutdownStarted) refreshRgbView();
    });
    connect(rtcp_receiver_IR, &QThread::finished, this, [this]() {
        if (rtcp_receiver_IR->isRunning()) return;
        m_irFramesReceived = 0;
        m_irFrameAge.invalidate();
    });
    // The third stream can come online later than the original two.
    m_narrowRetry.setInterval(5000);
    connect(&m_narrowRetry, &QTimer::timeout, this, [this]() {
        if (!m_playbackMode && !m_shutdownStarted && !rtcp_receiver_narrow->isRunning())
            rtcp_receiver_narrow->start();
    });
    m_zoomTimer.setTimerType(Qt::PreciseTimer);
    m_zoomTimer.setInterval(16);
    connect(&m_zoomTimer, &QTimer::timeout, this, &MainWindow::advanceZoom);


    sender = new CommandSender(this);
    m_aiSettingsDialog = new AISettingsDialog(this);
    const QSettings clientSettings("config.ini", QSettings::IniFormat);
    m_aiSettingsDialog->setPreset(clientSettings.value("ai/preset").toString());
    m_aiPresetIndicator = new QLabel(this);
    m_aiPresetIndicator->setObjectName("ai_active_preset");
    statusBar()->addPermanentWidget(m_aiPresetIndicator);
    setAiPresetStatus(tr("Selected"), tr("Preset changes are sent automatically when connected."));

    const auto addPresetShortcut = [this](QWidget *window, Qt::Key key,
                                          void (AISettingsDialog::*toggle)()) {
        auto *shortcut = new QShortcut(QKeySequence(key), window);
        shortcut->setAutoRepeat(false);
        connect(shortcut, &QShortcut::activated, this, [this, toggle]() {
            if (!m_playbackMode && !m_shutdownStarted && ui->actionAISettings->isEnabled())
                (m_aiSettingsDialog->*toggle)();
        });
    };
    for (auto *window : {static_cast<QWidget *>(this), static_cast<QWidget *>(m_aiSettingsDialog)}) {
        addPresetShortcut(window, Qt::Key_F1, &AISettingsDialog::toggleClouds);
        addPresetShortcut(window, Qt::Key_F2, &AISettingsDialog::toggleSize);
    }
    connect(ui->actionAISettings, &QAction::triggered, this, [this]() {
        if (m_playbackMode || m_shutdownStarted) return;
        m_aiSettingsDialog->show();
        m_aiSettingsDialog->raise();
        m_aiSettingsDialog->activateWindow();
    });
    connect(m_aiSettingsDialog, &AISettingsDialog::presetRequested, this, &MainWindow::requestAiPreset);
    m_aiPresetRetryTimer.setInterval(1000);
    connect(&m_aiPresetRetryTimer, &QTimer::timeout, this, [this]() {
        if (m_shutdownStarted || m_playbackMode) { m_aiPresetRetryTimer.stop(); return; }
        if (m_aiPresetRequestAge.elapsed() >= 15000) {
            m_aiPresetRetryTimer.stop();
            setAiPresetStatus(tr("Unconfirmed"), tr("No confirmation from both cameras. Check the server connection and preset support."));
            return;
        }
        sender->sendUserUpdate(QJsonObject{{"ai", QJsonObject{{"preset", m_requestedAiPreset}}}});
    });
    m_skyScanDialog = new SkyScanDialog(this);
    connect(m_skyScanDialog, &SkyScanDialog::commandRequested, this, [this](const QJsonObject &update) {
        sender->sendUserUpdate(update);
    });
    connect(m_skyScanDialog, &SkyScanDialog::directionRequested, this, [this](double azimuth, double elevation) {
        sendMoveToCommand(azimuth, elevation, ui->controls->x_speed, ui->controls->y_speed);
    });

    m_joystick = new JoystickController(this);
    m_manualZoom = new ManualZoomController(this);
    m_manualZoom->setObjectName("manual_zoom_controller");
    connect(m_manualZoom, &ManualZoomController::zoomSpeed, this, [this](const QString &camera, double speed) {
        // Disarm joystick zoom first, so its Stop cannot cancel the new UI command.
        const bool blocked=m_shutdownStarted || m_playbackMode || ui->alg_zoom->isChecked()
            || (m_interfaceLayout && m_interfaceLayout->isEditing());
        m_joystick->setZoomEnabled(!blocked && !m_manualZoom->active());
        auto &zoom = camera == "ir_cam" ? m_irDigital : m_rgbDigital;
        zoom.hold(speed);
        startZoomAnimation();
    });
    for (auto entry : {qMakePair(ui->zoom_out_hold,-1),qMakePair(ui->zoom_in_hold,1)}) {
        connect(entry.first,&QPushButton::pressed,this,[this,direction=entry.second]() {
            updateManualZoomControls();
            m_manualZoom->press(m_primaryInfrared ? "ir_cam" : "rgb_cam",direction,ui->zoom_speed_spin->value());
        });
        connect(entry.first,&QPushButton::released,m_manualZoom,&ManualZoomController::release);
    }
    connect(m_joystick, &JoystickController::targetSelectionRequested,
            this, &MainWindow::selectTargetAtCrosshair);
    connect(m_joystick, &JoystickController::followingStopRequested, this, [this]() {
        if (m_shutdownStarted || m_playbackMode) return;
        stopFollowing();
        statusBar()->showMessage(tr("Target following stopped"),4000);
    });
    connect(m_joystick, &JoystickController::precisionModeChanged,
            ui->openGLWidget_RGB, &VideoWidget::setPrecisionMode);
    connect(m_joystick, &JoystickController::precisionModeChanged,
            ui->openGLWidget_IR, &VideoWidget::setPrecisionMode);
    connect(m_joystick, &JoystickController::precisionModeChanged, this, [this](bool enabled) {
        ui->controls->setPrecisionMode(enabled);
        const double ratio=enabled ? .2 : 5.0;
        if (m_precisionMode==enabled) return;
        m_precisionMode=enabled;
        temp_speed_x*=ratio;
        temp_speed_y*=ratio;
        if (!qFuzzyIsNull(temp_speed_x) || !qFuzzyIsNull(temp_speed_y))
            sender->sendMove(QString::number(temp_speed_x,'f',4)+"|"+QString::number(temp_speed_y,'f',4));
        for (auto *video : {ui->openGLWidget_RGB,ui->openGLWidget_IR}) {
            if (!video->mouseSteeringActive()) continue;
            const QPoint sectors=video->mouseSteeringSectors();
            const QPointF maximum=ui->controls->mouseSpeedLimits();
            sender->sendMove(QString::number(maximum.x()*sectors.x()/10.0,'f',4)+"|"
                             +QString::number(maximum.y()*sectors.y()/10.0,'f',4));
        }
    });
    connect(ui->joystick_zoom_mode, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_joystick->setContinuousZoom(index == 1);
    });
    connect(m_joystick, &JoystickController::zoomMotion, this, [this](int direction) {
        if (!joystickZoomCamera.isEmpty()) {
            (joystickZoomCamera == "ir_cam" ? m_irDigital : m_rgbDigital).stop();
            joystickZoomCamera.clear();
        }
        if (direction) {
            if (ui->alg_zoom->isChecked() || m_playbackMode || m_shutdownStarted) return;
            joystickZoomCamera = m_primaryInfrared ? "ir_cam" : "rgb_cam";
            activeZoom().hold(direction);
        }
        startZoomAnimation();
    });
    m_joystick->speedLimits = [this]() { return ui->controls->joystickSpeedLimits(); };
    m_joystick->inputAllowed = [this]() {
        return !m_shutdownStarted && isActiveWindow()
            && !(m_interfaceLayout && m_interfaceLayout->isEditing())
            && !ui->openGLWidget_RGB->mouseSteeringActive()
            && !ui->openGLWidget_IR->mouseSteeringActive();
    };
    connect(m_joystick, &JoystickController::statusChanged, this, [this](const QString& text) {
        statusBar()->showMessage(text, 6000);
    });
    connect(m_joystick, &JoystickController::controlStarted, this, [this]() {
        temp_speed_x=0; temp_speed_y=0;
        const QSignalBlocker blocker(ui->btn_follow);
        ui->btn_follow->setChecked(false);
        ui->btn_follow->setText(tr("follow object"));
        sender->sendUserUpdate(QJsonObject{{"target", QJsonObject{{"id", -1}, {"filled", false}}},
                                          {"ptz", QJsonObject{{"stop", true}}}});
    });
    connect(m_joystick, &JoystickController::velocityChanged, this, [this](QPointF velocity) {
        if (velocity.isNull()) { sender->sendCmd("stop"); return; }
        sender->sendMove(QString::number(velocity.x(), 'f', 4) + "|" + QString::number(velocity.y(), 'f', 4));
    });
    connect(m_joystick, &JoystickController::controlStopped, this, [this]() { sender->sendCmd("stop"); });

    const auto selectZoom = [this](double value) {
        if (ui->alg_zoom->isChecked() || m_shutdownStarted || m_playbackMode
                || (m_interfaceLayout && m_interfaceLayout->isEditing())) return;
        m_manualZoom->release();
        activeZoom().request(value);
        setZoomSelection(activeZoom().target());
        startZoomAnimation();
    };
    const auto stepZoom = [this,selectZoom](int steps) {
        if (steps) selectZoom(ui->zoom_spin->value() + steps);
    };
    connect(m_joystick, &JoystickController::zoomStep, this, stepZoom);
    connect(ui->controls, &motion_controller::send_zoom, this, stepZoom);

    for (VideoWidget* video : {ui->openGLWidget_RGB, ui->openGLWidget_IR}) {
        connect(video, &VideoWidget::mouseSteeringStarted, this, [this]() {
            temp_speed_x=0; temp_speed_y=0;
            m_joystick->suspend();
            const QSignalBlocker blocker(ui->btn_follow);
            ui->btn_follow->setChecked(false);
            ui->btn_follow->setText(tr("follow object"));
            sender->sendUserUpdate(QJsonObject{
                {"target", QJsonObject{{"id", -1}, {"filled", false}}},
                {"ptz", QJsonObject{{"stop", true}}}
            });
        });
        connect(video, &VideoWidget::mouseSteeringStep, this, [this](QPoint sectors) {
            if (sectors.isNull()) { sender->sendCmd("stop"); return; }
            const QPointF maximum = ui->controls->mouseSpeedLimits();
            sender->sendMove(QString::number(maximum.x() * sectors.x() / 10.0, 'f', 4)
                             + "|" + QString::number(maximum.y() * sectors.y() / 10.0, 'f', 4));
        });
        connect(video, &VideoWidget::mouseSteeringStopped, this, [this]() {
            sender->sendCmd("stop");
        });
        connect(video, &VideoWidget::mouseZoomSteps, this, stepZoom);
    }

    ui->zoom_spin->setKeyboardTracking(false);
    connect(ui->zoom_spin, &QDoubleSpinBox::valueChanged, this, selectZoom);
    connect(ui->zoom_slider, &QSlider::valueChanged, this, [selectZoom](int value) {
        selectZoom(value / 100.0);
    });

    auto *applyFocusLimit = ui->apply_focus_near_limit;
    auto *autoFocus = ui->autofocus_toggle;
    connect(ui->ir_cut_toggle, &QPushButton::clicked, this, [this](bool checked) {
        if (m_primaryInfrared || m_playbackMode) return;
        const bool enabled = !checked;
        sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"ir_cut", enabled}}}});
        ui->ir_cut_toggle->setText(enabled ? tr("Anti-fog: ON") : tr("Anti-fog: OFF"));
    });
    connect(applyFocusLimit, &QPushButton::clicked, this, [this](bool enabled) {
        if (m_primaryInfrared || m_playbackMode) return;
        const QJsonValue limit=enabled ? QJsonValue(200) : QJsonValue(QJsonValue::Null);
        sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"focus_near_m", limit}}}});
    });
    connect(autoFocus, &QPushButton::clicked, this, [this](bool enabled) {
        if (m_primaryInfrared || m_playbackMode) return;
        m_joystick->suspend();
        sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"autofocus", enabled}}}});
    });
    const auto sendFocusMotion = [this, autoFocus](int direction) {
        if (direction && (m_primaryInfrared || !ui->focus_slider->isEnabled())) return;
        sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"focus_move", direction}}}});
        if (direction) {
            const QSignalBlocker blocker(autoFocus);
            autoFocus->setChecked(false);
        }
    };
    auto *focusTimer = new QTimer(this);
    focusTimer->setInterval(250);
    const auto stopSliderFocus = [this, focusTimer, sendFocusMotion]() {
        if (!focusTimer->isActive()) return;
        focusTimer->stop();
        const QSignalBlocker blocker(ui->focus_slider);
        ui->focus_slider->setValue(0);
        sendFocusMotion(0);
    };
    connect(ui->focus_slider, &QSlider::valueChanged, this,
            [this, focusTimer, sendFocusMotion](int direction) {
        m_joystick->suspend();
        sendFocusMotion(direction);
        if (direction) focusTimer->start();
        else focusTimer->stop();
    });
    connect(ui->focus_slider, &QSlider::sliderReleased, this, stopSliderFocus);
    connect(focusTimer, &QTimer::timeout, this, [this, stopSliderFocus, sendFocusMotion]() {
        if (!isActiveWindow() || m_shutdownStarted
                || m_primaryInfrared) {
            stopSliderFocus();
            return;
        }
        sendFocusMotion(ui->focus_slider->value());
    });
    connect(m_joystick, &JoystickController::focusMotion, this,
            [focusTimer, sendFocusMotion](int direction) {
        if (!focusTimer->isActive()) sendFocusMotion(direction);
    });
    connect(autoFocus, &QPushButton::clicked, this, stopSliderFocus);
    const auto updateFocusControls = [this, stopSliderFocus]() {
        stopSliderFocus();
        m_joystick->suspend();
        updateRgbOnlyControls();
    };
    connect(this, &MainWindow::activeCameraChanged, this, [updateFocusControls](int) { updateFocusControls(); });
    updateFocusControls();


    const auto updateZoomMode = [this]() {
        m_rgbDigital.stop();
        m_irDigital.stop();
        const bool automatic = ui->alg_zoom->isChecked();
        updateManualZoomControls();
        ui->joystick_zoom_mode->setEnabled(!automatic);
        ui->auto_zoom_min_percent->setEnabled(automatic);
        ui->auto_zoom_max_percent->setEnabled(automatic);
        ui->zoom_speed_spin->setEnabled(!m_playbackMode);
        ui->zoom_slider->setEnabled(!automatic);
        ui->zoom_spin->setEnabled(!automatic);
        syncActiveCameraZoom();
    };
    connect(ui->alg_zoom, &QCheckBox::toggled, this, updateZoomMode);
    connect(ui->joystick_zoom_mode, &QComboBox::currentIndexChanged, this, updateZoomMode);
    ui->zoom_speed_spin->setValue(clientSettings.value("pref/digital_zoom_speed", 4).toInt());
    connect(ui->zoom_speed_spin, &QSpinBox::valueChanged, this, [](int speed) {
        QSettings("config.ini", QSettings::IniFormat).setValue("pref/digital_zoom_speed", speed);
    });
    connect(ui->btn_follow, &QPushButton::toggled, this, [this](bool) {
        stopAutoZoom();
    });
    updateZoomMode();

    connect(this, &MainWindow::activeCameraChanged, this, [this](int) {
        m_joystick->suspend();
        syncActiveCameraZoom();
    });
    recorder = new VideoRecorder(this);
    stream_rgb_recorder= new StreamRecorder(this);
    stream_ir_recorder= new StreamRecorder(this);
    // Called by the recorder's streaming thread. This getter only reads
    // a mutex-protected metadata snapshot; it does not access GUI state.
    stream_rgb_recorder->setTelemetryProvider([video=ui->openGLWidget_RGB](quint64 timestamp) {
        return video->recordingTelemetrySnapshot(timestamp);
    });
    m_streamPartTimer.setSingleShot(true);
    m_streamPartTimer.setInterval(600000);
    connect(&m_streamPartTimer, &QTimer::timeout, this, &MainWindow::rotateStreamPart);
    connect(stream_rgb_recorder, &StreamRecorder::segmentLimitReached,
            this, &MainWindow::rotateStreamPart, Qt::QueuedConnection);
    connect(stream_ir_recorder, &StreamRecorder::segmentLimitReached,
            this, &MainWindow::rotateStreamPart, Qt::QueuedConnection);
    const QIcon recOn = recordingIcon(true);
    const QIcon recOff = recordingIcon(false);
    for (auto *button : {ui->self_record, ui->stream_record}) {
        button->setIconSize(QSize(80, 24));
        button->setIcon(recOff);
    }
    auto *recBlink = new QTimer(this);
    recBlink->setInterval(500);
    recBlink->setTimerType(Qt::PreciseTimer);
    connect(recBlink, &QTimer::timeout, this,
            [this, recOn, recOff, phase = false]() mutable {
        phase = !phase;
        ui->self_record->setIcon(recorder->isRecording() && phase ? recOn : recOff);
        const bool streamsRecording = !m_stoppingStream
                && stream_rgb_recorder->isRecording() && stream_ir_recorder->isRecording();
        ui->stream_record->setIcon(streamsRecording && phase ? recOn : recOff);
    });
    recBlink->start();
    auto *recordingAvailability = new QTimer(this);
    recordingAvailability->setInterval(250);
    connect(recordingAvailability, &QTimer::timeout, this, &MainWindow::updateRecordingAvailability);
    recordingAvailability->start();
    updateRecordingAvailability();
    m_streamFinishTimer.setInterval(50);
    connect(&m_streamFinishTimer,&QTimer::timeout,this,&MainWindow::checkStreamTelemetryTail);
    const auto recordingFailure=[this](const QString &message) {
        m_rotateStreamPending = false;
        qWarning().noquote()<<"Recording failed:"<<message;
        ui->stream_record->setToolTip(message);
        statusBar()->showMessage(tr("Recording failed: ")+message,30000);
        if (m_collectingStreamTelemetry && !m_stoppingStream)
            stopStreamRecording();
    };
    connect(stream_rgb_recorder,&StreamRecorder::recordingError,
            this,recordingFailure,Qt::QueuedConnection);
    connect(stream_ir_recorder,&StreamRecorder::recordingError,
            this,recordingFailure,Qt::QueuedConnection);
    //// linkers
    ui->openGLWidget_RGB->link_storages(&storage);
    ui->openGLWidget_IR->link_storages(&ir_storage);

    connect(this, &MainWindow::update_focus, this, [this](const Detection &focus) {
        ui->openGLWidget_RGB->update_focus(m_focusCamera == "rgb" ? focus : Detection{});
        ui->openGLWidget_IR->update_focus(m_focusCamera == "ir" ? focus : Detection{});
    });
    connect(ui->openGLWidget_RGB,&VideoWidget::update_list,this, &MainWindow::update_list);
    connect(ui->openGLWidget_IR,&VideoWidget::update_list,this, &MainWindow::update_list);

    connect(ui->controls, &motion_controller::moveCommand,this,&MainWindow::sendMoveCommand);
    connect(ui->controls, &motion_controller::moveToCommand,this,&MainWindow::sendMoveToCommand);

    connect(ui->controls, &motion_controller::change_cam, this,
            [this](int index) { setPrimaryCamera(index == 1); });

    UDP_receiver = new CommandReceiver(this);
    connect(UDP_receiver, &CommandReceiver::metaObjectsReceived, m_skyScanDialog, &SkyScanDialog::updateTelemetry);
    connect(UDP_receiver, &CommandReceiver::metaObjectsReceived,ui->openGLWidget_RGB, &VideoWidget::setMeta);
    connect(UDP_receiver, &CommandReceiver::metaObjectsReceived,ui->openGLWidget_IR, &VideoWidget::setMeta);
    connect(UDP_receiver, &CommandReceiver::metaObjectsReceived,this, &MainWindow::cacheTelemetry);
    connect(UDP_receiver, &CommandReceiver::metaObjectsReceived, this,
            [this](const QJsonObject &packet) {
        if (!m_haveLiveMetadata && (packet.contains("rgb") || packet.contains("ir"))) {
            m_haveLiveMetadata = true;
            syncActiveCameraZoom();
        }
        const QJsonObject rgb = packet.value("rgb").toObject();
        const QJsonValue focus = rgb.value("focus_position");
        const qint64 reportId = rgb.value("focus_updated_ms").toInteger();
        if (reportId != m_focusReportId) {
            m_focusReportId = reportId;
            m_focusReportAge.restart();
        }
        ui->focus_position_value->setText(focus.isDouble() && m_focusReportAge.isValid()
                && m_focusReportAge.elapsed() < 5000
                ? QString::number(focus.toInt()) : QString::fromUtf8("—"));
        const auto aiTest = packet.value("ai_test").toObject();
        interfaceUi->cb_ai_pose_test->setEnabled(aiTest.value("available").toBool());
        interfaceUi->cb_ai_pose_test->setChecked(aiTest.value("enabled").toBool());
        updateAutoZoom(packet);
    });
    connect(ui->openGLWidget_RGB, &VideoWidget::set_meta_f_z,this,&MainWindow::update_meta);
    connect(this, &MainWindow::update_zoom,ui->controls, &motion_controller::update_zoom);
    connect(ui->openGLWidget_RGB, &VideoWidget::set_meta_a_p_g_m,this,&MainWindow::update_meta_pos);
    connect(ui->openGLWidget_RGB, &VideoWidget::set_meta_a_p_g_m,ui->controls, &motion_controller::update_aim);
    connect(ui->openGLWidget_RGB, &VideoWidget::set_meta_d,this,&MainWindow::update_distance);
    auto *rangeAgeTimer = new QTimer(this);
    connect(rangeAgeTimer, &QTimer::timeout, this, [this] { update_distance(0); });
    rangeAgeTimer->start(250);
    update_distance(0);
    connect(ui->openGLWidget_RGB, &VideoWidget::moveToCommand,this,&MainWindow::sendMoveToCommandPos);
    connect(ui->openGLWidget_IR, &VideoWidget::moveToCommand,this,&MainWindow::sendMoveToCommandPos);
    connect(ui->openGLWidget_RGB, &VideoWidget::targetSelectionRequested,
            this, [this](const QString &key) {
        if (!m_primaryInfrared) selectAndFollowTarget(key);
    });
    connect(ui->openGLWidget_IR, &VideoWidget::targetSelectionRequested,
            this, [this](const QString &key) {
        if (m_primaryInfrared) selectAndFollowTarget(key);
    });

    QSettings settings("config.ini", QSettings::IniFormat);
    {
        const int oldTarget=settings.value("pref/auto_zoom_target_percent",20).toInt();
        const int minimum=qBound(1,settings.value("pref/auto_zoom_min_percent",qRound(oldTarget*.9)).toInt(),100);
        const int maximum=qBound(minimum,settings.value("pref/auto_zoom_max_percent",qRound(oldTarget*1.1)).toInt(),100);
        ui->auto_zoom_min_percent->setValue(minimum);
        ui->auto_zoom_max_percent->setValue(maximum);
    }
    const auto widthRangeChanged=[this](bool minimumChanged) {
        if (ui->auto_zoom_min_percent->value()>ui->auto_zoom_max_percent->value()) {
            if (minimumChanged) {
                const QSignalBlocker blocker(ui->auto_zoom_max_percent);
                ui->auto_zoom_max_percent->setValue(ui->auto_zoom_min_percent->value());
            } else {
                const QSignalBlocker blocker(ui->auto_zoom_min_percent);
                ui->auto_zoom_min_percent->setValue(ui->auto_zoom_max_percent->value());
            }
        }
        QSettings prefs("config.ini",QSettings::IniFormat);
        prefs.setValue("pref/auto_zoom_min_percent",ui->auto_zoom_min_percent->value());
        prefs.setValue("pref/auto_zoom_max_percent",ui->auto_zoom_max_percent->value());
        stopAutoZoom();
    };
    connect(ui->auto_zoom_min_percent,&QSpinBox::valueChanged,this,[widthRangeChanged](int){widthRangeChanged(true);});
    connect(ui->auto_zoom_max_percent,&QSpinBox::valueChanged,this,[widthRangeChanged](int){widthRangeChanged(false);});
    QStringList name= {"Plane","Bird","Drone","Human","Car"};
    QVariantList perfect_size= {78,114,26,36,56};
    settings.setValue("obj_name" ,name);
    settings.setValue("obj_size" ,perfect_size);
    // Restore after all visibility handlers are connected; apply defaults too.
    for (auto *box : interfaceDialog->findChildren<QPushButton*>()) {
        if (!box->isCheckable()) continue;
        if (box == interfaceUi->cb_ai_pose_test) continue; // Test mode must never auto-enable from settings.
        const bool checked = settings.value("interface/" + box->objectName(), box->isChecked()).toBool();
        box->setChecked(checked);
        emit box->toggled(checked);
        connect(box, &QPushButton::toggled, this, [box](bool value) {
            QSettings conf("config.ini", QSettings::IniFormat);
            conf.setValue("interface/" + box->objectName(), value);
            conf.sync();
            if (conf.status() != QSettings::NoError)
                qWarning() << "Could not save interface settings to" << conf.fileName();
        });
    }
    for (auto *box : {interfaceUi->cb_show_prediction_circles,interfaceUi->cb_hide_other_detections}) {
        const bool checked=settings.value("interface/"+box->objectName(),box->isChecked()).toBool();
        box->setChecked(checked);
        emit box->toggled(checked);
        connect(box,&QCheckBox::toggled,this,[box](bool value) {
            QSettings conf("config.ini",QSettings::IniFormat);
            conf.setValue("interface/"+box->objectName(),value);
        });
    }
    ui->joystick_zoom_mode->setCurrentIndex(1);
    ui->controls->restorePreferences(settings);
    const int zoomMode = settings.value("pref/joystick_zoom_mode", ui->joystick_zoom_mode->currentIndex()).toInt();
    if (zoomMode >= 0 && zoomMode < ui->joystick_zoom_mode->count())
        ui->joystick_zoom_mode->setCurrentIndex(zoomMode);
    m_joystick->setContinuousZoom(ui->joystick_zoom_mode->currentIndex() == 1);
    updateZoomMode();
    for (auto *video : {ui->openGLWidget_RGB,ui->openGLWidget_IR}) {
        video->enable_click=ui->controls->clickMovementEnabled();
        video->enable_target_click=ui->controls->clickFollowEnabled();
    }
    const auto savePreferences = [this]() {
        QSettings prefs("config.ini", QSettings::IniFormat);
        prefs.setValue("pref/joystick_zoom_mode", ui->joystick_zoom_mode->currentIndex());
        ui->controls->savePreferences(prefs);
        prefs.sync();
        if (prefs.status() != QSettings::NoError)
            qWarning() << "Could not save preferences to" << prefs.fileName();
    };
    connect(ui->joystick_zoom_mode, &QComboBox::currentIndexChanged, this, savePreferences);
    connect(ui->controls, &motion_controller::preferencesChanged, this, savePreferences);
    setupPlayback();
    setupInterfaceLayoutEditor(interfaceDialog);
    qApp->installEventFilter(this);
    connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
        if (state!=Qt::ApplicationActive) m_manualZoom->release();
    });
}

void MainWindow::updateManualZoomControls()
{
    const bool blocked=m_shutdownStarted || m_playbackMode || ui->alg_zoom->isChecked()
        || (m_interfaceLayout && m_interfaceLayout->isEditing());
    m_manualZoom->setBlocked(blocked);
    ui->zoom_out_hold->setEnabled(!blocked);
    ui->zoom_in_hold->setEnabled(!blocked);
    m_joystick->setZoomEnabled(!blocked && !m_manualZoom->active());
}

void MainWindow::updateRgbOnlyControls()
{
    const bool enabled=!m_primaryInfrared && !m_playbackMode;
    const bool focus = enabled && m_stationCapabilities.value("rgb_focus").toBool(true);
    ui->autofocus_toggle->setEnabled(focus);
    ui->apply_focus_near_limit->setEnabled(focus);
    ui->focus_slider->setEnabled(focus);
    ui->ir_cut_toggle->setEnabled(enabled && m_stationCapabilities.value("ir_cut").toBool(true));
}

void MainWindow::applyStationCapabilities(const QJsonObject &capabilities)
{
    // Existing Orins can omit the entire object or individual optional features.
    if (m_stationCapabilities == capabilities) return;
    m_stationCapabilities = capabilities;
    updateRgbOnlyControls();
    const bool presets = capabilities.value("ai_presets").toBool(true);
    ui->actionAISettings->setEnabled(presets);
    m_aiPresetIndicator->setVisible(presets);
    if (!presets) {
        m_aiPresetRetryTimer.stop();
        m_requestedAiPreset.clear();
        m_aiSettingsDialog->hide();
    }
    ui->btn_search->setEnabled(capabilities.value("sky_scan").toBool(true));
    if (!capabilities.value("rgb_narrow").toBool(true)) {
        m_narrowRetry.stop();
        rtcp_receiver_narrow->stop();
    }
}

void MainWindow::setupInterfaceLayoutEditor(QDialog *dialog)
{
    m_interfaceLayout=new InterfaceLayoutController(ui->display_widget,this);
    m_interfaceLayout->registerBlock("left_box",ui->left_box,tr("Object panel"),0,0);
    m_interfaceLayout->registerBlock("camera_box",ui->widget_cam_zoom,tr("Cameras"),2,0);
    m_interfaceLayout->registerBlock("rangefinder_box",ui->distance,tr("Rangefinder"),2,0);
    m_interfaceLayout->registerBlock("control_box",ui->control_box,tr("Controls"),2,0);
    m_interfaceLayout->registerBlock("bottom_box",ui->bottom_box,tr("Telemetry panel"),1,2);
    m_interfaceLayout->registerBlock("preview",ui->openGLWidget_IR,tr("Camera preview"),2,0,QSize(16,9));

    auto *group=new QGroupBox(tr("Interface layout"),dialog);
    auto *layout=new QVBoxLayout(group);
    auto *transparencyForm=new QFormLayout;
    auto *transparency=new QSpinBox(group);
    transparency->setObjectName("interface_transparency");
    transparency->setRange(0,100);
    transparency->setSuffix(" %");
    transparency->setToolTip(tr("0%: opaque. 100%: fully transparent. Applies to all panels and the camera preview."));
    transparencyForm->addRow(tr("Block transparency"),transparency);
    layout->addLayout(transparencyForm);
    QList<QGraphicsOpacityEffect*> panelOpacity;
    for (QWidget *panel : {static_cast<QWidget*>(ui->left_box),static_cast<QWidget*>(ui->widget_cam_zoom),
                          static_cast<QWidget*>(ui->distance),static_cast<QWidget*>(ui->control_box),
                          static_cast<QWidget*>(ui->bottom_box)}) {
        auto *effect=new QGraphicsOpacityEffect(panel);
        effect->setOpacity(1.0);
        panel->setGraphicsEffect(effect);
        panelOpacity.append(effect);
    }
    const auto applyTransparency=[this,panelOpacity](int value) {
        const qreal opacity=1.0-value/100.0;
        for (auto *effect : panelOpacity) effect->setOpacity(opacity);
        ui->openGLWidget_RGB->setPreviewOpacity(opacity);
        ui->openGLWidget_IR->setPreviewOpacity(opacity);
    };
    QSettings appearanceSettings("config.ini",QSettings::IniFormat);
    transparency->setValue(qBound(0,appearanceSettings.value("interface/blocks_transparency",0).toInt(),100));
    applyTransparency(transparency->value());
    connect(transparency,&QSpinBox::valueChanged,this,[applyTransparency](int value) {
        applyTransparency(value);
        QSettings settings("config.ini",QSettings::IniFormat);
        settings.setValue("interface/blocks_transparency",value);
    });
    auto *edit=new QCheckBox(tr("Edit interface"),group);
    edit->setObjectName("cb_edit_interface");
    layout->addWidget(edit);
    auto *details=new QWidget(group);
    auto *form=new QFormLayout(details);
    auto *blocks=new QComboBox(details);
    blocks->setObjectName("layout_block");
    blocks->addItem(tr("Object panel"),"left_box");
    blocks->addItem(tr("Cameras"),"camera_box");
    blocks->addItem(tr("Rangefinder"),"rangefinder_box");
    blocks->addItem(tr("Controls"),"control_box");
    blocks->addItem(tr("Telemetry panel"),"bottom_box");
    blocks->addItem(tr("Camera preview"),"preview");
    auto *horizontal=new QComboBox(details);
    horizontal->setObjectName("layout_anchor_x");
    horizontal->addItems({tr("Left"),tr("Center"),tr("Right")});
    auto *vertical=new QComboBox(details);
    vertical->setObjectName("layout_anchor_y");
    vertical->addItems({tr("Top"),tr("Center"),tr("Bottom")});
    auto *scale=new QCheckBox(tr("Scale with window"),details);
    scale->setObjectName("layout_scale_with_window");
    form->addRow(tr("Block"),blocks);
    form->addRow(tr("Horizontal anchor"),horizontal);
    form->addRow(tr("Vertical anchor"),vertical);
    form->addRow(scale);
    auto *hint=new QLabel(tr("Drag a block to move it. Drag its edges to resize it."),details);
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *reset=new QPushButton(tr("Reset layout"),details);
    reset->setObjectName("layout_reset");
    form->addRow(reset);
    details->setEnabled(false);
    layout->addWidget(details);
    interfaceUi->settingsLayout->insertWidget(interfaceUi->settingsLayout->indexOf(interfaceUi->buttonBox),group);

    const auto refresh=[this,blocks,horizontal,vertical,scale]() {
        const QString key=m_interfaceLayout->selectedBlock();
        const QSignalBlocker b1(blocks),b2(horizontal),b3(vertical),b4(scale);
        blocks->setCurrentIndex(blocks->findData(key));
        horizontal->setCurrentIndex(m_interfaceLayout->horizontalAnchor(key));
        vertical->setCurrentIndex(m_interfaceLayout->verticalAnchor(key));
        scale->setChecked(m_interfaceLayout->scaleWithWindow(key));
    };
    connect(edit,&QCheckBox::toggled,m_interfaceLayout,&InterfaceLayoutController::setEditing);
    connect(m_interfaceLayout,&InterfaceLayoutController::editingChanged,this,[this,edit,details](bool enabled) {
        const QSignalBlocker blocker(edit);
        edit->setChecked(enabled);
        details->setEnabled(enabled);
        ui->openGLWidget_RGB->setInterfaceEditing(enabled);
        ui->openGLWidget_IR->setInterfaceEditing(enabled);
        ui->controls->setProperty("interfaceEditing",enabled);
        updateManualZoomControls();
        if (enabled) stopAutoZoom();
        m_joystick->suspend();
        if (enabled) {
            temp_speed_x=0; temp_speed_y=0;
            if (!m_playbackMode && !sender->main_ip.isEmpty() && sender->main_port>0)
                sender->sendUserUpdate(QJsonObject{
                    {"ptz",QJsonObject{{"stop",true}}},
                    {"rgb_cam",QJsonObject{{"focus_move",0}}}});
        }
    });
    connect(blocks,&QComboBox::currentIndexChanged,this,[this,blocks](int) {
        m_interfaceLayout->selectBlock(blocks->currentData().toString());
    });
    const auto changeAnchors=[this,horizontal,vertical]() {
        m_interfaceLayout->setAnchors(m_interfaceLayout->selectedBlock(),horizontal->currentIndex(),vertical->currentIndex());
    };
    connect(horizontal,&QComboBox::currentIndexChanged,this,[changeAnchors](int) {changeAnchors();});
    connect(vertical,&QComboBox::currentIndexChanged,this,[changeAnchors](int) {changeAnchors();});
    connect(scale,&QCheckBox::toggled,this,[this](bool enabled) {
        m_interfaceLayout->setScaleWithWindow(m_interfaceLayout->selectedBlock(),enabled);
    });
    connect(reset,&QPushButton::clicked,m_interfaceLayout,&InterfaceLayoutController::reset);
    connect(m_interfaceLayout,&InterfaceLayoutController::selectionChanged,this,[refresh](QString) {refresh();});
    connect(m_interfaceLayout,&InterfaceLayoutController::blockChanged,this,[refresh](QString) {refresh();});
    connect(m_interfaceLayout,&InterfaceLayoutController::layoutChanged,this,&MainWindow::scheduleInterfaceLayout);
    m_interfaceLayout->selectBlock("preview");
    refresh();
    scheduleInterfaceLayout();
}

MainWindow::~MainWindow()
{
    shutdownAndSave();
    qApp->removeEventFilter(this);
    delete interfaceUi;
    delete ui;
}

void MainWindow::shutdownAndSave()
{
    if (m_shutdownStarted) return;
    m_shutdownStarted=true;
    m_aiPresetRetryTimer.stop();
    updateManualZoomControls();
    if (m_interfaceLayout) m_interfaceLayout->setEditing(false);
    if (m_player) m_player->close();
    if (m_skyScanDialog) m_skyScanDialog->stopScan();
    stopAutoZoom();
    m_rotateStreamPending = false;
    m_streamPartTimer.stop();
    ui->stream_record->setEnabled(false);
    if (m_recordFrameConnection) disconnect(m_recordFrameConnection);
    if (m_streamTelemetryConnection) disconnect(m_streamTelemetryConnection);
    stopStreamRecording();
    if (m_stoppingStream) {
        // Keep UDP delivery alive during the bounded tail wait, even on quit.
        QEventLoop drain;
        QTimer poll;
        connect(&poll,&QTimer::timeout,&drain,[this,&drain]() {
            if (!m_stoppingStream) drain.quit();
        });
        poll.start(20);
        QTimer::singleShot(1800,&drain,&QEventLoop::quit);
        drain.exec(QEventLoop::ExcludeUserInputEvents);
        finishStreamRecording();
    }
    closeTelemetryFile(m_interfaceTelemetry);
    recorder->stop();
    sender->disconnectFromStation();
    stopLiveVideo();
    if (m_streamChecker) {
        m_streamChecker->requestInterruption();
        m_streamChecker->wait();
    }
}

void MainWindow::updateFollowingStatus(const QJsonObject &packet)
{
    if (m_playbackMode || m_shutdownStarted) return;
    bool enabled = false;
    QString camera;
    if (packet.contains("following")) {
        const auto status = packet.value("following").toObject();
        if (!status.value("enabled").isBool()) return;
        enabled = status.value("enabled").toBool();
        const auto idValue = status.value("id");
        const int id = idValue.toInt(-2);
        if (!idValue.isDouble() || (enabled ? id < 0 : id != -1)) return;
        camera = status.value("camera").toString();
        if (camera != "rgb" && camera != "ir") return;
        m_haveFollowingTelemetry = true;
    } else {
        if (m_haveFollowingTelemetry) return;
        // Legacy native target.id=-1 can mean temporarily not found while the
        // server selection is still armed. Only positive evidence enables Stop.
        const auto target = packet.value("target").toObject();
        if (!target.value("id").isDouble() || target.value("id").toInt(-1) < 0) return;
        camera = target.contains("camera") ? target.value("camera").toString() : QStringLiteral("rgb");
        if (camera != "rgb" && camera != "ir") return;
        enabled = true;
    }
    m_followCamera = enabled ? camera : QString();
    const QSignalBlocker blocker(ui->btn_follow);
    ui->btn_follow->setChecked(enabled);
    ui->btn_follow->setText(enabled ? tr("unfollow object") : tr("follow object"));
    const QString displayedCamera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    const auto &objects = m_primaryInfrared ? ir_storage : storage;
    const bool canStart = !(m_interfaceLayout && m_interfaceLayout->isEditing())
        && m_focusCamera == displayedCamera && !focus_name.isEmpty() && objects.contains(focus_name);
    ui->btn_follow->setEnabled(enabled || canStart);
}

void MainWindow::setAiPresetStatus(const QString &state, const QString &detail)
{
    m_aiSettingsDialog->setStatus(detail);
    m_aiPresetIndicator->setText(tr("AI: %1 | %2").arg(m_aiSettingsDialog->presetDescription(), state));
    m_aiPresetIndicator->setToolTip(m_aiSettingsDialog->preset() + '\n' + detail);
}

void MainWindow::requestAiPreset(const QString &id)
{
    if (m_shutdownStarted || m_playbackMode || !ui->actionAISettings->isEnabled()
        || !AISettingsDialog::isValidPreset(id)) return;
    if (main_ip.isEmpty() || sender->main_port <= 0 || sender->isPlaybackBlocked()) {
        setAiPresetStatus(tr("Offline"), tr("Connect to the server before applying a preset."));
        return;
    }
    m_requestedAiPreset = id;
    m_aiPresetRequestAge.start();
    setAiPresetStatus(tr("Pending"), tr("Applying preset to RGB and IR..."));
    sender->sendUserUpdate(QJsonObject{{"ai", QJsonObject{{"preset", id}}}});
    m_aiPresetRetryTimer.start();
    QSettings settings("config.ini", QSettings::IniFormat);
    settings.setValue("ai/preset", id);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        statusBar()->showMessage(tr("Could not save AI preset selection"), 5000);
}

void MainWindow::updateAiPresetStatus(const QJsonObject &packet)
{
    if (m_playbackMode || m_shutdownStarted || m_requestedAiPreset.isEmpty()) return;
    const auto ai = packet.value("ai_settings").toObject();
    if (ai.value("requested").toString() != m_requestedAiPreset) return;
    const auto rgb = ai.value("rgb").toObject();
    const auto ir = ai.value("ir").toObject();
    if (rgb.value("status").toString() == "error" || ir.value("status").toString() == "error") {
        m_aiPresetRetryTimer.stop();
        setAiPresetStatus(tr("Error"), tr("Preset loading failed on RGB or IR. Check the server log."));
        return;
    }
    const auto applied = [&ai, this](const QJsonObject &camera) {
        return camera.value("status").toString() == "applied"
            && camera.value("preset").toString() == m_requestedAiPreset
            && camera.value("revision").toInteger(-1) == ai.value("revision").toInteger(-2);
    };
    if (applied(rgb) && applied(ir)) {
        m_aiPresetRetryTimer.stop();
        setAiPresetStatus(tr("Applied"), tr("Preset applied to RGB and IR."));
    } else {
        setAiPresetStatus(tr("Pending"), tr("RGB: %1; IR: %2")
            .arg(applied(rgb) ? tr("Applied") : tr("Pending"),
                 applied(ir) ? tr("Applied") : tr("Pending")));
    }
}

void MainWindow::stopLiveVideo()
{
    m_narrowRetry.stop();
    m_zoomTimer.stop();
    const auto receivers = {rtcp_receiver_RGB, rtcp_receiver_narrow, rtcp_receiver_IR};
    for (auto *receiver : receivers) receiver->stop();
    for (auto *receiver : receivers) receiver->wait();
    m_wideFrame = {};
    m_narrowFrame = {};
    m_usingNarrow = false;
    m_rgbDigital.reset();
    m_irDigital.reset();
    m_haveLiveMetadata = false;
    m_rgbFramesReceived = m_irFramesReceived = 0;
    m_irFrameAge.invalidate();
}

void MainWindow::receiveRgbFrame(bool narrow, quint64 timestamp, const QImage &frame)
{
    if (m_shutdownStarted || m_playbackMode || frame.isNull()) return;
    RgbFrame &latest = narrow ? m_narrowFrame : m_wideFrame;
    latest.image = frame;
    latest.timestamp = timestamp;
    latest.age.restart();
    if (!narrow) m_rgbFramesReceived = qMin(2, m_rgbFramesReceived + 1);
    refreshRgbView(&latest);
}

void MainWindow::refreshRgbView(const RgbFrame *incoming)
{
    const double zoom = m_rgbDigital.value();
    bool narrow = m_lenses.useNarrow(zoom, m_usingNarrow, m_narrowFrame.fresh());
    // Never replace a live narrow picture with a missing wide frame.
    if (!narrow && m_usingNarrow && !m_wideFrame.fresh() && m_narrowFrame.fresh())
        narrow = true;
    const bool switched = m_usingNarrow != narrow;
    m_usingNarrow = narrow;
    const auto &source = narrow ? m_narrowFrame : m_wideFrame;
    if (!incoming || switched) {
        const double native = narrow ? m_lenses.narrowRatio : 1.0;
        ui->openGLWidget_RGB->setDigitalZoom(qMax(native, zoom), native, narrow);
    }
    if (incoming == &source || (switched && source.fresh()))
        ui->openGLWidget_RGB->setFrame(source.timestamp, source.image);
    if (switched && !m_primaryInfrared) syncActiveCameraZoom();
}

void MainWindow::resetStationTelemetry()
{
    // RTP timestamps and object IDs are local to the previous station.
    applyStationCapabilities({});
    m_telemetryPackets.clear();
    m_streamTelemetryPackets.clear();
    m_haveLiveMetadata = m_haveFollowingTelemetry = false;
    focus_name.clear();
    m_followCamera.clear();
    m_focusCamera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    m_focusReportId = 0;
    m_focusReportAge.invalidate();
    const QSignalBlocker followBlocker(ui->btn_follow), rangeBlocker(ui->btn_dist);
    ui->btn_follow->setChecked(false);
    ui->btn_follow->setEnabled(false);
    ui->btn_follow->setText(tr("follow object"));
    ui->btn_dist->setChecked(false);
    ui->btn_dist->setText(tr("calculate distance"));
    interfaceUi->cb_ai_pose_test->setChecked(false);
    interfaceUi->cb_ai_pose_test->setEnabled(false);
    for (auto *label : {ui->l_angle, ui->l_position, ui->l_gyro, ui->l_magnit, ui->l_fps, ui->focus_position_value})
        label->setText(QStringLiteral("—"));
    ui->controls->clearStationTelemetry();
    for (auto *video : {ui->openGLWidget_RGB, ui->openGLWidget_IR}) {
        video->clearStationTelemetry();
        video->clearLiveFrames();
        video->setDigitalZoom(1.0);
    }
    update_distance(0);
}

void MainWindow::try_to_connect(QStringList url_main)
{
    if (m_shutdownStarted || m_playbackMode || url_main.size() < 5) return;
    if (m_streamChecker || m_collectingStreamTelemetry || m_stoppingStream || recorder->isRecording()) {
        statusBar()->showMessage(tr("Finish recording or wait for the stream check before reconnecting."), 6000);
        return;
    }
    m_manualZoom->release();
    m_joystick->suspend();
    m_skyScanDialog->stopScan();
    m_skyScanDialog->hide();
    stopLiveVideo();
    m_lenses = {dialog_sett->rgbSwitchZoom(), dialog_sett->rgbNarrowRatio()};
    resetStationTelemetry();
    syncActiveCameraZoom();
    m_aiPresetRetryTimer.stop();
    m_requestedAiPreset.clear();
    setAiPresetStatus(tr("Selected"), tr("Preset changes are sent automatically when connected."));
    sender->setPlaybackBlocked(false);
    UDP_receiver->setPlaybackBlocked(false);
    m_joystick->setEnabled(true);
    updateRecordingAvailability();
    main_ip=url_main[0];
    main_port=url_main[1].toInt();
    meta_port=url_main[2].toInt();
    rgb_port=url_main[3].toInt();
    ir_port=url_main[4].toInt();
    const int narrowPort = url_main.value(5, QStringLiteral("5023")).toInt();
    const QString narrowUrl = QString("rtsp://%1:%2%3")
        .arg(main_ip).arg(narrowPort).arg(dialog_sett->rgbNarrowPath());
    rtcp_receiver_RGB->setUrl("rtsp://"+main_ip+":"+QString::number(rgb_port)+"/rgb");
    rtcp_receiver_RGB->start();
    rtcp_receiver_narrow->setUrl(narrowUrl);
    rtcp_receiver_narrow->start();
    m_narrowRetry.start();
    rtcp_receiver_IR ->setUrl("rtsp://"+main_ip+":"+QString::number(ir_port)+"/ir");
    rtcp_receiver_IR->start();

    qDebug()<<"update stream"<<"rtsp://"<<main_ip+":"+QString::number(rgb_port);
    qDebug()<<"update stream"<<"rtsp://"<<main_ip+":"+QString::number(ir_port);
    qDebug()<<"update meta"<<"UDP"<<main_ip<<url_main[1]<<url_main[2];

    if (!UDP_receiver->bind(main_ip,meta_port) || !sender->sendAddress(main_ip,main_port)
            || !sender->sendIp()) {
        sender->disconnectFromStation();
        statusBar()->showMessage(tr("Could not open the UDP connection to %1. Check the network and ports.").arg(main_ip));
        return;
    }
    statusBar()->clearMessage();
    sender->sendCmd("move_stab", ui->controls->stabilizationEnabled());
    sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"profile", "day"}}}});
    const QSignalBlocker irCutBlocker(ui->ir_cut_toggle);
    ui->ir_cut_toggle->setChecked(false);
    ui->ir_cut_toggle->setText(tr("IR-cut filter: ON"));
}

void MainWindow::recordIncomingFrame(quint64 frameIndex, quint64 timestamp, QImage frame)
{
    if (!recorder->isRecording())
        return;
    constexpr quint64 limitTicks = 600ULL * 100000;
    if (m_haveInterfacePartTimestamp && (timestamp < m_interfacePartFirstTimestamp
            || timestamp - m_interfacePartFirstTimestamp >= limitTicks)) {
        closeTelemetryFile(m_interfaceTelemetry);
        recorder->stop();
        if (!startInterfacePart()) {
            ui->self_record->setChecked(false);
            on_self_record_clicked(false);
            statusBar()->showMessage(tr("Could not open the next screen recording segment"), 10000);
            return;
        }
    }
    if (!m_haveInterfacePartTimestamp) {
        m_interfacePartFirstTimestamp = timestamp;
        m_haveInterfacePartTimestamp = true;
    }

    if (m_haveRecordedSourceIndex && frameIndex != m_lastRecordedSourceIndex + 1) {
        qWarning() << "Decoded frame gap during interface recording: expected"
                   << m_lastRecordedSourceIndex + 1 << "received" << frameIndex;
    }
    m_lastRecordedSourceIndex = frameIndex;
    m_haveRecordedSourceIndex = true;

    if (recorder->writeFrame(composeRecorderFrame(frame), timestamp)) {
        enqueueTelemetryFrame(m_interfaceTelemetry,timestamp);
    }
}

void MainWindow::recordStreamTelemetryFrame(quint64 timestamp)
{
    enqueueTelemetryFrame(m_streamTelemetry,timestamp);
}

void MainWindow::cacheTelemetry(const QJsonObject &packet)
{
    if (!m_playbackMode && !m_shutdownStarted && packet.value("capabilities").isObject())
        applyStationCapabilities(packet.value("capabilities").toObject());
    updateFollowingStatus(packet);
    updateAiPresetStatus(packet);
    const QJsonObject rgb = packet.value("rgb").toObject();
    if (!rgb.contains("ts"))
        return;

    const quint64 timestamp = rgb.value("ts").toInteger();
    // A telemetry packet is valid even when there are no detections. Preserve
    // it and normalize a missing/null AI field to an explicit empty array.
    QJsonObject packetToStore = packet;
    if (packetToStore.value("ai").isUndefined() || packetToStore.value("ai").isNull())
        packetToStore.insert("ai", QJsonArray());
    m_telemetryPackets.insert(timestamp, packetToStore);
    if (m_collectingStreamTelemetry && !m_streamTelemetryPackets.contains(timestamp))
        m_streamTelemetryPackets.insert(timestamp,packetToStore);


    // Ten seconds of telemetry at 30 Hz is enough for normal UDP/video jitter.
    while (m_telemetryPackets.size() > 300)
        m_telemetryPackets.erase(m_telemetryPackets.begin());

    flushTelemetryLines(m_interfaceTelemetry,false);
    // Stream telemetry is finalized from the MP4 frame list after EOS.
}

bool MainWindow::findTelemetryPacket(quint64 timestamp, bool allowEarlier,
                                     QJsonObject *packet) const
{
    auto it = m_telemetryPackets.constFind(timestamp);
    if (it != m_telemetryPackets.cend()) {
        *packet = it.value();
        return true;
    }

    if (!allowEarlier || m_telemetryPackets.isEmpty())
        return false;

    // Telemetry is produced slower than video. Keep the newest packet that is
    // not newer than this video frame, matching the on-screen box behaviour.
    it = m_telemetryPackets.upperBound(timestamp);
    if (it == m_telemetryPackets.cbegin())
        return false;
    --it;
    *packet = it.value();
    return true;
}

bool MainWindow::openTelemetryFile(TelemetryOutput &output,const QString &filename)
{
    closeTelemetryFile(output);
    output.file.setFileName(filename);
    if (!output.file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return false;
    output.pendingLines.clear();
    output.missingLines=0;
    output.firstEntry=true;
    output.file.write("{\n");
    return true;
}

void MainWindow::enqueueTelemetryFrame(TelemetryOutput &output,quint64 timestamp)
{
    if (!output.file.isOpen())
        return;
    output.pendingLines.enqueue({timestamp,ui->openGLWidget_RGB->recordingTelemetrySnapshot(timestamp)});
    flushTelemetryLines(output,false);
}

void MainWindow::flushTelemetryLines(TelemetryOutput &output,bool force)
{
    if (!output.file.isOpen())
        return;

    constexpr int syncDelayFrames = 15;
    while (!output.pendingLines.isEmpty()) {
        const PendingTelemetryLine &line = output.pendingLines.head();
        const bool deadlineReached = force || output.pendingLines.size() > syncDelayFrames;
        if (!deadlineReached && !m_telemetryPackets.contains(line.sourceTimestamp)) break;
        const QJsonObject fallback=m_telemetryPackets.isEmpty() ? QJsonObject() : m_telemetryPackets.constBegin().value();
        const auto selected=recording_telemetry::select(line.sourceTimestamp,m_telemetryPackets,line.atFrame,fallback);
        if (selected.match=="missing") ++output.missingLines;
        const auto packet=recording_telemetry::annotate(selected,line.sourceTimestamp);

        QByteArray lineBytes;
        if (!output.firstEntry)
            lineBytes += ",\n";
        lineBytes += "  \"";
        lineBytes += formatFrameTimestamp(line.sourceTimestamp).toUtf8();
        lineBytes += "\":";
        lineBytes += QJsonDocument(packet).toJson(QJsonDocument::Compact);
        output.file.write(lineBytes);
        output.firstEntry = false;
        output.pendingLines.dequeue();
    }
}

void MainWindow::closeTelemetryFile(TelemetryOutput &output)
{
    if (!output.file.isOpen())
        return;

    flushTelemetryLines(output,true);
    output.file.write("\n}\n");
    output.file.flush();
    output.file.close();
}

QImage MainWindow::composeRecorderFrame(const QImage &rgbFrame)
{
    QImage frame = this->grab().toImage().convertToFormat(QImage::Format_RGB888);
    QPoint pos =ui->openGLWidget_RGB->mapTo(this,QPoint(0,0));
    QPainter painter(&frame);
    const QImage renderedVideo = ui->openGLWidget_RGB->renderFrameForRecording(
        m_usingNarrow ? m_narrowFrame.image : rgbFrame);
    if (!renderedVideo.isNull())
        painter.drawImage(pos, renderedVideo);
    painter.end();
    if(frame.size()!=m_recordSize)
        frame=frame.scaled( m_recordSize,Qt::IgnoreAspectRatio, Qt::FastTransformation);
    return frame;
}

void MainWindow::scheduleInterfaceLayout()
{
    if (m_interfaceLayoutPending) return;
    m_interfaceLayoutPending = true;
    QTimer::singleShot(0, this, [this]() {
        m_interfaceLayoutPending = false;
        alignInterfaceLayout();
    });
}

void MainWindow::alignInterfaceLayout()
{
    VideoWidget *mainVideo = m_primaryInfrared ? ui->openGLWidget_IR : ui->openGLWidget_RGB;
    VideoWidget *previewVideo = m_primaryInfrared ? ui->openGLWidget_RGB : ui->openGLWidget_IR;
    const QRect available = ui->display_widget->contentsRect();
    QSize source = mainVideo->sourceSize();
    if (source.isEmpty()) source = QSize(16, 9);
    if (available.isEmpty()) return;
    constexpr int margin = 2;
    const auto displayBounds = [this, available](QWidget *widget) {
        QWidget *parent = widget->parentWidget();
        if (!parent) return QRect();
        const QPoint origin = parent->mapFromGlobal(
                ui->display_widget->mapToGlobal(available.topLeft()));
        return QRect(origin, available.size());
    };
    const QRect left = displayBounds(ui->left_box);
    ui->left_box->move(left.left() + margin, left.top() + margin);
    ui->left_box->raise();

    const QRect bottom = displayBounds(ui->bottom_box);
    ui->bottom_box->move(
        qMax(bottom.left(), bottom.left() + (bottom.width() - ui->bottom_box->width()) / 2),
        qMax(bottom.top(), bottom.bottom() + 1 - ui->bottom_box->height() - margin));
    ui->bottom_box->raise();

    const QRect preview = displayBounds(previewVideo);
    previewVideo->move(qMax(preview.left(), preview.right() + 1 - previewVideo->width() - margin),
                       preview.top() + margin);
    previewVideo->raise();

    int nextTop=available.top()+m_defaultControlPanelTop;
    for (QWidget *panel : {static_cast<QWidget*>(ui->widget_cam_zoom),static_cast<QWidget*>(ui->distance),
                          static_cast<QWidget*>(ui->control_box)}) {
        const QRect bounds=displayBounds(panel);
        const int y=qBound(bounds.top(),nextTop,qMax(bounds.top(),bounds.bottom()+1-panel->height()-margin));
        panel->move(qMax(bounds.left(),bounds.right()+1-panel->width()-margin),y);
        panel->raise();
        nextTop=y+panel->height()+margin;
    }

    if (m_interfaceLayout) m_interfaceLayout->apply();

    QRect videoBounds = available;
    if (interfaceUi->cb_limit_video_area->isChecked()) {
        QList<QRect> panels;
        for (QWidget *panel : {static_cast<QWidget*>(ui->left_box),static_cast<QWidget*>(ui->widget_cam_zoom),
                              static_cast<QWidget*>(ui->distance),static_cast<QWidget*>(ui->control_box)})
            if (!panel->isHidden()) panels.append(QRect(panel->mapTo(ui->display_widget,QPoint()),panel->size()));
        videoBounds=freeVideoArea(available,source,panels);
    }
    if (!videoBounds.isEmpty()) {
        QRect fitted(QPoint(0, 0), source.scaled(videoBounds.size(), Qt::KeepAspectRatio));
        fitted.moveCenter(videoBounds.center());
        if (mainVideo->geometry() != fitted) mainVideo->setGeometry(fitted);
    }
}

bool MainWindow::eventFilter(QObject *object, QEvent *event)
{
    if (object==this && (event->type()==QEvent::WindowDeactivate || event->type()==QEvent::Hide))
        m_manualZoom->release();
    if (event->type()==QEvent::KeyPress) {
        auto *key=static_cast<QKeyEvent*>(event);
        auto *widget=qobject_cast<QWidget*>(object);
        const auto editsText=[](QWidget *candidate) {
            for (;candidate;candidate=candidate->parentWidget())
                if (candidate->inherits("QLineEdit") || candidate->inherits("QTextEdit")
                    || candidate->inherits("QPlainTextEdit") || candidate->inherits("QAbstractSpinBox")
                    || candidate->inherits("QComboBox")) return true;
            return false;
        };
        if (key->key()==Qt::Key_0 && widget && widget->window()==this
            && !editsText(widget) && !editsText(QApplication::focusWidget())
            && !(key->modifiers() & (Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))
            && !m_shutdownStarted && !m_playbackMode
            && !(m_interfaceLayout && m_interfaceLayout->isEditing())) {
            if (!key->isAutoRepeat()) m_joystick->setPrecisionEnabled(!m_joystick->precisionEnabled());
            return true;
        }
    }
    if (object->property("targetSelectionSettings").toBool()
            && (event->type()==QEvent::Show || event->type()==QEvent::Hide)) {
        for (auto *video : {ui->openGLWidget_RGB, ui->openGLWidget_IR})
            video->setTargetSelectionPreview(event->type()==QEvent::Show);
    }
    if (object == ui->openGLWidget_RGB || object == ui->openGLWidget_IR
            || object == ui->widget_cam_zoom || object == ui->distance || object == ui->control_box
            || object == ui->left_box
            || object == ui->bottom_box || object == ui->display_widget) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show || event->type() == QEvent::Hide
                || event->type() == QEvent::ParentChange || event->type() == QEvent::LayoutRequest
                || (event->type() == QEvent::Move
                    && object == (m_primaryInfrared ? ui->openGLWidget_IR : ui->openGLWidget_RGB)))
            scheduleInterfaceLayout();
    }
    return QMainWindow::eventFilter(object, event);
}

void MainWindow::startZoomAnimation()
{
    if (m_shutdownStarted || m_playbackMode) return;
    if (!m_rgbDigital.moving() && !m_irDigital.moving()) {
        m_zoomTimer.stop();
        syncActiveCameraZoom();
    } else if (!m_zoomTimer.isActive()) {
        m_zoomClock.start();
        m_zoomTimer.start();
    }
}

void MainWindow::advanceZoom()
{
    // Bound the first step after a stalled UI so it cannot skip the transition.
    const double seconds = qMin(0.1, m_zoomClock.restart() / 1000.0);
    const int speed = ui->zoom_speed_spin->value();
    const bool rgbChanged = m_rgbDigital.advance(seconds, speed);
    const bool irChanged = m_irDigital.advance(seconds, speed);
    if (rgbChanged) refreshRgbView();
    if (irChanged) ui->openGLWidget_IR->setDigitalZoom(m_irDigital.value());
    if (m_primaryInfrared ? irChanged : rgbChanged) syncActiveCameraZoom();
    if (!m_rgbDigital.moving() && !m_irDigital.moving()) m_zoomTimer.stop();
}

void MainWindow::stopAutoZoom()
{
    if (!ui->alg_zoom->isChecked()) return;
    m_rgbDigital.stop();
    m_irDigital.stop();
}

void MainWindow::updateAutoZoom(const QJsonObject &packet)
{
    if (!ui->alg_zoom->isChecked() || m_playbackMode || m_shutdownStarted) return;
    stopAutoZoom();
    if (!ui->btn_follow->isChecked() || m_followCamera.isEmpty()
        || (m_interfaceLayout && m_interfaceLayout->isEditing())
        || packet.value("ai_test").toObject().value("enabled").toBool()) return;

    const bool ir = m_followCamera == "ir";
    const auto target = packet.value("target").toObject();
    const auto following = packet.value("following").toObject();
    const int id = following.value("id").toInt(
        target.value("camera").toString("rgb") == m_followCamera ? target.value("id").toInt(-1) : -1);
    // Server boxes remain in wide RGB coordinates, including while viewing narrow.
    const int width = ir ? ui->openGLWidget_IR->sourceSize().width() : m_wideFrame.image.width();
    if (id < 0 || width <= 0) return;
    const auto tracks = ai_metadata::entries(packet.value(ir ? "ai_ir" : "ai"));
    for (const auto &item : tracks) {
        const auto track = item.toObject();
        if (track.value("id").toInt(-1) != id || !track.value("valid").toBool(true)) continue;
        const auto box = track.value("box").toArray();
        if (box.size() != 4) continue;
        const double boxWidth = box.at(2).toDouble();
        if (!(boxWidth > 0 && boxWidth <= width)) continue;
        auto &zoom = ir ? m_irDigital : m_rgbDigital;
        const int minimum = ui->auto_zoom_min_percent->value();
        const int maximum = ui->auto_zoom_max_percent->value();
        const double coverage = 100.0 * boxWidth / width;
        const double displayed = coverage * zoom.value();
        if (displayed < minimum || displayed > maximum) {
            zoom.request((minimum + maximum) / (2.0 * coverage));
            startZoomAnimation();
        }
        break;
    }
}

void MainWindow::setPrimaryCamera(bool infrared)
{
    if (m_primaryInfrared == infrared) return;
    m_manualZoom->release();
    stopAutoZoom();
    VideoWidget *primaryVideo = m_primaryInfrared ? ui->openGLWidget_IR : ui->openGLWidget_RGB;
    VideoWidget *secondaryVideo = m_primaryInfrared ? ui->openGLWidget_RGB : ui->openGLWidget_IR;
    // Stop motion before reparenting OpenGL widgets or changing the control target.
    m_joystick->suspend();
    sender->sendUserUpdate(QJsonObject{{"rgb_cam", QJsonObject{{"focus_move", 0}}}});
    if (m_interfaceLayout) m_interfaceLayout->setBlockWidget("preview",nullptr);
    const QRect primaryGeometry = primaryVideo->geometry();
    const QRect secondaryGeometry = secondaryVideo->geometry();
    const QSize minimum = primaryVideo->minimumSize();
    const QSize maximum = primaryVideo->maximumSize();
    const QSizePolicy policy = primaryVideo->sizePolicy();
    primaryVideo->setMinimumSize(secondaryVideo->minimumSize());
    primaryVideo->setMaximumSize(secondaryVideo->maximumSize());
    primaryVideo->setSizePolicy(secondaryVideo->sizePolicy());
    secondaryVideo->setMinimumSize(minimum);
    secondaryVideo->setMaximumSize(maximum);
    secondaryVideo->setSizePolicy(policy);
    secondaryVideo->setGeometry(primaryGeometry);
    primaryVideo->setGeometry(secondaryGeometry);
    secondaryVideo->show();
    primaryVideo->show();
    m_primaryInfrared = infrared;
    ui->openGLWidget_RGB->setOverlaysEnabled(!infrared);
    ui->openGLWidget_IR->setOverlaysEnabled(infrared);
    ui->openGLWidget_RGB->setPreviewMode(infrared);
    ui->openGLWidget_IR->setPreviewMode(!infrared);
    if (m_interfaceLayout) m_interfaceLayout->setBlockWidget("preview",primaryVideo);
    scheduleInterfaceLayout();
    emit activeCameraChanged(infrared ? 1 : 0);
    update_list();
    if (!ui->btn_follow->isChecked())
        ui->btn_follow->setEnabled(!m_playbackMode && !focus_name.isEmpty()
            && m_focusCamera == (infrared ? "ir" : "rgb"));
}

void MainWindow::setZoomSelection(double value)
{
    const QSignalBlocker spinBlocker(ui->zoom_spin);
    const QSignalBlocker sliderBlocker(ui->zoom_slider);
    ui->zoom_spin->setValue(value);
    ui->zoom_slider->setValue(qRound(value * 100));
}

void MainWindow::syncActiveCameraZoom()
{
    const bool ir = m_primaryInfrared;
    const auto &zoom = activeZoom();
    const bool narrow = !ir && !m_playbackMode && m_usingNarrow;
    const QString camera = ir ? QStringLiteral("IR")
        : m_playbackMode ? QStringLiteral("RGB")
        : narrow ? tr("RGB узкая") : tr("RGB широкая");
    double current = narrow ? qMax(m_lenses.narrowRatio, zoom.value()) : zoom.value();
    if (m_playbackMode) current = ir ? m_playbackIrZoom : m_playbackRgbZoom;
    const QSignalBlocker sliderBlocker(ui->zoom_slider);
    const QSignalBlocker spinBlocker(ui->zoom_spin);
    ui->zoom_slider->setRange(100, qRound(zoom.maximum() * 100));
    ui->zoom_slider->setSingleStep(10);
    ui->zoom_slider->setPageStep(100);
    ui->zoom_spin->setRange(1.0, zoom.maximum());
    const bool waitingForNarrow = !ir && !m_playbackMode && !narrow && current >= m_lenses.switchZoom;
    ui->widget_cam_zoom->setTitle(tr("Cameras") + " " + camera);
    ui->zoom_info->setToolTip(waitingForNarrow
        ? tr("Нет свежих кадров с узкоугольной камеры. Показывается широкоугольная.")
        : tr("Текущий масштаб изображения"));
    if (!std::isfinite(current) || current < 1.0 || current > zoom.maximum()) {
        ui->zoom_info->setText(QStringLiteral("—"));
        return;
    }
    // During a preset move keep the requested value editable. The label always
    // shows the effective magnification, including the fixed narrow lens.
    const bool continuous = m_manualZoom->active() || !joystickZoomCamera.isEmpty()
        || ui->alg_zoom->isChecked() || m_playbackMode;
    if (!ui->zoom_slider->isSliderDown())
        setZoomSelection(continuous ? current : zoom.target());
    ui->zoom_info->setText(locale().toString(current, 'f', 2)
                           + (waitingForNarrow ? QStringLiteral("× ⚠") : QStringLiteral("×")));
    if (!m_playbackMode && m_haveLiveMetadata) emit update_zoom(current);
}

void MainWindow::update_meta(quint64 frame, int zoom)
{
    Q_UNUSED(zoom);
    ui->l_fps->setText(formatFrameTimestamp(frame));
}

void MainWindow::update_meta_pos(QVector2D ang, QVector3D pos, QVector3D gyro, QVector3D mag)
{
    ui->l_angle->setText(QString("a = %0 b = %1").arg(ang.x()).arg(ang.y()));
    ui->l_position->setText((QString("x = %0 y = %1 z = %2").arg(pos.x()).arg(pos.y()).arg(pos.z())));
    ui->l_gyro->setText((QString("x = %0 y = %1 z = %2").arg(gyro.x(), 6,'d',3).arg(gyro.y(), 6,'d',3).arg(gyro.z(), 6,'d',3)));
    ui->l_magnit->setText((QString("x = %0 y = %1 z = %2").arg(mag.x(), 6,'d',3).arg(mag.y(), 6,'d',3).arg(mag.z(), 6,'d',3)));
    if(test_counter<0)return;
    test_counter++;
    if(test_counter>900){
        test_counter=0;
    }else if(test_counter==10){
        sender->sendMove(QString("%0|%1").arg(10).arg(0));
    }else if(test_counter==450){
        sender->sendMove(QString("%0|%1").arg(-10).arg(0));
    }
}

void MainWindow::update_distance(double dist)
{
    Q_UNUSED(dist);
    ui->l_dist->setText(ui->openGLWidget_RGB->rangeText());
}

void MainWindow::sendMoveCommand(const QString& cmd, double speed, bool pressed)
{
    if (m_interfaceLayout && m_interfaceLayout->isEditing() && cmd!="stop") return;
    qDebug()<<"sendMove"<<cmd<<speed<<pressed;
    if(cmd=="stop"){
        temp_speed_x=0; temp_speed_y=0;
        sender->sendCmd(cmd);
    }else if(cmd=="home"){
        sender->sendCmd(QString("%0|%1").arg(speed).arg(speed));
    }else if(cmd=="aim"){
        sender->sendCmd(cmd);
    }else{
        QString temp;
        if(!pressed)speed=0;
        temp_speed_x=cmd=="right"?speed:(cmd=="left"?-speed:temp_speed_x);
        temp_speed_y=cmd=="down"?speed:(cmd=="up"?-speed:temp_speed_y);
        temp= QString("%0|%1").arg(temp_speed_x).arg(temp_speed_y);
        sender->sendMove(temp);
//        qDebug()<<"sendMove"<<temp<<pressed<<speed<<temp_speed_x<<temp_speed_y;
    }
}

void MainWindow::sendMoveToCommandPos(QPointF pos)
{
    if (m_interfaceLayout && m_interfaceLayout->isEditing()) return;
    sendMoveToCommand(pos.x(),pos.y(),ui->controls->x_speed,ui->controls->y_speed);
}

void MainWindow::sendMoveToCommand(double pos_x, double pos_y, double speed_x, double speed_y)
{
    if (m_interfaceLayout && m_interfaceLayout->isEditing()) return;
    if(speed_x==0 && speed_y==0 ) sender->sendCmd("stop");
    else sender->sendMoveTo(QString("%0|%1|%2|%3").arg(pos_x).arg(-pos_y).arg(speed_x).arg(speed_y));
}

void MainWindow::update_list()
{
    const QString camera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    const auto *video = m_primaryInfrared ? ui->openGLWidget_IR : ui->openGLWidget_RGB;
    const auto &objects = m_playbackMode ? video->playbackObjects()
        : (m_primaryInfrared ? ir_storage : storage);
    for (int i=ui->obj_list->count()-1; i>=0; --i) {
        if (!objects.contains(ui->obj_list->item(i)->text()))
            delete ui->obj_list->takeItem(i);
    }
    for (const auto &key : objects.keys()) {
        if (ui->obj_list->findItems(key,Qt::MatchExactly).isEmpty()) ui->obj_list->addItem(key);
    }
    if (m_focusCamera != camera) {
        ui->obj_list->setCurrentItem(nullptr);
        if (!ui->btn_follow->isChecked()) ui->btn_follow->setEnabled(false);
        return;
    }
    if (!focus_name.isEmpty() && !objects.contains(focus_name)) {
        const int selectedId=focus_name.section(' ', -1).toInt();
        for (auto it=objects.cbegin(); it!=objects.cend(); ++it) {
            if (it.value().id==selectedId) {
                focus_name=it.key();
                ui->obj_list->setCurrentItem(ui->obj_list->findItems(focus_name,Qt::MatchExactly).first());
                break;
            }
        }
        if (!objects.contains(focus_name) && !ui->btn_follow->isChecked()) {
            focus_name.clear();
            ui->btn_follow->setEnabled(false);
        }
    }
}


void MainWindow::selectTargetAtCrosshair()
{
    if (m_shutdownStarted || m_playbackMode || (m_interfaceLayout && m_interfaceLayout->isEditing())) return;
    const auto *video = m_primaryInfrared ? ui->openGLWidget_IR : ui->openGLWidget_RGB;
    const auto &objects = m_primaryInfrared ? ir_storage : storage;
    const QString key=video->targetAtCrosshair();
    if (key.isEmpty() || !objects.contains(key)) {
        statusBar()->showMessage(tr("No visible target available"),4000);
        return;
    }
    selectAndFollowTarget(key);
}

void MainWindow::selectAndFollowTarget(const QString &key)
{
    if (m_primaryInfrared && !m_stationCapabilities.value("ir_tracking").toBool(true)) return;
    const auto &objects = m_primaryInfrared ? ir_storage : storage;
    if (m_shutdownStarted || m_playbackMode
        || (m_interfaceLayout && m_interfaceLayout->isEditing())
        || !objects.contains(key)) return;
    // Finish manual control before sending the follow command. Holding the
    // trigger must not immediately cancel the newly selected target.
    m_joystick->suspend();
    focus_name=key;
    m_focusCamera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    update_list();
    const auto items=ui->obj_list->findItems(key,Qt::MatchExactly);
    if (!items.isEmpty()) ui->obj_list->setCurrentItem(items.first());
    emit update_focus(objects.value(key));
    ui->btn_follow->setEnabled(true);
    ui->btn_follow->setChecked(true);
    stopAutoZoom();
    on_btn_follow_clicked(true);
    statusBar()->showMessage(tr("Following %1 target %2")
        .arg(m_focusCamera.toUpper()).arg(objects.value(key).id),4000);
}

void MainWindow::on_obj_list_itemClicked(QListWidgetItem *item)
{
    if (m_shutdownStarted || m_playbackMode || !item
        || (m_interfaceLayout && m_interfaceLayout->isEditing())) return;
    const auto &objects = m_primaryInfrared ? ir_storage : storage;
    if (!objects.contains(item->text())) return;
    focus_name=item->text();
    m_focusCamera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    ui->btn_follow->setEnabled(true);
    emit update_focus(objects.value(focus_name));
}


void MainWindow::on_btn_follow_clicked(bool checked)
{
    if (m_shutdownStarted || m_playbackMode) return;
    if (!checked) { stopFollowing(); return; }
    if (m_interfaceLayout && m_interfaceLayout->isEditing()) return;
    const auto &objects = m_focusCamera == "ir" ? ir_storage : storage;
    if ((m_primaryInfrared && !m_stationCapabilities.value("ir_tracking").toBool(true))
        || focus_name.isEmpty() || !objects.contains(focus_name)
        || m_focusCamera != (m_primaryInfrared ? "ir" : "rgb")) {
        const QSignalBlocker blocker(ui->btn_follow);
        ui->btn_follow->setChecked(false);
        return;
    }
    m_joystick->suspend();
    m_followCamera = m_focusCamera;
    ui->btn_follow->setText(tr("unfollow object"));
    sender->sendTarget(objects.value(focus_name).id,ui->f_count->value(),0,QPointF(),QPoint(),m_followCamera);
}

void MainWindow::stopFollowing()
{
    m_joystick->suspend();
    const QSignalBlocker blocker(ui->btn_follow);
    ui->btn_follow->setChecked(false);
    ui->btn_follow->setText(tr("follow object"));
    stopAutoZoom();
    const QString camera = m_followCamera.isEmpty()
        ? (m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb")) : m_followCamera;
    sender->sendUserUpdate(QJsonObject{{"target", QJsonObject{{"camera",camera},{"id",-1},{"filled",false}}},
                                     {"ptz", QJsonObject{{"stop",true}}}});
    m_followCamera.clear();
}

void MainWindow::on_btn_search_clicked(bool checked)
{
    Q_UNUSED(checked);
    m_skyScanDialog->setZoomParameters(ui->zoom_speed_spin->value(), (ui->auto_zoom_min_percent->value()+ui->auto_zoom_max_percent->value())/2);
    m_skyScanDialog->show();
    m_skyScanDialog->raise();
    m_skyScanDialog->activateWindow();
}


void MainWindow::on_btn_dist_clicked(bool checked)
{
    if(checked){
        if(ui->dist_freq->currentIndex()!=0){
            ui->btn_dist->setText(tr("stop calculate distance"));
        }else{
            ui->btn_dist->blockSignals(true);
            ui->btn_dist->click();
            ui->btn_dist->blockSignals(false);
        }
        int fin=1;
        if(ui->dist_freq->currentIndex()==1) fin = 4;
        else if(ui->dist_freq->currentIndex()==2) fin =6;
        sender->sendCmd("range_find",fin);
    }else{
        ui->btn_dist->setText(tr("calculate distance"));
        sender->sendCmd("range_stop");
    }
}


bool MainWindow::startInterfacePart()
{
    const QString base = m_interfaceSessionBase
            + QString("_part%1").arg(++m_interfacePart, 3, 10, QLatin1Char('0'));
    if (!recorder->start(m_recordSize, 30, base)) return false;
    if (!openTelemetryFile(m_interfaceTelemetry, base + ".telemetry.json")) {
        recorder->stop();
        return false;
    }
    m_haveInterfacePartTimestamp = false;
    return true;
}

void MainWindow::rotateStreamPart()
{
    if (m_shutdownStarted || m_stoppingStream || !m_collectingStreamTelemetry) return;
    m_rotateStreamPending = true;
    stopStreamRecording();
}

bool MainWindow::bothVideoStreamsLive() const
{
    return rtcp_receiver_RGB->isRunning() && rtcp_receiver_IR->isRunning()
            && m_rgbFramesReceived >= 2 && m_irFramesReceived >= 2
            && m_wideFrame.age.isValid() && m_irFrameAge.isValid()
            && m_wideFrame.age.elapsed() <= 1500 && m_irFrameAge.elapsed() <= 1500;
}

void MainWindow::updateRecordingAvailability()
{
    if (m_playbackMode) {
        ui->self_record->setEnabled(false); ui->stream_record->setEnabled(false);
        return;
    }
    if (m_shutdownStarted) return;
    const bool ready = bothVideoStreamsLive();
    ui->self_record->setEnabled(false);
    ui->stream_record->setEnabled(!m_streamChecker && !m_stoppingStream
                                 && (m_collectingStreamTelemetry || ready));
    const QString waiting = tr("Frames from both RGB and IR streams are required to start recording");
    for (auto *button : {ui->stream_record}) {
        if (!ready && !button->isChecked()) button->setToolTip(waiting);
        else if (button->toolTip() == waiting) button->setToolTip({});
    }
}

bool MainWindow::requireLiveVideo()
{
    if (bothVideoStreamsLive()) return true;
    statusBar()->showMessage(tr("Recording not started: wait for video from both RGB and IR cameras"), 6000);
    return false;
}

void MainWindow::on_self_record_clicked(bool checked)
{
    if (checked) {
        ui->self_record->setChecked(false);
        return;
    }
    if (checked && !requireLiveVideo()) {
        ui->self_record->setChecked(false);
        updateRecordingAvailability();
        return;
    }
    if(checked){
        m_recordSize=this->grab().size();
        m_recordSize.setWidth(m_recordSize.width() & ~1);
        m_recordSize.setHeight(m_recordSize.height() & ~1);
        m_interfaceSessionBase = QDir(QCoreApplication::applicationDirPath()).filePath(
            "video-telemetry/record_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz"));
        m_interfacePart = 0;
        if (!startInterfacePart()) {
            ui->self_record->setChecked(false);
            return;
        }
        ui->self_record->setText(tr("stop self record"));
        m_haveRecordedSourceIndex = false;
        m_recordFrameConnection = connect(
            rtcp_receiver_RGB, &RtspReceiver::frameDecoded,
            this, &MainWindow::recordIncomingFrame,
            Qt::QueuedConnection);
    }else{
        ui->self_record->setText(tr("start self record"));
        if (m_recordFrameConnection) {
            disconnect(m_recordFrameConnection);
            m_recordFrameConnection = {};
        }
        closeTelemetryFile(m_interfaceTelemetry);
        qInfo() << "Interface recording frame count:" << recorder->frameCount();
        qInfo() << "Telemetry recording:" << recorder->outputBasePath()+".telemetry.json"
                << "missing packets:" << m_interfaceTelemetry.missingLines;
        recorder->stop();
    }
}


void MainWindow::checkAndStartStreamRecording()
{
    if (m_shutdownStarted || m_stoppingStream || m_collectingStreamTelemetry || m_streamChecker)
        return;
    if (!requireLiveVideo()) {
        ui->stream_record->setChecked(false);
        updateRecordingAvailability();
        return;
    }
    const QString rgbUrl="rtsp://"+main_ip+":"+QString::number(rgb_port)+"/rgb";
    const QString irUrl="rtsp://"+main_ip+":"+QString::number(ir_port)+"/ir";
    ui->stream_record->setEnabled(false);
    ui->stream_record->setText(tr("checking RGB / IR..."));
    ui->stream_record->setToolTip({});

    QPointer<MainWindow> window(this);
    QThread *checker=QThread::create([window,rgbUrl,irUrl]() {
        QString rgbError;
        QString irError;
        const bool rgbAvailable=StreamRecorder::checkStreamAvailable(rgbUrl,4000,&rgbError);
        if (QThread::currentThread()->isInterruptionRequested()) return;
        const bool irAvailable=StreamRecorder::checkStreamAvailable(irUrl,4000,&irError);
        if(!window)
            return;
        QMetaObject::invokeMethod(window,[window,rgbUrl,irUrl,rgbAvailable,irAvailable,
                                          rgbError,irError]() {
            if(!window || window->m_shutdownStarted)
                return;
            window->ui->stream_record->setEnabled(true);
            if(!rgbAvailable || !irAvailable) {                                     // Remove this comment when the thermal camera is available
                QStringList errors;
                if(!rgbAvailable) errors<<"RGB: "+rgbError;
                if(!irAvailable) errors<<"IR: "+irError;
                const QString message=errors.join("; ");
                qWarning()<<"Stream recording preflight failed:"<<message;
                window->ui->stream_record->setChecked(false);
                window->ui->stream_record->setText(tr("start stream record"));
                window->ui->stream_record->setToolTip(message);
                return;
            }
            if(window->ui->stream_record->isChecked())
                window->startVerifiedStreamRecording(rgbUrl,irUrl);
        },Qt::QueuedConnection);
    });
    m_streamChecker=checker;
    checker->setParent(this);
    connect(checker,&QThread::finished,this,[this,checker]() {
        if (m_streamChecker==checker) m_streamChecker=nullptr;
        checker->deleteLater();
    });
    checker->start();
}

void MainWindow::startVerifiedStreamRecording(const QString &rgbUrl,const QString &irUrl)
{
    if (m_shutdownStarted || m_stoppingStream || m_collectingStreamTelemetry) return;
    // The asynchronous RTSP probes may take seconds; recheck decoded video now.
    if (!requireLiveVideo()) {
        ui->stream_record->setChecked(false);
        ui->stream_record->setText(tr("start stream record"));
        updateRecordingAvailability();
        return;
    }
    if (!recording_telemetry::available(ui->openGLWidget_RGB->recordingTelemetrySnapshot(0))) {
        const auto error=tr("Cannot start recording: server telemetry has not been received yet.");
        qWarning().noquote()<<error;
        statusBar()->showMessage(error,15000);
        ui->stream_record->setChecked(false);
        ui->stream_record->setText(tr("start stream record"));
        return;
    }
    const QString outputDirectory=
        QDir(QCoreApplication::applicationDirPath()).filePath("video-telemetry");
    if (!QDir().mkpath(outputDirectory)) {
        qWarning()<<"Cannot create recording directory:"<<outputDirectory;
        ui->stream_record->setChecked(false);
        ui->stream_record->setText(tr("start stream record"));
        return;
    }
    if (m_streamPart == 0)
        m_streamSessionBase = QDir(outputDirectory).filePath(
            "stream_"+QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz"));
    const QString sessionBasePath = m_streamSessionBase
            + QString("_part%1").arg(++m_streamPart, 3, 10, QLatin1Char('0'));
    const QString telemetryFilename=sessionBasePath+".telemetry.json";
    m_streamTelemetry.file.setFileName(telemetryFilename);
    m_streamTelemetryPackets=m_telemetryPackets;
    m_collectingStreamTelemetry=true;
    if (!stream_rgb_recorder->start(rgbUrl,sessionBasePath)
        || !stream_ir_recorder->start(irUrl,sessionBasePath)) {                               // Remove this comment when the thermal camera is available
        if(m_streamTelemetryConnection) {
            disconnect(m_streamTelemetryConnection);
            m_streamTelemetryConnection={};
        }
        stopStreamRecording();
        ui->stream_record->setChecked(false);
        ui->stream_record->setText(tr("start stream record"));
        return;
    }
    ui->stream_record->setText(tr("stop stream record"));
    m_streamPartTimer.start();
}

void MainWindow::writeStreamTelemetry()
{
    if (!m_streamTelemetry.file.isOpen()) return;
    const auto timestamps=stream_rgb_recorder->recordedTimestamps();
    const auto snapshots=stream_rgb_recorder->recordedTelemetry();
    // Index keys remain unique for duplicate RTP timestamps and timestamp wrap.
    // The original telemetry TS is never replaced by the video timestamp.
    quint64 missing=0, exact=0, snapshotCount=0, backfilled=0, reused=0;
    QJsonObject fallback;
    for (const auto &snapshot : snapshots)
        if (recording_telemetry::available(snapshot)) { fallback=snapshot; break; }
    if (fallback.isEmpty() && !m_streamTelemetryPackets.isEmpty())
        fallback=m_streamTelemetryPackets.constBegin().value();
    QJsonObject previousPacket;
    bool first=true;
    for (qsizetype index=0; index<timestamps.size(); ++index) {
        const quint64 timestamp=timestamps[index];
        const auto selected=recording_telemetry::select(timestamp,m_streamTelemetryPackets,snapshots.value(index),fallback);
        if (selected.match=="exact") ++exact;
        else if (selected.match=="latest_at_frame") ++snapshotCount;
        else if (selected.match=="backfilled_available") ++backfilled;
        else ++missing;
        auto packet=recording_telemetry::annotate(selected,timestamp,index,stream_rgb_recorder->frameCountVerified());
        auto state=selected.packet; state.remove("_video_widget");
        const bool repeated=index>0 && !state.isEmpty() && state==previousPacket;
        auto recording=packet.value("_recording").toObject();
        recording.insert("telemetry_reused",repeated); packet.insert("_recording",recording);
        if (repeated) ++reused;
        previousPacket=state;
        const QByteArray line=(first?QByteArray():QByteArray(",\n"))
            +"  \""+QByteArray::number(index)+"\":"
            +QJsonDocument(packet).toJson(QJsonDocument::Compact);
        if (m_streamTelemetry.file.write(line)!=line.size()) {
            const QString error=tr("Telemetry write failed: ")+m_streamTelemetry.file.errorString();
            qCritical().noquote()<<error;
            ui->stream_record->setToolTip(error);
            statusBar()->showMessage(error,30000);
            break;
        }
        first=false;
    }
    m_streamTelemetry.firstEntry=first;
    qInfo()<<"RGB MP4 / telemetry entries:"<<timestamps.size()
           <<"missing:"<<missing
           <<"exact:"<<exact<<"at_frame:"<<snapshotCount<<"backfilled:"<<backfilled<<"reused:"<<reused
           <<"verified:"<<stream_rgb_recorder->frameCountVerified();
}

void MainWindow::stopStreamRecording()
{
    if (m_stoppingStream) return;
    if (!m_collectingStreamTelemetry
            && !stream_rgb_recorder->isRecording() && !stream_ir_recorder->isRecording())
        return;
    m_streamPartTimer.stop();
    m_stoppingStream=true;
    ui->stream_record->setText(tr("finalizing recording..."));
    ui->stream_record->setEnabled(false);
    stream_rgb_recorder->stop();
    stream_ir_recorder->stop();
    // Accept delayed UDP packets after the final MP4 frame list is fixed.
    m_streamFinishElapsed.start();
    m_streamFinishTimer.start();
}



void MainWindow::checkStreamTelemetryTail()
{
    if (!m_stoppingStream) return;
    bool complete=true;
    const auto timestamps=stream_rgb_recorder->recordedTimestamps();
    for (quint64 timestamp : timestamps) {
        if (timestamp!=0 && !m_streamTelemetryPackets.contains(timestamp)) {
            complete=false;
            break;
        }
    }
    if (complete || m_streamFinishElapsed.elapsed()>=1500) finishStreamRecording();
}

void MainWindow::finishStreamRecording()
{
    if (!m_stoppingStream) return;
    m_streamFinishTimer.stop();
    const QString filename=m_streamTelemetry.file.fileName();
    if (openTelemetryFile(m_streamTelemetry,filename)) {
        writeStreamTelemetry();
        closeTelemetryFile(m_streamTelemetry);
        m_streamTelemetryPackets.clear();
    } else {
        const QString error=tr("Cannot save telemetry: ")+m_streamTelemetry.file.errorString();
        m_rotateStreamPending = false;
        qCritical().noquote()<<error;
        statusBar()->showMessage(error,30000);
        ui->stream_record->setToolTip(error);
        // Retain the RAM packets on a disk error; do not report success.
    }
    m_collectingStreamTelemetry=false;
    ui->stream_record->setChecked(false);
    ui->stream_record->setText(tr("start stream record"));
    ui->stream_record->setEnabled(!m_shutdownStarted);
    m_stoppingStream=false;
    const bool continueRecording = m_rotateStreamPending && !m_shutdownStarted && !m_closeAfterStream;
    m_rotateStreamPending = false;
    if (continueRecording) {
        ui->stream_record->setChecked(true);
        QTimer::singleShot(0, this, [this]() {
            if (m_shutdownStarted || !ui->stream_record->isChecked()) return;
            startVerifiedStreamRecording("rtsp://"+main_ip+":"+QString::number(rgb_port)+"/rgb",
                                         "rtsp://"+main_ip+":"+QString::number(ir_port)+"/ir");
        });
    }
    if (m_closeAfterStream && !m_shutdownStarted)
        QTimer::singleShot(0,this,[this]() { close(); });
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_collectingStreamTelemetry || m_stoppingStream) {
        m_closeAfterStream=true;
        m_rotateStreamPending=false;
        stopStreamRecording();
        event->ignore();
        return;
    }
    shutdownAndSave();
    QMainWindow::closeEvent(event);
}

void MainWindow::on_stream_record_clicked(bool checked)
{
    if(checked) {
        m_streamPart = 0;
        m_rotateStreamPending = false;
        checkAndStartStreamRecording();
    } else {
        m_rotateStreamPending = false;
        stopStreamRecording();
    }
}
