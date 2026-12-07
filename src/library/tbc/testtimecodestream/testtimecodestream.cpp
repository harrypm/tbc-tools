/******************************************************************************
 * testtimecodestream.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 *
 * Unit test for TimecodeStream: the frame-count arithmetic (25-frame,
 * 30-frame and drop-frame) and the rebuilding of a per-frame timecode track
 * from readings with gaps, strays and breaks in them.
 *
 * Uses explicit verify() checks instead of assert(): the test target builds
 * Release (-DNDEBUG), where assert() is compiled out.
 ******************************************************************************/

#include <iostream>

#include <QString>
#include <QVector>

#include "timecodestream.h"

using std::cerr;

using Timecode = TimecodeStream::Timecode;
using Source = TimecodeStream::Source;
using Readings = QVector<TimecodeStream::FrameReadings>;

static bool g_failed = false;

static void verify(bool condition, const QString &what)
{
    if (!condition) {
        cerr << "FAIL: " << what.toStdString() << "\n";
        g_failed = true;
    }
}

static Timecode makeTimecode(qint32 hour, qint32 minute, qint32 second, qint32 frame, bool dropFrame = false)
{
    Timecode timecode;
    timecode.isValid = true;
    timecode.hour = hour;
    timecode.minute = minute;
    timecode.second = second;
    timecode.frame = frame;
    timecode.dropFrame = dropFrame;
    return timecode;
}

// Readings for frames [first, first + length) that count on from `start`, as
// a clean tape would give them: the same value in both fields.
static void fillReadings(Readings &readings, qint32 first, qint32 length, const Timecode &start, qint32 frameRate)
{
    const qint32 startCount = TimecodeStream::toFrameCount(start, frameRate);
    for (qint32 i = 0; i < length; ++i) {
        const Timecode timecode = TimecodeStream::fromFrameCount(startCount + i, frameRate, start.dropFrame);
        readings[first + i][0].timecode = timecode;
        readings[first + i][1].timecode = timecode;
    }
}

static void clearReadings(Readings &readings, qint32 first, qint32 length)
{
    for (qint32 i = 0; i < length; ++i) {
        readings[first + i] = TimecodeStream::FrameReadings();
    }
}

static void testFrameCounts()
{
    verify(TimecodeStream::frameRateFor(PAL) == 25 && TimecodeStream::frameRateFor(SECAM) == 25
               && TimecodeStream::frameRateFor(MESECAM) == 25,
           QStringLiteral("625-line systems count 25 frames"));
    verify(TimecodeStream::frameRateFor(NTSC) == 30 && TimecodeStream::frameRateFor(PAL_M) == 30,
           QStringLiteral("525-line systems count 30 frames"));

    verify(TimecodeStream::toFrameCount(makeTimecode(0, 0, 1, 0), 25) == 25, QStringLiteral("25-frame second"));
    verify(TimecodeStream::toFrameCount(makeTimecode(1, 0, 0, 0), 30) == 108000, QStringLiteral("30-frame hour"));
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 0, 0, 25), 25) == -1, QStringLiteral("frame 25 of 25"));
    verify(TimecodeStream::toFrameCount(makeTimecode(24, 0, 0, 0), 25) == -1, QStringLiteral("hour 24"));
    verify(TimecodeStream::toFrameCount(Timecode(), 25) == -1, QStringLiteral("invalid timecode has no count"));

    // Drop-frame: two frame numbers skipped each minute, except every tenth
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 1, 0, 2, true), 30) == 1800, QStringLiteral("00:01:00;02"));
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 10, 0, 0, true), 30) == 17982, QStringLiteral("00:10:00;00"));
    verify(TimecodeStream::toFrameCount(makeTimecode(1, 0, 0, 0, true), 30) == 107892, QStringLiteral("01:00:00;00"));
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 1, 0, 0, true), 30) == -1, QStringLiteral("00:01:00;00 is skipped"));
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 1, 0, 1, true), 30) == -1, QStringLiteral("00:01:00;01 is skipped"));
    verify(TimecodeStream::toFrameCount(makeTimecode(0, 0, 0, 0, true), 25) == -1, QStringLiteral("no drop-frame at 25"));

    verify(TimecodeStream::fromFrameCount(1800, 30, true).toString() == QStringLiteral("00:01:00;02"),
           QStringLiteral("count 1800 drop-frame"));
    verify(TimecodeStream::fromFrameCount(1799, 30, true).toString() == QStringLiteral("00:00:59;29"),
           QStringLiteral("count 1799 drop-frame"));
    verify(TimecodeStream::fromFrameCount(-1, 25, false).toString() == QStringLiteral("23:59:59:24"),
           QStringLiteral("counts wrap backwards over midnight"));
    verify(TimecodeStream::fromFrameCount(25 * 86400, 25, false).toString() == QStringLiteral("00:00:00:00"),
           QStringLiteral("counts wrap forwards over midnight"));
    verify(Timecode().toString().isEmpty(), QStringLiteral("invalid timecode prints empty"));

    // Every count of a day survives the round trip, on all three count bases
    const struct { qint32 frameRate; bool dropFrame; qint32 day; } bases[] = {
        {25, false, 2160000}, {30, false, 2592000}, {30, true, 2589408}};
    for (const auto &base : bases) {
        qint32 mismatches = 0;
        for (qint32 count = 0; count < base.day; ++count) {
            const Timecode timecode = TimecodeStream::fromFrameCount(count, base.frameRate, base.dropFrame);
            if (TimecodeStream::toFrameCount(timecode, base.frameRate) != count) {
                ++mismatches;
            }
        }
        verify(mismatches == 0,
               QStringLiteral("round trip at %1%2: %3 mismatches")
                   .arg(base.frameRate).arg(base.dropFrame ? QStringLiteral(" drop-frame") : QString()).arg(mismatches));
    }
}

