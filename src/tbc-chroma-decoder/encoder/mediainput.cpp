/************************************************************************

    mediainput.cpp

    tbc-chroma-encoder - Composite video encoder
    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-chroma-encoder is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.

************************************************************************/

/*
    References:

    [BT.601] "Studio encoding parameters of digital television for standard
    4:3 and wide-screen 16:9 aspect ratios", Rec. ITU-R BT.601-7.

    [ITU] "Time and control code standards, for production applications in
    order to facilitate the international exchange of television programmes on
    magnetic tapes", Rec. ITU-R BR.780-2.

    [CTA] "Line 21 Data Services", ANSI/CTA-608-E S-2019.

    [A53] "ATSC Digital Television Standard: Part 4 - MPEG-2 Video System
    Characteristics", A/53 Part 4:2009, section 6.2.3 (cc_data).

    [DV] "Recording - Helical-scan digital video cassette recording system
    using 6,35 mm magnetic tape for consumer use (525-60, 625-50, 1125-60 and
    1250-50 systems)", IEC 61834-4 (pack headers; the time code pack is 0x13).
*/

#include "mediainput.h"

#include "tbc/logging.h"
#include "vbigenerator.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <map>

namespace {

// Frame rates, compared with a tolerance that tells 29.97 from 30
bool isRate(double rate, double nominal)
{
    return std::abs(rate - nominal) < nominal * 0.0005;
}

// A rational from ffprobe ("30000/1001", "8:9"), or 0 if absent or invalid
double parseRatio(const QString &text)
{
    const QStringList parts = text.split(QRegularExpression(QStringLiteral("[/:]")));
    if (parts.size() != 2) {
        return 0.0;
    }
    const double num = parts[0].toDouble();
    const double den = parts[1].toDouble();
    return (num > 0.0 && den > 0.0) ? num / den : 0.0;
}

// Frames per 24 hours at a nominal rate (30 or 25), dropping frames or not
qint64 framesPerDay(qint32 nominalRate, bool dropFrame)
{
    // Drop frame skips frame numbers 0 and 1 at the start of every minute
    // except each tenth [ITU 5.2.2.1 (via SMPTE 12M)]
    return dropFrame ? (24LL * 107892) : (24LL * 3600 * nominalRate);
}

// Frame number of a time address (frames since 00:00:00:00)
qint64 timecodeToFrame(qint32 hours, qint32 minutes, qint32 seconds, qint32 frames,
                       qint32 nominalRate, bool dropFrame)
{
    const qint64 totalMinutes = (60LL * hours) + minutes;
    qint64 frame = (((totalMinutes * 60) + seconds) * nominalRate) + frames;
    if (dropFrame) {
        frame -= 2 * (totalMinutes - (totalMinutes / 10));
    }
    return frame;
}

// Time address of a frame number
void frameToTimecode(qint64 frame, qint32 nominalRate, bool dropFrame,
                     qint32 &hours, qint32 &minutes, qint32 &seconds, qint32 &frames)
{
    frame %= framesPerDay(nominalRate, dropFrame);
    if (frame < 0) {
        frame += framesPerDay(nominalRate, dropFrame);
    }
    if (dropFrame) {
        // Put back the frame numbers skipped by each minute so far
        const qint64 tenMinutes = frame / 17982;
        const qint64 remainder = frame % 17982;
        frame += 18 * tenMinutes;
        if (remainder > 2) {
            frame += 2 * ((remainder - 2) / 1798);
        }
    }
    frames = static_cast<qint32>(frame % nominalRate);
    seconds = static_cast<qint32>((frame / nominalRate) % 60);
    minutes = static_cast<qint32>((frame / (nominalRate * 60LL)) % 60);
    hours = static_cast<qint32>(frame / (nominalRate * 3600LL));
}

// Read HH:MM:SS:FF, where ';' (or '.' or ',') before FF marks drop frame
bool parseTimecode(const QString &text, qint32 &hours, qint32 &minutes, qint32 &seconds, qint32 &frames,
                   bool &dropFrame)
{
    static const QRegularExpression pattern(QStringLiteral("^\\s*(\\d{1,2}):(\\d{2}):(\\d{2})([:;.,])(\\d{2})\\s*$"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch()) {
        return false;
    }
    hours = match.captured(1).toInt();
    minutes = match.captured(2).toInt();
    seconds = match.captured(3).toInt();
    frames = match.captured(5).toInt();
    dropFrame = match.captured(4) != QStringLiteral(":");
    return hours < 24 && minutes < 60 && seconds < 60;
}

// Bytes from ffprobe's -show_data hex dump: lines of an 8-digit offset, ": ",
// 16 bytes of hex in groups of two padded to 41 characters, then ASCII
QByteArray parseHexDump(const QString &dump)
{
    QByteArray bytes;
    const QStringList lines = dump.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        if (line.size() < 10) {
            continue;
        }
        QString hex = line.mid(10, 41);
        hex.remove(QLatin1Char(' '));
        bytes += QByteArray::fromHex(hex.toLatin1());
    }
    return bytes;
}

// The timecode of a decoded frame from its side data: SMPTE 12M (isGop
// false) or MPEG-2 GOP timecode (isGop true); empty if it has neither
QString frameTimecode(const QJsonObject &frame, bool &isGop)
{
    for (const QJsonValue &sideValue : frame.value(QStringLiteral("side_data_list")).toArray()) {
        const QJsonObject sideData = sideValue.toObject();
        const QJsonArray timecodes = sideData.value(QStringLiteral("timecodes")).toArray();
        if (!timecodes.isEmpty()) {
            isGop = false;
            return timecodes.first().toObject().value(QStringLiteral("value")).toString();
        }
        if (sideData.contains(QStringLiteral("timecode"))) {
            isGop = true;
            return sideData.value(QStringLiteral("timecode")).toString();
        }
    }
    return QString();
}

} // namespace

MediaInput::MediaInput(const Options &_options)
    : options(_options)
{
}

MediaInput::~MediaInput()
{
    if (ffmpeg.state() != QProcess::NotRunning) {
        ffmpeg.kill();
        ffmpeg.waitForFinished(-1);
    }
}

QString MediaInput::findTool(const QString &name)
{
    // The Linux AppImage/tar launchers run the real binary through the bundled
    // loader, so applicationDirPath() is usr/lib there; they export the real
    // bin directory instead. Exports and conversions must use the ffmpeg
    // shipped beside the tools, never one from the host (see AGENTS.md).
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList dirs;
    const QString envBinDir = qEnvironmentVariable("TBC_TOOLS_APP_BIN_DIR");
    if (!envBinDir.isEmpty()) {
        dirs << envBinDir;
    }
    dirs << appDir
         << QDir(appDir).filePath(QStringLiteral("../bin"))
         << QDir(appDir).filePath(QStringLiteral("../MacOS"))
         << QDir(appDir).filePath(QStringLiteral("../Resources/bin"));

#if defined(Q_OS_WIN)
    const QString fileName = name + QStringLiteral(".exe");
#else
    const QString fileName = name;
#endif
    for (const QString &dir : dirs) {
        const QFileInfo candidateInfo(QDir(dir).filePath(fileName));
        if (candidateInfo.isFile() && candidateInfo.isExecutable()) {
            return candidateInfo.absoluteFilePath();
        }
    }

    // Development builds (build/bin) have no bundled ffmpeg: use the Nix
    // shell's
    return QStandardPaths::findExecutable(name);
}

// Run ffprobe and return what it writes to stdout
QByteArray MediaInput::runProbe(const QStringList &arguments, bool &ok) const
{
    QProcess process;
    process.start(ffprobePath, arguments);
    ok = process.waitForStarted(-1) && process.waitForFinished(-1)
         && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!ok) {
        const QString error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        if (!error.isEmpty()) {
            tbcDebugStream() << "MediaInput: ffprobe" << arguments << "failed:" << error;
        }
    }
    return process.readAllStandardOutput();
}

