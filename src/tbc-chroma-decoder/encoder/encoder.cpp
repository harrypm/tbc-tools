/************************************************************************

    encoder.cpp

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

/*!
    \class Encoder

    This is the abstract base class for video encoders. A subclass of Encoder
    implements an encoder for a particular video standard.

    References:

    [Poynton] "Digital Video and HDTV Algorithms and Interfaces" by Charles
    Poynton, 2003, first edition, ISBN 1-55860-792-7. Later editions have less
    material about analogue video standards.

    [EBU] "Specification of interfaces for 625-line digital PAL signals",
    (https://tech.ebu.ch/docs/tech/tech3280.pdf) EBU Tech. 3280-E.

    [SMPTE] "System M/NTSC Composite Video Signals Bit-Parallel Digital Interface",
    (https://ieeexplore.ieee.org/document/7290873) SMPTE 244M-2003.

    [Clarke] "Colour encoding and decoding techniques for line-locked sampled
    PAL and NTSC television signals" (https://www.bbc.co.uk/rd/publications/rdreport_1986_02),
    BBC Research Department Report 1986/02, by C.K.P. Clarke.
 */

#include "encoder.h"

#include "vbigenerator.h"

#include <QSemaphore>
#include <QThread>
#include <algorithm>
#include <atomic>

Encoder::Encoder(QIODevice &_input, QFile &_tbcFile, QFile &_chromaFile, TbcMetaData &_metaData,
                 int _fieldOffset, bool _isComponent)
    : input(_input), tbcFile(_tbcFile), chromaFile(_chromaFile), metaData(_metaData),
      fieldOffset(_fieldOffset), isComponent(_isComponent)
{
}

void Encoder::setRaster(qint32 top, qint32 height)
{
    activeTop = top;
    activeHeight = height;
    inputFrame.resize(activeWidth * activeHeight * 3 * 2);
}

void Encoder::setVbi(const std::vector<qint32> &vitcFieldLines, qint32 captionFieldLine,
                     std::function<void(qint32, FrameVbi &)> vbiForFrame)
{
    vitcLines = vitcFieldLines;
    captionLine = captionFieldLine;
    vbiSource = std::move(vbiForFrame);
}

void Encoder::setThreads(qint32 threads)
{
    threadCount = threads;
}

void Encoder::setExpectedFrames(qint64 frames)
{
    expectedFrames = frames;
}

void Encoder::setFrameLimit(qint64 frames)
{
    frameLimit = frames;
}

void Encoder::setWidescreen(bool widescreen)
{
    videoParameters.isWidescreen = widescreen;
}

double Encoder::zeroHPosition() const
{
    return lineZeroH(0, activeTop) * videoParameters.sampleRate;
}

qint32 Encoder::rasterLeft() const
{
    return activeLeft;
}

qint32 Encoder::rasterWidth() const
{
    return activeWidth;
}

const TbcMetaData::VideoParameters &Encoder::parameters() const
{
    return videoParameters;
}

qint64 Encoder::framesEncoded() const
{
    return numFrames;
}

bool Encoder::encode()
{
    // Store video parameters
    metaData.setVideoParameters(videoParameters);

    const size_t frameSize = static_cast<size_t>(2 * videoParameters.fieldHeight) * videoParameters.fieldWidth;
    frameSamples.resize(frameSize);
    if (chromaFile.isOpen()) {
        chromaSamples.resize(frameSize);
    }

    const QString expected = expectedFrames > 0 ? QString::number(expectedFrames) : QStringLiteral("?");

    // Process frames until EOF (or the frame limit)
    numFrames = 0;
    while (frameLimit <= 0 || numFrames < frameLimit) {
        const qint32 result = readFrame();
        if (result == -1) {
            return false;
        } else if (result == 0) {
            break;
        }
        if (!encodeFrame(static_cast<qint32>(numFrames))) {
            return false;
        }
        numFrames++;

        if ((numFrames % 25) == 0) {
            qInfo().noquote() << QString("Progress: %1/%2 frames").arg(numFrames).arg(expected);
        }
    }
    qInfo().noquote() << QString("Progress: %1/%1 frames").arg(numFrames);

    return true;
}

// Read one frame from the input.
// Returns 0 on EOF, 1 on success; on failure, prints an error and returns -1.
qint32 Encoder::readFrame()
{
    qint64 remainBytes = inputFrame.size();
    qint64 posBytes = 0;
    while (remainBytes > 0) {
        const qint64 count = input.read(inputFrame.data() + posBytes, remainBytes);
        if (count < 0) {
            qCritical() << "Error reading from input file";
            return -1;
        } else if (count == 0) {
            // A file is at its end here; a pipe from ffmpeg may just not have
            // the next frame yet
            if (input.waitForReadyRead(-1) || input.bytesAvailable() > 0) {
                continue;
            }
            if (remainBytes == inputFrame.size()) {
                // EOF at the start of a frame
                return 0;
            }
            qCritical() << "Unexpected end of input file";
            return -1;
        }
        remainBytes -= count;
        posBytes += count;
    }

    return 1;
}

