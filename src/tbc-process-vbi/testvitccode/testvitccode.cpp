/******************************************************************************
 * testvitccode.cpp
 * tbc-process-vbi - VBI and IEC NTSC specific processor for ld-decode
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 *
 * Unit test for VitcCode, on synthetic VITC lines: that both readings decode a
 * clean line, that decodeDegradedLine reads the weak, lifted, noisy and
 * glitched lines decodeLine cannot, that neither finds a code on lines that do
 * not carry one, and which of a field's lines decodeLines believes.
 *
 * Uses explicit verify() checks instead of assert(): the test target builds
 * Release (-DNDEBUG), where assert() is compiled out.
 ******************************************************************************/

#include <array>
#include <cmath>
#include <iostream>
#include <random>
#include <vector>

#include <QString>

#include "tbc/logging.h"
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

static TbcMetaData::VideoParameters parametersFor(VideoSystem system)
{
    TbcMetaData::VideoParameters videoParameters;
    videoParameters.system = system;
    if (system == PAL) {
        videoParameters.fieldWidth = 1135;
        videoParameters.colourBurstStart = 98;
        videoParameters.colourBurstEnd = 138;
        videoParameters.black16bIre = 16384;
        videoParameters.white16bIre = 54016;
    } else {
        videoParameters.fieldWidth = 910;
        videoParameters.colourBurstStart = 74;
        videoParameters.colourBurstEnd = 110;
        videoParameters.black16bIre = 15360;
        videoParameters.white16bIre = 51200;
    }
    return videoParameters;
}

// What is wrong with a synthetic line
struct LineSpec {
    double amplitudeIre = 80.0; // level of a one above blanking
    double liftIre = 0.0;       // DC error on the whole line
    double noiseIre = 0.0;      // RMS noise
    double startShift = 0.0;    // samples the code sits away from its nominal place
    bool glitch = false;        // a spike between the colour burst and the code
    bool code = true;           // false: random bits with no VITC framing
    quint32 seed = 1;
};

// The eight raw VITC groups for a timecode, user bits in the high nibbles
static std::array<qint32, 8> rawVitc(qint32 hour, qint32 minute, qint32 second, qint32 frame, quint32 userBits)
{
    std::array<qint32, 8> data{frame % 10, frame / 10, second % 10, second / 10,
                               minute % 10, minute / 10, hour % 10, hour / 10};
    for (qint32 group = 0; group < 8; group++) {
        data[group] |= static_cast<qint32>((userBits >> (4 * group)) & 0xF) << 4;
    }
    return data;
}

// One scanline carrying the given VITC data
static SourceVideo::Data makeLine(const TbcMetaData::VideoParameters &videoParameters,
                                  const std::array<qint32, 8> &data, const LineSpec &spec)
{
    std::mt19937 rng(spec.seed);
    // Uniform in [0, 1), the same on every platform (the standard library's
    // distributions are not)
    const auto uniform = [&rng]() { return rng() / 4294967296.0; };

    // 9 bytes of a one, a zero and eight bits, LSB first; the last byte makes
    // the XOR of the bits taken eight at a time come to zero
    std::array<bool, 90> bits{};
    for (qint32 byteNum = 0; byteNum < 9; byteNum++) {
        bits[byteNum * 10] = true;
        for (qint32 i = 0; i < 8 && byteNum < 8; i++) {
            bits[(byteNum * 10) + 2 + i] = ((data[byteNum] >> i) & 1) != 0;
        }
    }
    qint32 crc = 0;
    for (qint32 bit = 0; bit < 82; bit++) {
        if (bits[bit]) crc ^= 1 << (bit % 8);
    }
    for (qint32 bit = 82; bit < 90; bit++) {
        bits[bit] = ((crc >> (bit % 8)) & 1) != 0;
    }
    if (!spec.code) {
        for (bool &bit : bits) bit = uniform() < 0.5;
    }

    const double ire = (videoParameters.white16bIre - videoParameters.black16bIre) / 100.0;
    const double bitSamples = videoParameters.fieldWidth / 115.0;
    // 11.2 usec (625-line) or 10.0 usec (525-line) after the sync edge
    const double codeStart = ((videoParameters.system == PAL) ? 198.6 : 143.2) + spec.startShift;
    const qint32 syncEnd = static_cast<qint32>(videoParameters.fieldWidth * 0.073);

    SourceVideo::Data line(videoParameters.fieldWidth);
    for (qint32 i = 0; i < videoParameters.fieldWidth; i++) {
        double level = 0.0;
        if (i < syncEnd) {
            level = -40.0;
        } else if (i >= videoParameters.colourBurstStart && i < videoParameters.colourBurstEnd) {
            level = 20.0 * std::sin(i * 1.5707963267948966);
        } else {
            // A four-sample average stands in for the code's limited rise time
            for (qint32 tap = 0; tap < 8; tap++) {
                const double position = ((i - 2.0 + (tap * 0.5)) - codeStart) / bitSamples;
                if (position >= 0.0 && position < 90.0 && bits[static_cast<qint32>(position)]) {
                    level += spec.amplitudeIre / 8.0;
                }
            }
        }
        if (spec.glitch && i >= videoParameters.colourBurstEnd + 10 && i < videoParameters.colourBurstEnd + 16) {
            level = 70.0;
        }
        if (spec.noiseIre > 0.0) {
            // Twelve uniforms summed are near enough Gaussian
            double gaussian = -6.0;
            for (qint32 n = 0; n < 12; n++) gaussian += uniform();
            level += gaussian * spec.noiseIre;
        }
        const double sample = videoParameters.black16bIre + ((level + spec.liftIre) * ire);
        line[i] = static_cast<quint16>(qBound(0.0, sample, 65535.0));
    }
    return line;
}