bool MediaInput::probe(bool &notFound)
{
    notFound = false;
    ffprobePath = findTool(QStringLiteral("ffprobe"));
    ffmpegPath = findTool(QStringLiteral("ffmpeg"));
    if (ffprobePath.isEmpty() || ffmpegPath.isEmpty()) {
        notFound = true;
        return false;
    }

    bool ok = false;
    const QByteArray json = runProbe({QStringLiteral("-v"), QStringLiteral("error"),
                                      QStringLiteral("-show_format"), QStringLiteral("-show_streams"),
                                      QStringLiteral("-of"), QStringLiteral("json"), options.fileName}, ok);
    if (!ok) {
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    const QJsonObject format = root.value(QStringLiteral("format")).toObject();
    formatName = format.value(QStringLiteral("format_name")).toString();
    duration = format.value(QStringLiteral("duration")).toString().toDouble();

    QString streamTimecode;
    QString dataTimecode;
    for (const QJsonValue &value : root.value(QStringLiteral("streams")).toArray()) {
        const QJsonObject stream = value.toObject();
        const QString type = stream.value(QStringLiteral("codec_type")).toString();
        const qint32 index = stream.value(QStringLiteral("index")).toInt();
        const QString timecode = stream.value(QStringLiteral("tags")).toObject().value(QStringLiteral("timecode")).toString();
        const bool attachedPicture = stream.value(QStringLiteral("disposition")).toObject()
                                         .value(QStringLiteral("attached_pic")).toInt() != 0;

        if (type == QStringLiteral("video") && !attachedPicture && videoIndex < 0) {
            videoIndex = index;
            codecName = stream.value(QStringLiteral("codec_name")).toString();
            width = stream.value(QStringLiteral("width")).toInt();
            height = stream.value(QStringLiteral("height")).toInt();
            sampleAspect = parseRatio(stream.value(QStringLiteral("sample_aspect_ratio")).toString());
            probedFieldOrder = stream.value(QStringLiteral("field_order")).toString();
            colourSpace = stream.value(QStringLiteral("color_space")).toString();
            decoderDelay = stream.value(QStringLiteral("has_b_frames")).toInt();
            hasA53 = stream.value(QStringLiteral("closed_captions")).toInt() != 0;
            frameCount = stream.value(QStringLiteral("nb_frames")).toString().toLongLong();
            startTime = stream.value(QStringLiteral("start_time")).toString().toDouble();
            const double streamDuration = stream.value(QStringLiteral("duration")).toString().toDouble();
            if (streamDuration > 0.0) {
                duration = streamDuration;
            }

            // In a container, avg_frame_rate is the better guide: interlaced
            // H.264 can give its field rate as r_frame_rate, and soft
            // telecined or variable-rate video averages below it. A raw
            // elementary stream has no timestamps to average, and ffprobe
            // reports the demuxer's default (25/1) there, or nonsense for
            // raw DV (60000/1); its r_frame_rate comes from the bitstream.
            static const QStringList rawFormats {
                QStringLiteral("mpegvideo"), QStringLiteral("mpeg1video"), QStringLiteral("h264"), QStringLiteral("hevc"),
                QStringLiteral("vvc"), QStringLiteral("m4v"), QStringLiteral("vc1"), QStringLiteral("cavsvideo"),
                QStringLiteral("avs2"), QStringLiteral("avs3"), QStringLiteral("dirac"), QStringLiteral("obu"),
                QStringLiteral("mjpeg"), QStringLiteral("dv"),
            };
            bool rawStream = false;
            for (const QString &name : formatName.split(QLatin1Char(','))) {
                rawStream = rawStream || rawFormats.contains(name);
            }
            const double averageRate = parseRatio(stream.value(QStringLiteral("avg_frame_rate")).toString());
            const double baseRate = parseRatio(stream.value(QStringLiteral("r_frame_rate")).toString());
            const bool averagePlausible = averageRate >= 1.0 && averageRate <= 121.0;
            sourceRate = ((averagePlausible && !rawStream) || baseRate <= 0.0) ? averageRate : baseRate;
            streamTimecode = timecode;
        } else if (type == QStringLiteral("data") && dataTimecode.isEmpty()) {
            // A QuickTime/MP4 tmcd track
            dataTimecode = timecode;
        } else if (type == QStringLiteral("subtitle") && c608Index < 0
                   && stream.value(QStringLiteral("codec_name")).toString() == QStringLiteral("eia_608")) {
            c608Index = index;
        }
    }

    if (videoIndex < 0 || width <= 0 || height <= 0 || sourceRate <= 0.0) {
        return false;
    }

    // Decode the first frames for what only frames carry: per-frame timecode
    // (SMPTE 12M, MPEG-2 GOP), A/53 captions (ffprobe's closed_captions flag
    // stays 0 unless it decodes), and the time of the first frame, which
    // caption packets are timed against
    bool scanned = false;
    const QJsonArray firstFrames = probeFrames(QStringLiteral("%+#60"), scanned);
    for (qint32 i = 0; i < firstFrames.size(); i++) {
        const QJsonObject frame = firstFrames[i].toObject();
        bool timed = false;
        const double frameTime = frame.value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble(&timed);
        if (i == 0 && timed) {
            firstFrameTime = frameTime;
        }
        if (firstFrameTimecode.isEmpty()) {
            firstFrameTimecode = frameTimecode(frame, firstTimecodeIsGop);
            firstTimecodeIndex = i;
        }
        for (const QJsonValue &sideValue : frame.value(QStringLiteral("side_data_list")).toArray()) {
            hasA53 = hasA53 || sideValue.toObject().value(QStringLiteral("side_data_type")).toString()
                                   == QStringLiteral("ATSC A53 Part 4 Closed Captions");
        }
    }
    // ffmpeg's MPEG-1/2 decoder gives a GOP's timecode to the frame it
    // outputs while reading the GOP header. Unless the stream is low delay,
    // that output is a frame behind (has_b_frames), so a GOP timecode lands
    // on the frame before its GOP's first. The first GOP's waits for the
    // first output instead, unless the next frame's GOP header replaces it
    // before then (intra-only video with a GOP on every frame). The next GOP
    // timecode tells which: it belongs <delay> frames after the frame it is
    // on, so it is that much further on from a first timecode that was kept.
    firstGopReplaced = false;
    if (firstTimecodeIsGop && decoderDelay > 0 && firstTimecodeIndex == 0) {
        const qint32 countRate = static_cast<qint32>(std::max<long>(1, std::lround(sourceRate)));
        qint32 hours, minutes, seconds, frames;
        bool dropFrame, nextDropFrame;
        if (parseTimecode(firstFrameTimecode, hours, minutes, seconds, frames, dropFrame)) {
            dropFrame = dropFrame && countRate == 30;
            const qint64 first = timecodeToFrame(hours, minutes, seconds, frames, countRate, dropFrame);
            for (qint32 i = 1; i < firstFrames.size(); i++) {
                bool gop = false;
                if (parseTimecode(frameTimecode(firstFrames[i].toObject(), gop), hours, minutes, seconds, frames, nextDropFrame)) {
                    firstGopReplaced = gop && timecodeToFrame(hours, minutes, seconds, frames, countRate, dropFrame) - first == i;
                    break;
                }
            }
        }
    }
    if (firstTimecodeIsGop && (firstTimecodeIndex > 0 || firstGopReplaced)) {
        firstTimecodeIndex += decoderDelay;
    }

    // Where the starting timecode comes from, best first
    const QString formatTimecode = format.value(QStringLiteral("tags")).toObject().value(QStringLiteral("timecode")).toString();
    if (!streamTimecode.isEmpty()) {
        timecodeTag = streamTimecode;
        timecodeTagOrigin = QStringLiteral("video stream timecode tag");
    } else if (!dataTimecode.isEmpty()) {
        timecodeTag = dataTimecode;
        timecodeTagOrigin = QStringLiteral("timecode track");
    } else if (!formatTimecode.isEmpty()) {
        timecodeTag = formatTimecode;
        timecodeTagOrigin = QStringLiteral("container timecode tag");
    }

    // Choose the video system by frame rate: 25/50 Hz material is PAL, the
    // 30/60 Hz family and film rates (telecined) NTSC; for anything else,
    // whichever rate is closer
    if (options.systemAuto) {
        double fieldRate = sourceRate;
        if (fieldRate < 40.0) {
            fieldRate *= 2.0;
        }
        videoSystem = std::abs(fieldRate - 50.0) < std::abs(fieldRate - 59.94) ? PAL : NTSC;
        if (isRate(sourceRate, 24.0) || isRate(sourceRate, 24000.0 / 1001.0)) {
            videoSystem = NTSC;
        }
    } else {
        videoSystem = options.system;
    }

    return true;
}

VideoSystem MediaInput::system() const
{
    return videoSystem;
}

void MediaInput::plan(const Encoder &encoder)
{
    const TbcMetaData::VideoParameters &parameters = encoder.parameters();
    const bool is525 = (videoSystem == NTSC);
    outputRate = is525 ? 30000.0 / 1001.0 : 25.0;

    // --- Field order of the source ---
    // ffprobe's tt/bb say which field comes first in time; tb/bt mean it is
    // displayed in the opposite order to coding, first-displayed first
    const bool sdHeight525 = (height == 480 || height == 486 || height == 512);
    const bool sdHeight576 = (height == 576 || height == 608);
    if (options.fieldOrder != QStringLiteral("auto")) {
        sourceFieldOrder = options.fieldOrder;
    } else if (probedFieldOrder == QStringLiteral("tt") || probedFieldOrder == QStringLiteral("bt")) {
        sourceFieldOrder = QStringLiteral("tff");
    } else if (probedFieldOrder == QStringLiteral("bb") || probedFieldOrder == QStringLiteral("tb")) {
        sourceFieldOrder = QStringLiteral("bff");
    } else if (probedFieldOrder == QStringLiteral("progressive")) {
        sourceFieldOrder = QStringLiteral("progressive");
    } else if (codecName == QStringLiteral("dvvideo")) {
        // DV is bottom field first in both systems
        sourceFieldOrder = QStringLiteral("bff");
    } else if ((width == 720 || width == 704) && (sdHeight525 || sdHeight576)) {
        // Unflagged SD video: the usual order for its system
        sourceFieldOrder = sdHeight525 ? QStringLiteral("bff") : QStringLiteral("tff");
    } else {
        sourceFieldOrder = QStringLiteral("progressive");
    }
    const bool interlaced = sourceFieldOrder != QStringLiteral("progressive");

    // --- Frame rate ---
    // Same rate: frame for frame. Double rate progressive: each frame becomes
    // a field. 23.976 Hz film: 2:3 pulldown for NTSC, played 4% fast for PAL.
    // Integer 24/30/60 Hz: played 0.1% slow, as on video. Anything else:
    // fields resampled to the output field rate.
    QStringList rateFilters;
    QString rateMode;
    frameExact = false;
    timeScale = 1.0;
    if (is525 && isRate(sourceRate, 30000.0 / 1001.0)) {
        rateMode = QStringLiteral("none");
        frameExact = true;
    } else if (is525 && isRate(sourceRate, 30.0)) {
        rateMode = QStringLiteral("none");
        timeScale = 1001.0 / 1000.0;
        frameExact = true;
        rateConversion = QStringLiteral("30 Hz played at 29.97 Hz");
    } else if (is525 && (isRate(sourceRate, 60000.0 / 1001.0) || isRate(sourceRate, 60.0))) {
        rateMode = QStringLiteral("interlace");
        timeScale = isRate(sourceRate, 60.0) ? 1001.0 / 1000.0 : 1.0;
        rateConversion = QStringLiteral("each frame of %1 Hz progressive video becomes a field").arg(sourceRate, 0, 'f', 2);
    } else if (is525 && (isRate(sourceRate, 24000.0 / 1001.0) || isRate(sourceRate, 24.0))) {
        rateMode = QStringLiteral("telecine");
        timeScale = isRate(sourceRate, 24.0) ? 1001.0 / 1000.0 : 1.0;
        rateConversion = QStringLiteral("2:3 pulldown from %1 Hz").arg(sourceRate, 0, 'f', 3);
    } else if (!is525 && isRate(sourceRate, 25.0)) {
        rateMode = QStringLiteral("none");
        frameExact = true;
    } else if (!is525 && isRate(sourceRate, 50.0)) {
        rateMode = QStringLiteral("interlace");
        rateConversion = QStringLiteral("each frame of 50 Hz progressive video becomes a field");
    } else if (!is525 && (isRate(sourceRate, 24000.0 / 1001.0) || isRate(sourceRate, 24.0))) {
        rateMode = QStringLiteral("none");
        timeScale = sourceRate / 25.0;
        frameExact = true;
        rateConversion = QStringLiteral("%1 Hz film played at 25 Hz").arg(sourceRate, 0, 'f', 3);
    } else {
        rateMode = QStringLiteral("resample");
        rateConversion = QStringLiteral("%1 Hz resampled to %2 fields a second")
                             .arg(sourceRate, 0, 'f', 3).arg(2.0 * outputRate, 0, 'f', 2);
    }
    if (rateConversion.isEmpty()) {
        rateConversion = QStringLiteral("none (frame for frame)");
    }
    if (timeScale != 1.0) {
        rateFilters << QStringLiteral("setpts=PTS*%1").arg(timeScale, 0, 'f', 10);
    }

    // --- Picture geometry ---
    // 4fSC samples per 13.5 MHz sample, and where the Rec. 601 digital active
    // line starts: 122 (525-line) or 132 (625-line) samples after 0H [BT.601]
    const double scale601 = parameters.sampleRate / 13.5e6;
    const double zeroH = encoder.zeroHPosition();
    const double start601 = zeroH + ((is525 ? 122.0 : 132.0) * scale601);
    const qint32 rasterLeft = encoder.rasterLeft();
    const qint32 rasterWidth = encoder.rasterWidth();

    // SD video of the output system is placed sample-exact by Rec. 601
    // timing; D10 (IMX) frames carry 26 (525) or 32 (625) VBI lines above
    // the picture, which tbc-video-export pads in black
    qint32 pictureHeight = height;
    qint32 cropTop = 0;
    const bool d10 = width == 720 && ((is525 && height == 512) || (!is525 && height == 608));
    if (d10) {
        cropTop = is525 ? 26 : 32;
        pictureHeight = height - cropTop;
    }
    const double displayAspect = (sampleAspect > 0.0 ? sampleAspect : 1.0) * width / std::max(1, pictureHeight);
    bool sd601 = (width == 720 || width == 704)
                 && ((is525 && (pictureHeight == 480 || pictureHeight == 486)) || (!is525 && pictureHeight == 576));
    // An SD frame without a sample aspect ratio is 4:3
    const double sourceAspect = (sd601 && sampleAspect <= 0.0) ? 4.0 / 3.0 : displayAspect;
    const bool sourceIsWide = sourceAspect > 1.5;
    if (sd601 && sourceIsWide && (options.aspect == QStringLiteral("fit") || options.aspect == QStringLiteral("crop"))) {
        // Anamorphic 16:9 SD to be letterboxed or cropped: place it as a
        // picture with that aspect ratio instead
        sd601 = false;
    }

    // Frame lines of the picture. 525: a 486-line picture (lines 21-263 and
    // 283-525) starts on frame line 39 when bottom field first, a 480-line one
    // (lines 23-262 and 285-524) on 43. 625: 576 lines (23-310 and 336-623)
    // start on frame line 44 top field first. The opposite field order moves
    // the picture down (525) or up (625) a line, so that its first field
    // still lands in the TBC's first field.
    const bool topFirstRaster = is525 ? (sourceFieldOrder == QStringLiteral("tff")) : (sourceFieldOrder != QStringLiteral("bff"));
    qint32 sourceWidth = width;
    double sw;
    double sh;
    double pictureLeft;
    qint32 pictureTop;
    if (sd601) {
        if (is525 && pictureHeight == 486) {
            rasterTopLine = topFirstRaster ? 40 : 39;
        } else {
            rasterTopLine = topFirstRaster ? 44 : 43;
        }
        rasterRows = std::min(pictureHeight, (is525 ? 525 : 625) - rasterTopLine);
        sw = std::round(sourceWidth * scale601);
        sh = pictureHeight;
        // A 704-sample line is the middle of the 720 [BT.601]
        pictureLeft = start601 + ((sourceWidth == 704 ? 8.0 : 0.0) * scale601);
        pictureTop = 0;
        widescreen = sourceIsWide;
        pictureMapping = QStringLiteral("Rec. 601 %1x%2%3 placed by timing, %4")
                             .arg(width).arg(pictureHeight)
                             .arg(d10 ? QStringLiteral(" (D10, VBI rows dropped)") : QString())
                             .arg(widescreen ? QStringLiteral("anamorphic 16:9") : QStringLiteral("4:3"));
    } else {
        // Anything else fills the 4:3 picture (704 samples of a Rec. 601
        // line by 480 or 576 lines) according to its display aspect ratio
        const double areaWidth = 704.0 * scale601;
        const double areaHeight = is525 ? 480.0 : 576.0;
        rasterTopLine = topFirstRaster ? 44 : 43;
        rasterRows = static_cast<qint32>(areaHeight);

        QString mode = options.aspect;
        if (mode == QStringLiteral("auto")) {
            mode = std::abs(sourceAspect - (4.0 / 3.0)) < 0.02 ? QStringLiteral("stretch") : QStringLiteral("fit");
        }
        sw = areaWidth;
        sh = areaHeight;
        if (mode == QStringLiteral("fit")) {
            if (sourceAspect > 4.0 / 3.0) {
                sh = areaHeight * (4.0 / 3.0) / sourceAspect;
            } else {
                sw = areaWidth * sourceAspect / (4.0 / 3.0);
            }
        } else if (mode == QStringLiteral("crop")) {
            if (sourceAspect > 4.0 / 3.0) {
                sw = areaWidth * sourceAspect / (4.0 / 3.0);
            } else {
                sh = areaHeight * (4.0 / 3.0) / sourceAspect;
            }
        }
        sw = std::round(sw);
        sh = 2.0 * std::round(sh / 2.0);
        pictureLeft = start601 + (8.0 * scale601) + ((areaWidth - sw) / 2.0);
        pictureTop = 2 * static_cast<qint32>(std::lround((areaHeight - sh) / 4.0));
        widescreen = (mode == QStringLiteral("stretch")) && sourceIsWide;
        const QString modeText = (mode == QStringLiteral("fit")) ? QStringLiteral("fitted inside (letterbox/pillarbox)")
                               : (mode == QStringLiteral("crop")) ? QStringLiteral("cropped to fill")
                               : widescreen ? QStringLiteral("stretched (anamorphic 16:9)")
                               : QStringLiteral("filling");
        pictureMapping = QStringLiteral("%1x%2 at %3:1 %4 the 4:3 picture")
                             .arg(width).arg(pictureHeight).arg(sourceAspect, 0, 'f', 3).arg(modeText);
    }

    // --- The ffmpeg filter graph ---
    QStringList filters = rateFilters;
    const bool resample = rateMode == QStringLiteral("resample");
    if (resample && interlaced) {
        // Each field becomes a frame before resampling (these frames are
        // not output as they are, so the deinterlacer only has to be good
        // enough to resample from)
        filters << QStringLiteral("bwdif=mode=send_field:parity=%1:deint=all")
                       .arg(sourceFieldOrder == QStringLiteral("tff") ? QStringLiteral("tff") : QStringLiteral("bff"));
    }
    if (cropTop > 0) {
        filters << QStringLiteral("crop=%1:%2:0:%3").arg(width).arg(pictureHeight).arg(cropTop);
    }
    // Scale field by field when the frames are still interlaced, to limited
    // range Rec. 601 Y'CbCr (HD without colour information is Rec. 709)
    QString scaleFilter = QStringLiteral("scale=%1:%2:flags=lanczos+accurate_rnd+full_chroma_int:interl=%3"
                                         ":out_range=tv:out_color_matrix=bt601")
                              .arg(static_cast<qint32>(sw)).arg(static_cast<qint32>(sh))
                              .arg((interlaced && !resample) ? 1 : 0);
    if ((colourSpace.isEmpty() || colourSpace == QStringLiteral("unknown")) && height >= 720) {
        scaleFilter += QStringLiteral(":in_color_matrix=bt709");
    }
    filters << scaleFilter << QStringLiteral("format=yuv444p16le");

    // Place the picture on the encoder's raster: pad to make room on the
    // left/top, then crop to the raster
    const qint32 x = static_cast<qint32>(std::lround(pictureLeft - rasterLeft));
    const qint32 padLeft = std::max(x, 0);
    const qint32 cropLeft = std::max(-x, 0);
    const qint32 padWidth = std::max(padLeft + static_cast<qint32>(sw), cropLeft + rasterWidth);
    const qint32 padHeight = std::max(pictureTop + static_cast<qint32>(sh), rasterRows);
    filters << QStringLiteral("pad=%1:%2:%3:%4:black").arg(padWidth).arg(padHeight).arg(padLeft).arg(pictureTop)
            << QStringLiteral("crop=%1:%2:%3:0").arg(rasterWidth).arg(rasterRows).arg(cropLeft);

    // Rate conversion that works on whole frames goes last, on the raster.
    // The order of the fields it makes follows the raster: a picture starting
    // on an even frame line is top field first.
    const QString firstField = (rasterTopLine % 2 == 0) ? QStringLiteral("top") : QStringLiteral("bottom");
    const QString scan = (rasterTopLine % 2 == 0) ? QStringLiteral("tff") : QStringLiteral("bff");
    if (rateMode == QStringLiteral("telecine")) {
        filters << QStringLiteral("telecine=first_field=%1:pattern=23").arg(firstField);
    } else if (rateMode == QStringLiteral("interlace")) {
        filters << QStringLiteral("interlace=scan=%1:lowpass=complex").arg(scan);
    } else if (resample) {
        filters << QStringLiteral("fps=%1").arg(is525 ? QStringLiteral("60000/1001") : QStringLiteral("50"))
                << QStringLiteral("interlace=scan=%1:lowpass=complex").arg(scan);
    }
    filters << QStringLiteral("format=yuv444p16le");

    ffmpegArguments = QStringList {
        QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"), QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-i"), options.fileName,
        QStringLiteral("-map"), QStringLiteral("0:%1").arg(videoIndex),
        QStringLiteral("-an"), QStringLiteral("-sn"), QStringLiteral("-dn"),
        QStringLiteral("-vf"), filters.join(QLatin1Char(',')),
        QStringLiteral("-r"), is525 ? QStringLiteral("30000/1001") : QStringLiteral("25"),
    };
    if (options.maxFrames > 0) {
        ffmpegArguments << QStringLiteral("-frames:v") << QString::number(options.maxFrames);
    }
    ffmpegArguments << QStringLiteral("-pix_fmt") << QStringLiteral("yuv444p16le")
                    << QStringLiteral("-f") << QStringLiteral("rawvideo") << QStringLiteral("pipe:1");

    // How many frames to expect, for progress reports
    expected = (duration > 0.0) ? static_cast<qint64>(std::lround(duration * timeScale * outputRate)) : 0;
    if (frameExact && frameCount > 0) {
        expected = frameCount;
    }
    if (options.maxFrames > 0 && (expected == 0 || options.maxFrames < expected)) {
        expected = options.maxFrames;
    }
}

