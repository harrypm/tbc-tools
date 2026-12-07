/************************************************************************

    vitccode.cpp

    tbc-process-vbi - VBI and IEC NTSC specific processor for ld-decode
    Copyright (C) 2022 Adam Sampson

    This file is part of tbc-tools.

    tbc-process-vbi is free software: you can redistribute it and/or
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

#include "vitccode.h"
#include "vbiutilities.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "tbc/logging.h"
#include "vitcdecoder.h"

/*!
    \class VitcCode

    Decoder for vertical interval timecode (VITC) lines.

    References:

    [ITU] "Time and control code standards, for production applications in
    order to facilitate the international exchange of television programmes on
    magnetic tapes", (https://www.itu.int/rec/R-REC-BR.780/en) Rec. ITU-R BR.780-2.

    [SMPTE] "Standard for Television - Time and Control Code"
    (https://ieeexplore.ieee.org/document/7289820 - not open-access), ST 12-1:2008.
*/

// How far apart decodeDegradedLine wants the ones and the zeros of a line, in
// units of their combined spread, before it will believe what it read
static constexpr double kMinimumEyeOpening = 2.5;

// Read a VITC signal from a scanline.
// Return true if a signal was found and successfully decoded, false otherwise.
bool VitcCode::decodeLine(const SourceVideo::Data &lineData,
                          const TbcMetaData::VideoParameters& videoParameters,
                          TbcMetaData::Field& fieldMetadata)
{
    // Reset data to invalid
    fieldMetadata.vitc.inUse = false;
    std::fill(fieldMetadata.vitc.vitcData.begin(), fieldMetadata.vitc.vitcData.end(), 0);

    // Convert line data to binary values.
    // For NTSC, 40 IRE is halfway between the 0 and 1 limits; PAL is very close to this. [ITU 6.18.1]
    const qint32 zcPoint = videoParameters.black16bIre
                           + ((40 * (videoParameters.white16bIre - videoParameters.black16bIre)) / 100);
    QVector<bool> dataBits = getTransitionMap(lineData, zcPoint);

    // Number of samples per bit [ITU 6.18]
    const double bitSamples = videoParameters.fieldWidth / 115.0;

    // VITC encodes 8 x 8-bit bytes of real data, plus an 8-bit CRC. Each byte
    // is preceded with 10 for synchronisation, making 90 bits overall. [ITU 6.15]
    std::array<qint32, 9> vitcData;
    std::fill(vitcData.begin(), vitcData.end(), 0);

    // The CRC is computed over the raw data including the synchronisation
    // bits, and has the generator x^8 + 1. [ITU 6.16.6] This is equivalent to
    // just breaking the raw data into bytes and XORing them together.
    std::array<qint32, 12> crcData;
    std::fill(crcData.begin(), crcData.end(), 0);

    // Find the leading edge of the first byte. As per [ITU 6.19], there should
    // be (625/525-line) 11.2/10.0 usec between the leading edge of the sync
    // pulse and the leading edge of the first byte, and 1.9/2.1 usec between
    // the trailing edge and the next sync pulse, but in practice signals that
    // don't meet these specs are common. So start searching from the end of
    // the colourburst, and just make sure there's space for 90 bits before the
    // next sync pulse.
    double byteStart = videoParameters.colourBurstEnd;
    double byteStartLimit = static_cast<double>(lineData.size()) - (90 * bitSamples);
    if (!findTransition(dataBits, false, byteStart, byteStartLimit)) {
        tbcDebugStream() << "VitcCode::decodeLine(): No leading zero found";
        return false;
    }
    if (!findTransition(dataBits, true, byteStart, byteStartLimit)) {
        tbcDebugStream() << "VitcCode::decodeLine(): No leading edge found";
        return false;
    }

    // Sample each of the 9 bytes
    qint32 bitCount = 0;
    for (qint32 byteNum = 0; byteNum < 9; byteNum++) {
        // Resynchronise by finding the 1-0 transition in the synchronisation sequence
        byteStart += bitSamples * 0.5;
        byteStartLimit += 10 * bitSamples;
        if (!findTransition(dataBits, false, byteStart, byteStartLimit)) {
            tbcDebugStream() << "VitcCode::decodeLine(): No transition found for byte" << byteNum;
            return false;
        }
        byteStart -= bitSamples;

        // Extract 10 bits by sampling the centre of each bit, LSB first
        for (qint32 i = 0; i < 10; i++) {
            const qint32 bit = dataBits[static_cast<qint32>(byteStart + ((i + 0.5) * bitSamples))] ? 1 : 0;
            vitcData[byteNum] |= bit << i;

            // Accumulate bits for the CRC as well
            crcData[(bitCount / 8)] |= bit << (bitCount % 8);
            bitCount++;
        }

        // Check for, and remove, the synchronisation sequence
        if ((vitcData[byteNum] & 3) != 1) {
            tbcDebugStream() << "VitcCode::decodeLine(): No synchronisation sequence found for byte" << byteNum;
            return false;
        }
        vitcData[byteNum] >>= 2;

        // Advance to the next byte
        byteStart += 10.0 * bitSamples;
    }

    // Check the CRC is valid
    qint32 crcTotal = 0;
    for (qint32 crcValue: crcData) crcTotal ^= crcValue;
    if (crcTotal != 0) {
        tbcDebugStream() << "VitcCode::decodeLine(): Invalid CRC" << crcTotal;
        return false;
    }

    // Everything looks good -- update the metadata
    fieldMetadata.vitc.inUse = true;
    std::copy(vitcData.begin(), vitcData.begin() + 8, fieldMetadata.vitc.vitcData.begin());
    tbcDebugStream() << "VitcCode::decodeLine(): Found VITC";

    // The CRC cannot see two errors eight bits apart, which a noisy or weak
    // line does produce. The other reading is far less easily misled: if it
    // reads this line too, and differently, it is the one to believe.
    TbcMetaData::Field secondOpinion;
    if (decodeDegradedLine(lineData, videoParameters, secondOpinion)
        && secondOpinion.vitc.vitcData != fieldMetadata.vitc.vitcData) {
        tbcDebugStream() << "VitcCode::decodeLine(): Taking the degraded-line reading instead";
        fieldMetadata.vitc = secondOpinion.vitc;
    }

    return true;
}

