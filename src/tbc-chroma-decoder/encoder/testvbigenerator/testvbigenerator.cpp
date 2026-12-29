/************************************************************************

    testvbigenerator.cpp

    Unit tests for the encoder's VBI data lines
    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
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

// The encoder writes frames carrying VITC and CTA-608 data to a TBC; the
// lines are then read back with the decoders tbc-process-vbi uses (VitcCode
// and VitcDecoder for VITC, the library's slicer for line 21/22 data).

#include <QBuffer>
#include <QTemporaryFile>
#include <iostream>
#include <memory>

#include "ntscencoder.h"
#include "palencoder.h"
#include "sourcevideo.h"
#include "tbcmetadata.h"
#include "vbi/cc608_slicer.h"
#include "vbigenerator.h"
#include "vitccode.h"
#include "vitcdecoder.h"

using std::cerr;
using std::cout;

static bool g_failed = false;

static void verify(bool condition, const QString &what)
{
    if (!condition) {
        cerr << "FAIL: " << what.toStdString() << "\n";
        g_failed = true;
    }
}

// A 7-bit character with its odd parity bit [CTA-608-E 5.2]
static quint8 withParity(quint8 value)
{
    value &= 0x7F;
    qint32 ones = 0;
    for (qint32 bit = 0; bit < 7; bit++) {
        ones += (value >> bit) & 1;
    }
    return static_cast<quint8>((ones % 2) == 0 ? (value | 0x80) : value);
}

// VbiGenerator::vitcData gives what VitcDecoder reads back, with the drop
// frame flag only in 30-frame systems
static void testCodewords()
{
    for (const VideoSystem system : {NTSC, PAL}) {
        const qint32 frameRate = (system == NTSC) ? 30 : 25;
        for (qint32 n = 0; n < 200; n++) {
            const qint32 hours = n % 24, minutes = (n * 7) % 60, seconds = (n * 13) % 60, frames = n % frameRate;
            const bool dropFrame = (n % 2) == 1;
            const VitcDecoder::Vitc vitc = VitcDecoder::decode(
                VbiGenerator::vitcData(hours, minutes, seconds, frames, dropFrame, system), system);
            const QString name = QStringLiteral("%1 codeword %2:%3:%4:%5")
                                     .arg(system == NTSC ? "NTSC" : "PAL").arg(hours).arg(minutes).arg(seconds).arg(frames);
            verify(vitc.isValid, name + QStringLiteral(" is valid"));
            verify(vitc.hour == hours && vitc.minute == minutes && vitc.second == seconds && vitc.frame == frames,
                   name + QStringLiteral(" decodes to the same time"));
            verify(vitc.isDropFrame == (dropFrame && system == NTSC), name + QStringLiteral(" has the right drop frame flag"));
            verify(!vitc.isFieldMark && !vitc.isColFrame && vitc.binaryGroupFlags == 0,
                   name + QStringLiteral(" has no flags set"));
        }
    }
}

struct EncodeCase {
    VideoSystem system;
    bool addSetup = true;
    bool scLocked = false;
    qint32 threads = 2;
    QString name;
};

// Encode frames of black with VITC and captions, and read every field's VBI
// lines back
static void testEncodedFrames(const EncodeCase &testCase)
{
    const bool isNtsc = testCase.system == NTSC;
    const std::vector<qint32> vitcLines = isNtsc ? std::vector<qint32> {14, 16} : std::vector<qint32> {19, 21};
    const qint32 captionLine = isNtsc ? 21 : 22;
    const qint32 frameCount = 6;

    QBuffer input;
    QTemporaryFile tbcFile;
    QFile chromaFile;
    TbcMetaData metaData;
    if (!tbcFile.open()) {
        verify(false, testCase.name + QStringLiteral(": cannot create a temporary file"));
        return;
    }

    std::unique_ptr<Encoder> encoder;
    if (isNtsc) {
        encoder.reset(new NTSCEncoder(input, tbcFile, chromaFile, metaData, 0, true, WIDEBAND_YUV, testCase.addSetup));
    } else {
        encoder.reset(new PALEncoder(input, tbcFile, chromaFile, metaData, 0, true, testCase.scLocked));
    }

    // A raster as the media path sets one (480 or 576 lines of picture),
    // filled with black Y'CbCr: planar Y, Cb, Cr
    const qint32 rasterTop = isNtsc ? 43 : 44;
    const qint32 rasterHeight = isNtsc ? 480 : 576;
    encoder->setRaster(rasterTop, rasterHeight);
    const qint32 planeSize = encoder->rasterWidth() * rasterHeight;
    QByteArray frames;
    for (qint32 frame = 0; frame < frameCount; frame++) {
        QByteArray planes(planeSize * 3 * 2, 0);
        quint16 *samples = reinterpret_cast<quint16 *>(planes.data());
        std::fill(samples, samples + planeSize, static_cast<quint16>(16 * 256));
        std::fill(samples + planeSize, samples + (3 * planeSize), static_cast<quint16>(128 * 256));
        frames += planes;
    }
    input.setData(frames);
    input.open(QIODevice::ReadOnly);

    // Frame n: 01:02:03:0n (drop frame for NTSC), and caption pairs that
    // differ per frame and field
    const auto timecodeFrame = [](qint32 frameNo) { return 10 + frameNo; };
    const auto captionPair = [](qint32 frameNo, qint32 field) {
        return std::array<quint8, 2> {withParity(static_cast<quint8>((field == 0 ? 0x41 : 0x30) + frameNo)),
                                      withParity(static_cast<quint8>((field == 0 ? 0x61 : 0x14) + frameNo))};
    };
    encoder->setVbi(vitcLines, captionLine, [&](qint32 frameNo, FrameVbi &vbi) {
        vbi.hasVitc = true;
        vbi.vitcData = VbiGenerator::vitcData(1, 2, 3, timecodeFrame(frameNo), isNtsc, testCase.system);
        vbi.hasCaptions = true;
        vbi.captions = {captionPair(frameNo, 0), captionPair(frameNo, 1)};
    });
    encoder->setThreads(testCase.threads);

    verify(encoder->encode(), testCase.name + QStringLiteral(": encode() succeeds"));
    verify(encoder->framesEncoded() == frameCount, testCase.name + QStringLiteral(": every frame is encoded"));
    verify(metaData.getNumberOfFields() == 2 * frameCount, testCase.name + QStringLiteral(": two fields of metadata per frame"));

    tbcFile.flush();
    tbcFile.seek(0);
    const QByteArray tbcData = tbcFile.readAll();
    const TbcMetaData::VideoParameters &videoParameters = metaData.getVideoParameters();
    const qint32 fieldWidth = videoParameters.fieldWidth;
    const qint32 fieldHeight = videoParameters.fieldHeight;
    if (tbcData.size() != static_cast<qint64>(frameCount) * 2 * fieldHeight * fieldWidth * 2) {
        verify(false, testCase.name + QStringLiteral(": the TBC is %1 bytes, not %2 fields").arg(tbcData.size()).arg(2 * frameCount));
        return;
    }
    const quint16 *samples = reinterpret_cast<const quint16 *>(tbcData.constData());

    // One field line (1-based), as tbc-process-vbi reads it
    const auto fieldLine = [&](qint32 fieldNo, qint32 line) {
        const quint16 *start = samples + ((static_cast<qint64>(fieldNo) * fieldHeight) + (line - 1)) * fieldWidth;
        SourceVideo::Data data(fieldWidth);
        std::copy(start, start + fieldWidth, data.begin());
        return data;
    };

    VitcCode vitcCode;
    qint32 vitcRead = 0;
    qint32 captionsRead = 0;
    for (qint32 frameNo = 0; frameNo < frameCount; frameNo++) {
        for (qint32 fieldIndex = 0; fieldIndex < 2; fieldIndex++) {
            const qint32 fieldNo = (frameNo * 2) + fieldIndex;
            const QString where = QStringLiteral("%1: frame %2 field %3").arg(testCase.name).arg(frameNo).arg(fieldIndex + 1);

            for (const qint32 line : vitcLines) {
                TbcMetaData::Field field;
                const bool found = vitcCode.decodeLine(fieldLine(fieldNo, line), videoParameters, field);
                verify(found, where + QStringLiteral(": VITC on line %1 is decoded").arg(line));
                if (!found) {
                    continue;
                }
                const VitcDecoder::Vitc vitc = VitcDecoder::decode(field.vitc.vitcData, testCase.system);
                const bool right = vitc.isValid && vitc.hour == 1 && vitc.minute == 2 && vitc.second == 3
                                   && vitc.frame == timecodeFrame(frameNo) && vitc.isDropFrame == isNtsc
                                   && vitc.isFieldMark == (fieldIndex == 1);
                verify(right, where + QStringLiteral(": VITC on line %1 reads %2:%3:%4:%5%6%7")
                                          .arg(line).arg(vitc.hour).arg(vitc.minute).arg(vitc.second).arg(vitc.frame)
                                          .arg(vitc.isDropFrame ? " DF" : "").arg(vitc.isFieldMark ? " field mark" : ""));
                vitcRead += right ? 1 : 0;
            }

            // A line between the VITC lines has nothing on it
            TbcMetaData::Field emptyField;
            verify(!vitcCode.decodeLine(fieldLine(fieldNo, vitcLines.front() + 1), videoParameters, emptyField),
                   where + QStringLiteral(": no VITC between the VITC lines"));

            const SourceVideo::Data ccLine = fieldLine(fieldNo, captionLine);
            const tbc::vbi::Cc608LineSlice cc = tbc::vbi::slice_cc608_line(
                ccLine.constData(), static_cast<size_t>(ccLine.size()), fieldWidth,
                videoParameters.black16bIre, videoParameters.white16bIre,
                static_cast<size_t>(qMax(0, videoParameters.colourBurstEnd)), 0);
            const std::array<quint8, 2> expected = captionPair(frameNo, fieldIndex);
            const bool right = cc.found && cc.parityOk[0] && cc.parityOk[1] && !cc.repaired[0] && !cc.repaired[1]
                               && cc.rawBytes[0] == expected[0] && cc.rawBytes[1] == expected[1];
            verify(right, where + QStringLiteral(": caption line %1 reads %2 %3 (found %4, run-in %5 IRE, eye %6), expected %7 %8")
                                      .arg(captionLine)
                                      .arg(cc.rawBytes[0], 2, 16, QLatin1Char('0')).arg(cc.rawBytes[1], 2, 16, QLatin1Char('0'))
                                      .arg(cc.found).arg(cc.runInAmplitudeIre, 0, 'f', 1).arg(cc.eyeOpening, 0, 'f', 2)
                                      .arg(expected[0], 2, 16, QLatin1Char('0')).arg(expected[1], 2, 16, QLatin1Char('0')));
            captionsRead += right ? 1 : 0;
        }
    }
    cout << testCase.name.toStdString() << ": VITC " << vitcRead << "/" << (frameCount * 2 * vitcLines.size())
         << " lines, captions " << captionsRead << "/" << (frameCount * 2) << " fields\n";
}

int main()
{
    testCodewords();
    testEncodedFrames({NTSC, true, false, 2, QStringLiteral("NTSC")});
    testEncodedFrames({NTSC, false, false, 1, QStringLiteral("NTSC-J (no setup), one thread")});
    testEncodedFrames({PAL, true, false, 2, QStringLiteral("PAL line-locked")});
    testEncodedFrames({PAL, true, true, 3, QStringLiteral("PAL subcarrier-locked")});

    if (g_failed) {
        cerr << "testvbigenerator: FAILED\n";
        return 1;
    }
    cout << "testvbigenerator: all tests passed\n";
    return 0;
}