void MediaInput::planRaw(VideoSystem system)
{
    videoSystem = system;
    outputRate = (system == NTSC) ? 30000.0 / 1001.0 : 25.0;
    sourceRate = outputRate;
    frameExact = true;
    expected = options.maxFrames;
}

qint32 MediaInput::rasterTop() const
{
    return rasterTopLine;
}

qint32 MediaInput::rasterHeight() const
{
    return rasterRows;
}

bool MediaInput::isWidescreen() const
{
    return widescreen;
}

qint64 MediaInput::expectedFrames() const
{
    return expected;
}

// Use a timecode as the start of the output's continuous count. One from a
// source at another rate keeps its hours, minutes and seconds, and its frame
// number is scaled to the output's frame count.
void MediaInput::setStartTimecode(const QString &text, double rate, const QString &origin)
{
    qint32 hours, minutes, seconds, frames;
    bool sourceDropFrame;
    if (!parseTimecode(text, hours, minutes, seconds, frames, sourceDropFrame)) {
        qWarning().noquote() << "Ignoring" << origin << "timecode" << text << "- expected HH:MM:SS:FF";
        return;
    }
    nominalRate = (videoSystem == NTSC) ? 30 : 25;
    const qint32 sourceNominal = std::max(1, static_cast<qint32>(std::lround(rate)));
    if (sourceNominal != nominalRate) {
        frames = frames * nominalRate / sourceNominal;
    }
    dropFrame = sourceDropFrame && nominalRate == 30;
    if (frames >= nominalRate) {
        frames = nominalRate - 1;
    }
    startTimecode = timecodeToFrame(hours, minutes, seconds, frames, nominalRate, dropFrame);
    timecodeOrigin = origin;
    vitcOn = true;
}

