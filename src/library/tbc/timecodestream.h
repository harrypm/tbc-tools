/******************************************************************************
 * timecodestream.h
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 *
 * A per-frame timecode track rebuilt from the timecode readings a capture
 * holds. The readings come from VITC today; an LTC decoder can feed the same
 * builder (see docs/fix_notes/dev_note_timecode-stream-vitc-ltc_2026-12-07.md).
 ******************************************************************************/

#ifndef TIMECODESTREAM_H
#define TIMECODESTREAM_H

#include <QString>
#include <QVector>
#include <QtGlobal>
#include <array>

#include "tbcmetadata.h"

class TimecodeStream
{
public:
    // A timecode value. dropFrame only ever applies to the 30-frame count.
    struct Timecode {
        bool isValid = false;
        qint32 hour = 0;
        qint32 minute = 0;
        qint32 second = 0;
        qint32 frame = 0;
        bool dropFrame = false;

        // "HH:MM:SS:FF", or "HH:MM:SS;FF" for drop-frame; empty if not valid
        QString toString() const;
    };

    // What one field said. userBits packs the eight binary groups, group 1 in
    // the low nibble.
    struct Reading {
        Timecode timecode;
        quint32 userBits = 0;
    };

    // The two fields of one frame, first field first
    using FrameReadings = std::array<Reading, 2>;

    enum class Source : quint8 {
        None,   // no timecode could be established for this frame
        Read,   // read from this frame
        Filled, // counted on (or back) from the frames that were read
    };

    struct Frame {
        Timecode timecode;
        Source source = Source::None;
        quint32 userBits = 0; // only meaningful when source is Read
        qint32 run = -1;      // index into runs(), -1 when source is None
    };

    // A stretch of frames over which the timecode counts without a break
    struct Run {
        qint32 firstFrame = 0; // 0-based
        qint32 length = 0;
        qint32 readFrames = 0; // how many of them were read, not filled
    };

    // Number of frames the timecode counts per second: 30 for the 525-line
    // systems (NTSC, PAL-M), 25 otherwise.
    static qint32 frameRateFor(VideoSystem system);

    // Frames since 00:00:00:00, or -1 if the value cannot occur (out of range,
    // or one of the frame numbers drop-frame skips).
    static qint32 toFrameCount(const Timecode &timecode, qint32 frameRate);

    // The inverse; counts wrap at 24 hours.
    static Timecode fromFrameCount(qint32 frameCount, qint32 frameRate, bool dropFrame);

    // Build the stream from one pair of readings per frame.
    //
    // A reading is trusted when both fields of its frame agree, or when another
    // frame within ten seconds continues the same count. Trusted readings are
    // joined into runs; frames in between, and before the first reading, are
    // counted on from their run. Once a run is established, a different count
    // only takes over when the running one does not come back.
    static TimecodeStream fromReadings(const QVector<FrameReadings> &readings, qint32 frameRate);

    // Build the stream from the VITC stored with each field (tbc-process-vbi)
    static TimecodeStream fromVitc(const TbcMetaData &metaData);

    qint32 frameRate() const { return m_frameRate; }
    const QVector<Frame> &frames() const { return m_frames; }
    const QVector<Run> &runs() const { return m_runs; }

    // False when no reading in the capture could be trusted
    bool hasTimecode() const { return !m_runs.isEmpty(); }

    // Timecode of a 0-based frame; not valid when out of range or unknown
    Timecode timecodeAt(qint32 frame) const;

private:
    qint32 m_frameRate = 25;
    QVector<Frame> m_frames;
    QVector<Run> m_runs;
};

#endif // TIMECODESTREAM_H