// Read VITC from the candidate lines of one field, given in order of
// preference. Return true if a signal was found on any of them.
bool VitcCode::decodeLines(const std::vector<SourceVideo::Data> &lines,
                           const TbcMetaData::VideoParameters& videoParameters,
                           TbcMetaData::Field& fieldMetadata)
{
    // The plain reading of every line first, stopping at the first whose
    // digits make a time...
    TbcMetaData::Vitc notATime;
    std::fill(notATime.vitcData.begin(), notATime.vitcData.end(), 0);
    for (const SourceVideo::Data &lineData : lines) {
        if (!decodeLine(lineData, videoParameters, fieldMetadata)) {
            continue;
        }
        if (VitcDecoder::decode(fieldMetadata.vitc.vitcData, videoParameters.system).isValid) {
            return true;
        }
        if (!notATime.inUse) {
            notATime = fieldMetadata.vitc;
        }
    }

    // ...then the reading for lines that one cannot decode
    for (const SourceVideo::Data &lineData : lines) {
        if (decodeDegradedLine(lineData, videoParameters, fieldMetadata)) {
            return true;
        }
    }

    // Failing both, report a line that passed its CRC without making a time
    // (or nothing at all)
    fieldMetadata.vitc = notATime;
    return notATime.inUse;
}