bool MediaInput::readVbiSources()
{
    nominalRate = (videoSystem == NTSC) ? 30 : 25;
    vbiRead = true;

    // printSummary() describes the order below for --dry-run: keep them in step

    // --- Timecode ---
    if (options.vitc != QStringLiteral("off")) {
        if (!options.timecodeStart.isEmpty()) {
            setStartTimecode(options.timecodeStart, outputRate, QStringLiteral("--timecode-start"));
            if (!vitcOn) {
                qCritical().noquote() << "Invalid --timecode-start" << options.timecodeStart << "- expected HH:MM:SS:FF or HH:MM:SS;FF";
                return false;
            }
        } else if (videoIndex >= 0) {
            // Per-frame timecode keeps any breaks in it (a camcorder's
            // record starts and stops); it is only used frame for frame, and
            // when the source counts frames as the output does
            const bool sameCount = frameExact && std::lround(sourceRate) == nominalRate;
            if (sameCount && codecName == QStringLiteral("dvvideo")) {
                readDvTimecodes();
            }
            if (sameCount && !vitcOn) {
                readFrameTimecodes();
            }
            if (vitcOn) {
                // Count on from each timecode through frames that have none
                // (unreadable DV packs; all but the first frame of each GOP),
                // and back from the first
                size_t firstValid = 0;
                while (frameTimecodes[firstValid] < 0) {
                    firstValid++;
                }
                for (size_t i = firstValid; i > 0; i--) {
                    frameTimecodes[i - 1] = frameTimecodes[i] - 1;
                }
                for (size_t i = firstValid + 1; i < frameTimecodes.size(); i++) {
                    if (frameTimecodes[i] < 0) {
                        frameTimecodes[i] = frameTimecodes[i - 1] + 1;
                    }
                }
            }
            if (!vitcOn && !firstFrameTimecode.isEmpty()) {
                // Counted on from the first frame that has one, as the rate
                // changes (or the per-frame read failed)
                setStartTimecode(firstFrameTimecode, sourceRate,
                                 firstTimecodeIsGop ? QStringLiteral("MPEG-2 GOP timecode at the start")
                                                    : QStringLiteral("SMPTE 12M timecode at the start"));
                if (vitcOn) {
                    startTimecode -= std::lround(firstTimecodeIndex * timeScale * outputRate / sourceRate);
                }
            }
            if (!vitcOn && !timecodeTag.isEmpty()) {
                setStartTimecode(timecodeTag, sourceRate, timecodeTagOrigin);
            }
        }
        if (!vitcOn && options.vitc == QStringLiteral("on")) {
            nominalRate = (videoSystem == NTSC) ? 30 : 25;
            dropFrame = false;
            startTimecode = 0;
            timecodeOrigin = QStringLiteral("--vitc on (the source has no timecode)");
            vitcOn = true;
        }
    }

    // --- Captions ---
    if (options.captions != QStringLiteral("off")) {
        QString sccFile = options.captionFile;
        if (sccFile.isEmpty()) {
            const QFileInfo inputInfo(options.fileName);
            const QString sidecar = QDir(inputInfo.absolutePath()).filePath(inputInfo.completeBaseName() + QStringLiteral(".scc"));
            if (QFileInfo::exists(sidecar)) {
                sccFile = sidecar;
            }
        }

        if (!options.captionFile.isEmpty()) {
            if (!readSccCaptions(options.captionFile)) {
                return false;
            }
        } else if (videoIndex >= 0 && (hasA53 || (options.captions == QStringLiteral("on") && c608Index < 0 && sccFile.isEmpty()))) {
            readA53Captions();
        }
        if (!captionsOn && videoIndex >= 0 && c608Index >= 0) {
            readC608Captions();
        }
        if (!captionsOn && !sccFile.isEmpty() && options.captionFile.isEmpty()) {
            readSccCaptions(sccFile);
        }
        if (!captionsOn && options.captions == QStringLiteral("on")) {
            captionOrigin = QStringLiteral("none in the source, null characters only");
            captionsOn = true;
        }
    }

    // Captions are timed against the output; sort them, keeping each
    // field's order
    std::stable_sort(captionPairs.begin(), captionPairs.end(),
                     [](const CaptionPair &a, const CaptionPair &b) { return a.time < b.time; });
    return true;
}