// What a reading made of a set of differently-seeded lines
struct Tally {
    qint32 right = 0; // decoded to the data the line carries
    qint32 wrong = 0; // decoded to something else
};

static Tally decodeLines(VideoSystem system, LineSpec spec, bool degradedReading, qint32 count)
{
    const TbcMetaData::VideoParameters videoParameters = parametersFor(system);
    const qint32 frameRate = (system == PAL) ? 25 : 30;
    VitcCode vitcCode;
    Tally tally;
    for (qint32 n = 0; n < count; n++) {
        spec.seed = 1000 + n;
        const std::array<qint32, 8> data = rawVitc(n % 24, (n * 7) % 60, (n * 13) % 60, n % frameRate,
                                                   0x9E3779B9u * static_cast<quint32>(n));
        TbcMetaData::Field field;
        const SourceVideo::Data line = makeLine(videoParameters, data, spec);
        const bool found = degradedReading ? vitcCode.decodeDegradedLine(line, videoParameters, field)
                                           : vitcCode.decodeLine(line, videoParameters, field);
        verify(found == field.vitc.inUse, QStringLiteral("the result and the field's in-use flag agree"));
        if (found && spec.code && field.vitc.vitcData == data) {
            tally.right++;
        } else if (found) {
            tally.wrong++;
        }
    }
    return tally;
}

// Run both readings over the same lines. decodeDegradedLine must decode at
// least `degradedAtLeast` of them; decodeLine no more than `plainAtMost`, so
// that a case stops passing once it no longer shows a gain. Neither may
// decode a line to anything but what it carries.
static void compare(VideoSystem system, const LineSpec &spec, qint32 count, const QString &what,
                    qint32 plainAtMost, qint32 degradedAtLeast)
{
    const QString name = QStringLiteral("%1 %2").arg(system == PAL ? QStringLiteral("PAL") : QStringLiteral("NTSC"), what);
    const Tally plain = decodeLines(system, spec, false, count);
    const Tally degraded = decodeLines(system, spec, true, count);
    cout << name.toStdString() << ": decodeLine " << plain.right << "/" << count << " (" << plain.wrong
         << " wrong), decodeDegradedLine " << degraded.right << "/" << count << " (" << degraded.wrong << " wrong)\n";
    verify(plain.right <= plainAtMost, name + QStringLiteral(": decodeLine decoded more than the case allows for"));
    verify(degraded.right >= degradedAtLeast, name + QStringLiteral(": decodeDegradedLine decoded too few"));
    verify(degraded.wrong == 0, name + QStringLiteral(": decodeDegradedLine decoded a line wrongly"));
    verify(plain.wrong == 0, name + QStringLiteral(": decodeLine decoded a line wrongly"));
}

