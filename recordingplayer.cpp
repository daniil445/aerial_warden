#include "recordingplayer.h"
#include "aimetadata.h"
#include "mp4sampleindex.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <QSet>
#include <algorithm>

namespace {
QString pipelineError(GstElement *pipeline) {
    GstBus *bus = gst_element_get_bus(pipeline);
    GstMessage *message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
    gst_object_unref(bus);
    if (!message) return {};
    GError *error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    QString text = QString::fromUtf8(error->message);
    g_error_free(error);
    gst_message_unref(message);
    return text;
}
GstElement *filePipeline(const QString &file, bool decode, QString *error) {
    GError *failure = nullptr;
    GstElement *pipeline = gst_parse_launch(decode
        ? "uridecodebin name=source ! videoconvert ! video/x-raw,format=RGB ! appsink name=frames sync=false max-buffers=2 drop=false"
        : "filesrc name=source ! qtdemux ! h264parse ! video/x-h264,alignment=au ! appsink name=frames sync=false max-buffers=64 drop=false", &failure);
    if (failure || !pipeline) {
        *error = failure ? QString::fromUtf8(failure->message) : QStringLiteral("Cannot create playback pipeline");
        if (failure) g_error_free(failure);
        if (pipeline) gst_object_unref(pipeline);
        return nullptr;
    }
    GstElement *source = gst_bin_get_by_name(GST_BIN(pipeline), "source");
    const QByteArray path = (decode ? QUrl::fromLocalFile(file).toString() : file).toUtf8();
    g_object_set(source, decode ? "uri" : "location", path.constData(), nullptr);
    gst_object_unref(source);
    return pipeline;
}
}

RecordingPlayer::RecordingPlayer(QObject *parent) : QObject(parent) {
    gst_init(nullptr, nullptr);
    m_timer.setInterval(10);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &RecordingPlayer::tick);
}
RecordingPlayer::~RecordingPlayer() { close(); }

bool RecordingPlayer::indexVideo(const QString &file, QVector<qint64> &pts, qint64 &duration, QString *error) {
    GstElement *pipeline = filePipeline(file, false, error);
    if (!pipeline) return false;
    auto *sink = GST_APP_SINK(gst_bin_get_by_name(GST_BIN(pipeline), "frames"));
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    QElapsedTimer stalled;
    stalled.start();
    bool ok = true;
    while (!gst_app_sink_is_eos(sink)) {
        GstSample *sample = gst_app_sink_try_pull_sample(sink, 100 * GST_MSECOND);
        if (sample) {
            const auto time = GST_BUFFER_PTS(gst_sample_get_buffer(sample));
            if (GST_CLOCK_TIME_IS_VALID(time)) pts.append(qint64(time));
            gst_sample_unref(sample);
            stalled.restart();
        } else {
            *error = pipelineError(pipeline);
            if (!error->isEmpty() || stalled.elapsed() > 10000) {
                if (error->isEmpty()) *error = QStringLiteral("Video indexing timed out");
                ok = false;
                break;
            }
        }
    }
    gint64 length = 0;
    gst_element_query_duration(pipeline, GST_FORMAT_TIME, &length);
    duration = length;
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(sink);
    gst_object_unref(pipeline);
    std::sort(pts.begin(), pts.end());
    if (pts.isEmpty()) { *error = QStringLiteral("No video frames found"); return false; }
    return ok;
}