// The decoded frames of the video stream (all, or an ffprobe read interval)
// with their timestamps and side data
QJsonArray MediaInput::probeFrames(const QString &interval, bool &ok) const
{
    QStringList arguments {
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-select_streams"), QString::number(videoIndex),
        QStringLiteral("-show_frames"),
        QStringLiteral("-show_entries"), QStringLiteral("frame=best_effort_timestamp_time:side_data=side_data_type,timecode:timecode=value"),
        QStringLiteral("-of"), QStringLiteral("json"),
    };
    if (!interval.isEmpty()) {
        arguments << QStringLiteral("-read_intervals") << interval;
    }
    arguments << options.fileName;

    // "side_data" also selects packet side data, so ffprobe may list
    // packets and frames together
    const QJsonObject root = QJsonDocument::fromJson(runProbe(arguments, ok)).object();
    if (root.contains(QStringLiteral("frames"))) {
        return root.value(QStringLiteral("frames")).toArray();
    }
    QJsonArray frames;
    for (const QJsonValue &entry : root.value(QStringLiteral("packets_and_frames")).toArray()) {
        if (entry.toObject().value(QStringLiteral("type")).toString() == QStringLiteral("frame")) {
            frames.append(entry);
        }
    }
    return frames;
}

// Per-frame timecode from the decoder: SMPTE 12M timecode (H.264/HEVC SEI,
// for example), or MPEG-2 GOP timecode, which only starts each GOP. Only
// read through when the first frames have some (most files have none).
bool MediaInput::readFrameTimecodes()
{
    if (firstFrameTimecode.isEmpty()) {
        return false;
    }
    qInfo() << "Reading per-frame timecode...";
    bool ok = false;
    const QJsonArray frames = probeFrames(QString(), ok);
    if (!ok) {
        return false;
    }
    nominalRate = (videoSystem == NTSC) ? 30 : 25;
    bool firstDropFrame = false;
    bool haveFirst = false;
    frameTimecodes.assign(static_cast<size_t>(frames.size()), -1);
    for (qint32 i = 0; i < frames.size(); i++) {
        qint32 hours, minutes, seconds, frameNumber;
        bool frameDropFrame;
        bool gop = false;
        if (parseTimecode(frameTimecode(frames[i].toObject(), gop), hours, minutes, seconds, frameNumber, frameDropFrame)
            && frameNumber < nominalRate) {
            if (!haveFirst) {
                firstDropFrame = frameDropFrame && nominalRate == 30;
                haveFirst = true;
            }
            // The frame a GOP timecode belongs to (see probe())
            const qint32 index = i + ((gop && (i > 0 || firstGopReplaced)) ? decoderDelay : 0);
            if (index < frames.size()) {
                frameTimecodes[index] = timecodeToFrame(hours, minutes, seconds, frameNumber, nominalRate, firstDropFrame);
            }
        }
    }
    if (!haveFirst) {
        frameTimecodes.clear();
        return false;
    }

    dropFrame = firstDropFrame;
    timecodeOrigin = firstTimecodeIsGop ? QStringLiteral("MPEG-2 GOP timecode") : QStringLiteral("per-frame SMPTE 12M timecode");
    vitcOn = true;
    return true;
}