// decodeLines: which of a field's candidate lines is believed
static void testLinePolicy(VideoSystem system)
{
    const TbcMetaData::VideoParameters videoParameters = parametersFor(system);
    const QString name = (system == PAL) ? QStringLiteral("PAL") : QStringLiteral("NTSC");
    VitcCode vitcCode;

    const std::array<qint32, 8> first = rawVitc(1, 2, 3, 4, 0x12345678);
    const std::array<qint32, 8> second = rawVitc(10, 20, 30, 15, 0);
    // Passes the CRC, but hour 39 is not a time
    const std::array<qint32, 8> notATime = rawVitc(39, 0, 0, 0, 0);

    LineSpec cleanSpec;
    LineSpec weakSpec;
    weakSpec.amplitudeIre = 35.0;
    LineSpec blankSpec;
    blankSpec.amplitudeIre = 0.0;
    blankSpec.noiseIre = 2.0;

    const SourceVideo::Data blank = makeLine(videoParameters, first, blankSpec);
    const SourceVideo::Data clean = makeLine(videoParameters, first, cleanSpec);
    const SourceVideo::Data weak = makeLine(videoParameters, second, weakSpec);
    const SourceVideo::Data invalid = makeLine(videoParameters, notATime, cleanSpec);

    TbcMetaData::Field field;
    verify(vitcCode.decodeLines({blank, SourceVideo::Data(), clean}, videoParameters, field)
               && field.vitc.inUse && field.vitc.vitcData == first,
           name + QStringLiteral(": the line with a code is found among blank and missing ones"));

    verify(vitcCode.decodeLines({weak, blank, clean}, videoParameters, field) && field.vitc.vitcData == first,
           name + QStringLiteral(": a line the plain reading decodes is preferred to an earlier degraded one"));

    verify(vitcCode.decodeLines({blank, weak, blank}, videoParameters, field)
               && field.vitc.inUse && field.vitc.vitcData == second,
           name + QStringLiteral(": a degraded line is read when no line decodes plainly"));

    verify(vitcCode.decodeLines({invalid, clean}, videoParameters, field) && field.vitc.vitcData == first,
           name + QStringLiteral(": a line whose digits are not a time is passed over for one that is"));
    verify(vitcCode.decodeLines({invalid, weak}, videoParameters, field) && field.vitc.vitcData == second,
           name + QStringLiteral(": ...even for one only the degraded reading decodes"));

    verify(vitcCode.decodeLines({blank, invalid}, videoParameters, field)
               && field.vitc.inUse && field.vitc.vitcData == notATime,
           name + QStringLiteral(": a CRC-valid line that is not a time is still reported when it is all there is"));

    field.vitc.inUse = true;
    verify(!vitcCode.decodeLines({blank, blank}, videoParameters, field) && !field.vitc.inUse,
           name + QStringLiteral(": nothing is found on blank lines"));
    verify(!vitcCode.decodeLines({}, videoParameters, field) && !field.vitc.inUse,
           name + QStringLiteral(": nothing is found with no lines"));
}

int main()
{
    setDebug(false);

    for (const VideoSystem system : {PAL, NTSC}) {
        const qint32 count = 200;

        // Both readings decode a clean line, wherever the code sits
        compare(system, LineSpec(), count, QStringLiteral("clean"), count, count);
        verify(decodeLines(system, LineSpec(), false, count).right == count,
               QStringLiteral("clean: decodeLine decodes every line"));
        for (const double shift : {-20.0, -7.5, 9.25, 15.0}) {
            LineSpec shifted;
            shifted.startShift = shift;
            compare(system, shifted, count, QStringLiteral("code moved %1 samples").arg(shift), count, count);
        }

        // What decodeLine cannot read at all
        LineSpec weak;
        weak.amplitudeIre = 35.0;
        compare(system, weak, count, QStringLiteral("35 IRE code"), 0, count);

        LineSpec lifted;
        lifted.liftIre = 45.0;
        compare(system, lifted, count, QStringLiteral("line lifted 45 IRE"), 0, count);

        LineSpec glitched;
        glitched.glitch = true;
        compare(system, glitched, count, QStringLiteral("spike ahead of the code"), 0, count);

        // Noise, and a low code in noise. The bounds sit well clear of what
        // each reading manages (see the printed counts).
        const struct { double amplitudeIre; double noiseIre; qint32 plainAtMost; qint32 degradedAtLeast; } noisyCases[] = {
            {80.0, 18.0, 190, 195},
            {60.0, 12.0, 175, 195},
            {60.0, 18.0, 40, 180},
            {50.0, 6.0, 135, 195},
            {40.0, 6.0, 0, 195},
            // The eye is all but shut: better nothing than a wrong timecode
            {40.0, 25.0, 0, 0},
        };
        for (const auto &noisyCase : noisyCases) {
            LineSpec noisy;
            noisy.amplitudeIre = noisyCase.amplitudeIre;
            noisy.noiseIre = noisyCase.noiseIre;
            compare(system, noisy, count,
                    QStringLiteral("%1 IRE code, %2 IRE noise").arg(noisyCase.amplitudeIre).arg(noisyCase.noiseIre),
                    noisyCase.plainAtMost, noisyCase.degradedAtLeast);
        }

        // Lines without a code: nothing may be found
        LineSpec blank;
        blank.amplitudeIre = 0.0;
        blank.noiseIre = 3.0;
        LineSpec noise;
        noise.amplitudeIre = 0.0;
        noise.noiseIre = 25.0;
        LineSpec randomBits;
        randomBits.code = false;
        randomBits.noiseIre = 2.0;
        for (const LineSpec &empty : {blank, noise, randomBits}) {
            const QString what = empty.code ? QStringLiteral("no code, %1 IRE noise").arg(empty.noiseIre)
                                            : QStringLiteral("random bits");
            const Tally plain = decodeLines(system, empty, false, 2000);
            const Tally degraded = decodeLines(system, empty, true, 2000);
            verify(plain.right + plain.wrong == 0, what + QStringLiteral(": decodeLine finds nothing"));
            verify(degraded.right + degraded.wrong == 0, what + QStringLiteral(": decodeDegradedLine finds nothing"));
        }

        testLinePolicy(system);
    }

    if (g_failed) {
        return 1;
    }
    cout << "testvitccode: all checks passed\n";
    return 0;
}
