#pragma once

#include "UDPReceiver.h"
#include "digitalzoom.h"
#include <QKeyEvent>
#include <QListWidget>
#include <QSettings>


#include <QMainWindow>
#include <QFile>
#include <QTimer>
#include <QElapsedTimer>
#include <QQueue>
#include <QPointer>
#include <RtspReceiver.h>
#include <conn_settings.h>
#include <VideoRecorder.h>
#include <StreamRecorder.h>
#include "UDPSender.h"
#include "func_and_structure.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
class InterfaceSettings;
}
QT_END_NAMESPACE

class JoystickController;
class ManualZoomController;
class SkyScanDialog;
class AISettingsDialog;
class RecordingPlayer;
class QToolBar;
class QSlider;
class QLabel;
class QDialog;
class InterfaceLayoutController;

class MainWindow : public QMainWindow
{
    Q_OBJECT
    QString joystickZoomCamera;

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();
    QImage composeRecorderFrame(const QImage& rgbFrame);

signals:
    void activeCameraChanged(int index);
    void send_mess(QJsonObject& obj);
    void moveCommand(QString cmd, bool pressed);
    void update_focus(Detection focus);
    void update_storage(Detection stored);
    void show_movement(bool);
    void update_zoom(double);
public slots:
    void selectTargetAtCrosshair();
    void shutdownAndSave();
    void try_to_connect(QStringList);
    void update_meta(quint64 frame, int zoom);
    void update_meta_pos(QVector2D,QVector3D,QVector3D,QVector3D);
    void update_distance(double);
    void sendMoveCommand(const QString& cmd, double speed, bool pressed);
    void sendMoveToCommand(double pos_x, double pos_y, double speed_x, double speed_y);
    void sendMoveToCommandPos(QPointF pos);
    void update_list();
    void recordIncomingFrame(quint64 frameIndex, quint64 timestamp, QImage frame);
    void recordStreamTelemetryFrame(quint64 timestamp);
    void cacheTelemetry(const QJsonObject& packet);

protected:
private slots:
    void on_btn_follow_clicked(bool checked);
    void on_btn_search_clicked(bool checked);
    void on_btn_dist_clicked(bool checked);
    void on_obj_list_itemClicked(QListWidgetItem *item);
    void on_self_record_clicked(bool checked);
    void on_stream_record_clicked(bool checked);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void setupInterfaceLayoutEditor(QDialog *dialog);
    void updateRgbOnlyControls();
    void updateManualZoomControls();
    ManualZoomController *m_manualZoom = nullptr;
    bool m_precisionMode = false;
    InterfaceLayoutController *m_interfaceLayout = nullptr;
    void selectAndFollowTarget(const QString &key);
    void stopFollowing();
    void setupPlayback();
    void openRecording();
    void loadRecording(const QString &file);
    friend class PlaybackTest;
    void leavePlayback();
    void setPlaybackUi(bool enabled);
    bool m_playbackMode = false;
    QString m_liveWindowTitle;
    RecordingPlayer *m_player = nullptr;
    QToolBar *m_playbackBar = nullptr;
    QSlider *m_playbackPosition = nullptr;
    QLabel *m_playbackTime = nullptr;
    QAction *m_playbackPause = nullptr, *m_playbackOpen = nullptr, *m_playbackClose = nullptr;
    QMap<QWidget *, bool> m_playbackWidgetStates;
    QMap<QAction *, bool> m_playbackActionStates;
    SkyScanDialog *m_skyScanDialog = nullptr;
    AISettingsDialog *m_aiSettingsDialog = nullptr;
    QLabel *m_aiPresetIndicator = nullptr;
    QString m_requestedAiPreset;
    QTimer m_aiPresetRetryTimer;
    QElapsedTimer m_aiPresetRequestAge;
    void requestAiPreset(const QString &id);
    void setAiPresetStatus(const QString &state, const QString &detail);
    void updateAiPresetStatus(const QJsonObject &packet);
    void updateFollowingStatus(const QJsonObject &packet);
    bool m_haveFollowingTelemetry = false;
    void stopAutoZoom();
    void updateAutoZoom(const QJsonObject &packet);
    void startZoomAnimation();
    void advanceZoom();
    void stopLiveVideo();
    void resetStationTelemetry();
    void applyStationCapabilities(const QJsonObject &capabilities);
    QJsonObject m_stationCapabilities;
    void receiveRgbFrame(bool narrow, quint64 timestamp, const QImage &frame);
    struct RgbFrame {
        QImage image;
        quint64 timestamp = 0;
        QElapsedTimer age;
        bool fresh() const { return age.isValid() && age.elapsed() < 500; }
    };
    void refreshRgbView(const RgbFrame *incoming = nullptr);
    RgbFrame m_wideFrame, m_narrowFrame;
    bool m_usingNarrow = false;
    RgbLensSettings m_lenses;
    DigitalZoom m_rgbDigital{50}, m_irDigital{6};
    DigitalZoom &activeZoom() { return m_primaryInfrared ? m_irDigital : m_rgbDigital; }
    QTimer m_zoomTimer, m_narrowRetry;
    QElapsedTimer m_zoomClock;
    bool m_haveLiveMetadata = false;
    bool m_primaryInfrared = false;
    int m_defaultControlPanelTop = 0;
    bool m_interfaceLayoutPending = false;
    void alignInterfaceLayout();
    void scheduleInterfaceLayout();
    QElapsedTimer m_irFrameAge;
    int m_rgbFramesReceived = 0, m_irFramesReceived = 0;
    bool bothVideoStreamsLive() const;
    void updateRecordingAvailability();
    bool requireLiveVideo();
    QString m_interfaceSessionBase, m_streamSessionBase;
    int m_interfacePart = 0, m_streamPart = 0;
    quint64 m_interfacePartFirstTimestamp = 0;
    bool m_haveInterfacePartTimestamp = false;
    bool m_rotateStreamPending = false;
    QTimer m_streamPartTimer;
    bool startInterfacePart();
    void rotateStreamPart();
    void setPrimaryCamera(bool infrared);
    friend class RecordingTest;
    Ui::MainWindow *ui;
    Ui::InterfaceSettings *interfaceUi;

