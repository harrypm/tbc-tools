/************************************************************************

    encoder.h

    tbc-chroma-encoder - Composite video encoder
    Copyright (C) 2019-2022 Adam Sampson
    Copyright (C) 2022 Phillip Blucas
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

#ifndef ENCODER_H
#define ENCODER_H

#include <QByteArray>
#include <QFile>
#include <QIODevice>
#include <QThreadPool>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

#include "tbcmetadata.h"

// Limits, zero points and scaling factors (from 0-1) for Y'CbCr colour representations
// [Poynton ch25 p305] [BT.601-7 sec 2.5.3]
static constexpr double ONE_MINUS_Kb = 1.0 - 0.114;
static constexpr double ONE_MINUS_Kr = 1.0 - 0.299;
static constexpr double Y_ZERO = 16.0 * 256.0;
static constexpr double Y_SCALE = 219.0 * 256.0;
static constexpr double C_ZERO = 128.0 * 256.0;
static constexpr double C_SCALE = 112.0 * 256.0;

// kB = sqrt(209556997.0 / 96146491.0) / 3.0
// kR = sqrt(221990474.0 / 288439473.0)
// [Poynton eq 28.1 p336]
static constexpr double kB = 0.49211104112248356308804691718185;
static constexpr double kR = 0.87728321993817866838972487283129;

// [Poynton eq 25.5 p307]
static constexpr double cbScale = ONE_MINUS_Kb * kB / C_SCALE;
static constexpr double crScale = ONE_MINUS_Kr * kR / C_SCALE;

// Types of sync pulse [Poynton p521 for PAL, p502 for NTSC]
enum SyncPulseType {
    NONE = 0,
    NORMAL,
    EQUALIZATION,
    BROAD
};

// VBI data to insert into one frame
struct FrameVbi {
    // VITC, in the layout of TbcMetaData::Vitc::vitcData. The encoder sets
    // the field mark bit itself on the second field.
    bool hasVitc = false;
    std::array<qint32, 8> vitcData {};

    // CTA-608 byte pairs (with their parity bits) for the caption line of
    // the first and second field
    bool hasCaptions = false;
    std::array<std::array<quint8, 2>, 2> captions {{{0x80, 0x80}, {0x80, 0x80}}};
};

class Encoder
{
public:
    // Constructor.
    // This only sets the member variables it takes as parameters; subclasses
    // must initialise the VideoParameters, compute the active region and
    // resize inputFrame.
    Encoder(QIODevice &input, QFile &tbcFile, QFile &chromaFile, TbcMetaData &metaData,
            int fieldOffset, bool isComponent);
    virtual ~Encoder() = default;

    // Place the input image on frame lines [top, top + height) instead of the
    // standard active area (the input frame size changes to match)
    void setRaster(qint32 top, qint32 height);

    // Insert VITC on the given field lines and/or CTA-608 data on the given
    // caption field line (-1 for none) of both fields, taking each frame's
    // data from vbiForFrame
    void setVbi(const std::vector<qint32> &vitcFieldLines, qint32 captionFieldLine,
                std::function<void(qint32 frameNo, FrameVbi &vbi)> vbiForFrame);

    // Optional settings: worker threads (0 = one per logical CPU), the frame
    // count to report progress against (0 = unknown), the most frames to
    // encode (0 = all), and the 16:9 flag
    void setThreads(qint32 threads);
    void setExpectedFrames(qint64 frames);
    void setFrameLimit(qint64 frames);
    void setWidescreen(bool widescreen);

    // Where the input image goes in each line: the 0H position on the first
    // line of the frame, in samples from the start of the line, and the first
    // sample and width of the input raster
    double zeroHPosition() const;
    qint32 rasterLeft() const;
    qint32 rasterWidth() const;
    const TbcMetaData::VideoParameters &parameters() const;

    // Encode input RGB/YCbCr stream to TBC.
    // Returns true on success; on failure, prints an error and returns false.
    bool encode();

    // Frames written by encode()
    qint64 framesEncoded() const;

protected:
    qint32 readFrame();
    bool encodeFrame(qint32 frameNo);

    // Fill in the metadata for a generated field
    virtual void getFieldMetadata(qint32 fieldNo, TbcMetaData::Field &fieldData) = 0;

    // Time of 0H on a line, in seconds from the line's first sample
    virtual double lineZeroH(qint32 fieldNo, qint32 frameLine) const = 0;

    // Encode one line of a field into composite video, in units of the
    // blanking-to-white range (0.0 is blanking, 1.0 is white).
    // outputC includes the chroma signal and burst.
    // outputVBS includes the luma signal, blanking and syncs.
    // vbiLine is true on a line that will carry VBI data: no picture or setup.
    // Called from several threads at once, so it must not change the object.
    virtual void encodeLine(qint32 fieldNo, qint32 frameLine, const quint16 *inputData, bool vbiLine,
                            std::vector<double> &outputC, std::vector<double> &outputVBS) const = 0;

    // Scale a line of data to 16-bit samples.
    void convertLine(const std::vector<double> &input, quint16 *output, bool isChroma) const;

    // Write samples to one of the output files.
    // Returns true on success; on failure, prints an error and returns false.
    bool writeSamples(const std::vector<quint16> &samples, QFile &file);

    QIODevice &input;
    QFile &tbcFile;
    QFile &chromaFile;
    TbcMetaData &metaData;
    int fieldOffset;
    bool isComponent;

    TbcMetaData::VideoParameters videoParameters;
    qint32 activeWidth;
    qint32 activeHeight;
    qint32 activeLeft;
    qint32 activeTop;

    QByteArray inputFrame;

    std::vector<qint32> vitcLines;
    qint32 captionLine = -1;
    std::function<void(qint32, FrameVbi &)> vbiSource;
    FrameVbi frameVbi;

    qint32 threadCount = 0;
    QThreadPool threadPool;
    qint64 expectedFrames = 0;
    qint64 frameLimit = 0;
    qint64 numFrames = 0;

    // Composite (or VBS) and chroma samples for a whole frame, in TBC order
    std::vector<quint16> frameSamples;
    std::vector<quint16> chromaSamples;
};

// Generate a gate waveform with raised-cosine transitions, with 50% points at given start and end times
static inline double raisedCosineGate(double t, double startTime, double endTime, double halfRiseTime)
{
    if (t < startTime - halfRiseTime) {
        return 0.0;
    } else if (t < startTime + halfRiseTime) {
        return 0.5 + (0.5 * sin((M_PI / 2.0) * ((t - startTime) / halfRiseTime)));
    } else if (t < endTime - halfRiseTime) {
        return 1.0;
    } else if (t < endTime + halfRiseTime) {
        return 0.5 - (0.5 * sin((M_PI / 2.0) * ((t - endTime) / halfRiseTime)));
    } else {
        return 0.0;
    }
}

#endif
