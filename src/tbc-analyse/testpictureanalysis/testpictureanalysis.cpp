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
#include <QMap>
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

// A tape as measureField would see it, frame by frame, and how often it is read
struct Span {
    qint32 start;
    qint32 end;
    FrameClass frameClass;
    double left = -1;   // -1: no edge
    double right = -1;
};

struct Tape {
    qint32 frames;
    QVector<Span> spans;
    QMap<qint32, FrameMeasure> odd;  // frames that read differently (dropouts)
    int reads = 0;

    bool measure(qint32 frame, FrameMeasure *out)
    {
        ++reads;
        if (odd.contains(frame)) {
            *out = odd.value(frame);
            return true;
        }
        for (const Span &span : spans) {
            if (frame < span.start || frame > span.end) continue;
            *out = FrameMeasure();
            out->frameClass = span.frameClass;
            // the measure wanders by a fraction of a sample, as a real one does
            const double wander = ((frame * 2654435761u) % 1000) / 1000.0 - 0.5;
            out->hasLeft = span.left >= 0;
            out->hasRight = span.right >= 0;
            out->left = static_cast<float>(span.left + wander * 0.8);
            out->right = static_cast<float>(span.right - wander * 0.8);
            return true;
        }
        return false;
    }

    // What the app does: read the frames the answer asks for
    Result scan(Scope scope, const Options &options, qint32 stride, QMap<qint32, FrameMeasure> *measures = nullptr)
    {
        QMap<qint32, FrameMeasure> own;
        Result result;
        reads = 0;
        const bool completed = scanSource(frames, stride, options, scope, measures ? measures : &own, &result,
                                          [this](qint32 frame, FrameMeasure *out) { return measure(frame, out); });
        assert(completed);
        return result;
    }
};

