/************************************************************************

    mediainput.h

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

#ifndef MEDIAINPUT_H
#define MEDIAINPUT_H

#include <QJsonArray>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>
#include <array>
#include <deque>
#include <vector>

#include "encoder.h"
#include "tbcmetadata.h"

// Video from any file the bundled ffmpeg can read, converted to the encoder's
// raster and frame rate, plus the timecode and CTA-608 captions it carries
// for the VBI.
class MediaInput
{
public:
    struct Options {
        QString fileName;
        bool systemAuto = true;
        VideoSystem system = PAL;
        QString aspect = "auto";       // auto, fit, crop, stretch
        QString fieldOrder = "auto";   // auto, tff, bff, progressive
        QString vitc = "auto";         // auto, on, off
        QString captions = "auto";     // auto, on, off
        QString captionFile;           // SCC or text subtitle file; empty: <input>.scc, .srt, ... beside the input
        QString subtitles = "auto";    // text subtitle track to caption: auto, off, or its number (1: the first)
        QString timecodeStart;         // HH:MM:SS:FF (';' before FF for drop frame); empty: from the source
        qint64 maxFrames = 0;          // 0: all
    };

    explicit MediaInput(const Options &options);
    ~MediaInput();

    // A tool bundled with tbc-tools: the directory the Linux launchers
    // declare, then the binary's own directory and the bundle layouts; PATH
    // is only a development fallback. Empty if not found.
    static QString findTool(const QString &name);

    // Read the stream information and choose the video system. Returns false
    // if the file has no video ffprobe can read (notFound is set when
    // ffprobe itself is missing).
    bool probe(bool &notFound);
    VideoSystem system() const;

    // Plan the conversion to the encoder's raster, given where its raster
    // and 0H fall in each line
    void plan(const Encoder &encoder);

    // Raw RGB48/YUV444P16 input: no conversion, but timecode and captions
    // can still come from --timecode-start and --cc-file
    void planRaw(VideoSystem system);

    qint32 rasterTop() const;
    qint32 rasterHeight() const;
    bool isWidescreen() const;
    qint64 expectedFrames() const;

    // Find the timecode and captions to insert (reads the file again)
    bool readVbiSources();
    bool vitcEnabled() const;
    bool captionsEnabled() const;
    void frameVbi(qint32 frameNo, FrameVbi &vbi);

    // Describe the source and the plan
    void printSummary() const;

    // Run ffmpeg; the encoder reads frames from device()
    bool start();
    QIODevice &device();
    bool finish(qint64 framesEncoded);

private:
    struct CaptionPair {
        double time;    // seconds from the first frame of the output
        qint32 field;   // 0: field 1 (CC1/CC2/T1/T2), 1: field 2 (CC3/CC4/T3/T4/XDS)
        quint8 byte0;
        quint8 byte1;
    };

    // A subtitle stream; number counts them from 1 (CEA-608 tracks aside)
    struct SubtitleTrack {
        qint32 index;
        qint32 number;
        QString codec;
        QString language;
        QString title;
        bool isText;    // text subtitles, which can become captions (not pictures)
        bool isDefault;
        bool forced;
        bool hearingImpaired;
        QString describe() const;
    };

    QByteArray runProbe(const QStringList &arguments, bool &ok, const QString &program = QString()) const;
    QJsonArray probeFrames(const QString &interval, bool &ok) const;
    bool readFrameTimecodes();
    bool readDvTimecodes();
    bool readA53Captions();
    bool readC608Captions();
    bool readSccCaptions(const QString &fileName);
    bool readSubtitleCaptions(const QString &fileName, qint32 streamIndex, const QString &description);
    const SubtitleTrack *requestedSubtitleTrack(QString &problem) const;
    void setStartTimecode(const QString &text, double sourceRate, const QString &origin);

    Options options;
    QString ffmpegPath;
    QString ffprobePath;

    // Source stream
    qint32 videoIndex = -1;
    qint32 c608Index = -1;
    QString formatName;
    QString codecName;
    qint32 width = 0;
    qint32 height = 0;
    double sampleAspect = 0.0;
    double sourceRate = 0.0;
    double duration = 0.0;
    double startTime = 0.0;
    qint64 frameCount = 0;
    QString probedFieldOrder;
    QString colourSpace;
    qint32 decoderDelay = 0;    // frames the decoder holds back (ffprobe has_b_frames)
    bool hasA53 = false;
    std::vector<SubtitleTrack> subtitleTracks;
    qint32 autoSubtitle = -1;   // the text track --cc-subtitles auto would use (into subtitleTracks)
    QString timecodeTag;
    QString timecodeTagOrigin;

    // From decoding the first frames: when the first is shown, and the first
    // per-frame timecode (and which frame of those had it)
    double firstFrameTime = -1.0;
    QString firstFrameTimecode;
    bool firstTimecodeIsGop = false;
    qint32 firstTimecodeIndex = 0;
    bool firstGopReplaced = false;  // the first GOP timecode read is the second frame's (see probe())
    bool vbiRead = false;           // readVbiSources() has run (not a --dry-run)

    // Plan
    VideoSystem videoSystem = PAL;
    QString sourceFieldOrder;   // tff, bff or progressive
    QString pictureMapping;
    QString rateConversion;
    double outputRate = 25.0;
    double timeScale = 1.0;     // output time per source time
    bool frameExact = true;     // one output frame per source frame
    qint32 rasterTopLine = 0;
    qint32 rasterRows = 0;
    bool widescreen = false;
    QStringList ffmpegArguments;
    qint64 expected = 0;

    // Timecode: frame numbers counted at nominalRate (30 or 25 frames a
    // second, dropping frames if dropFrame), per output frame or from a start
    bool vitcOn = false;
    QString timecodeOrigin;
    qint32 nominalRate = 25;
    bool dropFrame = false;
    qint64 startTimecode = 0;
    std::vector<qint64> frameTimecodes;

    // Captions, in time order, and what is waiting to go on each field
    bool captionsOn = false;
    QString captionOrigin;
    double captionRate = 0.0;   // byte pairs per second per field in the source
    std::vector<CaptionPair> captionPairs;
    size_t nextCaption = 0;
    std::array<std::deque<std::array<quint8, 2>>, 2> captionQueue;

    QProcess ffmpeg;
};

#endif
