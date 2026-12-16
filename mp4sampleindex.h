#pragma once
#include <QFile>
#include <QString>
#include <QVector>
#include <QtEndian>
#include <limits>
#include <stdexcept>
#include <utility>

// Original container sample order, including samples qtdemux clips at segment
// stop. These indices refer to the recorder sidecar, not decoder output order.
struct Mp4SampleIndex {
    QVector<qint64> pts;
    qint64 timescale = 0;
    bool zeroDurationTail = false;
};

namespace mp4_sample_index_detail {
struct Box { qint64 payload = 0, end = 0; QByteArray type; };

class Reader {
public:
    explicit Reader(QFile &source) : file(source) {}

    QByteArray bytes(qint64 at, qint64 size, qint64 end) {
        if (at < 0 || size < 0 || at > end || size > end - at || !file.seek(at))
            fail("MP4 metadata extends beyond its box");
        const QByteArray data = file.read(size);
        if (data.size() != size) fail("Truncated MP4 metadata");
        return data;
    }
    quint32 u32(qint64 at, qint64 end) {
        const auto data = bytes(at, 4, end);
        return qFromBigEndian<quint32>(data.constData());
    }
    quint64 u64(qint64 at, qint64 end) {
        const auto data = bytes(at, 8, end);
        return qFromBigEndian<quint64>(data.constData());
    }
    QVector<Box> children(qint64 begin, qint64 end) {
        QVector<Box> result;
        for (qint64 offset = begin; offset < end;) {
            const auto header = bytes(offset, 8, end);
            quint64 size = qFromBigEndian<quint32>(header.constData());
            qint64 headerSize = 8;
            if (size == 1) { size = u64(offset + 8, end); headerSize = 16; }
            else if (size == 0) size = quint64(end - offset);
            if (size < quint64(headerSize) || size > quint64(end - offset))
                fail("Invalid MP4 box size");
            result.append({offset + headerSize, offset + qint64(size), header.mid(4, 4)});
            offset += qint64(size);
        }
        return result;
    }
    Box child(const Box &parent, const char *type, bool required = true) {
        Box found;
        for (const auto &box : children(parent.payload, parent.end)) {
            if (box.type != type) continue;
            if (!found.type.isEmpty()) fail("Duplicate MP4 sample metadata box");
            found = box;
        }
        if (required && found.type.isEmpty()) fail("Missing MP4 sample metadata box");
        return found;
    }
    static void fail(const char *message) { throw std::runtime_error(message); }
private:
    QFile &file;
};

inline qint64 add(qint64 a, qint64 b) {
    const auto max = std::numeric_limits<qint64>::max();
    const auto min = std::numeric_limits<qint64>::min();
    if ((b > 0 && a > max - b) || (b < 0 && a < min - b))
        Reader::fail("MP4 sample timestamp overflow");
    return a + b;
}

inline qint64 nanoseconds(qint64 value, qint64 scale) {
    constexpr qint64 second = 1000000000;
    const qint64 whole = value / scale;
    if (whole > std::numeric_limits<qint64>::max() / second ||
        whole < std::numeric_limits<qint64>::min() / second)
        Reader::fail("MP4 sample time exceeds nanosecond range");
    // scale is uint32, so the remainder multiplication fits int64.
    return add(whole * second, (value % scale) * second / scale);
}

inline void parse(Reader &read, const Box &track, Mp4SampleIndex &result) {
    const Box media = read.child(track, "mdia");
    const Box header = read.child(media, "mdhd");
    const quint32 version = read.u32(header.payload, header.end) >> 24;
    if (version > 1) Reader::fail("Unsupported MP4 media-header version");
    result.timescale = read.u32(header.payload + (version ? 20 : 12), header.end);
    if (!result.timescale) Reader::fail("Invalid MP4 media timescale");
    const Box table = read.child(read.child(media, "minf"), "stbl");
    const Box sizes = read.child(table, "stsz");
    if (read.u32(sizes.payload, sizes.end) >> 24)
        Reader::fail("Unsupported MP4 sample-size version");
    const quint32 fixedSize = read.u32(sizes.payload + 4, sizes.end);
    const quint32 sampleCount = read.u32(sizes.payload + 8, sizes.end);
    if (!sampleCount || sampleCount > 10000000)
        Reader::fail("Invalid or excessive MP4 video sample count");
    if (!fixedSize && quint64(sampleCount) * 4 > quint64(sizes.end - sizes.payload - 12))
        Reader::fail("Truncated MP4 sample-size table");

    const Box timing = read.child(table, "stts");
    if (read.u32(timing.payload, timing.end) >> 24)
        Reader::fail("Unsupported MP4 decoding-time version");
    const quint32 entryCount = read.u32(timing.payload + 4, timing.end);
    if (quint64(entryCount) * 8 > quint64(timing.end - timing.payload - 8))
        Reader::fail("Truncated MP4 decoding-time table");
    result.pts.reserve(sampleCount);
    qint64 timestamp = 0;
    for (quint32 i = 0; i < entryCount; ++i) {
        const qint64 entry = timing.payload + 8 + qint64(i) * 8;
        const quint32 count = read.u32(entry, timing.end);
        const quint32 delta = read.u32(entry + 4, timing.end);
        if (!count || count > sampleCount - quint32(result.pts.size()))
            Reader::fail("MP4 decoding-time and sample-size counts differ");
        for (quint32 n = 0; n < count; ++n) {
            result.pts.append(timestamp);
            timestamp = add(timestamp, delta);
        }
        if (i + 1 == entryCount) result.zeroDurationTail = delta == 0;
    }
    if (result.pts.size() != sampleCount)
        Reader::fail("MP4 decoding-time and sample-size counts differ");

    const Box composition = read.child(table, "ctts", false);
    if (!composition.type.isEmpty()) {
        const quint32 compositionVersion = read.u32(composition.payload, composition.end) >> 24;
        if (compositionVersion > 1) Reader::fail("Unsupported MP4 composition-time version");
        const quint32 entries = read.u32(composition.payload + 4, composition.end);
        if (quint64(entries) * 8 > quint64(composition.end - composition.payload - 8))
            Reader::fail("Truncated MP4 composition-time table");
        quint32 sample = 0;
        for (quint32 i = 0; i < entries; ++i) {
            const qint64 entry = composition.payload + 8 + qint64(i) * 8;
            const quint32 count = read.u32(entry, composition.end);
            const quint32 raw = read.u32(entry + 4, composition.end);
            const qint64 offset = compositionVersion ? qint64(qint32(raw)) : qint64(raw);
            if (!count || count > sampleCount - sample)
                Reader::fail("MP4 composition-time and sample-size counts differ");
            for (quint32 n = 0; n < count; ++n, ++sample)
                result.pts[sample] = add(result.pts[sample], offset);
        }
        if (sample != sampleCount) Reader::fail("Incomplete MP4 composition-time table");
    }

    qint64 mediaTime = 0;
    const Box edits = read.child(track, "edts", false);
    if (!edits.type.isEmpty()) {
        const Box list = read.child(edits, "elst");
        const quint32 editVersion = read.u32(list.payload, list.end) >> 24;
        if (editVersion > 1 || read.u32(list.payload + 4, list.end) != 1)
            Reader::fail("Complex MP4 edit lists cannot be mapped reliably");
        const qint64 entry = list.payload + 8;
        mediaTime = editVersion ? qint64(read.u64(entry + 8, list.end))
                                : qint64(qint32(read.u32(entry + 4, list.end)));
        const qint64 ratePosition = entry + (editVersion ? 16 : 8);
        if (mediaTime < 0 || read.u32(ratePosition, list.end) != 0x00010000)
            Reader::fail("Empty or rate-changing MP4 edits cannot be mapped reliably");
    }
    for (auto &pts : result.pts) pts = nanoseconds(add(pts, -mediaTime), result.timescale);
}
} // namespace mp4_sample_index_detail

inline bool readMp4SampleIndex(const QString &path, Mp4SampleIndex *output, QString *error) {
    if (error) error->clear();
    if (!output) { if (error) *error = QStringLiteral("Missing MP4 sample-index output"); return false; }
    *output = {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { if (error) *error = file.errorString(); return false; }
    try {
        using namespace mp4_sample_index_detail;
        Reader read(file);
        const Box movie = read.child({0, file.size(), {}}, "moov");
        Box video;
        for (const auto &track : read.children(movie.payload, movie.end)) {
            if (track.type != "trak") continue;
            const Box media = read.child(track, "mdia");
            const Box handler = read.child(media, "hdlr");
            if (read.bytes(handler.payload + 8, 4, handler.end) != "vide") continue;
            if (!video.type.isEmpty()) Reader::fail("Multiple MP4 video tracks are ambiguous");
            video = track;
        }
        if (video.type.isEmpty()) Reader::fail("No MP4 video track found");
        Mp4SampleIndex result;
        parse(read, video, result);
        *output = std::move(result);
        return true;
    } catch (const std::exception &failure) {
        if (error) *error = QString::fromUtf8(failure.what());
        return false;
    }
}