Span picture(qint32 start, qint32 end, double left = 185, double right = 1107)
{
    return {start, end, FrameClass::Picture, left, right};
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

void testScanContentRange()
{
    cerr << "Testing scanSource: first and last frame of the content\n";
    // static, black, picture, black, static
    Tape tape;
    tape.frames = 100000;
    tape.spans = {{1, 4000, FrameClass::Noise}, {4001, 4100, FrameClass::Black}, picture(4101, 90000),
                  {90001, 90050, FrameClass::Black}, {90051, 100000, FrameClass::Noise}};
    Options options;

    // Whole: the exact frames
    Result result = tape.scan(Scope::Whole, options, 25);
    assert(result.firstFrame == 4101 && result.lastFrame == 90000);
    assert(result.isFinal() && result.runs.size() == 1);
    assert(result.runs.at(0).start == 4101 && result.runs.at(0).end == 90000);

    // From the ends: the same frames, from a few hundred reads
    result = tape.scan(Scope::FirstFrame, options, 25);
    assert(result.firstFrame == 4101);
    assert(tape.reads < 220);
    result = tape.scan(Scope::LastFrame, options, 25);
    assert(result.lastFrame == 90000);
    assert(tape.reads < 420);

    // A tape that starts and ends with picture: a handful of reads
    Tape plain;
    plain.frames = 100000;
    plain.spans = {picture(1, 100000)};
    result = plain.scan(Scope::FirstFrame, options, 25);
    assert(result.firstFrame == 1 && plain.reads <= 3);
    result = plain.scan(Scope::LastFrame, options, 25);
    assert(result.lastFrame == 100000 && plain.reads <= 3);

    // The measures of a scan are kept: the other end then reads only its own
    QMap<qint32, FrameMeasure> kept;
    tape.scan(Scope::FirstFrame, options, 25, &kept);
    tape.scan(Scope::Whole, options, 25, &kept);
    const int wholeReads = tape.reads;
    assert(wholeReads < 100000 / 25 + 40);
    tape.scan(Scope::LastFrame, options, 25, &kept);
    assert(tape.reads == 0);

    // Black as content moves the ends out to it
    options.blackIsContent = true;
    result = tape.scan(Scope::Whole, options, 25);
    assert(result.firstFrame == 4001 && result.lastFrame == 90050);
    options.blackIsContent = false;

    // A single frame of picture in the static is not the start
    Tape lone;
    lone.frames = 200;
    lone.spans = {{1, 59, FrameClass::Noise}, picture(60, 60), {61, 99, FrameClass::Noise}, picture(100, 200)};
    assert(lone.scan(Scope::Whole, options, 1).firstFrame == 100);
    assert(lone.scan(Scope::FirstFrame, options, 1).firstFrame == 100);

    // Nothing but static: no content, and no crash
    Tape empty;
    empty.frames = 300;
    empty.spans = {{1, 300, FrameClass::Noise}};
    assert(empty.scan(Scope::Whole, options, 25).firstFrame == 0);
    assert(empty.scan(Scope::FirstFrame, options, 25).firstFrame == 0);
    assert(empty.scan(Scope::LastFrame, options, 25).lastFrame == 0);
}

void testScanShifts()
{
    cerr << "Testing scanSource: a run for each position of the picture\n";
    Options options;

    // Three recordings: the second sits 10 samples to the right, the third
    // back where the first was, with black between them
    Tape tape;
    tape.frames = 3000;
    tape.spans = {{1, 100, FrameClass::Noise}, picture(101, 1000), {1001, 1008, FrameClass::Black},
                  picture(1009, 2000, 195, 1117), picture(2001, 2900, 185.4, 1106.8), {2901, 3000, FrameClass::Noise}};
    Result result = tape.scan(Scope::Whole, options, 25);
    assert(result.isFinal() && result.runs.size() == 3);
    assert(result.firstFrame == 101 && result.lastFrame == 2900);
    // each run ends on the last frame of its picture, and the next starts after it
    assert(result.runs.at(0).start == 101 && result.runs.at(0).end == 1000);
    assert(result.runs.at(1).start == 1001 && result.runs.at(1).end == 2000);
    assert(result.runs.at(2).start == 2001 && result.runs.at(2).end == 2900);
    // the position is the middle of the picture
    assert(std::abs(result.runs.at(0).position - 646.0) < 0.6);
    assert(std::abs(result.runs.at(1).position - 656.0) < 0.6);
    assert(std::abs(result.runs.at(2).position - result.runs.at(0).position) < 0.3);
    assert(tape.reads < 3000 / 25 + 80);

    // The picture flips between two positions 4 samples apart for stretches
    // of 30 to 500 frames, as a capture with a time base that toggles does:
    // every flip is a run. Between them there are dropouts.
    Tape flips;
    flips.frames = 6000;
    qint32 frame = 1;
    const qint32 lengths[] = {200, 30, 500, 45, 80, 300, 31, 120, 60, 700, 90, 33};
    int index = 0;
    QVector<qint32> starts;
    while (frame <= flips.frames) {
        const qint32 length = lengths[index % 12];
        const bool shifted = index % 2 == 1;
        flips.spans.append(picture(frame, std::min(frame + length - 1, flips.frames), shifted ? 191.2 : 187.1,
                                   shifted ? 1106.4 : 1102.0));
        starts.append(frame);
        frame += length;
        ++index;
    }
    for (const qint32 odd : {777, 2222, 2223, 4001, 5555}) {
        FrameMeasure wild;
        wild.frameClass = FrameClass::Picture;
        wild.hasLeft = wild.hasRight = true;
        wild.left = 140;
        wild.right = 1190;
        flips.odd.insert(odd, wild);
    }
    result = flips.scan(Scope::Whole, options, 25);
    assert(result.isFinal());
    assert(result.runs.size() == starts.size());
    for (int run = 0; run < result.runs.size(); ++run) {
        assert(result.runs.at(run).start == (run == 0 ? 1 : starts.at(run)));
        assert(std::abs(result.runs.at(run).position - (run % 2 == 1 ? 648.8 : 644.55)) < 0.6);
    }
    assert(flips.reads < flips.frames / 25 + 40 * starts.size());

    // Both edges place the picture. The left edge steps and the right hardly
    // follows; the right edge alone goes 5 further out (a wider picture); the
    // left edge alone goes 3 further in: each is a position, in the middle of
    // its edges.
    Tape edges;
    edges.frames = 2000;
    edges.spans = {picture(1, 500, 187, 1103.7), picture(501, 1000, 190.5, 1103.9), picture(1001, 1500, 190.5, 1108.9),
                   picture(1501, 2000, 193.5, 1108.9)};
    result = edges.scan(Scope::Whole, options, 25);
    assert(result.isFinal() && result.runs.size() == 4);
    const double middles[] = {645.35, 647.2, 649.7, 651.2};
    for (int run = 0; run < 4; ++run) {
        assert(result.runs.at(run).start == 1 + 500 * run && result.runs.at(run).end == 500 * (run + 1));
        assert(std::abs(result.runs.at(run).position - middles[run]) < 0.3);
    }
}

void testScanNotShifts()
{
    cerr << "Testing scanSource: what is not a move of the picture\n";
    Options options;

    // Dark content at one edge or both, a narrower picture in the same place:
    // one run
    Tape tape;
    tape.frames = 2000;
    tape.spans = {picture(1, 300, 185, 989), picture(301, 600), picture(601, 900, 420, 1107),
                  picture(901, 1200, 300, 900), picture(1201, 1500, 195, 1097), {1501, 1700, FrameClass::Black},
                  picture(1701, 2000)};
    Result result = tape.scan(Scope::Whole, options, 25);
    assert(result.isFinal() && result.runs.size() == 1);
    assert(result.runs.at(0).start == 1 && result.runs.at(0).end == 2000);
    // The tape starts on the dark content: the run still sits where its
    // whole picture does
    assert(std::abs(result.runs.at(0).position - 646.0) < 0.6);

    // A picture that gets narrower about the same middle (a fade, a
    // recording with wider blanking), or with one edge that moves by less
    // than twice the minimum, has not moved
    Tape narrower;
    narrower.frames = 1000;
    narrower.spans = {picture(1, 500, 187, 1103), picture(501, 1000, 190, 1100)};
    assert(narrower.scan(Scope::Whole, options, 25).runs.size() == 1);
    narrower.spans = {picture(1, 500, 187, 1103), picture(501, 1000, 187, 1104.5)};
    assert(narrower.scan(Scope::Whole, options, 25).runs.size() == 1);

    // Dropouts and static in the middle of the picture: not positions
    Tape glitches;
    glitches.frames = 3000;
    glitches.spans = {picture(1, 3000)};
    for (qint32 frame = 400; frame < 405; ++frame) {  // a short burst: its edges are 30 samples off
        FrameMeasure burst;
        burst.frameClass = FrameClass::Picture;
        burst.hasLeft = burst.hasRight = true;
        burst.left = 215;
        burst.right = 1137;
        glitches.odd.insert(frame, burst);
    }
    for (qint32 frame = 900; frame < 960; ++frame) {  // a stretch of static: no edges
        FrameMeasure noise;
        noise.frameClass = FrameClass::Noise;
        glitches.odd.insert(frame, noise);
    }
    for (qint32 frame : {1500, 1525, 2000, 2501}) {  // lone frames with only one edge moved
        FrameMeasure odd;
        odd.frameClass = FrameClass::Picture;
        odd.hasLeft = odd.hasRight = true;
        odd.left = 185;
        odd.right = 1010;
        glitches.odd.insert(frame, odd);
    }
    result = glitches.scan(Scope::Whole, options, 25);
    assert(result.isFinal() && result.runs.size() == 1);
    assert(result.runs.at(0).start == 1 && result.runs.at(0).end == 3000);

    // A move smaller than the minimum is not followed; with a lower minimum it is
    Tape small;
    small.frames = 1000;
    small.spans = {picture(1, 500), picture(501, 1000, 186.5, 1108.5)};
    options.minimumShift = 2.0;
    assert(small.scan(Scope::Whole, options, 25).runs.size() == 1);
    options.minimumShift = 1.0;
    result = small.scan(Scope::Whole, options, 25);
    assert(result.runs.size() == 2 && result.runs.at(1).start == 501);
    assert(std::abs(result.runs.at(1).position - result.runs.at(0).position - 1.5) < 0.6);

    // One edge moves far and the other does not follow: dark content at that
    // edge, not a shift
    Tape dark;
    dark.frames = 1000;
    dark.spans = {picture(1, 500), picture(501, 1000, 240, 1117)};
    assert(dark.scan(Scope::Whole, options, 25).runs.size() == 1);

    // A slow drift is followed, not cut
    Tape drift;
    drift.frames = 4000;
    for (qint32 frame = 1; frame <= 4000; frame += 100) drift.spans.append(picture(frame, frame + 99, 185 + frame / 700.0, 1107 + frame / 700.0));
    assert(drift.scan(Scope::Whole, options, 25).runs.size() == 1);
}

int main()
{
    testMeasureEdges();
    testMeasureDarkEdgeAndDropout();
    testMeasureClasses();
    testScanContentRange();
    testScanShifts();
    testScanNotShifts();
    cerr << "All picture analysis tests passed\n";
    return 0;
}
