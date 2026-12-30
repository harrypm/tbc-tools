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
#include <QtAlgorithms>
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

// <input name>.<suffix> beside the input, for the first suffix that exists
QString sidecarFile(const QString &input, const QStringList &suffixes)
{
    const QFileInfo inputInfo(input);
    for (const QString &suffix : suffixes) {
        const QString path = QDir(inputInfo.absolutePath()).filePath(inputInfo.completeBaseName() + QLatin1Char('.') + suffix);
        if (QFileInfo::exists(path)) {
            return path;
        }
    }
    return QString();
}

// Text subtitle files that can become captions
const QStringList subtitleSuffixes {QStringLiteral("srt"), QStringLiteral("ass"), QStringLiteral("ssa"), QStringLiteral("vtt")};

// CTA-608 characters beyond ASCII [CTA]: the standard set replaces ten
// ASCII codes; special characters are 0x11 0x30-0x3F; the extended sets,
// 0x12 and 0x13 0x20-0x3F, are written over a standard character sent
// just before (shown by decoders without them). Code points, not literals:
// the source is read in the local code page by some compilers.
const std::pair<char32_t, quint8> cta608StandardSet[] = {
    {0x00E1, 0x2A}, {0x00E9, 0x5C}, {0x00ED, 0x5E}, {0x00F3, 0x5F}, {0x00FA, 0x60},
    {0x00E7, 0x7B}, {0x00F7, 0x7C}, {0x00D1, 0x7D}, {0x00F1, 0x7E}, {0x2588, 0x7F},
};
const char32_t cta608Special[16] = {
    0x00AE, 0x00B0, 0x00BD, 0x00BF, 0x2122, 0x00A2, 0x00A3, 0x266A,
    0x00E0, 0x0000, 0x00E8, 0x00E2, 0x00EA, 0x00EE, 0x00F4, 0x00FB,
};
const char32_t cta608Extended[2][32] = {
    {   // 0x12: Spanish, French and miscellaneous
        0x00C1, 0x00C9, 0x00D3, 0x00DA, 0x00DC, 0x00FC, 0x2018, 0x00A1,
        0x002A, 0x2019, 0x2014, 0x00A9, 0x2120, 0x2022, 0x201C, 0x201D,
        0x00C0, 0x00C2, 0x00C7, 0x00C8, 0x00CA, 0x00CB, 0x00EB, 0x00CE,
        0x00CF, 0x00EF, 0x00D4, 0x00D9, 0x00F9, 0x00DB, 0x00AB, 0x00BB,
    },
    {   // 0x13: Portuguese, German and Danish
        0x00C3, 0x00E3, 0x00CD, 0x00CC, 0x00EC, 0x00D2, 0x00F2, 0x00D5,
        0x00F5, 0x007B, 0x007D, 0x005C, 0x005E, 0x005F, 0x007C, 0x007E,
        0x00C4, 0x00E4, 0x00D6, 0x00F6, 0x00DF, 0x00A5, 0x00A4, 0x2502,
        0x00C5, 0x00E5, 0x00D8, 0x00F8, 0x250C, 0x2510, 0x2514, 0x2518,
    },
};
// The standard character sent before each extended one
const char cta608Fallback[2][33] = {
    "AEOUUu'!.'-cs.\"\"AACEEEeIIiOUuU\"\"",
    "AaIIiOoOo()/'-!-AaOosYc!AaOo++++",
};

// The CTA-608 code for a character: a standard character (below 0x100), or
// a special or extended one (0x11xx-0x13xx) with the standard character to
// send before it. False if there is none.
bool cta608Code(char32_t c, quint16 &code, quint8 &fallback)
{
    fallback = 0;
    // Plain forms of typography: extended quotes and dashes cost an extra
    // frame each to send
    switch (c) {
    case 0x0060: case 0x00B4: case 0x2018: case 0x2019: case 0x201B: case 0x2032:
        c = 0x27;
        break;
    case 0x201C: case 0x201D: case 0x201E: case 0x2033:
        c = 0x22;
        break;
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212:
        c = 0x2D;
        break;
    case 0x0009: case 0x00A0: case 0x2007: case 0x2009: case 0x200A: case 0x202F: case 0x3000:
        c = 0x20;
        break;
    case 0x266B: case 0x266C:
        c = 0x266A;
        break;
    default:
        break;
    }
    for (const auto &entry : cta608StandardSet) {
        if (entry.first == c) {
            code = entry.second;
            return true;
        }
    }
    if (c >= 0x20 && c < 0x7F && c != 0x2A && c != 0x5C && c != 0x5E && c != 0x5F && c != 0x60
        && c != 0x7B && c != 0x7C && c != 0x7D && c != 0x7E) {
        code = static_cast<quint16>(c);
        return true;
    }
    for (qint32 i = 0; i < 16; i++) {
        if (c != 0 && cta608Special[i] == c) {
            code = static_cast<quint16>(0x1130 + i);
            return true;
        }
    }
    for (qint32 set = 0; set < 2; set++) {
        for (qint32 i = 0; i < 32; i++) {
            if (cta608Extended[set][i] == c) {
                code = static_cast<quint16>(((0x12 + set) << 8) | (0x20 + i));
                fallback = static_cast<quint8>(cta608Fallback[set][i]);
                return true;
            }
        }
    }
    return false;
}

// Odd parity in bit 7 of a line 21 byte [CTA]
quint8 withParity(quint8 value)
{
    value &= 0x7F;
    return (qPopulationCount(value) % 2 == 0) ? static_cast<quint8>(value | 0x80) : value;
}