// Per-frame timecode from DV subcode: the time code pack (0x13) is repeated
// in the subcode blocks of every DIF sequence [DV]. ffmpeg's DV demuxer only
// reports the first frame's; copying the DV frames out (never through the dv
// muxer, which writes its own timecode) keeps them all.
bool MediaInput::readDvTimecodes()
{
    QProcess process;
    QFile file;
    QIODevice *stream = nullptr;
    if (formatName == QStringLiteral("dv")) {
        file.setFileName(options.fileName);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        stream = &file;
    } else {
        process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process.start(ffmpegPath, {QStringLiteral("-nostdin"), QStringLiteral("-v"), QStringLiteral("error"),
                                   QStringLiteral("-i"), options.fileName,
                                   QStringLiteral("-map"), QStringLiteral("0:%1").arg(videoIndex),
                                   QStringLiteral("-c"), QStringLiteral("copy"),
                                   QStringLiteral("-f"), QStringLiteral("rawvideo"), QStringLiteral("pipe:1")});
        if (!process.waitForStarted(-1)) {
            return false;
        }
        stream = &process;
    }

    // Have at least `size` bytes in the buffer, waiting for a pipe as needed
    QByteArray buffer;
    const auto fill = [stream, &buffer](qint64 size) {
        while (buffer.size() < size) {
            const QByteArray chunk = stream->read(size - buffer.size());
            if (!chunk.isEmpty()) {
                buffer += chunk;
            } else if (!stream->waitForReadyRead(-1) && stream->bytesAvailable() == 0) {
                return false;
            }
        }
        return true;
    };

    qInfo() << "Reading DV subcode timecode...";

    // The header block of the first DIF sequence says 525-60 (10 sequences of
    // 150 80-byte blocks) or 625-50 (12) [DV]. A second channel (DV50) follows
    // the first with its own header block, FSC set.
    if (!fill(80)) {
        return false;
    }
    const qint32 sequences = ((static_cast<quint8>(buffer[3]) & 0x80) != 0) ? 12 : 10;
    const bool is525 = sequences == 10;
    const qint64 channelSize = sequences * 12000LL;
    qint64 frameSize = channelSize;
    if (fill(channelSize + 80) && (static_cast<quint8>(buffer[channelSize]) & 0xE0) == 0
        && (static_cast<quint8>(buffer[channelSize + 1]) & 0x08) != 0) {
        frameSize = 2 * channelSize;
    }

    nominalRate = is525 ? 30 : 25;
    bool haveFirst = false;
    bool firstDropFrame = false;
    frameTimecodes.clear();
    while (fill(frameSize)) {
        // Every copy of the pack in the first channel votes
        std::map<qint64, qint32> votes;
        bool frameDropFrame = false;
        for (qint32 sequence = 0; sequence < sequences; sequence++) {
            for (qint32 block = 1; block <= 2; block++) {
                for (qint32 syncBlock = 0; syncBlock < 6; syncBlock++) {
                    const qint32 offset = (sequence * 12000) + (block * 80) + 6 + (syncBlock * 8);
                    const quint8 *pack = reinterpret_cast<const quint8 *>(buffer.constData()) + offset;
                    if (pack[0] != 0x13) {
                        continue;
                    }
                    const qint32 frameUnits = pack[1] & 0x0F, frameTens = (pack[1] >> 4) & 0x03;
                    const qint32 secondUnits = pack[2] & 0x0F, secondTens = (pack[2] >> 4) & 0x07;
                    const qint32 minuteUnits = pack[3] & 0x0F, minuteTens = (pack[3] >> 4) & 0x07;
                    const qint32 hourUnits = pack[4] & 0x0F, hourTens = (pack[4] >> 4) & 0x03;
                    if (frameUnits > 9 || secondUnits > 9 || minuteUnits > 9 || hourUnits > 9) {
                        continue;
                    }
                    const qint32 frames = (frameTens * 10) + frameUnits, seconds = (secondTens * 10) + secondUnits;
                    const qint32 minutes = (minuteTens * 10) + minuteUnits, hours = (hourTens * 10) + hourUnits;
                    if (frames >= nominalRate || seconds > 59 || minutes > 59 || hours > 23) {
                        continue;
                    }
                    frameDropFrame = is525 && ((pack[1] & 0x40) != 0);
                    votes[timecodeToFrame(hours, minutes, seconds, frames, nominalRate, haveFirst ? firstDropFrame : frameDropFrame)]++;
                }
            }
        }
        qint64 timecode = -1;
        qint32 bestVotes = 0;
        for (const auto &vote : votes) {
            if (vote.second > bestVotes) {
                timecode = vote.first;
                bestVotes = vote.second;
            }
        }
        if (timecode >= 0 && !haveFirst) {
            haveFirst = true;
            firstDropFrame = frameDropFrame;
        }
        frameTimecodes.push_back(timecode);
        buffer.remove(0, frameSize);
    }
    if (process.state() != QProcess::NotRunning) {
        process.waitForFinished(-1);
    }

    if (!haveFirst) {
        frameTimecodes.clear();
        return false;
    }

    dropFrame = firstDropFrame;
    timecodeOrigin = QStringLiteral("DV subcode (per frame)");
    vitcOn = true;
    return true;
}

// ATSC A/53 captions (cc_data in MPEG-2 user data or H.264/HEVC SEI, and DVD
// line 21 user data, which ffmpeg converts), read through the lavfi movie
// source's closed caption output
bool MediaInput::readA53Captions()
{
    qInfo() << "Reading embedded (A/53) captions...";

    // The file name is an option value inside a filter graph: escape it for
    // both levels of parsing
    const auto escape = [](const QString &text, const QString &special) {
        QString result;
        for (const QChar c : text) {
            if (special.contains(c)) {
                result += QLatin1Char('\\');
            }
            result += c;
        }
        return result;
    };
    const QString path = QDir::fromNativeSeparators(QFileInfo(options.fileName).absoluteFilePath());
    const QString graph = QStringLiteral("movie=%1:s=%2[out0+subcc]")
                              .arg(escape(escape(path, QStringLiteral("\\':")), QStringLiteral("\\'[],;")))
                              .arg(videoIndex);

    // Stream 1 is the closed caption output (stream 0, the decoded video,
    // would dump every frame)
    bool ok = false;
    const QByteArray json = runProbe({QStringLiteral("-v"), QStringLiteral("error"),
                                      QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), graph,
                                      QStringLiteral("-select_streams"), QStringLiteral("1"),
                                      QStringLiteral("-show_packets"), QStringLiteral("-show_data"),
                                      QStringLiteral("-show_entries"), QStringLiteral("packet=pts_time,data"),
                                      QStringLiteral("-of"), QStringLiteral("json")}, ok);
    if (!ok) {
        qWarning() << "Could not read the embedded captions";
        return false;
    }

    // Caption packets carry the time of their frame; time them from the
    // first frame (the movie source keeps the decoder's timestamps)
    const QJsonArray packets = QJsonDocument::fromJson(json).object().value(QStringLiteral("packets")).toArray();
    double firstFrame = firstFrameTime;
    double time = -1.0;
    qint64 pairs = 0;
    for (const QJsonValue &value : packets) {
        const QJsonObject packet = value.toObject();
        // A frame without a timestamp (the last of a raw stream can have
        // none) follows the one before it
        bool timed = false;
        const double packetTime = packet.value(QStringLiteral("pts_time")).toString().toDouble(&timed);
        if (timed) {
            time = packetTime;
        } else if (time >= 0.0) {
            time += 1.0 / sourceRate;
        } else {
            continue;
        }
        if (firstFrame < 0.0) {
            firstFrame = time;
        }

        // cc_data triples: marker bits, cc_valid, cc_type (0: field 1,
        // 1: field 2, 2-3: DTVCC), then two bytes [A53]
        const QByteArray data = parseHexDump(packet.value(QStringLiteral("data")).toString());
        for (qint32 i = 0; i + 2 < data.size(); i += 3) {
            const quint8 flags = static_cast<quint8>(data[i]);
            if ((flags & 0x04) == 0 || (flags & 0x03) > 1) {
                continue;
            }
            captionPairs.push_back({(time - firstFrame) * timeScale, flags & 0x01,
                                    static_cast<quint8>(data[i + 1]), static_cast<quint8>(data[i + 2])});
            pairs++;
        }
    }
    if (pairs == 0) {
        return false;
    }

    tbcDebugStream() << "MediaInput: A/53 captions timed from" << firstFrame << "s," << packets.size() << "packets";
    captionOrigin = QStringLiteral("embedded A/53 captions (%1 byte pairs)").arg(pairs);
    captionRate = sourceRate / timeScale;
    captionsOn = true;
    return true;
}

