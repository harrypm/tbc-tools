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

#include <QPair>
#include <QVector>
#include <QtGlobal>

// What a frame holds, and where its picture sits on the line.
//
// The Edit tab uses this to find the first and last frame of picture and to
// make a segment each time the picture moves sideways (a recording from
// another machine or source), with the X offset that follows it.
//
// measureField() looks at one field; analyse() turns the measures of some of
// the frames into the content range and the runs of one picture position, and
// names the frames it still needs to place a boundary on the exact frame.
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
    // Both edges must move this far the same way for a new position (samples)
    double minimumShift = 4.0;
    // Black frames count as content for the first and last frame
    bool blackIsContent = false;
    // A position held for fewer frames is ignored
    qint32 minimumRunFrames = 12;
};

// Consecutive frames with the picture in one position
struct Run {
    qint32 start = 0;
    qint32 end = 0;
    // Samples the picture sits to the right of the first run's
    double position = 0;
    // The outermost edges of the picture seen in the run, where both showed
    bool hasEdges = false;
    double left = 0;
    double right = 0;
};

struct Result {
    // The content: first and last frame of picture (0 = none found)
    qint32 firstFrame = 0;
    qint32 lastFrame = 0;
    // In order, covering firstFrame..lastFrame
    QVector<Run> runs;
    // Inclusive frame ranges not measured yet that hold a boundary: measure
    // them and analyse again
    QVector<QPair<qint32, qint32>> unresolved;
};

// |samples| in frame order
Result analyse(const QVector<Sample> &samples, const Options &options);

} // namespace PictureAnalysis

#endif // PICTUREANALYSIS_H