    conn_settings* dialog_sett;
    RtspReceiver* rtcp_receiver_RGB;
    RtspReceiver* rtcp_receiver_narrow;
    RtspReceiver* rtcp_receiver_IR;
    CommandReceiver* UDP_receiver;
    CommandSender* sender;
    // target_escort* follower;
    VideoRecorder* recorder;
    StreamRecorder* stream_rgb_recorder;
    StreamRecorder* stream_ir_recorder;

    QMap <QString,Detection> storage;
    QMap<QString,Detection> ir_storage;

    QSize m_recordSize;
    QMetaObject::Connection m_recordFrameConnection;
    QMetaObject::Connection m_streamTelemetryConnection;
    quint64 m_lastRecordedSourceIndex=0;
    bool m_haveRecordedSourceIndex=false;

    struct PendingTelemetryLine {
        quint64 sourceTimestamp=0;
        QJsonObject atFrame;
    };
    struct TelemetryOutput {
        QFile file;
        QQueue<PendingTelemetryLine> pendingLines;
        int missingLines=0;
        bool firstEntry=true;
    };
    TelemetryOutput m_interfaceTelemetry;
    TelemetryOutput m_streamTelemetry;
    QMap<quint64,QJsonObject> m_telemetryPackets;
    QMap<quint64,QJsonObject> m_streamTelemetryPackets;
    bool m_collectingStreamTelemetry=false;
    bool m_shutdownStarted=false;
    QPointer<QThread> m_streamChecker;
    bool m_stoppingStream=false;
    bool m_closeAfterStream=false;
    QTimer m_streamFinishTimer;
    QElapsedTimer m_streamFinishElapsed;
    void finishStreamRecording();
    void checkStreamTelemetryTail();
    void writeStreamTelemetry();
    bool openTelemetryFile(TelemetryOutput& output,const QString& filename);
    void enqueueTelemetryFrame(TelemetryOutput& output,quint64 timestamp);
    void flushTelemetryLines(TelemetryOutput& output,bool force);
    void closeTelemetryFile(TelemetryOutput& output);
    bool findTelemetryPacket(quint64 timestamp, bool allowEarlier,
                             QJsonObject *packet) const;
    void checkAndStartStreamRecording();
    void startVerifiedStreamRecording(const QString& rgbUrl,const QString& irUrl);
    void stopStreamRecording();

    double temp_speed_x=0;
    double temp_speed_y=0;
    QString main_ip;
    double m_playbackRgbZoom = 0, m_playbackIrZoom = 0;
    qint64 m_focusReportId = 0;
    QElapsedTimer m_focusReportAge;
    void syncActiveCameraZoom();
    void setZoomSelection(double value);
    JoystickController* m_joystick = nullptr;
    QString focus_name;
    QString m_focusCamera = QStringLiteral("rgb");
    QString m_followCamera;
    int main_port;
    int meta_port;
    int rgb_port;
    int ir_port;

    int test_counter=-10;
};
