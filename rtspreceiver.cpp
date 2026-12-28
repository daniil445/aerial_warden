#include "RtspReceiver.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QMetaObject>
#include <QMutexLocker>

#include <gst/rtp/gstrtpbuffer.h>
#include <gst/video/video.h>

RtspReceiver::RtspReceiver(QObject *parent)
    : QThread(parent)
{
   auto base = QCoreApplication::applicationDirPath(); //for release
   QString gstPath = base + "/gstreamer-1.0";
   if (QDir(gstPath).exists()){
       qputenv("PATH", (base + ";" + base + "/gstreamer-1.0").toUtf8());

       qputenv("GST_PLUGIN_PATH", (base + "/gstreamer-1.0").toUtf8());
       qputenv("GST_PLUGIN_SYSTEM_PATH", (base + "/gstreamer-1.0").toUtf8());
       qputenv("GST_REGISTRY_FORK", "no"); // required for Windows debug builds
   }
   gst_init(nullptr, nullptr);
}


RtspReceiver::~RtspReceiver()
{
    stop();
    wait();
}

void RtspReceiver::setUrl(const QString &url)
{
    Q_ASSERT(!isRunning());
    QMutexLocker locker(&m_frameMutex);
    ++m_streamGeneration;
    m_latestFrame = {};
    m_latestFrameTime = 0;
    m_deliveryScheduled = false;
    m_stopRequested=false;
    m_url = url;
}

void RtspReceiver::stop()
{
    m_stopRequested = true;
    // The receiver owns all pipeline destruction and polls the bus every 100 ms.
}

void RtspReceiver::run()
{
    if (m_stopRequested) return;
    m_decodedFrameIndex.store(0, std::memory_order_relaxed);

    if (qgetenv("AERIALWARDEN_VIDEO_DECODER") != "cpu") {
        if (GstElementFactory *factory = gst_element_factory_find("nvh264dec")) {
            gst_object_unref(factory);
            if (receive("nvh264dec") || m_stopRequested) return;
            qWarning().noquote() << "[RTSP]" << m_url << "retrying with avdec_h264";
        }
    }
    receive("avdec_h264");
}

bool RtspReceiver::receive(const char *decoderName)
{
    if (m_stopRequested) return true;
    {
        QMutexLocker locker(&m_timestampMutex);
        m_rtpTimestampByPts.clear();
    }
    m_lastSeq.store(0, std::memory_order_relaxed);

    const QString pipelineDesc = QString(
        "rtspsrc name=src location=\"%1\" protocols=udp latency=0 drop-on-latency=true buffer-mode=none ! "
        "rtph264depay name=depay ! "
        "h264parse ! "
        "%2 name=decoder ! "
        "videoconvert n-threads=0 ! "
        "video/x-raw,format=RGB ! "
        "appsink name=sink sync=false emit-signals=true max-buffers=1 drop=true enable-last-sample=false"
        ).arg(m_url, QString::fromLatin1(decoderName));

    GError *error = nullptr;
    m_pipeline = gst_parse_launch(pipelineDesc.toUtf8().constData(), &error);
    if (!m_pipeline || error) {
        qWarning().noquote() << "[RTSP]" << decoderName << "pipeline creation failed"
                             << (error ? error->message : "");
        if (error) g_error_free(error);
        if (m_pipeline) gst_object_unref(m_pipeline);
        m_pipeline = nullptr;
        return false;
    }

    GstElement *src = gst_bin_get_by_name(GST_BIN(m_pipeline), "src");
    m_sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "sink");
    GstElement *decoder = gst_bin_get_by_name(GST_BIN(m_pipeline), "decoder");
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(decoder), "max-display-delay"))
        g_object_set(decoder, "max-display-delay", 0, nullptr);
    gst_object_unref(decoder);

    g_signal_connect(m_sink, "new-sample", G_CALLBACK(on_new_sample), this);
    g_signal_connect(src, "pad-added", G_CALLBACK(on_pad_added), this);

    GstBus *bus = gst_element_get_bus(m_pipeline);
    const bool started = gst_element_set_state(m_pipeline, GST_STATE_PLAYING)
                         != GST_STATE_CHANGE_FAILURE;
    bool ok = started;
    if (started) {
        qInfo().noquote() << "[RTSP]" << m_url << "decoder" << decoderName;
        emit connected();
    } else {
        qWarning().noquote() << "[RTSP]" << m_url << decoderName << "failed to start";
    }

    while (started && !m_stopRequested) {
        GstMessage *message = gst_bus_timed_pop_filtered(
            bus, 100 * GST_MSECOND,
            GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        if (!message) continue;

        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            GError *pipelineError = nullptr;
            gst_message_parse_error(message, &pipelineError, nullptr);
            qWarning().noquote() << "[RTSP]" << m_url << decoderName
                                 << (pipelineError ? pipelineError->message : "pipeline error");
            if (pipelineError) g_error_free(pipelineError);
            ok = false;
        }
        gst_message_unref(message);
        break;
    }

    gst_element_set_state(m_pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(src);
    gst_object_unref(m_sink);
    gst_object_unref(m_pipeline);
    m_pipeline = nullptr;
    m_sink = nullptr;
    if (started) emit disconnected();
    return ok;
}