// A QuickTime/MP4 CEA-608 track (c608). ffmpeg turns each sample into cc_data
// triples; older versions pass the 'cdat'/'cdt2' atoms through as they are.
bool MediaInput::readC608Captions()
{
    qInfo() << "Reading the CEA-608 caption track...";
    bool ok = false;
    const QByteArray json = runProbe({QStringLiteral("-v"), QStringLiteral("error"),
                                      QStringLiteral("-select_streams"), QString::number(c608Index),
                                      QStringLiteral("-show_packets"), QStringLiteral("-show_data"),
                                      QStringLiteral("-show_entries"), QStringLiteral("packet=pts_time,data"),
                                      QStringLiteral("-of"), QStringLiteral("json"), options.fileName}, ok);
    if (!ok) {
        qWarning() << "Could not read the caption track";
        return false;
    }

    qint64 pairs = 0;
    for (const QJsonValue &value : QJsonDocument::fromJson(json).object().value(QStringLiteral("packets")).toArray()) {
        const QJsonObject packet = value.toObject();
        // Samples in a QuickTime/MP4 file always have a time; skip any without
        bool timed = false;
        const double packetTime = packet.value(QStringLiteral("pts_time")).toString().toDouble(&timed);
        if (!timed) {
            continue;
        }
        const double time = packetTime - (firstFrameTime >= 0.0 ? firstFrameTime : startTime);
        const QByteArray data = parseHexDump(packet.value(QStringLiteral("data")).toString());

        // A sample covering several frames holds a pair per frame
        std::array<qint32, 2> count {0, 0};
        const auto addPair = [&](qint32 field, quint8 byte0, quint8 byte1) {
            captionPairs.push_back({(time + (count[field] / sourceRate)) * timeScale, field, byte0, byte1});
            count[field]++;
            pairs++;
        };

        if (data.size() >= 8 && (data.mid(4, 4) == "cdat" || data.mid(4, 4) == "cdt2")) {
            qint32 offset = 0;
            while (offset + 8 <= data.size()) {
                const qint32 size = (static_cast<quint8>(data[offset]) << 24) | (static_cast<quint8>(data[offset + 1]) << 16)
                                    | (static_cast<quint8>(data[offset + 2]) << 8) | static_cast<quint8>(data[offset + 3]);
                if (size < 8 || offset + size > data.size()) {
                    break;
                }
                const qint32 field = (data.mid(offset + 4, 4) == "cdt2") ? 1 : 0;
                for (qint32 i = offset + 8; i + 1 < offset + size; i += 2) {
                    addPair(field, static_cast<quint8>(data[i]), static_cast<quint8>(data[i + 1]));
                }
                offset += size;
            }
        } else {
            for (qint32 i = 0; i + 2 < data.size(); i += 3) {
                const quint8 flags = static_cast<quint8>(data[i]);
                if ((flags & 0x04) == 0 || (flags & 0x03) > 1) {
                    continue;
                }
                addPair(flags & 0x01, static_cast<quint8>(data[i + 1]), static_cast<quint8>(data[i + 2]));
            }
        }
    }
    if (pairs == 0) {
        return false;
    }

    captionOrigin = QStringLiteral("CEA-608 caption track (%1 byte pairs)").arg(pairs);
    captionRate = sourceRate / timeScale;
    captionsOn = true;
    return true;
}

// Scenarist SCC: lines of a timecode then hex words, one word (a field 1
// byte pair) per frame from that time. Times are on the video's timecode if
// it has one and they fall after its start, otherwise from 00:00:00:00.
bool MediaInput::readSccCaptions(const QString &fileName)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qCritical().noquote() << "Cannot open caption file" << fileName;
        return false;
    }
    QTextStream stream(&file);
    if (!stream.readLine().trimmed().startsWith(QStringLiteral("Scenarist_SCC"))) {
        qCritical().noquote() << fileName << "is not a Scenarist SCC file";
        return false;
    }

    // The video's starting timecode, in 29.97 Hz frames
    qint64 videoStart = -1;
    qint32 hours, minutes, seconds, frames;
    bool sccDropFrame;
    const QString videoTimecode = !options.timecodeStart.isEmpty() ? options.timecodeStart : timecodeTag;
    if (parseTimecode(videoTimecode, hours, minutes, seconds, frames, sccDropFrame)) {
        videoStart = timecodeToFrame(hours, minutes, seconds, std::min(frames, 29), 30, sccDropFrame);
    }
    if (!frameTimecodes.empty() && nominalRate == 30) {
        videoStart = frameTimecodes.front();
    }

    static const QRegularExpression wordPattern(QStringLiteral("^[0-9a-fA-F]{4}$"));
    qint64 pairs = 0;
    bool firstLine = true;
    bool useVideoStart = false;
    while (!stream.atEnd()) {
        const QStringList fields = stream.readLine().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (fields.isEmpty() || !parseTimecode(fields[0], hours, minutes, seconds, frames, sccDropFrame) || frames > 29) {
            continue;
        }
        const qint64 sccFrame = timecodeToFrame(hours, minutes, seconds, frames, 30, sccDropFrame);
        if (firstLine) {
            useVideoStart = videoStart >= 0 && sccFrame >= videoStart;
            firstLine = false;
        }
        const qint64 frameNumber = sccFrame - (useVideoStart ? videoStart : 0);
        for (qint32 i = 1; i < fields.size(); i++) {
            if (!wordPattern.match(fields[i]).hasMatch()) {
                continue;
            }
            const quint32 word = fields[i].toUInt(nullptr, 16);
            const double time = (frameNumber + i - 1) * 1001.0 / 30000.0;
            if (time >= 0.0) {
                captionPairs.push_back({time, 0, static_cast<quint8>(word >> 8), static_cast<quint8>(word & 0xFF)});
                pairs++;
            }
        }
    }

    captionOrigin = QStringLiteral("SCC file %1 (%2 byte pairs)").arg(QFileInfo(fileName).fileName()).arg(pairs);
    captionRate = 30000.0 / 1001.0;
    captionsOn = true;
    return true;
}

bool MediaInput::vitcEnabled() const
{
    return vitcOn;
}

bool MediaInput::captionsEnabled() const
{
    return captionsOn;
}

void MediaInput::frameVbi(qint32 frameNo, FrameVbi &vbi)
{
    if (vitcOn) {
        qint64 timecode = startTimecode + frameNo;
        if (!frameTimecodes.empty()) {
            const qint64 last = static_cast<qint64>(frameTimecodes.size()) - 1;
            timecode = (frameNo <= last) ? frameTimecodes[frameNo] : frameTimecodes[last] + (frameNo - last);
        }
        qint32 hours, minutes, seconds, frames;
        frameToTimecode(timecode, nominalRate, dropFrame, hours, minutes, seconds, frames);
        vbi.vitcData = VbiGenerator::vitcData(hours, minutes, seconds, frames, dropFrame, videoSystem);
        vbi.hasVitc = true;
    }

    if (captionsOn) {
        // Queue each field's byte pairs up to the middle of this frame, then
        // send one per field. At the same rate, that is the frame's own pair;
        // when the rate changes, null pairs (padding) are dropped so that the
        // queue cannot grow, and a queue that runs dry sends nulls.
        const bool sameRate = captionRate <= 0.0 || isRate(captionRate, outputRate);
        const double frameMiddle = (frameNo + 0.5) / outputRate;
        while (nextCaption < captionPairs.size() && captionPairs[nextCaption].time < frameMiddle) {
            const CaptionPair &pair = captionPairs[nextCaption++];
            const bool isNull = (pair.byte0 & 0x7F) == 0 && (pair.byte1 & 0x7F) == 0;
            if (isNull && !sameRate) {
                continue;
            }
            auto &queue = captionQueue[pair.field];
            queue.push_back({pair.byte0, pair.byte1});
            if (queue.size() > 120) {
                queue.pop_front();
            }
        }
        for (qint32 field = 0; field < 2; field++) {
            auto &queue = captionQueue[field];
            if (queue.empty()) {
                vbi.captions[field] = {0x80, 0x80};
            } else {
                vbi.captions[field] = queue.front();
                queue.pop_front();
            }
        }
        vbi.hasCaptions = true;
    }
}

