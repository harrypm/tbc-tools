/******************************************************************************
 * pictureanalysis.h
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef PICTUREANALYSIS_H
#define PICTUREANALYSIS_H

#include <functional>
#include <QMap>
#include <QVector>
#include <QtGlobal>

// What a frame holds, and where its picture sits on the line.
//
// The Edit tab uses this to find the first and last frame of picture and to
// make a segment each time the picture moves sideways (a recording from
// another machine or source), with the X offset that centres the active area
// on it.
//
// measureField() looks at one field; analyse() turns the measures of some of
// the frames into the content range and the runs of one picture position, and
// names the frames it still needs to place each boundary on its exact frame;
// scanSource() is the loop between them.
namespace PictureAnalysis {

enum class FrameClass : quint8 {
    Picture,
    Black,   // signal, nothing in the picture
    Noise,   // static: no line resembles the next
};

// The parts of the video parameters the measures need
struct FieldGeometry {
    qint32 fieldWidth = 0;
    qint32 fieldHeight = 0;
    qint32 colourBurstEnd = 0;
    qint32 activeVideoStart = 0;
    qint32 activeVideoEnd = 0;
    qint32 firstActiveFieldLine = 0;
    qint32 lastActiveFieldLine = 0;
    qint32 black16bIre = 0;
    qint32 white16bIre = 0;
    qint32 blanking16bIre = -1;  // -1: not known, black is used

    bool isValid() const;
};

struct FrameMeasure {
    FrameClass frameClass = FrameClass::Black;
    // Where the picture rises out of the porch on each side, in samples.
    // Dark content at an edge puts the measure inside the picture, never
    // outside it; without a rise there is no measure.
    bool hasLeft = false;
    bool hasRight = false;
    float left = 0;
    float right = 0;
};

// |field| holds fieldWidth * fieldHeight samples
FrameMeasure measureField(const quint16 *field, const FieldGeometry &geometry);

struct Sample {
    qint32 frame = 0;  // 1-based
    FrameMeasure measure;
};

struct Options {
    // How far the middle of the picture's two edges must move for a new
    // position (samples). A move of 1 puts 2 samples more black on one side
    // than on the other.
    double minimumShift = 1.0;
    // Black frames count as content for the first and last frame
    bool blackIsContent = false;
    // A position held for fewer frames is ignored (a dropout, a glitch)
    qint32 minimumRunFrames = 12;
};

// Consecutive frames with the picture in one position
struct Run {
    qint32 start = 0;
    qint32 end = 0;
    // Where the picture sits: the middle of its edges (samples along the
    // line). An active area centred on it has the same black on each side.
    double position = 0;
    // The edges of the picture in the run (the median of what was measured)
    bool hasEdges = false;
    double left = 0;
    double right = 0;
};

struct Result {
    // The content: first and last frame of picture (0 = none found)
    qint32 firstFrame = 0;
    qint32 lastFrame = 0;
    // In order, tiling firstFrame..lastFrame
    QVector<Run> runs;
    // Frames to measure next, to place each end on its exact frame, each
    // boundary between runs, and to check that an odd measure is a position
    // held for a while and not a glitch. Empty when the answer is final.
    QVector<qint32> wantedFirst;
    QVector<qint32> wantedLast;
    QVector<qint32> wantedRuns;

    bool isFinal() const { return wantedFirst.isEmpty() && wantedLast.isEmpty() && wantedRuns.isEmpty(); }
};

// |samples| in frame order. Frames are only measured where the answer needs
// them: ask again with the frames the result wants measured too.
Result analyse(const QVector<Sample> &samples, const Options &options);

// How much of the source to read
enum class Scope : quint8 {
    Whole,       // the content and every position of the picture in it
    FirstFrame,  // from the start, forward, until the content begins
    LastFrame,   // from the end, backward, until the content ends
};

// Measure and analyse until the answer for |scope| is final. |measures| holds
// what is known and gains what is measured; |measure| reads one frame (false
// when it cannot be, which counts as a frame without picture). One frame in
// |stride| is measured first. |isCancelled| is polled between frames,
// |progress| (done, total so far) now and then; both may be empty.
// Returns false if cancelled.
bool scanSource(qint32 frameCount, qint32 stride, const Options &options, Scope scope,
                QMap<qint32, FrameMeasure> *measures, Result *result,
                const std::function<bool(qint32, FrameMeasure *)> &measure,
                const std::function<bool()> &isCancelled = {},
                const std::function<void(int, int)> &progress = {});

} // namespace PictureAnalysis

#endif // PICTUREANALYSIS_H