GstFlowReturn RtspReceiver::on_new_sample(GstAppSink *sink, gpointer user_data)
{
    RtspReceiver *self = static_cast<RtspReceiver*>(user_data);

    GstSample *sample = gst_app_sink_pull_sample(sink);
    if (!sample)
        return GST_FLOW_OK;

    GstBuffer *buffer = gst_sample_get_buffer(sample);
    GstCaps *caps = gst_sample_get_caps(sample);

    GstStructure *s = gst_caps_get_structure(caps, 0);

    int width = 0;
    int height = 0;

    gst_structure_get_int(s, "width", &width);
    gst_structure_get_int(s, "height", &height);

    GstMapInfo map;

    if (gst_buffer_map(buffer, &map, GST_MAP_READ)) {
        QImage img(
            map.data,
            width,
            height,
            width * 3,
            QImage::Format_RGB888
            );

        quint64 frameTime = self->m_lastSeq.load(std::memory_order_relaxed);
        const GstClockTime framePts = GST_BUFFER_PTS(buffer);
        if (GST_CLOCK_TIME_IS_VALID(framePts)) {
            QMutexLocker locker(&self->m_timestampMutex);
            auto timestampIt = self->m_rtpTimestampByPts.find(framePts);
            if (timestampIt != self->m_rtpTimestampByPts.end()) {
                frameTime = timestampIt.value();
                while (!self->m_rtpTimestampByPts.isEmpty()
                       && self->m_rtpTimestampByPts.firstKey() <= framePts) {
                    self->m_rtpTimestampByPts.erase(self->m_rtpTimestampByPts.begin());
                }
            }
        }
        const quint64 frameIndex = self->m_decodedFrameIndex.fetch_add(
            1, std::memory_order_relaxed);

        QImage ownedFrame = img.copy();

        // Unlike frameReady, this signal is deliberately not coalesced: while a
        // recorder is connected, every decoded RGB frame must reach it.
        emit self->frameDecoded(frameIndex, frameTime, ownedFrame);

        bool scheduleDelivery = false;
        {
            QMutexLocker locker(&self->m_frameMutex);
            // The GStreamer buffer becomes invalid after this callback, therefore
            // exactly one deep copy is necessary.  Replace an older, undisplayed
            // frame instead of growing Qt's queued-signal backlog.
            self->m_latestFrame = ownedFrame;
            self->m_latestFrameTime = frameTime;
            if (!self->m_deliveryScheduled) {
                self->m_deliveryScheduled = true;
                scheduleDelivery = true;
            }
        }
        if (scheduleDelivery) {
            // setUrl runs on the GUI thread only after this worker has stopped.
            // A delivery still in the GUI queue belongs to the old session.
            QMetaObject::invokeMethod(self, [self, generation = self->m_streamGeneration]() {
                if (generation == self->m_streamGeneration) self->deliverLatestFrame();
            }, Qt::QueuedConnection);
        }
//        qDebug()<<"frameFrame "<<self->m_lastSeq<<img.size();
        gst_buffer_unmap(buffer, &map);
    }

    gst_sample_unref(sample);

//    qDebug() << "Frame get processing 0:" <<  QString::number( getTimeNs(0)/1000000000.0,'d',3)<<" s";

    return GST_FLOW_OK;
}

void RtspReceiver::deliverLatestFrame()
{
    QImage image;
    quint64 time = 0;
    {
        QMutexLocker locker(&m_frameMutex);
        image = m_latestFrame;
        time = m_latestFrameTime;
        m_deliveryScheduled = false;
    }
    if (!m_stopRequested && !image.isNull())
        emit frameReady(time, image);
}

void RtspReceiver::on_pad_added(
    GstElement *src,
    GstPad *pad,
    gpointer user_data)
{
    RtspReceiver *self = static_cast<RtspReceiver*>(user_data);

    qDebug() << "pad-added";

    gst_pad_add_probe(
        pad,
        GST_PAD_PROBE_TYPE_BUFFER,
        on_rtp_probe,
        self,
        nullptr
    );

    GstElement *depay = gst_bin_get_by_name(GST_BIN(self->m_pipeline), "depay");
    GstPad *sinkpad = gst_element_get_static_pad(depay, "sink");

    if (!gst_pad_is_linked(sinkpad))
        gst_pad_link(pad, sinkpad);

    gst_object_unref(sinkpad);
    gst_object_unref(depay);
}



GstPadProbeReturn RtspReceiver::on_rtp_probe(
    GstPad *pad,
    GstPadProbeInfo *info,
    gpointer user_data)
{
    RtspReceiver *self = static_cast<RtspReceiver*>(user_data);

    GstBuffer *buffer = gst_pad_probe_info_get_buffer(info);
    if (!buffer)
        return GST_PAD_PROBE_OK;
    GstClockTime pts = GST_BUFFER_PTS(buffer);

    GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;

    if (!gst_rtp_buffer_map(buffer, GST_MAP_READ, &rtp))
        return GST_PAD_PROBE_OK;

    guint16 seq = gst_rtp_buffer_get_seq(&rtp);
    quint64 ts  = gst_rtp_buffer_get_timestamp(&rtp);
    quint32 ssrc = gst_rtp_buffer_get_ssrc(&rtp);
    gboolean marker = gst_rtp_buffer_get_marker(&rtp);


    gst_rtp_buffer_unmap(&rtp);
    self->m_lastSeq.store(ts, std::memory_order_relaxed);

    if (marker && GST_CLOCK_TIME_IS_VALID(pts)) {
        QMutexLocker locker(&self->m_timestampMutex);
        self->m_rtpTimestampByPts.insert(pts, ts);
        while (self->m_rtpTimestampByPts.size() > 240)
            self->m_rtpTimestampByPts.erase(self->m_rtpTimestampByPts.begin());
    }

    //if(marker)qDebug() << "RTP" << "seq =" << seq<< "ts =" << ts << "ssrc =" << ssrc<< "marker =" << marker;

//    if(marker && self->m_url.split('/').last()=="rgb")getTimeNs(0);
    return GST_PAD_PROBE_OK;
}