// Read a VITC signal from a scanline that decodeLine could not decode.
// Return true if a signal was found and successfully decoded, false otherwise.
//
// decodeLine slices at a fixed 40 IRE, takes the first edge after the colour
// burst as the start of the code and reads one sample per bit. This reading
// makes none of those assumptions: it finds the code by where its nine
// synchronisation pairs fit best, slices halfway between the levels those
// pairs have, and averages the middle half of each bit cell.
bool VitcCode::decodeDegradedLine(const SourceVideo::Data &lineData,
                                  const TbcMetaData::VideoParameters& videoParameters,
                                  TbcMetaData::Field& fieldMetadata)
{
    // Reset data to invalid
    fieldMetadata.vitc.inUse = false;
    std::fill(fieldMetadata.vitc.vitcData.begin(), fieldMetadata.vitc.vitcData.end(), 0);

    // The code is 90 bits at 115 bits per line [ITU 6.18], somewhere between
    // the colour burst and the end of the line
    const double bitSamples = videoParameters.fieldWidth / 115.0;
    const qint32 lineSize = static_cast<qint32>(lineData.size());
    const qint32 firstStart = videoParameters.colourBurstEnd;
    const qint32 lastStart = static_cast<qint32>(lineSize - (90 * bitSamples));
    if (firstStart < 0 || lastStart < firstStart) {
        return false;
    }

    // A code swings 80 IRE; give up on anything under 20
    const double minimumSwing = (videoParameters.white16bIre - videoParameters.black16bIre) / 5.0;

    // Running sum of the line, for the mean level over any span of it
    std::vector<qint64> runningSum(static_cast<size_t>(lineSize) + 1, 0);
    quint16 lowest = 65535;
    quint16 highest = 0;
    for (qint32 i = 0; i < lineSize; i++) {
        runningSum[i + 1] = runningSum[i] + lineData[i];
        if (i >= firstStart) {
            lowest = qMin(lowest, lineData[i]);
            highest = qMax(highest, lineData[i]);
        }
    }
    if (highest - lowest < minimumSwing) {
        return false;
    }

    // Mean level of part of a bit cell: `from` and `to` are fractions of it
    const auto cellLevel = [&runningSum, bitSamples](qint32 codeStart, qint32 bit, double from, double to) {
        const qint32 first = static_cast<qint32>(codeStart + ((bit + from) * bitSamples) + 0.5);
        const qint32 last = qMax(first + 1, static_cast<qint32>(codeStart + ((bit + to) * bitSamples) + 0.5));
        return static_cast<double>(runningSum[last] - runningSum[first]) / (last - first);
    };

    // Each of the 9 bytes opens with a 1 then a 0 [ITU 6.15]. Over whole bit
    // cells, the difference between the two is greatest exactly where the code
    // starts, and falls away on either side.
    qint32 codeStart = firstStart;
    double bestContrast = 0.0;
    for (qint32 start = firstStart; start <= lastStart; start++) {
        double contrast = 0.0;
        for (qint32 byteNum = 0; byteNum < 9; byteNum++) {
            contrast += cellLevel(start, byteNum * 10, 0.0, 1.0) - cellLevel(start, (byteNum * 10) + 1, 0.0, 1.0);
        }
        if (contrast > bestContrast) {
            bestContrast = contrast;
            codeStart = start;
        }
    }

    // Slice halfway between the levels of those ones and zeros, measured over
    // the middle half of each cell to keep clear of its edges
    double oneLevel = 0.0;
    double zeroLevel = 0.0;
    for (qint32 byteNum = 0; byteNum < 9; byteNum++) {
        oneLevel += cellLevel(codeStart, byteNum * 10, 0.25, 0.75) / 9.0;
        zeroLevel += cellLevel(codeStart, (byteNum * 10) + 1, 0.25, 0.75) / 9.0;
    }
    if (oneLevel - zeroLevel < minimumSwing) {
        return false;
    }
    const double sliceLevel = (oneLevel + zeroLevel) / 2.0;

    // Read the 90 bits, LSB first. The CRC [ITU 6.16.6] is the XOR of the raw
    // bits taken eight at a time, as in decodeLine.
    std::array<qint32, 9> vitcData;
    std::fill(vitcData.begin(), vitcData.end(), 0);
    qint32 crcTotal = 0;
    std::array<double, 2> levelSum{0.0, 0.0};
    std::array<double, 2> levelSquareSum{0.0, 0.0};
    std::array<qint32, 2> levelCount{0, 0};
    for (qint32 bit = 0; bit < 90; bit++) {
        const double level = cellLevel(codeStart, bit, 0.25, 0.75);
        const qint32 value = (level > sliceLevel) ? 1 : 0;
        if (value != 0) {
            vitcData[bit / 10] |= 1 << (bit % 10);
            crcTotal ^= 1 << (bit % 8);
        }
        levelSum[value] += level;
        levelSquareSum[value] += level * level;
        levelCount[value]++;
    }

    // Check for, and remove, the synchronisation sequences
    for (qint32 &byte : vitcData) {
        if ((byte & 3) != 1) {
            return false;
        }
        byte >>= 2;
    }
    if (crcTotal != 0) {
        return false;
    }

    // The CRC cannot see two errors eight bits apart, so do not rely on it
    // when the eye is nearly shut: the ones and the zeros must sit well clear
    // of each other for their spread. (There are at least nine of each.)
    std::array<double, 2> mean;
    std::array<double, 2> deviation;
    for (qint32 value = 0; value < 2; value++) {
        mean[value] = levelSum[value] / levelCount[value];
        deviation[value] = std::sqrt(qMax(0.0, (levelSquareSum[value] / levelCount[value]) - (mean[value] * mean[value])));
    }
    if ((mean[1] - mean[0]) < kMinimumEyeOpening * (deviation[0] + deviation[1])) {
        return false;
    }

    // The CRC is only eight bits, and this reading is tried on every line with
    // something on it: also insist that the digits make a time
    std::copy(vitcData.begin(), vitcData.begin() + 8, fieldMetadata.vitc.vitcData.begin());
    if (!VitcDecoder::decode(fieldMetadata.vitc.vitcData, videoParameters.system).isValid) {
        std::fill(fieldMetadata.vitc.vitcData.begin(), fieldMetadata.vitc.vitcData.end(), 0);
        return false;
    }

    fieldMetadata.vitc.inUse = true;
    tbcDebugStream() << "VitcCode::decodeDegradedLine(): Found VITC";

    return true;
}

// Return the 1-based frame line numbers that are likely to contain VITC signals
std::vector<qint32> VitcCode::getLineNumbers(const TbcMetaData::VideoParameters& videoParameters)
{
    // VITC can be on any line between 10-20 (525-line) or 6-22 (625-line), but
    // the standards [ITU 6.20, SMPTE 10.6] recommend lines to use. Try the
    // recommended lines first (prioritising those that don't clash with
    // LaserDisc VBI), then the others.
    if (videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM) {
        // 625-line
        return {
            21, 19, 18, 20,
            6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 22,
        };
    } else {
        // 525-line
        return {
            14, 12, 16, 18,
            10, 11, 13, 15, 17, 19, 20,
        };
    }
}