bool RecordingPlayer::createDecoder(Decoder &d, const QString &file, QString *error) {
    d.pipeline = filePipeline(file, true, error);
    if (!d.pipeline) return false;
    d.sink = GST_APP_SINK(gst_bin_get_by_name(GST_BIN(d.pipeline), "frames"));
    gst_element_set_state(d.pipeline, GST_STATE_PAUSED);
    const auto result = gst_element_get_state(d.pipeline, nullptr, nullptr, 5 * GST_SECOND);
    *error = pipelineError(d.pipeline);
    if (result == GST_STATE_CHANGE_FAILURE || result == GST_STATE_CHANGE_ASYNC || !error->isEmpty()) {
        if (error->isEmpty()) *error = QStringLiteral("Video decoder did not become ready");
        destroyDecoder(d);
        return false;
    }
    gst_element_set_state(d.pipeline, GST_STATE_PLAYING);
    gint64 duration = 0;
    if (gst_element_query_duration(d.pipeline, GST_FORMAT_TIME, &duration) && duration > 0)
        d.duration = duration;
    return true;
}
void RecordingPlayer::destroyDecoder(Decoder &d) {
    if (d.pipeline) gst_element_set_state(d.pipeline, GST_STATE_NULL);
    if (d.next) gst_sample_unref(d.next);
    if (d.sink) gst_object_unref(d.sink);
    if (d.pipeline) gst_object_unref(d.pipeline);
    d = {};
}
void RecordingPlayer::close() {
    m_timer.stop();
    setPlaying(false);
    destroyDecoder(m_rgb);
    destroyDecoder(m_ir);
    m_pts.clear(); m_packets.clear(); m_rgbDetections.clear(); m_irDetections.clear();
    m_sourcePts.clear(); m_sourceFrames.clear(); m_warning.clear();
    m_rgbEnded = m_irEnded = false;
    m_position = m_anchor = m_duration = 0;
    m_lastFrame = -1;
}
bool RecordingPlayer::open(const QString &file, QString *error) {
    close();
    error->clear();
    QString base = QFileInfo(file).absoluteFilePath();
    for (const auto &suffix : {QStringLiteral("_rgb.mp4"), QStringLiteral("_ir.mp4"), QStringLiteral(".telemetry.json")})
        if (base.endsWith(suffix, Qt::CaseInsensitive)) { base.chop(suffix.size()); break; }
    const QString rgb = base + "_rgb.mp4", ir = base + "_ir.mp4", meta = base + ".telemetry.json";
    for (const auto &path : {rgb, ir, meta})
        if (!QFileInfo::exists(path)) { *error = tr("Missing recording file: %1").arg(path); return false; }
    QFile input(meta);
    if (!input.open(QIODevice::ReadOnly)) { *error = input.errorString(); return false; }
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(input.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        *error = tr("Invalid telemetry JSON: %1").arg(parse.errorString()); return false;
    }
    const auto object = document.object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool valid = false;
        const int index = it.key().toInt(&valid);
        if (!valid || index < 0 || !it->isObject()) continue;
        const auto packet = it->toObject();
        m_packets.insert(index, packet);
        if (!ai_metadata::entries(packet.value("ai")).isEmpty()) m_rgbDetections.insert(index, packet);
        if (packet.contains("ai_ir")) m_irDetections.insert(index, packet);
    }
    if (!indexVideo(rgb, m_pts, m_duration, error)) { close(); return false; }
    mapSourceFrames(rgb);
    QVector<qint64> irPts;
    qint64 irDuration = 0;
    if (!indexVideo(ir, irPts, irDuration, error)) { close(); return false; }
    if (!createDecoder(m_rgb, rgb, error) || !createDecoder(m_ir, ir, error)) { close(); return false; }
    m_rgb.lastSample = m_pts.last();
    m_ir.lastSample = irPts.last();
    m_duration = qMax(qMax(m_duration,irDuration), qMax(m_rgb.duration, m_ir.duration));
    m_name = QFileInfo(base).fileName();
    m_timer.start();
    setPlaying(true);
    return true;
}
void RecordingPlayer::mapSourceFrames(const QString &file)
{
    m_sourceFrames.fill(-1,m_pts.size());
    Mp4SampleIndex source;
    QString error;
    if (!readMp4SampleIndex(file,&source,&error)) {
        // Unknown container layout must not silently shift telemetry by index.
        m_warning=tr("Video is playable; frame association with telemetry could not be verified.");
        return;
    }
    m_sourcePts=source.pts;
    QMap<qint64,int> byTime;
    for (int i=0; i<m_sourcePts.size(); ++i) {
        const qint64 pts=m_sourcePts[i];
        if (byTime.contains(pts)) byTime[pts]=-1; // Ambiguous timestamps.
        else byTime.insert(pts,i);
    }
    QSet<int> used;
    int missing=0;
    for (int i=0; i<m_pts.size(); ++i) {
        auto it=byTime.lowerBound(m_pts[i]);
        if (it!=byTime.begin() && (it==byTime.end()
                || qAbs(std::prev(it).key()-m_pts[i])<qAbs(it.key()-m_pts[i]))) --it;
        if (it!=byTime.end() && qAbs(it.key()-m_pts[i])<=GST_USECOND
                && it.value()>=0 && !used.contains(it.value())) {
            m_sourceFrames[i]=it.value();
            used.insert(it.value());
        }
        if (m_sourceFrames[i]<0 || !m_packets.contains(m_sourceFrames[i])) ++missing;
    }
    int extra=0;
    for (auto it=m_packets.cbegin();it!=m_packets.cend();++it)
        if (!used.contains(it.key())) ++extra;
    if (missing || extra)
        m_warning=tr("Partial recording: %1 video frames without telemetry; %2 telemetry entries without a playable frame.")
            .arg(missing).arg(extra);
}
void RecordingPlayer::setPlaying(bool playing) {
    if (m_playing == playing) return;
    m_playing = playing;
    m_anchor = m_position;
    m_clock.restart();
    emit playingChanged(playing);
}
void RecordingPlayer::seek(qint64 milliseconds) {
    seekTime(milliseconds * GST_MSECOND);
}
void RecordingPlayer::stepFrame(int direction) {
    if (!isOpen() || m_pts.isEmpty() || direction == 0) return;
    // Pause and use actual indexed RGB timestamps, including variable FPS.
    // Position also tracks a pending seek, so rapid clicks accumulate.
    const int current = m_lastFrame >= 0 ? m_lastFrame
        : qBound(0, int(std::upper_bound(m_pts.cbegin(),m_pts.cend(),m_position)-m_pts.cbegin())-1,
                 int(m_pts.size())-1);
    setPlaying(false);
    const int next = qBound(0,current+(direction>0 ? 1 : -1),int(m_pts.size())-1);
    seekTime(m_pts[next]);
}
void RecordingPlayer::seekTime(qint64 nanoseconds) {
    if (!isOpen()) return;
    qint64 target = qBound(qint64(0), nanoseconds, qMax(qint64(0), m_duration - 1));
    // Accurate seeks may clip the first buffer PTS to an arbitrary requested
    // millisecond. Seek to an actual RGB sample boundary to retain its identity.
    if (!m_pts.isEmpty() && target<=m_rgb.lastSample) {
        auto sample=std::lower_bound(m_pts.cbegin(),m_pts.cend(),target);
        if (sample!=m_pts.cbegin() && (sample==m_pts.cend()
                || qAbs(*std::prev(sample)-target)<qAbs(*sample-target))) --sample;
        if (sample!=m_pts.cend()) target=*sample;
    }
    for (auto *d : {&m_rgb, &m_ir}) {
        if (!gst_element_seek_simple(d->pipeline, GST_FORMAT_TIME,
                GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE), qMin(target,d->lastSample))) {
            setPlaying(false); emit errorOccurred(tr("Cannot seek recording")); return;
        }
        if (d->next) gst_sample_unref(d->next);
        d->next = nullptr; d->pts = -1; d->image = {};
    }
    m_anchor = m_position = target;
    m_clock.restart();
    m_lastFrame = -1;
    m_rgbEnded=m_irEnded=false;
    tick();
}
bool RecordingPlayer::advance(Decoder &d, qint64 time) {
    bool changed = false;
    for (int i = 0; i < 16; ++i) {
        if (!d.next) d.next = gst_app_sink_try_pull_sample(d.sink, 0);
        if (!d.next) break;
        GstBuffer *buffer = gst_sample_get_buffer(d.next);
        const qint64 pts = qint64(GST_BUFFER_PTS(buffer));
        // An accurate seek starts at the first sample at/after the requested
        // time. Accept that first sample even when seeking while paused.
        if (pts > time && !d.image.isNull()) break;
        GstStructure *caps = gst_caps_get_structure(gst_sample_get_caps(d.next), 0);
        int width = 0, height = 0;
        gst_structure_get_int(caps, "width", &width);
        gst_structure_get_int(caps, "height", &height);
        GstMapInfo map;
        if (width > 0 && height > 0 && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
            const int stride = (width * 3 + 3) & ~3;
            if (map.size >= size_t(stride * height)) {
                d.image = QImage(map.data, width, height, stride, QImage::Format_RGB888).copy();
                d.pts = pts;
                changed = true;
            }
            gst_buffer_unmap(buffer, &map);
        }
        gst_sample_unref(d.next); d.next = nullptr;
    }
    return changed;
}
QJsonObject RecordingPlayer::packetAt(int frame) const {
    const int source=m_sourceFrames.value(frame,-1);
    QJsonObject packet = m_packets.value(source);
    const bool missing=source<0 || !m_packets.contains(source);
    packet.insert("_playback_missing",missing);
    packet.insert("_playback_source_frame",source);
    if (missing) {
        packet.insert("ai",QJsonArray()); packet.insert("ai_ir",QJsonArray());
        return packet;
    }
    // AI arrays are events rather than complete snapshots. Reconstruct the
    // last visible objects on seeking, with a one-second expiry.
    const auto restore = [&](const QMap<int, QJsonObject> &events, const QString &key) {
        auto it = events.upperBound(source);
        if (it == events.begin()) { packet.insert(key, QJsonArray()); return; }
        --it;
        const int event=it.key();
        const bool valid=event>=0 && event<m_sourcePts.size() && frame>=0 && frame<m_pts.size();
        packet.insert(key, valid && m_pts[frame]>=m_sourcePts[event]
                      && m_pts[frame]-m_sourcePts[event]<=GST_SECOND
                      ? ai_metadata::entries(it.value().value(key)) : QJsonArray());
    };
    restore(m_rgbDetections, "ai"); restore(m_irDetections, "ai_ir");
    return packet;
}
void RecordingPlayer::tick() {
    if (!isOpen()) return;
    for (auto *d : {&m_rgb, &m_ir}) {
        const auto error = pipelineError(d->pipeline);
        if (!error.isEmpty()) { m_timer.stop(); setPlaying(false); emit errorOccurred(error); return; }
    }
    if (m_playing) m_position = qMin(m_duration - 1, m_anchor + m_clock.nsecsElapsed());
    const bool rgbChanged = advance(m_rgb, m_position);
    const bool irChanged = advance(m_ir, m_position);
    const bool rgbEnded=m_rgb.duration>0 && m_position>=m_rgb.duration;
    const bool irEnded=m_ir.duration>0 && m_position>=m_ir.duration;
    const bool endedChanged=rgbEnded!=m_rgbEnded || irEnded!=m_irEnded;
    m_rgbEnded=rgbEnded; m_irEnded=irEnded;
    if (m_rgb.pts >= 0 && !m_ir.image.isNull() && (rgbChanged || irChanged || m_lastFrame < 0 || endedChanged)) {
        auto it = std::lower_bound(m_pts.cbegin(), m_pts.cend(), m_rgb.pts);
        if (it!=m_pts.cbegin() && (it==m_pts.cend()
                || qAbs(*std::prev(it)-m_rgb.pts)<qAbs(*it-m_rgb.pts))) --it;
        const int frame=it!=m_pts.cend() && qAbs(*it-m_rgb.pts)<=GST_USECOND
            ? int(it-m_pts.cbegin()) : -1;
        m_lastFrame = frame;
        auto packet=packetAt(rgbEnded ? -1 : frame);
        packet.insert("_playback_video",QJsonObject{{"rgb_ended",rgbEnded},{"ir_ended",irEnded}});
        if (irEnded) {
            packet.insert("ai_ir",QJsonArray());
            if (packet.value("target").toObject().value("camera").toString()=="ir") packet.remove("target");
        }
        emit framesReady(m_rgb.image, m_ir.image, packet, m_sourceFrames.value(frame,-1));
    }
    emit positionChanged(m_position / GST_MSECOND);
    if (m_playing && m_position >= m_duration - 1) setPlaying(false);
}