static void testCleanAndGaps()
{
    Readings readings(100);
    fillReadings(readings, 0, 100, makeTimecode(10, 0, 0, 0), 25);
    TimecodeStream stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.hasTimecode() && stream.runs().size() == 1, QStringLiteral("clean: one run"));
    verify(stream.runs().first().length == 100 && stream.runs().first().readFrames == 100,
           QStringLiteral("clean: every frame read"));
    verify(stream.timecodeAt(0).toString() == QStringLiteral("10:00:00:00"), QStringLiteral("clean: first frame"));
    verify(stream.timecodeAt(99).toString() == QStringLiteral("10:00:03:24"), QStringLiteral("clean: last frame"));
    verify(!stream.timecodeAt(100).isValid && !stream.timecodeAt(-1).isValid, QStringLiteral("clean: out of range"));

    // Nothing readable at the head, and a hole further in
    clearReadings(readings, 0, 10);
    clearReadings(readings, 40, 20);
    stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 1, QStringLiteral("gaps: still one run"));
    verify(stream.runs().first().firstFrame == 0 && stream.runs().first().length == 100
               && stream.runs().first().readFrames == 70,
           QStringLiteral("gaps: the run covers the unread frames"));
    verify(stream.timecodeAt(0).toString() == QStringLiteral("10:00:00:00")
               && stream.frames()[0].source == Source::Filled,
           QStringLiteral("gaps: counted back to the first frame"));
    verify(stream.timecodeAt(50).toString() == QStringLiteral("10:00:02:00")
               && stream.frames()[50].source == Source::Filled,
           QStringLiteral("gaps: counted on through the hole"));
    verify(stream.frames()[10].source == Source::Read, QStringLiteral("gaps: read frames stay read"));

    // One field per frame, and only every fortieth frame at that
    Readings sparse(400);
    const qint32 startCount = TimecodeStream::toFrameCount(makeTimecode(1, 2, 3, 4), 25);
    for (qint32 frame = 20; frame < 400; frame += 40) {
        sparse[frame][frame % 80 == 20 ? 0 : 1].timecode = TimecodeStream::fromFrameCount(startCount + frame, 25, false);
    }
    stream = TimecodeStream::fromReadings(sparse, 25);
    verify(stream.runs().size() == 1 && stream.runs().first().readFrames == 10,
           QStringLiteral("sparse: single-field readings that agree make one run"));
    verify(stream.timecodeAt(0).toString() == QStringLiteral("01:02:03:04"), QStringLiteral("sparse: first frame"));
}

static void testBreaks()
{
    // A cut straight from one recording to another
    Readings readings(100);
    fillReadings(readings, 0, 50, makeTimecode(1, 0, 0, 0), 25);
    fillReadings(readings, 50, 50, makeTimecode(2, 0, 0, 0), 25);
    TimecodeStream stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 2, QStringLiteral("cut: two runs"));
    verify(stream.runs()[1].firstFrame == 50 && stream.runs()[1].length == 50, QStringLiteral("cut: break at frame 50"));
    verify(stream.timecodeAt(49).toString() == QStringLiteral("01:00:01:24")
               && stream.timecodeAt(50).toString() == QStringLiteral("02:00:00:00"),
           QStringLiteral("cut: timecode either side"));
    verify(stream.frames()[49].run == 0 && stream.frames()[50].run == 1, QStringLiteral("cut: frames name their run"));

    // The same with nothing readable around the cut: the first run counts on
    // until the second is actually seen.
    clearReadings(readings, 40, 20);
    stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 2 && stream.runs()[0].length == 60 && stream.runs()[1].firstFrame == 60,
           QStringLiteral("cut in a hole: the earlier run carries on to the next reading"));
    verify(stream.timecodeAt(59).toString() == QStringLiteral("01:00:02:09")
               && stream.frames()[59].source == Source::Filled,
           QStringLiteral("cut in a hole: filled from the earlier run"));
}

