#include "mainwindow.h"
#include "aisettingsdialog.h"
#include "interfacelayoutcontroller.h"
#include "ui_mainwindow.h"
#include "ui_interface_settings.h"
#include "recordingplayer.h"
#include "joystickcontroller.h"
#include "manualzoomcontroller.h"
#include "skyscandialog.h"
#include <QFileDialog>
#include <QAbstractSpinBox>
#include <QCoreApplication>
#include <QJsonArray>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSlider>
#include <QStatusBar>
#include <QToolBar>

namespace {
QString playbackTime(qint64 ms) {
    const qint64 seconds = ms / 1000;
    return QString("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}
}

void MainWindow::setupPlayback()
{
    m_player = new RecordingPlayer(this);
    auto *menu = menuBar()->addMenu(QString::fromUtf8("Записи"));
    m_playbackOpen = menu->addAction(QString::fromUtf8("Открыть запись…"), this, &MainWindow::openRecording);
    m_playbackOpen->setObjectName("openRecording");
    m_playbackOpen->setShortcut(QKeySequence("Ctrl+O"));
    m_playbackClose = menu->addAction(QString::fromUtf8("Закрыть запись"), this, &MainWindow::leavePlayback);
    m_playbackClose->setEnabled(false);
    m_playbackBar = new QToolBar(QString::fromUtf8("Просмотр записи"), this);
    m_playbackBar->setObjectName("playbackToolbar");
    m_playbackBar->setMovable(false);
    addToolBar(Qt::BottomToolBarArea, m_playbackBar);
    m_playbackPause = m_playbackBar->addAction(QString::fromUtf8("Пауза"), this, [this]() {
        m_player->setPlaying(!m_player->isPlaying());
    });
    m_playbackBar->addAction(QString::fromUtf8("−1 кадр"), this, [this]() { m_player->stepFrame(-1); });
    m_playbackBar->addAction(QString::fromUtf8("+1 кадр"), this, [this]() { m_player->stepFrame(1); });
    m_playbackPosition = new QSlider(Qt::Horizontal, m_playbackBar);
    m_playbackPosition->setObjectName("playbackPosition");
    m_playbackPosition->setMinimumWidth(200);
    m_playbackBar->addWidget(m_playbackPosition);
    m_playbackTime = new QLabel(m_playbackBar);
    m_playbackBar->addWidget(m_playbackTime);
    m_playbackBar->addAction(QString::fromUtf8("Закрыть"), this, &MainWindow::leavePlayback);
    m_playbackBar->hide();
    connect(m_playbackPosition, &QSlider::sliderReleased, this, [this]() { m_player->seek(m_playbackPosition->value()); });
    connect(m_player, &RecordingPlayer::positionChanged, this, [this](qint64 ms) {
        if (!m_playbackPosition->isSliderDown()) m_playbackPosition->setValue(int(ms));
        m_playbackTime->setText(playbackTime(ms) + " / " + playbackTime(m_player->durationMs()));
    });
    connect(m_player, &RecordingPlayer::playingChanged, this, [this](bool playing) {
        m_playbackPause->setText(playing ? QString::fromUtf8("Пауза") : QString::fromUtf8("Продолжить"));
    });
    connect(this, &MainWindow::activeCameraChanged, this, [this](int) {
        if (!m_playbackMode) return;
        for (auto *widget : m_playbackWidgetStates.keys()) widget->setEnabled(false);
        update_list();
    });
    connect(m_player, &RecordingPlayer::errorOccurred, this, [this](const QString &error) {
        QMessageBox::warning(this, QString::fromUtf8("Просмотр записи"), error);
    });
    connect(m_player, &RecordingPlayer::framesReady, this,
            [this](const QImage &rgb, const QImage &ir, const QJsonObject &packet, int frame) {
        if (!m_playbackMode) return;
        ui->openGLWidget_RGB->setPlaybackFrame(rgb, packet);
        ui->openGLWidget_IR->setPlaybackFrame(ir, packet);
        m_rgbZoom = packet.value("rgb").toObject().value("zoom").toDouble();
        m_irZoom = packet.value("ir").toObject().value("zoom").toInt();
        syncActiveCameraZoom();
        const auto target = packet.value("target").toObject();
        const auto angles = target.value("a_pos").toArray();
        const QString details = packet.value("_playback_missing").toBool()
            ? QString::fromUtf8("Телеметрия кадра отсутствует")
            : QString::fromUtf8("Цель %1 | %2 | a_pos: %3°, %4°")
                  .arg(target.value("id").toInt(-1)).arg(target.value("filled").toVariant().toString())
                  .arg(angles.size() > 0 ? angles[0].toDouble() : 0, 0, 'f', 3)
                  .arg(angles.size() > 1 ? angles[1].toDouble() : 0, 0, 'f', 3);
        const auto video=packet.value("_playback_video").toObject();
        QStringList notes;
        if (!m_player->warning().isEmpty()) notes.append(m_player->warning());
        if (video.value("rgb_ended").toBool()) notes.append(tr("RGB ended; last frame shown"));
        if (video.value("ir_ended").toBool()) notes.append(tr("IR ended; last frame shown"));
        statusBar()->showMessage(QString::fromUtf8("ЗАПИСЬ: %1 | кадр %2 | %3")
                                .arg(m_player->name()).arg(frame).arg(details)
                                +(notes.isEmpty() ? QString() : " | "+notes.join(" | ")));
        update_list();
    });
}

void MainWindow::openRecording()
{
    if (m_shutdownStarted) return;
    if (m_collectingStreamTelemetry || m_stoppingStream || m_streamChecker || recorder->isRecording()) {
        QMessageBox::information(this, QString::fromUtf8("Просмотр записи"),
                                 QString::fromUtf8("Сначала завершите текущую запись видео."));
        return;
    }
    QSettings settings("config.ini", QSettings::IniFormat);
    const QString file = QFileDialog::getOpenFileName(this, QString::fromUtf8("Выберите запись RGB, IR или телеметрию"),
        settings.value("playback/directory", QCoreApplication::applicationDirPath() + "/video").toString(),
        QString::fromUtf8("Записи (*_rgb.mp4 *_ir.mp4 *.telemetry.json)"));
    if (file.isEmpty()) return;
    settings.setValue("playback/directory", QFileInfo(file).absolutePath());
    loadRecording(file);
}

void MainWindow::loadRecording(const QString &file)
{
    if (m_shutdownStarted || m_collectingStreamTelemetry || m_stoppingStream
            || m_streamChecker || recorder->isRecording()) return;
    if (!m_playbackMode) {
        m_liveWindowTitle = windowTitle();
        // Disarm live control before blocking its command transport.
        m_manualZoom->release();
        m_skyScanDialog->stopScan(); m_skyScanDialog->hide();
        m_joystick->setEnabled(false);
        stopAutoZoom();
        if (rtcp_receiver_RGB->isRunning() || rtcp_receiver_IR->isRunning())
            sender->sendUserUpdate(QJsonObject{{"target", QJsonObject{{"id", -1}, {"filled", false}}},
                {"ptz", QJsonObject{{"stop", true}}},
                {"rgb_cam", QJsonObject{{"auto_zoom", QJsonObject{{"enabled",false}}},
                                       {"zoom_speed", 0}, {"focus_move", 0}}},
                {"ir_cam", QJsonObject{{"auto_zoom", QJsonObject{{"enabled",false}}},
                                      {"zoom_speed", 0}}}});
        sender->setPlaybackBlocked(true);
        UDP_receiver->setPlaybackBlocked(true);
        m_playbackMode = true;
        if (m_interfaceLayout) m_interfaceLayout->setEditing(false);
        rtcp_receiver_RGB->stop(); rtcp_receiver_IR->stop();
        rtcp_receiver_RGB->wait(); rtcp_receiver_IR->wait();
        ui->openGLWidget_RGB->setPlaybackMode(true);
        ui->openGLWidget_IR->setPlaybackMode(true);
        setPlaybackUi(true);
    }
    statusBar()->showMessage(QString::fromUtf8("Открытие записи и индексация кадров…"));
    setCursor(Qt::WaitCursor);
    QString error;
    const bool opened = m_player->open(file, &error);
    unsetCursor();
    if (!opened) {
        leavePlayback();
        QMessageBox::warning(this, QString::fromUtf8("Не удалось открыть запись"), error);
        return;
    }
    m_playbackPosition->setRange(0, int(m_player->durationMs()));
    setWindowTitle(QString::fromUtf8("EOS EYE — ЗАПИСЬ: ") + m_player->name());
}

void MainWindow::setPlaybackUi(bool enabled)
{
    m_aiPresetIndicator->setVisible(!enabled);
    if (enabled) {
        m_aiPresetRetryTimer.stop();
        m_requestedAiPreset.clear();
        setAiPresetStatus(tr("Offline"), tr("Connect to the server before applying a preset."));
        // Disable interactive leaves, retaining panel layout and telemetry labels.
        for (auto *widget : centralWidget()->findChildren<QWidget *>()) {
            if (!(qobject_cast<QAbstractButton *>(widget) || qobject_cast<QAbstractSpinBox *>(widget)
                    || qobject_cast<QComboBox *>(widget) || qobject_cast<QAbstractSlider *>(widget))) continue;
            m_playbackWidgetStates.insert(widget, widget->isEnabled());
            widget->setEnabled(false);
        }
        m_playbackWidgetStates.insert(ui->controls, ui->controls->isEnabled());
        ui->controls->setEnabled(false);
        for (auto *action : {ui->actionSettings, ui->actionInitialize_rotator, ui->actionInterfaceSettings, ui->actionAISettings}) {
            m_playbackActionStates.insert(action, action->isEnabled()); action->setEnabled(false);
        }
        m_playbackWidgetStates.insert(interfaceUi->cb_ai_pose_test, interfaceUi->cb_ai_pose_test->isEnabled());
        interfaceUi->cb_ai_pose_test->setEnabled(false);
        dialog_sett->hide();
        m_aiSettingsDialog->hide();
        const QSignalBlocker followBlocker(ui->btn_follow);
        ui->btn_follow->setChecked(false);
        ui->btn_follow->setText(tr("follow object"));
    } else {
        for (auto it = m_playbackWidgetStates.cbegin(); it != m_playbackWidgetStates.cend(); ++it) it.key()->setEnabled(it.value());
        for (auto it = m_playbackActionStates.cbegin(); it != m_playbackActionStates.cend(); ++it) it.key()->setEnabled(it.value());
        m_playbackWidgetStates.clear(); m_playbackActionStates.clear();
    }
    m_playbackBar->setVisible(enabled);
    m_playbackClose->setEnabled(enabled);
    updateRgbOnlyControls();
    updateManualZoomControls();
}

void MainWindow::leavePlayback()
{
    if (!m_playbackMode) return;
    m_player->close();
    ui->openGLWidget_RGB->setPlaybackMode(false);
    ui->openGLWidget_IR->setPlaybackMode(false);
    storage.clear(); focus_name.clear();
    m_followCamera.clear();
    m_focusCamera = m_primaryInfrared ? QStringLiteral("ir") : QStringLiteral("rgb");
    ir_storage.clear();
    m_telemetryPackets.clear();
    m_rgbZoom = m_irZoom = 0;
    m_rgbFramesReceived = m_irFramesReceived = 0;
    m_rgbFrameAge.invalidate(); m_irFrameAge.invalidate();
    setPlaybackUi(false);
    m_playbackMode = false;
    updateRgbOnlyControls();
    updateManualZoomControls();
    // The transport stays blocked until an explicit live reconnection.
    setWindowTitle(m_liveWindowTitle);
    update_list(); updateRecordingAvailability();
    statusBar()->showMessage(QString::fromUtf8("Просмотр завершён. Для работы с оборудованием подключитесь заново."));
}