void MediaInput::printSummary() const
{
    if (videoIndex >= 0) {
        qInfo().noquote() << QString("Source: %1 %2x%3, %4 Hz, %5, sample aspect %6")
                                 .arg(codecName).arg(width).arg(height).arg(sourceRate, 0, 'f', 3)
                                 .arg(sourceFieldOrder == QStringLiteral("progressive") ? QStringLiteral("progressive")
                                      : sourceFieldOrder.toUpper())
                                 .arg(sampleAspect > 0.0 ? QString::number(sampleAspect, 'f', 4) : QStringLiteral("unknown"));
        qInfo().noquote() << "Output:" << (videoSystem == NTSC ? "NTSC" : "PAL")
                          << QString("(%1)").arg(options.systemAuto ? QStringLiteral("chosen from the frame rate") : QStringLiteral("as requested"));
        qInfo().noquote() << "Picture:" << pictureMapping;
        qInfo().noquote() << QString("Raster: frame lines %1-%2").arg(rasterTopLine).arg(rasterTopLine + rasterRows - 1);
        qInfo().noquote() << "Rate conversion:" << rateConversion;
        QStringList captionSources;
        if (hasA53) captionSources << QStringLiteral("A/53 captions");
        if (c608Index >= 0) captionSources << QStringLiteral("CEA-608 track");
        const QFileInfo inputInfo(options.fileName);
        const QString sidecar = inputInfo.completeBaseName() + QStringLiteral(".scc");
        if (!options.captionFile.isEmpty()) {
            captionSources << QStringLiteral("SCC file %1 (--cc-file)").arg(QFileInfo(options.captionFile).fileName());
        } else if (QFileInfo::exists(QDir(inputInfo.absolutePath()).filePath(sidecar))) {
            captionSources << QStringLiteral("%1 beside the input").arg(sidecar);
        }
        qInfo().noquote() << "Caption sources:" << (captionSources.isEmpty() ? QStringLiteral("none found") : captionSources.join(QStringLiteral(", ")));
        if (!firstFrameTimecode.isEmpty()) {
            qInfo().noquote() << QString("Frame timecode: %1%2 from %3")
                                     .arg(firstFrameTimecode,
                                          firstTimecodeIndex > 0 ? QString(" (frame %1)").arg(firstTimecodeIndex) : QString(),
                                          firstTimecodeIsGop ? QStringLiteral("MPEG-2 GOP headers") : QStringLiteral("SMPTE 12M side data"));
        }
        qInfo().noquote() << "Timecode tag:" << (timecodeTag.isEmpty() ? QStringLiteral("none") : timecodeTag + " (" + timecodeTagOrigin + ")");

        if (!vbiRead) {
            // --dry-run: what the encode will use, in readVbiSources()' order,
            // without reading every frame
            const bool sameCount = frameExact && std::lround(sourceRate) == ((videoSystem == NTSC) ? 30 : 25);
            QString vitcPlan;
            if (options.vitc == QStringLiteral("off")) {
                vitcPlan = QStringLiteral("off (--vitc off)");
            } else if (!options.timecodeStart.isEmpty()) {
                vitcPlan = QStringLiteral("from --timecode-start, starting %1").arg(options.timecodeStart);
            } else if (sameCount && codecName == QStringLiteral("dvvideo")) {
                vitcPlan = QStringLiteral("from the DV subcode (read per frame when encoding)");
            } else if (!firstFrameTimecode.isEmpty()) {
                vitcPlan = QStringLiteral("from the %1 timecode (%2)")
                               .arg(firstTimecodeIsGop ? QStringLiteral("MPEG-2 GOP") : QStringLiteral("SMPTE 12M"),
                                    sameCount ? QStringLiteral("read per frame when encoding") : QStringLiteral("counted on from the start"));
            } else if (!timecodeTag.isEmpty()) {
                vitcPlan = QStringLiteral("from the %1, starting %2").arg(timecodeTagOrigin, timecodeTag);
            } else if (options.vitc == QStringLiteral("on")) {
                vitcPlan = QStringLiteral("from --vitc on (the source has no timecode), starting 00:00:00:00");
            } else {
                vitcPlan = QStringLiteral("none (the source has no timecode; --vitc on counts from 00:00:00:00)");
            }
            qInfo().noquote() << "VITC:" << vitcPlan;

            QString captionPlan;
            if (options.captions == QStringLiteral("off")) {
                captionPlan = QStringLiteral("off (--cc off)");
            } else if (!options.captionFile.isEmpty()) {
                captionPlan = QStringLiteral("from %1 (--cc-file)").arg(QFileInfo(options.captionFile).fileName());
            } else if (hasA53) {
                captionPlan = QStringLiteral("from the A/53 user data");
            } else if (c608Index >= 0) {
                captionPlan = QStringLiteral("from the CEA-608 track");
            } else if (QFileInfo::exists(QDir(inputInfo.absolutePath()).filePath(sidecar))) {
                captionPlan = QStringLiteral("from %1 beside the input").arg(sidecar);
            } else if (options.captions == QStringLiteral("on")) {
                captionPlan = QStringLiteral("none found yet: the encode reads all the A/53 user data, else sends null characters");
            } else {
                captionPlan = QStringLiteral("none");
            }
            qInfo().noquote() << "Captions:" << captionPlan;
        }
    }
    if (vitcOn) {
        qint32 hours, minutes, seconds, frames;
        frameToTimecode(frameTimecodes.empty() ? startTimecode : frameTimecodes.front(), nominalRate, dropFrame,
                        hours, minutes, seconds, frames);
        qInfo().noquote() << QString("VITC: from %1, starting %2:%3:%4%5%6")
                                 .arg(timecodeOrigin)
                                 .arg(hours, 2, 10, QLatin1Char('0')).arg(minutes, 2, 10, QLatin1Char('0'))
                                 .arg(seconds, 2, 10, QLatin1Char('0')).arg(dropFrame ? ';' : ':')
                                 .arg(frames, 2, 10, QLatin1Char('0'));
    }
    if (captionsOn) {
        qInfo().noquote() << "Captions:" << captionOrigin;
    }
    if (!ffmpegArguments.isEmpty()) {
        QStringList quoted;
        for (const QString &argument : ffmpegArguments) {
            quoted << (argument.contains(QLatin1Char(' ')) || argument.contains(QLatin1Char(';')) || argument.isEmpty()
                       ? QStringLiteral("\"%1\"").arg(argument) : argument);
        }
        qInfo().noquote() << "ffmpeg:" << QDir::toNativeSeparators(ffmpegPath) << quoted.join(QLatin1Char(' '));
    }
}

bool MediaInput::start()
{
    ffmpeg.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    ffmpeg.start(ffmpegPath, ffmpegArguments, QIODevice::ReadOnly);
    if (!ffmpeg.waitForStarted(-1)) {
        qCritical().noquote() << "Cannot run ffmpeg:" << ffmpegPath << ffmpeg.errorString();
        return false;
    }
    return true;
}

QIODevice &MediaInput::device()
{
    return ffmpeg;
}

bool MediaInput::finish(qint64 framesEncoded)
{
    if (ffmpeg.state() != QProcess::NotRunning) {
        // The encoder stopped before the end of the video
        ffmpeg.kill();
        ffmpeg.waitForFinished(-1);
        return true;
    }
    if (ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0) {
        qCritical().noquote() << "ffmpeg failed to convert the video (exit code" << ffmpeg.exitCode() << ")";
        return false;
    }
    if (framesEncoded == 0) {
        qCritical() << "ffmpeg produced no video frames";
        return false;
    }
    return true;
}
