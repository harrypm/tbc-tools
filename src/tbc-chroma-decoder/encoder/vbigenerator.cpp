/************************************************************************

    vbigenerator.cpp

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

    [ITU] "Time and control code standards, for production applications in
    order to facilitate the international exchange of television programmes on
    magnetic tapes", (https://www.itu.int/rec/R-REC-BR.780/en) Rec. ITU-R BR.780-2.

    [CTA] "Line 21 Data Services", ANSI/CTA-608-E S-2019.
*/

#include "vbigenerator.h"

#include "encoder.h"

#include <cmath>

// A raised-cosine edge goes from 10% to 90% in 1.18066 times the half rise
// time raisedCosineGate takes: 2 * (2 / pi) * asin(0.8)
static constexpr double TEN_TO_NINETY = 1.18066;

std::array<qint32, 8> VbiGenerator::vitcData(qint32 hours, qint32 minutes, qint32 seconds, qint32 frames,
                                             bool dropFrame, VideoSystem system)
{
    // Units, then tens, of frames, seconds, minutes and hours [ITU Table 11]
    std::array<qint32, 8> data {
        frames % 10, (frames / 10) & 0x3,
        seconds % 10, (seconds / 10) & 0x7,
        minutes % 10, (minutes / 10) & 0x7,
        hours % 10, (hours / 10) & 0x3,
    };

    // Bit 14 is the drop frame flag in 30-frame systems only [ITU Table 11]
    if (dropFrame && (system == NTSC || system == PAL_M)) {
        data[1] |= 0x04;
    }

    return data;
}

void VbiGenerator::addVitc(std::vector<double> &line, const std::array<qint32, 8> &vitcData, bool secondField,
                           double sampleRate, double zeroH, VideoSystem system)
{
    const bool is525 = (system == NTSC || system == PAL_M);

    // The field mark is bit 35 (30-frame) or bit 75 (25-frame), and is set in
    // the second field [ITU Table 11]
    std::array<qint32, 8> data = vitcData;
    if (secondField) {
        data[is525 ? 3 : 7] |= 0x08;
    }

    // Nine groups of a one, a zero and eight bits, LSB first. The last
    // group's bits are the CRC, x^8 + 1 over bits 0-81, which makes the XOR of
    // all 90 bits taken eight at a time zero. [ITU 6.15, 6.16.6]
    std::array<bool, 90> bits {};
    for (qint32 group = 0; group < 9; group++) {
        bits[group * 10] = true;
        for (qint32 i = 0; i < 8 && group < 8; i++) {
            bits[(group * 10) + 2 + i] = ((data[group] >> i) & 1) != 0;
        }
    }
    qint32 crc = 0;
    for (qint32 bit = 0; bit < 82; bit++) {
        if (bits[bit]) crc ^= 1 << (bit % 8);
    }
    for (qint32 bit = 82; bit < 90; bit++) {
        bits[bit] = ((crc >> (bit % 8)) & 1) != 0;
    }

    // Each bit lasts 1 / (115 fH) and rises in 200 nsec; the leading edge of
    // bit 0 is 10.0 usec (525-line) or 11.2 usec (625-line) after 0H, its
    // earliest permitted time, which leaves the last bit 1.7 usec (525-line)
    // or 0.8 usec (625-line) clear of the latest. A one is 80 IRE (525-line)
    // or 550 mV (625-line), the middle of their ranges; a zero is blanking.
    // [ITU 6.18, 6.19]
    const double lineFrequency = is525 ? (315.0e6 / 88.0) * 2.0 / 455.0 : 15625.0;
    const double bitTime = 1.0 / (115.0 * lineFrequency);
    const double codeStart = is525 ? 10.0e-6 : 11.2e-6;
    const double halfRiseTime = 200.0e-9 / TEN_TO_NINETY;
    const double one = is525 ? 0.80 : 550.0 / 700.0;

    for (size_t x = 0; x < line.size(); x++) {
        const double t = (x / sampleRate) - zeroH - codeStart;
        const qint32 bit = static_cast<qint32>(std::floor(t / bitTime));
        double level = 0.0;
        for (qint32 b = bit - 1; b <= bit + 1; b++) {
            if (b >= 0 && b < 90 && bits[b]) {
                level += raisedCosineGate(t, b * bitTime, (b + 1) * bitTime, halfRiseTime);
            }
        }
        line[x] += one * level;
    }
}

void VbiGenerator::addCc608(std::vector<double> &line, quint8 byte0, quint8 byte1,
                            double sampleRate, double zeroH, VideoSystem system)
{
    const bool is525 = (system == NTSC || system == PAL_M);

    // D = 1 / (32 fH) [CTA Table 2 note 1]. CTA-608 only defines 525-line
    // signals; 625-line systems carry the same waveform on line 22.
    const double lineFrequency = is525 ? (315.0e6 / 88.0) * 2.0 / 455.0 : 15625.0;
    const double bitTime = 1.0 / (32.0 * lineFrequency);

    // The clock run-in is 7 cycles of a 1/D sine between its 0 IRE points,
    // with its first midpoint 10.5 usec after 0H (A) and its last 6.5 D later
    // (B, note 2); its negative-going midpoints fall on the bit edges (note
    // 3). The first start bit begins at its last midpoint, so the third
    // begins 2.0 D later (C).
    const double runInMidpoint = 10.5e-6;
    const double runInStart = runInMidpoint - (0.25 * bitTime);
    const double firstBit = runInMidpoint + (6.5 * bitTime);

    // Start bits 0, 0, 1, then each byte LSB first [CTA 5.2]
    std::array<bool, 19> bits {};
    bits[2] = true;
    for (qint32 i = 0; i < 8; i++) {
        bits[3 + i] = ((byte0 >> i) & 1) != 0;
        bits[11 + i] = ((byte1 >> i) & 1) != 0;
    }

    // A one (and the top of the run-in) is 50 IRE, a zero 0 IRE with no setup
    // (note 5); data bits rise in 240 nsec
    const double one = 0.5;
    const double halfRiseTime = 240.0e-9 / TEN_TO_NINETY;

    for (size_t x = 0; x < line.size(); x++) {
        const double t = (x / sampleRate) - zeroH;
        double level = 0.0;
        if (t >= runInStart && t < runInStart + (7.0 * bitTime)) {
            level = 0.5 - (0.5 * cos(2.0 * M_PI * (t - runInStart) / bitTime));
        }

        const double bitT = t - firstBit;
        const qint32 bit = static_cast<qint32>(std::floor(bitT / bitTime));
        for (qint32 b = bit - 1; b <= bit + 1; b++) {
            if (b >= 0 && b < 19 && bits[b]) {
                level += raisedCosineGate(bitT, b * bitTime, (b + 1) * bitTime, halfRiseTime);
            }
        }
        line[x] += one * level;
    }
}
