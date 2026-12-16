#pragma once
#include <QObject>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QMap>
#include <QTimer>
#include <QVector>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>

// Offline playback uses one clock for both decoders. RGB sample PTS are indexed
// before playback, so seeking retains the sidecar's exact frame-index mapping.
class RecordingPlayer : public QObject {
    Q_OBJECT
public:
    explicit RecordingPlayer(QObject *parent = nullptr);
    ~RecordingPlayer();
    bool open(const QString &file, QString *error);
    void close();
    void setPlaying(bool playing);
    bool isPlaying() const { return m_playing; }
    bool isOpen() const { return m_rgb.pipeline != nullptr; }
    qint64 durationMs() const { return m_duration / GST_MSECOND; }
    QString name() const { return m_name; }
    QString warning() const { return m_warning; }
    void seek(qint64 milliseconds);
    void stepFrame(int direction);
signals:
    void framesReady(const QImage &rgb, const QImage &ir, const QJsonObject &packet, int frame);
    void positionChanged(qint64 milliseconds);
    void playingChanged(bool playing);
    void errorOccurred(const QString &message);
private:
    friend class PlaybackTimelineTest;
    struct Decoder {
        GstElement *pipeline = nullptr;
        GstAppSink *sink = nullptr;
        GstSample *next = nullptr;
        QImage image;
        qint64 pts = -1;
        qint64 duration = 0;
        qint64 lastSample = 0;
    };
    static bool createDecoder(Decoder &decoder, const QString &file, QString *error);
    static void destroyDecoder(Decoder &decoder);
    static bool advance(Decoder &decoder, qint64 time);
    static bool indexVideo(const QString &file, QVector<qint64> &pts, qint64 &duration, QString *error);
    void tick();
    void seekTime(qint64 nanoseconds);
    QJsonObject packetAt(int frame) const;
    void mapSourceFrames(const QString &file);
    Decoder m_rgb, m_ir;
    QVector<qint64> m_pts;
    QVector<qint64> m_sourcePts;
    QVector<int> m_sourceFrames;
    QMap<int, QJsonObject> m_packets;
    QMap<int, QJsonObject> m_rgbDetections, m_irDetections;
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_position = 0, m_anchor = 0, m_duration = 0;
    int m_lastFrame = -1;
    bool m_playing = false;
    QString m_name;
    QString m_warning;
    bool m_rgbEnded = false, m_irEnded = false;
};