// Encode the frame in inputFrame, and write its two fields to the output.
// Returns true on success; on failure, prints an error and returns false.
//
// In a TBC file, the first field is always the one that starts with the
// half-line (i.e. frame line 44 for PAL or 39 for NTSC, counting from 0),
// and holds the even-numbered frame lines.
bool Encoder::encodeFrame(qint32 frameNo)
{
    frameVbi = FrameVbi();
    if (vbiSource) {
        vbiSource(frameNo, frameVbi);
    }

    const qint32 fieldWidth = videoParameters.fieldWidth;
    const qint32 fieldHeight = videoParameters.fieldHeight;
    const qint32 frameLines = 2 * fieldHeight;
    const bool separateChroma = chromaFile.isOpen();

    // Each line depends only on the input and its position in the field
    // sequence, so the lines of a frame are spread over worker threads
    std::atomic<qint32> nextLine(0);
    const auto encodeLines = [&]() {
        std::vector<double> outputC(fieldWidth);
        std::vector<double> outputVBS(fieldWidth);

        for (qint32 frameLine = nextLine++; frameLine < frameLines; frameLine = nextLine++) {
            const qint32 fieldIndex = frameLine % 2;
            const qint32 fieldNo = (frameNo * 2) + fieldIndex;
            const qint32 fieldLine = (frameLine / 2) + 1;

            // VBI data takes the place of any picture on its line
            const bool vitcLine = frameVbi.hasVitc
                                  && std::find(vitcLines.begin(), vitcLines.end(), fieldLine) != vitcLines.end();
            const bool captionDataLine = frameVbi.hasCaptions && fieldLine == captionLine;
            const bool vbiLine = vitcLine || captionDataLine;

            const quint16 *inputData = nullptr;
            if (!vbiLine && frameLine >= activeTop && frameLine < (activeTop + activeHeight)) {
                const qint32 row = frameLine - activeTop;
                if (isComponent) {
                    inputData = reinterpret_cast<const quint16 *>(inputFrame.constData()) + (row * activeWidth);
                } else {
                    inputData = reinterpret_cast<const quint16 *>(inputFrame.constData()) + (row * activeWidth * 3);
                }
            }
            encodeLine(fieldNo, frameLine, inputData, vbiLine, outputC, outputVBS);

            if (vbiLine) {
                const double zeroH = lineZeroH(fieldNo, frameLine);
                if (vitcLine) {
                    VbiGenerator::addVitc(outputVBS, frameVbi.vitcData, fieldIndex == 1,
                                          videoParameters.sampleRate, zeroH, videoParameters.system);
                } else {
                    const auto &pair = frameVbi.captions[fieldIndex];
                    VbiGenerator::addCc608(outputVBS, pair[0], pair[1],
                                           videoParameters.sampleRate, zeroH, videoParameters.system);
                }
            }

            const size_t offset = static_cast<size_t>((fieldIndex * fieldHeight) + (frameLine / 2)) * fieldWidth;
            if (separateChroma) {
                // Write C and VBS to separate output files
                convertLine(outputC, chromaSamples.data() + offset, true);
            } else {
                // Combine C and VBS into a single output file
                for (qint32 x = 0; x < fieldWidth; x++) {
                    outputVBS[x] += outputC[x];
                }
            }
            convertLine(outputVBS, frameSamples.data() + offset, false);
        }
    };

    const qint32 workers = threadCount > 0 ? threadCount : qMax(1, QThread::idealThreadCount());
    if (workers == 1) {
        encodeLines();
    } else {
        // The pool keeps its threads between frames; the semaphore says when
        // every worker has run out of lines
        threadPool.setMaxThreadCount(workers);
        QSemaphore finished(0);
        for (qint32 i = 0; i < workers; i++) {
            threadPool.start([&encodeLines, &finished]() {
                encodeLines();
                finished.release();
            });
        }
        finished.acquire(workers);
    }

    if (!writeSamples(frameSamples, tbcFile)) return false;
    if (separateChroma && !writeSamples(chromaSamples, chromaFile)) return false;

    // Generate field metadata
    for (qint32 fieldIndex = 0; fieldIndex < 2; fieldIndex++) {
        TbcMetaData::Field fieldData;
        getFieldMetadata((frameNo * 2) + fieldIndex, fieldData);
        metaData.appendField(fieldData);
    }

    return true;
}

void Encoder::convertLine(const std::vector<double> &input, quint16 *output, bool isChroma) const
{
    // Scale to a 16-bit output sample and limit the excursion to the
    // permitted sample values. [EBU p6] [SMPTE p6]
    //
    // With PAL line-locked sampling, some colours (e.g. the yellow
    // colourbar) can result in values outside this range because there
    // isn't enough headroom.
    //
    // Separate chroma is scaled like the normal signal, but centred on 0x7FFF.
    const double scale = videoParameters.white16bIre - videoParameters.blanking16bIre;
    const double offset = isChroma ? 0x7FFF : videoParameters.blanking16bIre;
    for (qint32 x = 0; x < videoParameters.fieldWidth; x++) {
        const double scaled = qBound(static_cast<double>(0x0100), (input[x] * scale) + offset, static_cast<double>(0xFEFF));
        output[x] = static_cast<quint16>(scaled);
    }
}

bool Encoder::writeSamples(const std::vector<quint16> &samples, QFile &file)
{
    // TBC data is unsigned 16-bit values in native byte order.
    const char *outputData = reinterpret_cast<const char *>(samples.data());
    qint64 remainBytes = static_cast<qint64>(samples.size()) * 2;
    qint64 posBytes = 0;
    while (remainBytes > 0) {
        qint64 count = file.write(outputData + posBytes, remainBytes);
        if (count < 0) {
            qCritical() << "Error writing to output file";
            return false;
        }
        remainBytes -= count;
        posBytes += count;
    }

    return true;
}