// A character of a caption: a CTA-608 code as cta608Code() gives
struct CaptionCell {
    quint16 code;
    quint8 fallback;
    bool italic;
    bool operator==(const CaptionCell &other) const
    {
        return code == other.code && fallback == other.fallback && italic == other.italic;
    }
};

// The character a caption cell shows
char32_t cellCharacter(const CaptionCell &cell)
{
    if (cell.code < 0x80) {
        for (const auto &entry : cta608StandardSet) {
            if (entry.second == cell.code) {
                return entry.first;
            }
        }
        return cell.code;
    }
    if ((cell.code >> 8) == 0x11) {
        return cta608Special[cell.code & 0x0F];
    }
    return cta608Extended[((cell.code >> 8) - 0x12) & 1][(cell.code - 0x20) & 0x1F];
}

// A byte pair to send (7-bit, parity added last); control codes go twice,
// in consecutive frames, so that one lost to noise is not missed [CTA]
struct CaptionUnit {
    quint8 byte0;
    quint8 byte1;
    bool doubled;
};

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

// Run ffprobe (or another program) and return what it writes to stdout
QByteArray MediaInput::runProbe(const QStringList &arguments, bool &ok, const QString &program) const
{
    const QString tool = program.isEmpty() ? ffprobePath : program;
    QProcess process;
    process.start(tool, arguments);
    ok = process.waitForStarted(-1) && process.waitForFinished(-1)
         && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!ok) {
        const QString error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        if (!error.isEmpty()) {
            tbcDebugStream() << "MediaInput:" << QFileInfo(tool).fileName() << arguments << "failed:" << error;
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
        } else if (type == QStringLiteral("subtitle")) {
            const QString codec = stream.value(QStringLiteral("codec_name")).toString();
            if (codec == QStringLiteral("eia_608")) {
                // A QuickTime/MP4 c608 caption track
                if (c608Index < 0) {
                    c608Index = index;
                }
            } else {
                // Text formats ffmpeg decodes to text; the rest (DVD, Blu-ray
                // and DVB subtitles) are pictures
                static const QStringList textCodecs {
                    QStringLiteral("subrip"), QStringLiteral("srt"), QStringLiteral("ass"), QStringLiteral("ssa"),
                    QStringLiteral("mov_text"), QStringLiteral("webvtt"), QStringLiteral("text"), QStringLiteral("microdvd"),
                    QStringLiteral("subviewer"), QStringLiteral("subviewer1"), QStringLiteral("sami"), QStringLiteral("realtext"),
                    QStringLiteral("jacosub"), QStringLiteral("mpl2"), QStringLiteral("pjs"), QStringLiteral("stl"),
                    QStringLiteral("vplayer"),
                };
                const QJsonObject disposition = stream.value(QStringLiteral("disposition")).toObject();
                const QJsonObject tags = stream.value(QStringLiteral("tags")).toObject();
                subtitleTracks.push_back({index, static_cast<qint32>(subtitleTracks.size()) + 1, codec,
                                          tags.value(QStringLiteral("language")).toString(),
                                          tags.value(QStringLiteral("title")).toString(), textCodecs.contains(codec),
                                          disposition.value(QStringLiteral("default")).toInt() != 0,
                                          disposition.value(QStringLiteral("forced")).toInt() != 0,
                                          disposition.value(QStringLiteral("hearing_impaired")).toInt() != 0});
            }
        }
    }

    if (videoIndex < 0 || width <= 0 || height <= 0 || sourceRate <= 0.0) {
        return false;
    }

    // The text subtitle track --cc-subtitles auto would caption: rather not
    // one only for forced (foreign language) parts, then English (CC1 is
    // the primary language), then one for the hard of hearing, then the
    // default, then the first
    qint32 bestScore = -1;
    for (size_t i = 0; i < subtitleTracks.size(); i++) {
        const SubtitleTrack &track = subtitleTracks[i];
        const QString language = track.language.toLower();
        const qint32 score = (track.forced ? 0 : 8) + ((language == QStringLiteral("eng") || language == QStringLiteral("en")) ? 4 : 0)
                             + (track.hearingImpaired ? 2 : 0) + (track.isDefault ? 1 : 0);
        if (track.isText && score > bestScore) {
            bestScore = score;
            autoSubtitle = static_cast<qint32>(i);
        }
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
        // Best first: a caption file or subtitle track asked for, the
        // input's own captions (A/53, a c608 track), a caption file beside
        // it (SCC, then text subtitles), then one of its subtitle tracks
        QString problem;
        const SubtitleTrack *requestedTrack = requestedSubtitleTrack(problem);
        if (!problem.isEmpty()) {
            qCritical().noquote() << problem;
            return false;
        }
        const bool requested = !options.captionFile.isEmpty() || requestedTrack != nullptr;
        const QString sccSidecar = requested ? QString() : sidecarFile(options.fileName, {QStringLiteral("scc")});
        const QString textSidecar = requested ? QString() : sidecarFile(options.fileName, subtitleSuffixes);
        const bool autoTrack = !requested && options.subtitles == QStringLiteral("auto") && autoSubtitle >= 0;

        if (!options.captionFile.isEmpty()) {
            const QFileInfo captionInfo(options.captionFile);
            if (!captionInfo.isFile()) {
                qCritical().noquote() << "Cannot open caption file" << options.captionFile;
                return false;
            }
            const bool read = (captionInfo.suffix().compare(QStringLiteral("scc"), Qt::CaseInsensitive) == 0)
                                  ? readSccCaptions(options.captionFile)
                                  : readSubtitleCaptions(options.captionFile, -1, QStringLiteral("subtitle file %1").arg(captionInfo.fileName()));
            if (!read) {
                return false;
            }
        } else if (requestedTrack != nullptr) {
            if (!readSubtitleCaptions(options.fileName, requestedTrack->index,
                                      QStringLiteral("subtitle track %1").arg(requestedTrack->describe()))) {
                return false;
            }
        } else if (videoIndex >= 0
                   && (hasA53 || (options.captions == QStringLiteral("on") && c608Index < 0 && sccSidecar.isEmpty()
                                  && textSidecar.isEmpty() && !autoTrack))) {
            readA53Captions();
        }
        if (!captionsOn && !requested && videoIndex >= 0 && c608Index >= 0) {
            readC608Captions();
        }
        if (!captionsOn && !sccSidecar.isEmpty()) {
            readSccCaptions(sccSidecar);
        }
        if (!captionsOn && !textSidecar.isEmpty()) {
            readSubtitleCaptions(textSidecar, -1, QStringLiteral("subtitle file %1 beside the input").arg(QFileInfo(textSidecar).fileName()));
        }
        if (!captionsOn && autoTrack) {
            const SubtitleTrack &track = subtitleTracks[autoSubtitle];
            readSubtitleCaptions(options.fileName, track.index, QStringLiteral("subtitle track %1").arg(track.describe()));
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

QString MediaInput::SubtitleTrack::describe() const
{
    QString text = QString::number(number);
    if (!language.isEmpty()) {
        text += QLatin1Char(' ') + language;
    }
    text += QStringLiteral(" (%1%2)").arg(codec, isText ? QString() : QStringLiteral(", pictures: cannot become captions"));
    if (!title.isEmpty()) {
        text += QStringLiteral(" \"%1\"").arg(title);
    }
    if (isDefault) {
        text += QStringLiteral(" [default]");
    }
    if (forced) {
        text += QStringLiteral(" [forced]");
    }
    if (hearingImpaired) {
        text += QStringLiteral(" [SDH]");
    }
    return text;
}

// The subtitle track --cc-subtitles names by number, if it does; problem
// says why it cannot be used
const MediaInput::SubtitleTrack *MediaInput::requestedSubtitleTrack(QString &problem) const
{
    problem.clear();
    bool isNumber = false;
    const qint32 number = options.subtitles.toInt(&isNumber);
    if (!isNumber) {
        return nullptr;
    }
    if (number < 1 || number > static_cast<qint32>(subtitleTracks.size())) {
        problem = subtitleTracks.empty()
                      ? QStringLiteral("--cc-subtitles %1: the input has no subtitle tracks").arg(number)
                      : QStringLiteral("--cc-subtitles %1: the input's subtitle tracks are 1-%2").arg(number).arg(subtitleTracks.size());
        return nullptr;
    }
    const SubtitleTrack &track = subtitleTracks[number - 1];
    if (!track.isText) {
        problem = QStringLiteral("--cc-subtitles %1: %2 subtitles are pictures, which cannot become captions")
                      .arg(number).arg(track.codec);
        return nullptr;
    }
    return &track;
}

// Text subtitles (a track of the input, or a subtitle file when streamIndex
// is -1) as pop-on captions on CC1 [CTA]. ffmpeg turns any text format into
// ASS events. Each caption is loaded into the decoder's hidden memory while
// the one before it is shown, and End Of Caption swaps them on the
// subtitle's first frame; Erase Displayed Memory clears the screen in gaps.
bool MediaInput::readSubtitleCaptions(const QString &fileName, qint32 streamIndex, const QString &description)
{
    qInfo().noquote() << QStringLiteral("Reading %1...").arg(description);
    if (ffmpegPath.isEmpty()) {
        ffmpegPath = findTool(QStringLiteral("ffmpeg"));
    }
    // -copyts keeps the times on the video's clock (and a subtitle file's as
    // written, rather than from its first subtitle)
    bool ok = false;
    const QString ass = QString::fromUtf8(runProbe({QStringLiteral("-nostdin"), QStringLiteral("-hide_banner"),
                                                    QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-copyts"),
                                                    QStringLiteral("-i"), fileName, QStringLiteral("-map"),
                                                    streamIndex >= 0 ? QStringLiteral("0:%1").arg(streamIndex) : QStringLiteral("0:s:0"),
                                                    QStringLiteral("-c:s"), QStringLiteral("ass"), QStringLiteral("-f"), QStringLiteral("ass"),
                                                    QStringLiteral("pipe:1")}, ok, ffmpegPath));
    if (!ok) {
        qWarning().noquote() << "Could not read" << description << "(only text subtitles can become captions)";
        return false;
    }

    // Output frame of an ASS time (H:MM:SS.cc). A track's times are on the
    // video's clock; a file's count from the start of the video.
    const double timeOrigin = (streamIndex < 0) ? 0.0 : ((firstFrameTime >= 0.0) ? firstFrameTime : startTime);
    const auto toFrame = [&](const QString &text, bool &valid) {
        const QStringList parts = text.trimmed().split(QLatin1Char(':'));
        valid = parts.size() == 3;
        const double seconds = valid ? (parts[0].toDouble() * 3600.0) + (parts[1].toDouble() * 60.0) + parts[2].toDouble() : 0.0;
        return static_cast<qint64>(std::llround((seconds - timeOrigin) * timeScale * outputRate));
    };

    // Characters as CTA-608 codes; an accented letter the character sets
    // lack becomes its letter, anything else '?'
    qint64 missing = 0;
    const auto addCharacter = [&missing](std::vector<CaptionCell> &line, char32_t c, bool italic) {
        if (c == 0x2026) {
            line.insert(line.end(), 3, CaptionCell {0x2E, 0, italic});
            return;
        }
        if ((c < 0x20 && c != 0x09) || c == 0x00AD || (c >= 0x200B && c <= 0x200F) || c == 0xFEFF) {
            return;
        }
        quint16 code = 0x3F;
        quint8 fallback = 0;
        if (!cta608Code(c, code, fallback)) {
            const QString letter = QString::fromUcs4(&c, 1).normalized(QString::NormalizationForm_D);
            if (letter.isEmpty() || !cta608Code(letter.at(0).unicode(), code, fallback)) {
                code = 0x3F;
                fallback = 0;
                missing++;
            }
        }
        line.push_back({code, fallback, italic});
    };

    // --- Read the ASS styles and events ---
    struct Style {
        bool italic = false;
        qint32 alignment = 2;   // as on a numeric keypad: 1-3 bottom, 4-6 middle, 7-9 top
    };
    struct Event {
        qint64 start;
        qint64 end;
        qint32 alignment;
        std::vector<std::vector<CaptionCell>> lines;
    };
    // SSA (v4) styles and every \a tag number alignments 1-3 bottom, 5-7
    // top, 9-11 middle
    const auto fromLegacy = [](qint32 alignment) {
        return (alignment >= 9) ? alignment - 5 : ((alignment >= 5) ? alignment + 2 : alignment);
    };
    QMap<QString, Style> styles;
    QStringList styleFormat;
    QStringList eventFormat;
    QString section;
    bool legacyStyles = false;
    std::vector<Event> events;
    qint64 subtitles = 0;
    for (QString line : ass.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            section = line.toLower();
            legacyStyles = legacyStyles || section == QStringLiteral("[v4 styles]");
            continue;
        }
        const qsizetype colon = line.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            continue;
        }
        const QString key = line.left(colon).trimmed();
        const QString value = line.mid(colon + 1);
        if (key == QStringLiteral("Format")) {
            QStringList names;
            for (const QString &name : value.split(QLatin1Char(','))) {
                names << name.trimmed().toLower();
            }
            (section == QStringLiteral("[events]") ? eventFormat : styleFormat) = names;
        } else if (key == QStringLiteral("Style")) {
            const QStringList values = value.split(QLatin1Char(','));
            const qsizetype nameAt = styleFormat.indexOf(QStringLiteral("name"));
            const qsizetype italicAt = styleFormat.indexOf(QStringLiteral("italic"));
            const qsizetype alignmentAt = styleFormat.indexOf(QStringLiteral("alignment"));
            if (nameAt < 0 || nameAt >= values.size()) {
                continue;
            }
            Style style;
            if (italicAt >= 0 && italicAt < values.size()) {
                style.italic = values[italicAt].trimmed() != QStringLiteral("0");
            }
            const qint32 alignment = (alignmentAt >= 0 && alignmentAt < values.size()) ? values[alignmentAt].trimmed().toInt() : 2;
            style.alignment = legacyStyles ? fromLegacy(alignment) : alignment;
            if (style.alignment < 1 || style.alignment > 9) {
                style.alignment = 2;
            }
            styles.insert(values[nameAt].trimmed(), style);
        } else if (key == QStringLiteral("Dialogue") && !eventFormat.isEmpty()) {
            // The fields, the last (the text) keeping its commas
            QStringList values;
            qsizetype from = 0;
            while (values.size() + 1 < eventFormat.size()) {
                const qsizetype comma = value.indexOf(QLatin1Char(','), from);
                if (comma < 0) {
                    break;
                }
                values << value.mid(from, comma - from).trimmed();
                from = comma + 1;
            }
            if (values.size() + 1 != eventFormat.size()) {
                continue;
            }
            values << value.mid(from);
            subtitles++;

            const qsizetype styleAt = eventFormat.indexOf(QStringLiteral("style"));
            QString styleName = (styleAt >= 0) ? values[styleAt] : QString();
            while (styleName.startsWith(QLatin1Char('*'))) {
                styleName.remove(0, 1);
            }
            const Style style = styles.value(styleName, styles.value(QStringLiteral("Default")));
            const qsizetype startAt = eventFormat.indexOf(QStringLiteral("start"));
            const qsizetype endAt = eventFormat.indexOf(QStringLiteral("end"));
            bool startValid = false;
            bool endValid = false;
            Event event {(startAt >= 0) ? toFrame(values[startAt], startValid) : 0,
                         (endAt >= 0) ? toFrame(values[endAt], endValid) : 0, style.alignment, {}};

            // The text: override tags in braces (italics, alignment, reset,
            // drawings, whose commands are not text), \N line breaks, \n and
            // \h spaces
            std::vector<std::vector<CaptionCell>> rawLines(1);
            bool italic = style.italic;
            bool drawing = false;
            bool aligned = false;
            const QList<uint> text = values.last().toUcs4();
            for (qsizetype i = 0; i < text.size(); i++) {
                const char32_t c = text[i];
                if (c == '{') {
                    const qsizetype close = text.indexOf('}', i);
                    if (close < 0) {
                        break;
                    }
                    const QString block = QString::fromUcs4(reinterpret_cast<const char32_t *>(text.constData() + i + 1), close - i - 1);
                    for (QString tag : block.split(QLatin1Char('\\'), Qt::SkipEmptyParts)) {
                        tag = tag.trimmed();
                        if (tag == QStringLiteral("i1")) {
                            italic = true;
                        } else if (tag == QStringLiteral("i0")) {
                            italic = false;
                        } else if (tag == QStringLiteral("i")) {
                            italic = style.italic;
                        } else if (tag.startsWith(QLatin1Char('r'))) {
                            italic = styles.value(tag.mid(1), style).italic;
                        } else if (tag.size() > 1 && tag.startsWith(QLatin1Char('p')) && tag.at(1).isDigit()) {
                            drawing = tag.mid(1).toInt() > 0;
                        } else if (!aligned && tag.size() > 2 && tag.startsWith(QStringLiteral("an")) && tag.at(2).isDigit()) {
                            const qint32 alignment = tag.mid(2).toInt();
                            if (alignment >= 1 && alignment <= 9) {
                                event.alignment = alignment;
                                aligned = true;
                            }
                        } else if (!aligned && tag.size() > 1 && tag.startsWith(QLatin1Char('a')) && tag.at(1).isDigit()) {
                            const qint32 alignment = fromLegacy(tag.mid(1).toInt());
                            if (alignment >= 1 && alignment <= 9) {
                                event.alignment = alignment;
                                aligned = true;
                            }
                        }
                    }
                    i = close;
                    continue;
                }
                if (drawing) {
                    continue;
                }
                if (c == '\\' && i + 1 < text.size() && (text[i + 1] == 'N' || text[i + 1] == 'n' || text[i + 1] == 'h')) {
                    if (text[i + 1] == 'N') {
                        rawLines.emplace_back();
                    } else {
                        rawLines.back().push_back({0x20, 0, italic});
                    }
                    i++;
                    continue;
                }
                addCharacter(rawLines.back(), c, italic);
            }

            // Single spaces between words, none at the ends; no empty lines
            for (const std::vector<CaptionCell> &rawLine : rawLines) {
                std::vector<CaptionCell> cells;
                for (const CaptionCell &cell : rawLine) {
                    if (cell.code != 0x20 || (!cells.empty() && cells.back().code != 0x20)) {
                        cells.push_back(cell);
                    }
                }
                while (!cells.empty() && cells.back().code == 0x20) {
                    cells.pop_back();
                }
                // Italics go by words. A mid-row code turns them on or off
                // and shows as a space: in place of a real one, or else in a
                // column of its own ("mundo ." for an upright full stop
                // after an italic word). So a word's punctuation takes the
                // italics of its letters, and a space between two italic (or
                // two upright) characters takes theirs.
                for (size_t start = 0; start < cells.size();) {
                    size_t end = start;
                    bool italicLetters = false;
                    bool uprightLetters = false;
                    for (; end < cells.size() && cells[end].code != 0x20; end++) {
                        if (QChar::isLetterOrNumber(cellCharacter(cells[end]))) {
                            (cells[end].italic ? italicLetters : uprightLetters) = true;
                        }
                    }
                    if (italicLetters != uprightLetters) {
                        for (size_t j = start; j < end; j++) {
                            cells[j].italic = italicLetters;
                        }
                    }
                    start = end + 1;
                }
                for (size_t j = 1; j + 1 < cells.size(); j++) {
                    if (cells[j].code == 0x20 && cells[j - 1].italic == cells[j + 1].italic) {
                        cells[j].italic = cells[j - 1].italic;
                    }
                }
                if (!cells.empty()) {
                    event.lines.push_back(cells);
                }
            }
            if (startValid && endValid && !event.lines.empty()) {
                events.push_back(event);
            }
        }
    }
    if (missing > 0) {
        qWarning().noquote() << QStringLiteral("%1: %2 characters have no CTA-608 equivalent and show as '?'").arg(description).arg(missing);
    }

    // A subtitle without an end lasts until the next starts, at most 5 s
    std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.start < b.start; });
    for (size_t i = 0; i < events.size(); i++) {
        if (events[i].end <= events[i].start) {
            events[i].end = events[i].start + std::llround(5.0 * outputRate);
            for (size_t j = i + 1; j < events.size(); j++) {
                if (events[j].start > events[i].start) {
                    events[i].end = std::min(events[i].end, events[j].start);
                    break;
                }
            }
        }
        events[i].start = std::max<qint64>(0, events[i].start);
    }

    // --- Captions: each change of what is on screen ---
    // Subtitles that overlap show together, the earlier first, without
    // repeating a line (typeset signs often repeat one on several layers)
    struct Segment {
        qint64 start;
        qint64 end;
        qint32 alignment;
        std::vector<std::vector<CaptionCell>> lines;
    };
    std::vector<qint64> bounds;
    for (const Event &event : events) {
        bounds.push_back(event.start);
        bounds.push_back(event.end);
    }
    std::sort(bounds.begin(), bounds.end());
    bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
    std::vector<Segment> segments;
    for (size_t b = 0; b + 1 < bounds.size(); b++) {
        Segment segment {bounds[b], bounds[b + 1], 2, {}};
        for (const Event &event : events) {
            if (event.start > segment.start || event.end < segment.end) {
                continue;
            }
            if (segment.lines.empty()) {
                segment.alignment = event.alignment;
            }
            for (const std::vector<CaptionCell> &line : event.lines) {
                if (std::find(segment.lines.begin(), segment.lines.end(), line) == segment.lines.end()) {
                    segment.lines.push_back(line);
                }
            }
        }
        if (segment.lines.empty()) {
            continue;
        }
        if (!segments.empty() && segments.back().end == segment.start && segments.back().alignment == segment.alignment
            && segments.back().lines == segment.lines) {
            segments.back().end = segment.end;
        } else {
            segments.push_back(segment);
        }
    }

    // Columns a row takes: its characters, and a mid-row code (shown as a
    // space) where italics start or stop, in place of a space if there is
    // one there
    const auto rowWidth = [](const std::vector<CaptionCell> &row) {
        qint32 width = 0;
        bool italic = false;
        for (size_t i = 0; i < row.size(); i++) {
            if (row[i].code == 0x20 && i + 1 < row.size() && row[i + 1].italic != italic) {
                italic = row[i + 1].italic;
            } else if (row[i].italic != italic) {
                italic = row[i].italic;
                width++;
            }
            width++;
        }
        return width;
    };

    // Preamble address codes for rows 1-15: first byte, and the second for
    // white at indent 0 (each 4 columns more adds 2) [CTA]
    static const quint8 pacCodes[15][2] = {
        {0x11, 0x50}, {0x11, 0x70}, {0x12, 0x50}, {0x12, 0x70}, {0x15, 0x50}, {0x15, 0x70}, {0x16, 0x50}, {0x16, 0x70},
        {0x17, 0x50}, {0x17, 0x70}, {0x10, 0x50}, {0x13, 0x50}, {0x13, 0x70}, {0x14, 0x50}, {0x14, 0x70},
    };
    constexpr qint32 columns = 32;
    constexpr qint32 maxRows = 4;

    // Each caption's rows (32 columns, broken between words; more than four
    // rows go in turn, sharing the time) and what loads them
    struct Caption {
        qint64 start;
        qint64 end;
        std::vector<CaptionUnit> units;
    };
    std::vector<Caption> captions;
    for (const Segment &segment : segments) {
        std::vector<std::vector<CaptionCell>> rows;
        for (const std::vector<CaptionCell> &line : segment.lines) {
            std::vector<CaptionCell> row;
            size_t i = 0;
            while (i < line.size()) {
                // The next word, and the space before it
                const size_t wordStart = (line[i].code == 0x20) ? i + 1 : i;
                size_t wordEnd = wordStart;
                while (wordEnd < line.size() && line[wordEnd].code != 0x20) {
                    wordEnd++;
                }
                std::vector<CaptionCell> candidate = row;
                candidate.insert(candidate.end(), line.begin() + (row.empty() ? wordStart : i), line.begin() + wordEnd);
                if (rowWidth(candidate) <= columns) {
                    row = candidate;
                    i = wordEnd;
                } else if (!row.empty()) {
                    rows.push_back(row);
                    row.clear();
                    i = wordStart;
                } else {
                    // A word longer than a row: as much of it as fits
                    size_t fit = wordStart + 1;
                    while (fit < wordEnd && rowWidth(std::vector<CaptionCell>(line.begin() + wordStart, line.begin() + fit + 1)) <= columns) {
                        fit++;
                    }
                    rows.emplace_back(line.begin() + wordStart, line.begin() + fit);
                    i = fit;
                }
            }
            if (!row.empty()) {
                rows.push_back(row);
            }
        }

        const size_t pages = (rows.size() + maxRows - 1) / maxRows;
        for (size_t page = 0; page < pages; page++) {
            const qint64 length = segment.end - segment.start;
            Caption caption {segment.start + (length * static_cast<qint64>(page)) / static_cast<qint64>(pages),
                             segment.start + (length * static_cast<qint64>(page + 1)) / static_cast<qint64>(pages), {}};
            std::vector<CaptionUnit> &units = caption.units;
            quint8 waiting = 0;   // a standard character waiting for a second
            const auto sendWaiting = [&]() {
                if (waiting != 0) {
                    units.push_back({waiting, 0, false});
                    waiting = 0;
                }
            };
            const auto character = [&](quint8 c) {
                if (waiting != 0) {
                    units.push_back({waiting, c, false});
                    waiting = 0;
                } else {
                    waiting = c;
                }
            };
            const auto control = [&](quint8 byte0, quint8 byte1) {
                sendWaiting();
                // The same code again straight after would be taken for its
                // repeat: a null pair between keeps both
                if (!units.empty() && units.back().doubled && units.back().byte0 == byte0 && units.back().byte1 == byte1) {
                    units.push_back({0, 0, false});
                }
                units.push_back({byte0, byte1, true});
            };

            control(0x14, 0x20);    // Resume Caption Loading (pop-on)
            control(0x14, 0x2E);    // Erase Non-displayed Memory
            const size_t firstRow = page * maxRows;
            const qint32 rowCount = static_cast<qint32>(std::min<size_t>(maxRows, rows.size() - firstRow));
            const qint32 topRow = (segment.alignment >= 7) ? 1 : ((segment.alignment >= 4) ? 8 - (rowCount / 2) : 16 - rowCount);
            for (qint32 r = 0; r < rowCount; r++) {
                const std::vector<CaptionCell> &row = rows[firstRow + r];
                // Placed by indent (multiples of 4 columns): left, right, or
                // as near the centre as that allows
                const qint32 width = rowWidth(row);
                const qint32 horizontal = (segment.alignment - 1) % 3;
                const qint32 rightmost = ((columns - width) / 4) * 4;
                const qint32 indent = (horizontal == 0) ? 0
                                      : ((horizontal == 2) ? rightmost : std::min(rightmost, (((columns - width) / 2 + 2) / 4) * 4));
                const quint8 *pac = pacCodes[topRow + r - 1];
                control(pac[0], static_cast<quint8>(pac[1] + (indent / 4) * 2));
                bool italic = false;
                for (size_t i = 0; i < row.size(); i++) {
                    const CaptionCell &cell = row[i];
                    // Italics on (mid-row code 0x112E) or off (white, 0x1120)
                    if (cell.code == 0x20 && i + 1 < row.size() && row[i + 1].italic != italic) {
                        italic = row[i + 1].italic;
                        control(0x11, italic ? 0x2E : 0x20);
                        continue;
                    }
                    if (cell.italic != italic) {
                        italic = cell.italic;
                        control(0x11, italic ? 0x2E : 0x20);
                    }
                    if (cell.code < 0x100) {
                        character(static_cast<quint8>(cell.code));
                    } else if ((cell.code >> 8) == 0x11) {
                        control(0x11, static_cast<quint8>(cell.code & 0xFF));
                    } else {
                        character(cell.fallback);
                        control(static_cast<quint8>(cell.code >> 8), static_cast<quint8>(cell.code & 0xFF));
                    }
                }
            }
            sendWaiting();
            captions.push_back(caption);
        }
    }

    // --- Send them: one byte pair a frame ---
    // Each caption is loaded just before its start (as caption files do),
    // or as soon as the one before it is shown. One that cannot be loaded
    // by its start is shown late, or left out if it would be shown for less
    // than a third of a second (or half its time), so that the rest keep
    // their timing.
    std::map<qint64, std::pair<quint8, quint8>> schedule;
    const auto isFree = [&schedule](qint64 frame) { return schedule.find(frame) == schedule.end(); };
    const auto freePair = [&isFree](qint64 frame) {
        while (!isFree(frame) || !isFree(frame + 1)) {
            frame++;
        }
        return frame;
    };
    const auto put = [&schedule](qint64 frame, quint8 byte0, quint8 byte1, bool doubled) {
        schedule[frame] = {byte0, byte1};
        if (doubled) {
            schedule[frame + 1] = {byte0, byte1};
        }
    };
    // Erase and End Of Caption codes follow an empty frame (kept empty with
    // a null pair), where an SCC file starts a new line: readers that time a
    // whole line by its first code, as ffmpeg's does, then time them right
    const auto codeFrame = [&isFree, &freePair](qint64 frame) {
        frame = freePair(frame);
        while (frame > 0 && !isFree(frame - 1)) {
            frame = freePair(frame + 1);
        }
        return frame;
    };
    const auto putCode = [&schedule, &put](qint64 frame, quint8 byte1) {
        if (frame > 0) {
            schedule[frame - 1] = {0x00, 0x00};
        }
        put(frame, 0x14, byte1, true);
    };
    const qint64 shortest = std::max<qint64>(1, std::llround(outputRate / 3.0));
    qint64 cursor = 0;
    qint64 eraseAt = -1;    // when the caption on screen ends, until it is erased or replaced
    qint64 late = 0;
    qint64 latest = 0;
    qint64 leftOut = 0;
    qint64 shown = 0;
    qint64 shownInRange = 0;    // within --frames
    qint64 firstShown = -1;
    for (const Caption &caption : captions) {
        // Erase the screen at the end of the caption before, unless this one
        // replaces it within a few frames
        if (eraseAt >= 0 && caption.start - eraseAt >= 3) {
            putCode(codeFrame(eraseAt), 0x2C);
            eraseAt = -1;
        }
        // Frames the load takes, with room for an erase code in the middle
        // (with the empty frame before it, and a frame left over beside it
        // when a code sent twice does not fit), and the empty frame before
        // End Of Caption
        qint64 needed = 5;
        for (const CaptionUnit &unit : caption.units) {
            needed += unit.doubled ? 2 : 1;
        }
        std::vector<qint64> frames;
        qint64 frame = std::max(cursor, caption.start - needed);
        for (const CaptionUnit &unit : caption.units) {
            if (unit.doubled) {
                frame = freePair(frame);
            } else {
                while (!isFree(frame)) {
                    frame++;
                }
            }
            frames.push_back(frame);
            frame += unit.doubled ? 2 : 1;
        }
        // (not straight after the load: its frames are not in the schedule yet)
        const qint64 endOfCaption = codeFrame(std::max(frame + 1, caption.start));
        if (caption.end - endOfCaption < std::min(shortest, (caption.end - caption.start + 1) / 2)) {
            leftOut++;
            if (eraseAt >= 0) {
                putCode(codeFrame(eraseAt), 0x2C);
                eraseAt = -1;
            }
            continue;
        }
        for (size_t u = 0; u < caption.units.size(); u++) {
            put(frames[u], caption.units[u].byte0, caption.units[u].byte1, caption.units[u].doubled);
        }
        putCode(endOfCaption, 0x2F);    // End Of Caption: show it
        if (endOfCaption > caption.start) {
            late++;
            latest = std::max(latest, endOfCaption - caption.start);
        }
        shown++;
        if (firstShown < 0) {
            firstShown = endOfCaption;
        }
        if (endOfCaption < options.maxFrames) {
            shownInRange++;
        }
        cursor = endOfCaption + 2;
        eraseAt = std::max(caption.end, cursor);
    }
    if (eraseAt >= 0) {
        putCode(codeFrame(eraseAt), 0x2C);
    }

    for (const auto &entry : schedule) {
        captionPairs.push_back({entry.first / outputRate, 0, withParity(entry.second.first), withParity(entry.second.second)});
    }
    tbcDebugStream() << "MediaInput:" << description << "-" << events.size() << "subtitles," << captions.size()
                     << "captions, timed from" << timeOrigin << "s";
    if (shown == 0) {
        qWarning().noquote() << description << "has no subtitles to caption";
        return true;
    }

    QStringList notes;
    if (late > 0) {
        notes << QStringLiteral("%1 shown late, by up to %2 frames").arg(late).arg(latest);
    }
    if (leftOut > 0) {
        notes << QStringLiteral("%1 left out, too short to send in time").arg(leftOut);
    }
    if (options.maxFrames > 0 && shownInRange < shown) {
        notes << (shownInRange > 0
                      ? QStringLiteral("%1 within the %2 frames encoded").arg(shownInRange).arg(options.maxFrames)
                      : QStringLiteral("none within the %1 frames encoded: the first is shown at frame %2 (%3 s)")
                            .arg(options.maxFrames).arg(firstShown).arg(firstShown / outputRate, 0, 'f', 1));
    }
    const auto count = [](qint64 n, const char *singular, const char *plural) {
        return QStringLiteral("%1 %2").arg(n).arg(QLatin1String(n == 1 ? singular : plural));
    };
    captionOrigin = QStringLiteral("%1 as pop-on captions (%2, %3%4)")
                        .arg(description, count(subtitles, "subtitle", "subtitles"), count(shown, "caption", "captions"),
                             notes.isEmpty() ? QString() : QStringLiteral("; ") + notes.join(QStringLiteral(", ")));
    captionRate = outputRate;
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
        const QString sccSidecar = sidecarFile(options.fileName, {QStringLiteral("scc")});
        const QString textSidecar = sidecarFile(options.fileName, subtitleSuffixes);
        if (!options.captionFile.isEmpty()) {
            captionSources << QStringLiteral("%1 (--cc-file)").arg(QFileInfo(options.captionFile).fileName());
        }
        for (const QString &sidecar : {sccSidecar, textSidecar}) {
            if (!sidecar.isEmpty()) {
                captionSources << QStringLiteral("%1 beside the input").arg(QFileInfo(sidecar).fileName());
            }
        }
        qInfo().noquote() << "Caption sources:" << (captionSources.isEmpty() ? QStringLiteral("none found") : captionSources.join(QStringLiteral(", ")));
        if (!subtitleTracks.empty()) {
            QStringList tracks;
            for (const SubtitleTrack &track : subtitleTracks) {
                tracks << track.describe();
            }
            qInfo().noquote() << "Subtitle tracks:" << tracks.join(QStringLiteral("; "));
        }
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

            QString problem;
            const SubtitleTrack *requestedTrack = requestedSubtitleTrack(problem);
            const QFileInfo captionInfo(options.captionFile);
            const bool captionFileIsScc = captionInfo.suffix().compare(QStringLiteral("scc"), Qt::CaseInsensitive) == 0;
            QString captionPlan;
            if (options.captions == QStringLiteral("off")) {
                captionPlan = QStringLiteral("off (--cc off)");
            } else if (!options.captionFile.isEmpty()) {
                captionPlan = QStringLiteral("from %1 (--cc-file)%2")
                                  .arg(captionInfo.fileName(), captionFileIsScc ? QString() : QStringLiteral(", as pop-on captions"));
            } else if (!problem.isEmpty()) {
                captionPlan = QStringLiteral("cannot encode: ") + problem;
            } else if (requestedTrack != nullptr) {
                captionPlan = QStringLiteral("from subtitle track %1 (--cc-subtitles), as pop-on captions").arg(requestedTrack->describe());
            } else if (hasA53) {
                captionPlan = QStringLiteral("from the A/53 user data");
            } else if (c608Index >= 0) {
                captionPlan = QStringLiteral("from the CEA-608 track");
            } else if (!sccSidecar.isEmpty()) {
                captionPlan = QStringLiteral("from %1 beside the input").arg(QFileInfo(sccSidecar).fileName());
            } else if (!textSidecar.isEmpty()) {
                captionPlan = QStringLiteral("from %1 beside the input, as pop-on captions").arg(QFileInfo(textSidecar).fileName());
            } else if (options.subtitles == QStringLiteral("auto") && autoSubtitle >= 0) {
                captionPlan = QStringLiteral("from subtitle track %1, as pop-on captions").arg(subtitleTracks[autoSubtitle].describe());
            } else if (options.captions == QStringLiteral("on")) {
                captionPlan = QStringLiteral("none found yet: the encode reads all the A/53 user data, else sends null characters");
            } else {
                captionPlan = QStringLiteral("none");
                if (!subtitleTracks.empty() && options.subtitles == QStringLiteral("auto")) {
                    captionPlan += QStringLiteral(" (the subtitle tracks are pictures, which cannot become captions)");
                } else if (autoSubtitle >= 0) {
                    captionPlan += QStringLiteral(" (--cc-subtitles off)");
                } else if (subtitleTracks.empty()) {
                    captionPlan += QStringLiteral(" (nothing in or beside the input; --cc-file takes an SCC or subtitle file, "
                                                  "or a video file with text subtitles)");
                }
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