static void testStrays()
{
    const Timecode start = makeTimecode(10, 0, 0, 0);
    Readings readings(100);
    fillReadings(readings, 0, 100, start, 25);

    // One field misread
    readings[30][1].timecode = makeTimecode(3, 33, 33, 3);
    TimecodeStream stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 1 && stream.timecodeAt(30).toString() == QStringLiteral("10:00:01:05")
               && stream.frames()[30].source == Source::Read,
           QStringLiteral("stray field: the agreeing field is used"));

    // The only reading of the frame is a misread
    readings[30][0] = TimecodeStream::Reading();
    stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 1 && stream.timecodeAt(30).toString() == QStringLiteral("10:00:01:05")
               && stream.frames()[30].source == Source::Filled,
           QStringLiteral("stray frame: ignored and counted over"));

    // A repeated frame: both fields give the previous frame's timecode
    fillReadings(readings, 0, 100, start, 25);
    readings[30] = readings[29];
    stream = TimecodeStream::fromReadings(readings, 25);
    verify(stream.runs().size() == 1 && stream.timecodeAt(30).toString() == QStringLiteral("10:00:01:05")
               && stream.frames()[30].source == Source::Filled,
           QStringLiteral("repeated frame: the running count holds"));

    // A lone reading from one field proves nothing; from both fields it does
    Readings lone(50);
    lone[5][0].timecode = makeTimecode(0, 0, 10, 5);
    stream = TimecodeStream::fromReadings(lone, 25);
    verify(!stream.hasTimecode() && !stream.timecodeAt(5).isValid && stream.frames()[5].source == Source::None,
           QStringLiteral("lone single-field reading: no timecode"));
    lone[5][1].timecode = makeTimecode(0, 0, 10, 5);
    stream = TimecodeStream::fromReadings(lone, 25);
    verify(stream.hasTimecode() && stream.runs().first().length == 50
               && stream.timecodeAt(0).toString() == QStringLiteral("00:00:10:00"),
           QStringLiteral("lone reading in both fields: one run"));

    // Frames paired across two pictures: the second field is always one ahead.
    // Losing the first field for a while must not shift the count.
    Readings straddled(60);
    const qint32 startCount = TimecodeStream::toFrameCount(start, 25);
    for (qint32 frame = 0; frame < 60; ++frame) {
        straddled[frame][0].timecode = TimecodeStream::fromFrameCount(startCount + frame, 25, false);
        straddled[frame][1].timecode = TimecodeStream::fromFrameCount(startCount + frame + 1, 25, false);
    }
    straddled[20][0] = TimecodeStream::Reading();
    straddled[21][0] = TimecodeStream::Reading();
    stream = TimecodeStream::fromReadings(straddled, 25);
    verify(stream.runs().size() == 1 && stream.timecodeAt(20).toString() == QStringLiteral("10:00:00:20")
               && stream.timecodeAt(59).toString() == QStringLiteral("10:00:02:09"),
           QStringLiteral("straddled fields: the first field's count is kept"));
}

static void testCountBases()
{
    // Drop-frame across a minute boundary
    Readings readings(30);
    fillReadings(readings, 0, 30, makeTimecode(0, 0, 59, 20, true), 30);
    clearReadings(readings, 8, 6);
    TimecodeStream stream = TimecodeStream::fromReadings(readings, 30);
    verify(stream.runs().size() == 1, QStringLiteral("drop-frame: one run over the minute"));
    verify(stream.timecodeAt(9).toString() == QStringLiteral("00:00:59;29")
               && stream.timecodeAt(10).toString() == QStringLiteral("00:01:00;02"),
           QStringLiteral("drop-frame: 00 and 01 skipped when filling"));

    // The same picture count without the flag is a different timecode track
    Readings mixed(60);
    fillReadings(mixed, 0, 30, makeTimecode(0, 5, 0, 2, true), 30);
    fillReadings(mixed, 30, 30, makeTimecode(0, 5, 1, 2, false), 30);
    stream = TimecodeStream::fromReadings(mixed, 30);
    verify(stream.runs().size() == 2 && !stream.timecodeAt(30).dropFrame && stream.timecodeAt(29).dropFrame,
           QStringLiteral("drop-frame flag change starts a new run"));

    // Over midnight
    Readings midnight(20);
    fillReadings(midnight, 0, 20, makeTimecode(23, 59, 59, 20), 25);
    clearReadings(midnight, 0, 3);
    stream = TimecodeStream::fromReadings(midnight, 25);
    verify(stream.runs().size() == 1 && stream.timecodeAt(0).toString() == QStringLiteral("23:59:59:20")
               && stream.timecodeAt(5).toString() == QStringLiteral("00:00:00:00"),
           QStringLiteral("midnight: one run across the wrap"));

    // User bits come from the field that was read
    Readings userBits(10);
    fillReadings(userBits, 0, 10, makeTimecode(1, 0, 0, 0), 25);
    userBits[4][0].userBits = 0x12345678;
    userBits[4][1].userBits = 0x12345678;
    stream = TimecodeStream::fromReadings(userBits, 25);
    verify(stream.frames()[4].userBits == 0x12345678 && stream.frames()[5].userBits == 0,
           QStringLiteral("user bits carried per frame"));

    verify(!TimecodeStream::fromReadings(Readings(), 25).hasTimecode(), QStringLiteral("no frames: no timecode"));
}

int main()
{
    testFrameCounts();
    testCleanAndGaps();
    testBreaks();
    testStrays();
    testCountBases();

    if (g_failed) {
        return 1;
    }
    std::cout << "testtimecodestream: all checks passed\n";
    return 0;
}
