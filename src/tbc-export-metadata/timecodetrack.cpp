/******************************************************************************
 * timecodetrack.cpp
 * tbc-export-metadata - Export ld-decode metadata into other formats
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "timecodetrack.h"

#include <QDebug>
#include <QFile>
#include <QTextStream>
#include <QtEndian>

#include "tbc/logging.h"
#include "timecodestream.h"

// The frames of the ranges (0-based, in the order they are joined), kept to
// the frames the TBC has
static QVector<qint32> framesOfRanges(const TimecodeStream &stream, const QVector<QPair<qint32, qint32>> &ranges)
{
    const qint32 frameTotal = static_cast<qint32>(stream.frames().size());
    QVector<qint32> frames;
    for (const QPair<qint32, qint32> &range : ranges.isEmpty() ? QVector<QPair<qint32, qint32>>{{1, frameTotal}} : ranges) {
        for (qint32 frame = qMax<qint32>(1, range.first); frame <= qMin(frameTotal, range.second); ++frame) {
            frames.append(frame - 1);
        }
    }
    return frames;
}

bool writeTimecodeMov(const TbcMetaData &metaData,
                      const QString &fileName,
                      const QVector<QPair<qint32, qint32>> &ranges)
{
    const TimecodeStream stream = TimecodeStream::fromVitc(metaData);
    const QVector<qint32> frames = framesOfRanges(stream, ranges);
    if (!stream.hasTimecode() || frames.isEmpty()) {
        QFile::remove(fileName);
        qInfo() << "No usable VITC timecode in the export range; no timecode track written";
        return true;
    }

    // One sample per stretch of consecutive frames that lies in one run: the
    // frame count of its first frame, lasting as long as the stretch
    const bool is30 = stream.frameRate() == 30;
    const quint32 timescale = is30 ? 30000 : 25;
    const quint32 frameDuration = is30 ? 1001 : 1;
    const bool dropFrame = stream.frames()[frames.first()].timecode.dropFrame;
    QByteArray samples;
    QByteArray sampleDurations;
    quint32 sampleTotal = 0;
    const auto be32 = [](QByteArray &to, quint32 value) {
        const quint32 big = qToBigEndian(value);
        to.append(reinterpret_cast<const char *>(&big), 4);
    };
    for (qsizetype position = 0; position < frames.size();) {
        const TimecodeStream::Frame &entry = stream.frames()[frames[position]];
        qsizetype next = position + 1;
        while (next < frames.size() && frames[next] == frames[next - 1] + 1
               && stream.frames()[frames[next]].run == entry.run) {
            ++next;
        }
        be32(samples, static_cast<quint32>(qMax(0, TimecodeStream::toFrameCount(entry.timecode, stream.frameRate()))));
        be32(sampleDurations, 1);
        be32(sampleDurations, static_cast<quint32>(next - position) * frameDuration);
        ++sampleTotal;
        position = next;
    }
    const quint32 duration = static_cast<quint32>(frames.size()) * frameDuration;

    // QuickTime File Format: a box is its size, its type, then its content
    const auto box = [&be32](const char *type, const QByteArray &content) {
        QByteArray out;
        be32(out, static_cast<quint32>(content.size()) + 8);
        return out + QByteArray(type, 4) + content;
    };
    const auto words = [&be32](std::initializer_list<quint32> values) {
        QByteArray out;
        for (const quint32 value : values) {
            be32(out, value);
        }
        return out;
    };
    const QByteArray matrix = words({0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000});

    const QByteArray fileType = box("ftyp", QByteArray("qt  ", 4) + words({0x200}) + QByteArray("qt  ", 4));
    const QByteArray mediaData = box("mdat", samples);

    // Sample description: drop-frame flag (1) and 24-hour wrap (2), the
    // time scale, the duration of a frame, and the frames counted per second
    QByteArray description = words({34}) + QByteArray("tmcd", 4) + QByteArray(6, '\0') + QByteArray("\0\1", 2)
                             + words({0, (dropFrame ? 1u : 0u) | 2u, timescale, frameDuration});
    description.append(static_cast<char>(stream.frameRate()));
    description.append('\0');

    const QByteArray sampleTable = box("stbl",
        box("stsd", words({0, 1}) + description)
        + box("stts", words({0, sampleTotal}) + sampleDurations)
        + box("stsc", words({0, 1, 1, sampleTotal, 1}))
        + box("stsz", words({0, 4, sampleTotal}))
        + box("stco", words({0, 1, static_cast<quint32>(fileType.size()) + 8})));
    const QByteArray timecodeInfo = box("tmcd",
        box("tcmi", words({0, 0, 0x000c0000}) + QByteArray(6, '\0') + QByteArray(6, '\xff')
                    + QByteArray("\5Arial", 6)));
    const QByteArray mediaInfo = box("minf",
        box("gmhd", box("gmin", words({0, 0x00408000, 0x80008000, 0})) + timecodeInfo)
        + box("dinf", box("dref", words({0, 1}) + box("alis", words({1}))))
        + sampleTable);
    const QByteArray media = box("mdia",
        box("mdhd", words({0, 0, 0, timescale, duration, 0}))
        + box("hdlr", words({0}) + QByteArray("mhlrtmcd", 8) + QByteArray(12, '\0') + QByteArray("\10TimeCode", 9))
        + mediaInfo);
    const QByteArray track = box("trak",
        box("tkhd", words({0x0000000f, 0, 0, 1, 0, duration, 0, 0, 0, 0}) + matrix + words({0, 0}))
        + media);
    const QByteArray movie = box("moov",
        box("mvhd", words({0, 0, 0, timescale, duration, 0x10000, 0x01000000, 0, 0}) + matrix
                    + QByteArray(24, '\0') + words({2}))
        + track);

    QFile file(fileName);
    if (!file.open(QFile::WriteOnly)
        || file.write(fileType + mediaData + movie) < 0) {
        tbcDebug(QStringLiteral("writeTimecodeMov: Could not write the output file"));
        return false;
    }
    file.close();

    qInfo().noquote() << QStringLiteral("Timecode track: %1 frames from %2 in %3 run(s)")
                             .arg(frames.size())
                             .arg(stream.timecodeAt(frames.first()).toString())
                             .arg(sampleTotal);
    return true;
}

bool writeTimecodeSrt(const TbcMetaData &metaData,
                      const QString &fileName,
                      const QVector<QPair<qint32, qint32>> &ranges)
{
    const TimecodeStream stream = TimecodeStream::fromVitc(metaData);
    const QVector<qint32> frames = framesOfRanges(stream, ranges);
    if (!stream.hasTimecode() || frames.isEmpty()) {
        QFile::remove(fileName);
        qInfo() << "No usable VITC timecode in the export range; no timecode track written";
        return true;
    }

    QFile file(fileName);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        tbcDebug(QStringLiteral("writeTimecodeSrt: Could not open file for output"));
        return false;
    }
    QTextStream out(&file);

    // A cue starts where its frame does, to the millisecond a Matroska muxer
    // gives the frame itself (nearest, never an exact half)
    const qint64 rateNum = stream.frameRate() == 30 ? 30000 : 25;
    const qint64 rateDen = stream.frameRate() == 30 ? 1001 : 1;
    const auto cueTime = [rateNum, rateDen](qint64 frame) {
        const qint64 ms = ((2 * frame * 1000 * rateDen) + rateNum) / (2 * rateNum);
        return QStringLiteral("%1:%2:%3,%4")
            .arg(ms / 3600000, 2, 10, QLatin1Char('0'))
            .arg((ms / 60000) % 60, 2, 10, QLatin1Char('0'))
            .arg((ms / 1000) % 60, 2, 10, QLatin1Char('0'))
            .arg(ms % 1000, 3, 10, QLatin1Char('0'));
    };
    for (qsizetype position = 0; position < frames.size(); ++position) {
        out << (position + 1) << '\n'
            << cueTime(position) << " --> " << cueTime(position + 1) << '\n'
            << stream.frames()[frames[position]].timecode.toString() << "\n\n";
    }
    file.close();
    return true;
}
