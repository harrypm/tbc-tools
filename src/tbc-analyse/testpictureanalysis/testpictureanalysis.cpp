/******************************************************************************
 * testpictureanalysis.cpp
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

// The checks below are assert()s: keep them in Release builds (-DNDEBUG),
// where they would otherwise compile to nothing and the test always pass.
#undef NDEBUG

#include <cassert>
#include <cmath>
#include <iostream>
#include <QVector>

#include "pictureanalysis.h"

using namespace PictureAnalysis;
using std::cerr;

namespace {

// A PAL field as a decoder writes it
FieldGeometry palGeometry()
{
    FieldGeometry geometry;
    geometry.fieldWidth = 1135;
    geometry.fieldHeight = 313;
    geometry.colourBurstEnd = 138;
    geometry.activeVideoStart = 185;
    geometry.activeVideoEnd = 1107;
    geometry.firstActiveFieldLine = 22;
    geometry.lastActiveFieldLine = 308;
    geometry.black16bIre = 16384;
    geometry.white16bIre = 54016;
    geometry.blanking16bIre = 16384;
    return geometry;
}

// NTSC: black sits 7.5 IRE above blanking
FieldGeometry ntscGeometry()
{
    FieldGeometry geometry;
    geometry.fieldWidth = 910;
    geometry.fieldHeight = 263;
    geometry.colourBurstEnd = 110;
    geometry.activeVideoStart = 134;
    geometry.activeVideoEnd = 894;
    geometry.firstActiveFieldLine = 20;
    geometry.lastActiveFieldLine = 259;
    geometry.black16bIre = 18048;
    geometry.white16bIre = 51200;
    geometry.blanking16bIre = 15360;
    return geometry;
}

quint32 randomState = 1;
double uniform()
{
    randomState = randomState * 1664525u + 1013904223u;
    return (randomState >> 8) / 16777216.0;
}
// Roughly normal, standard deviation 1
double noise()
{
    double sum = 0;
    for (int index = 0; index < 12; ++index) sum += uniform();
    return sum - 6.0;
}

struct Picture {
    double left = 185;        // where the picture is at half height
    double right = 1107;
    double noiseIre = 2.5;    // tape noise, everywhere
    double darkLeft = 0;      // this fraction of the width is black, from the left
    bool black = false;       // no picture at all
    int streakLine = -1;      // a dropout: 6 lines at white across the line
};

QVector<quint16> pictureField(const FieldGeometry &geometry, const Picture &picture)
{
    const double blanking = geometry.blanking16bIre;
    const double ire = (geometry.white16bIre - blanking) / 100.0;
    const double blackIre = (geometry.black16bIre - blanking) / ire;
    QVector<quint16> field(geometry.fieldWidth * geometry.fieldHeight);
    for (int line = 0; line < geometry.fieldHeight; ++line) {
        for (int x = 0; x < geometry.fieldWidth; ++x) {
            // Sync, then a porch that sags as a tape's does
            double level = x < 80 ? -40.0 : 3.0 * std::exp(-(x - 80) / 60.0);
            if (picture.streakLine >= 0 && line >= picture.streakLine && line < picture.streakLine + 6) {
                level = 100.0;
            } else {
                // Edges 6 samples long
                const double in = std::min(1.0, std::max(0.0, (x - picture.left) / 6.0 + 0.5))
                                  * std::min(1.0, std::max(0.0, (picture.right - x) / 6.0 + 0.5));
                double content = blackIre;
                if (!picture.black && x >= picture.left + picture.darkLeft * (picture.right - picture.left)) {
                    content += 35.0 + 25.0 * std::sin(x / 37.0) + 12.0 * std::sin(line / 17.0);
                }
                level += in * (content - level);
            }
            level += picture.noiseIre * noise();
            field[line * geometry.fieldWidth + x] =
                static_cast<quint16>(std::min(65535.0, std::max(0.0, blanking + level * ire)));
        }
    }
    return field;
}

// Static: every sample on its own
QVector<quint16> staticField(const FieldGeometry &geometry)
{
    QVector<quint16> field(geometry.fieldWidth * geometry.fieldHeight);
    for (quint16 &sample : field) sample = static_cast<quint16>(4000 + uniform() * 56000);
    return field;
}

FrameMeasure measured(const FieldGeometry &geometry, const Picture &picture)
{
    return measureField(pictureField(geometry, picture).constData(), geometry);
}

Sample sample(qint32 frame, FrameClass frameClass, double left = -1, double right = -1)
{
    Sample entry;
    entry.frame = frame;
    entry.measure.frameClass = frameClass;
    entry.measure.hasLeft = left >= 0;
    entry.measure.hasRight = right >= 0;
    entry.measure.left = static_cast<float>(left);
    entry.measure.right = static_cast<float>(right);
    return entry;
}

} // namespace

void testMeasureEdges()
{
    cerr << "Testing measureField: the edges of the picture\n";
    const FieldGeometry geometry = palGeometry();
    for (const double shift : {-23.0, -14.0, 0.0, 9.0}) {
        Picture picture;
        picture.left += shift;
        picture.right += shift;
        const FrameMeasure measure = measured(geometry, picture);
        assert(measure.frameClass == FrameClass::Picture);
        assert(measure.hasLeft && measure.hasRight);
        assert(std::abs(measure.left - picture.left) < 1.5);
        assert(std::abs(measure.right - picture.right) < 1.5);
    }

    // Twice the noise moves them by less than a sample
    Picture noisy;
    noisy.noiseIre = 5.0;
    const FrameMeasure measure = measured(geometry, noisy);
    assert(std::abs(measure.left - noisy.left) < 1.5 && std::abs(measure.right - noisy.right) < 1.5);
}

void testMeasureDarkEdgeAndDropout()
{
    cerr << "Testing measureField: dark content and dropouts\n";
    const FieldGeometry geometry = palGeometry();

    // Dark content at the left: that edge is measured inside the picture,
    // the other is still right
    Picture dark;
    dark.darkLeft = 0.3;
    const FrameMeasure darkMeasure = measured(geometry, dark);
    assert(darkMeasure.frameClass == FrameClass::Picture);
    assert(darkMeasure.hasLeft && darkMeasure.left > dark.left + 200);
    assert(darkMeasure.hasRight && std::abs(darkMeasure.right - dark.right) < 1.5);

    // A streak of white across the porch is not the picture
    Picture streak;
    streak.streakLine = 150;
    const FrameMeasure streakMeasure = measured(geometry, streak);
    assert(std::abs(streakMeasure.left - streak.left) < 1.5);
    assert(std::abs(streakMeasure.right - streak.right) < 1.5);
}

void testMeasureClasses()
{
    cerr << "Testing measureField: picture, black and static\n";
    const FieldGeometry pal = palGeometry();

    Picture black;
    black.black = true;
    const FrameMeasure palBlack = measured(pal, black);
    assert(palBlack.frameClass == FrameClass::Black);
    // PAL black is at blanking: there is no edge to see
    assert(!palBlack.hasLeft && !palBlack.hasRight);

    // NTSC black stands on its setup, so the edges show
    const FieldGeometry ntsc = ntscGeometry();
    Picture ntscPicture;
    ntscPicture.left = 139;
    ntscPicture.right = 880;
    ntscPicture.black = true;
    const FrameMeasure ntscBlack = measured(ntsc, ntscPicture);
    assert(ntscBlack.frameClass == FrameClass::Black);
    assert(ntscBlack.hasLeft && std::abs(ntscBlack.left - 139) < 1.5);
    assert(ntscBlack.hasRight && std::abs(ntscBlack.right - 880) < 1.5);
    ntscPicture.black = false;
    assert(measured(ntsc, ntscPicture).frameClass == FrameClass::Picture);

    const FrameMeasure noise = measureField(staticField(pal).constData(), pal);
    assert(noise.frameClass == FrameClass::Noise);
    assert(!noise.hasLeft && !noise.hasRight);

    // A picture under heavy noise is still a picture
    Picture noisy;
    noisy.noiseIre = 10.0;
    assert(measured(pal, noisy).frameClass == FrameClass::Picture);

    // Parameters that describe no field give nothing, not a crash
    assert(measureField(nullptr, pal).frameClass == FrameClass::Black);
    assert(!FieldGeometry().isValid());
}

void testAnalyseContentRange()
{
    cerr << "Testing analyse: first and last frame of picture\n";
    // One measure a second: static, black, picture, black, static
    QVector<Sample> samples = {
        sample(1, FrameClass::Noise),          sample(26, FrameClass::Noise),
        sample(51, FrameClass::Black),         sample(76, FrameClass::Picture, 185, 1107),
        sample(101, FrameClass::Picture, 185, 1107), sample(126, FrameClass::Picture, 185, 1107),
        sample(151, FrameClass::Black),        sample(176, FrameClass::Noise),
    };
    Options options;
    Result result = analyse(samples, options);
    assert(result.firstFrame == 76 && result.lastFrame == 126);
    assert(result.runs.size() == 1 && result.runs.at(0).start == 76 && result.runs.at(0).end == 126);
    // The frames between the measures on each side decide the exact frame
    assert(result.unresolved.size() == 2);
    assert(result.unresolved.at(0) == qMakePair(52, 75));
    assert(result.unresolved.at(1) == qMakePair(127, 150));

    // Black counted as content: from the first frame that is not static
    options.blackIsContent = true;
    result = analyse(samples, options);
    assert(result.firstFrame == 51 && result.lastFrame == 151);
    assert(result.unresolved.at(0) == qMakePair(27, 50));

    // With those frames measured the picture starts at 60 and ends at 140;
    // a single frame of picture in the static before it is not the start
    options.blackIsContent = false;
    QVector<Sample> dense;
    for (const Sample &entry : samples) {
        dense.append(entry);
        if (entry.frame == 51) {
            for (qint32 frame = 52; frame <= 75; ++frame) {
                dense.append(frame >= 60 || frame == 55 ? sample(frame, FrameClass::Picture, 185, 1107)
                                                        : sample(frame, FrameClass::Black));
            }
        }
        if (entry.frame == 126) {
            for (qint32 frame = 127; frame <= 150; ++frame) {
                dense.append(frame <= 140 ? sample(frame, FrameClass::Picture, 185, 1107)
                                          : sample(frame, FrameClass::Black));
            }
        }
    }
    result = analyse(dense, options);
    assert(result.firstFrame == 60 && result.lastFrame == 140);
    assert(result.unresolved.isEmpty());

    // Nothing but static: no content
    result = analyse({sample(1, FrameClass::Noise), sample(26, FrameClass::Noise)}, options);
    assert(result.firstFrame == 0 && result.runs.isEmpty());
    assert(analyse({}, options).firstFrame == 0);
}

void testAnalyseShifts()
{
    cerr << "Testing analyse: a segment for each picture position\n";
    Options options;

    // Three recordings: the second sits 10 samples right, the third back
    QVector<Sample> samples;
    for (qint32 frame = 1; frame <= 251; frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 1107));
    for (qint32 frame = 276; frame <= 501; frame += 25) samples.append(sample(frame, FrameClass::Picture, 195, 1117));
    for (qint32 frame = 526; frame <= 751; frame += 25) samples.append(sample(frame, FrameClass::Picture, 185.4, 1106.8));
    Result result = analyse(samples, options);
    assert(result.runs.size() == 3);
    assert(result.runs.at(0).start == 1 && result.runs.at(0).end == 275);
    assert(result.runs.at(1).start == 276 && result.runs.at(1).end == 525);
    assert(result.runs.at(2).start == 526 && result.runs.at(2).end == 751);
    assert(std::abs(result.runs.at(1).position - 10.0) < 0.01);
    assert(std::abs(result.runs.at(2).position) < 0.5);
    // Each run reports the edges it was found by
    assert(result.runs.at(1).hasEdges);
    assert(std::abs(result.runs.at(1).left - 195.0) < 0.01 && std::abs(result.runs.at(1).right - 1117.0) < 0.01);
    // The frames between the measures either side of each change
    assert(result.unresolved.size() == 2);
    assert(result.unresolved.at(0) == qMakePair(252, 275));
    assert(result.unresolved.at(1) == qMakePair(502, 525));

    // With them measured, the change is on its frame (260); black frames
    // before the new picture go with it
    QVector<Sample> dense;
    for (const Sample &entry : samples) {
        dense.append(entry);
        if (entry.frame == 251) {
            for (qint32 frame = 252; frame <= 275; ++frame) {
                if (frame < 258) dense.append(sample(frame, FrameClass::Picture, 185, 1107));
                else if (frame < 260) dense.append(sample(frame, FrameClass::Black));
                else dense.append(sample(frame, FrameClass::Picture, 195, 1117));
            }
        }
        if (entry.frame == 501) {
            for (qint32 frame = 502; frame <= 525; ++frame) {
                dense.append(frame < 510 ? sample(frame, FrameClass::Picture, 195, 1117)
                                         : sample(frame, FrameClass::Picture, 185.4, 1106.8));
            }
        }
    }
    result = analyse(dense, options);
    assert(result.unresolved.isEmpty());
    assert(result.runs.size() == 3);
    assert(result.runs.at(0).end == 257 && result.runs.at(1).start == 258);
    assert(result.runs.at(1).end == 509 && result.runs.at(2).start == 510);
}

void testAnalyseNotShifts()
{
    cerr << "Testing analyse: what is not a move of the picture\n";
    Options options;

    // Dark content at one edge or both, a narrower picture in the same
    // place, colour bars ending in black: one run
    QVector<Sample> samples;
    qint32 frame = 1;
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 989));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 1107));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 420, 1107));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 300, 900));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 195, 1097));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Black));
    for (int index = 0; index < 6; ++index, frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 1107));
    Result result = analyse(samples, options);
    assert(result.runs.size() == 1);
    assert(result.runs.at(0).start == 1 && result.runs.at(0).end == frame - 25);
    assert(result.unresolved.isEmpty());

    // One wild frame is left out
    samples.clear();
    for (frame = 1; frame <= 501; frame += 25) {
        samples.append(frame == 251 ? sample(frame, FrameClass::Picture, 150, 1107)
                                    : sample(frame, FrameClass::Picture, 185, 1107));
    }
    result = analyse(samples, options);
    assert(result.runs.size() == 1);

    // A move smaller than the minimum is not followed
    samples.clear();
    for (frame = 1; frame <= 251; frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 1107));
    for (; frame <= 501; frame += 25) samples.append(sample(frame, FrameClass::Picture, 188, 1110));
    assert(analyse(samples, options).runs.size() == 1);
    options.minimumShift = 2.0;
    result = analyse(samples, options);
    assert(result.runs.size() == 2 && std::abs(result.runs.at(1).position - 3.0) < 0.01);
    options.minimumShift = 4.0;

    // A position held for a few frames only is not a segment
    samples.clear();
    for (frame = 1; frame <= 60; ++frame) {
        samples.append(frame >= 30 && frame < 36 ? sample(frame, FrameClass::Picture, 200, 1122)
                                                 : sample(frame, FrameClass::Picture, 185, 1107));
    }
    result = analyse(samples, options);
    assert(result.runs.size() == 1 && result.runs.at(0).start == 1 && result.runs.at(0).end == 60);

    // The new recording starts dark at the edge that moved out: the move is
    // found, and it is the smaller of the two edge changes
    samples.clear();
    for (frame = 1; frame <= 251; frame += 25) samples.append(sample(frame, FrameClass::Picture, 185, 1107));
    for (; frame <= 501; frame += 25) samples.append(sample(frame, FrameClass::Picture, 240, 1117));
    result = analyse(samples, options);
    assert(result.runs.size() == 2);
    assert(std::abs(result.runs.at(1).position - 10.0) < 0.01);
}

int main()
{
    testMeasureEdges();
    testMeasureDarkEdgeAndDropout();
    testMeasureClasses();
    testAnalyseContentRange();
    testAnalyseShifts();
    testAnalyseNotShifts();
    cerr << "All picture analysis tests passed\n";
    return 0;
}
