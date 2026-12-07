/******************************************************************************
 * timecodestream.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "timecodestream.h"

#include <QHash>
#include <algorithm>
#include <vector>

#include "vitcdecoder.h"

namespace {

// Drop-frame skips frame numbers 00 and 01 at the start of every minute that
// is not a multiple of ten: 1798 frames in those minutes, 17982 in ten.
constexpr qint32 kDropFramesPerMinute = 1798;
constexpr qint32 kDropFramesPerTenMinutes = 17982;

qint32 framesPerDay(qint32 frameRate, bool dropFrame)
{
    return dropFrame ? kDropFramesPerTenMinutes * 6 * 24 : frameRate * 86400;
}

} // namespace

QString TimecodeStream::Timecode::toString() const
{
    if (!isValid) {
        return QString();
    }
    return QStringLiteral("%1:%2:%3%4%5")
        .arg(hour, 2, 10, QLatin1Char('0'))
        .arg(minute, 2, 10, QLatin1Char('0'))
        .arg(second, 2, 10, QLatin1Char('0'))
        .arg(dropFrame ? QLatin1Char(';') : QLatin1Char(':'))
        .arg(frame, 2, 10, QLatin1Char('0'));
}

qint32 TimecodeStream::frameRateFor(VideoSystem system)
{
    return (system == NTSC || system == PAL_M) ? 30 : 25;
}

qint32 TimecodeStream::toFrameCount(const Timecode &timecode, qint32 frameRate)
{
    if (!timecode.isValid
        || timecode.hour < 0 || timecode.hour > 23
        || timecode.minute < 0 || timecode.minute > 59
        || timecode.second < 0 || timecode.second > 59
        || timecode.frame < 0 || timecode.frame >= frameRate) {
        return -1;
    }

    const qint32 totalMinutes = (timecode.hour * 60) + timecode.minute;
    qint32 count = (((totalMinutes * 60) + timecode.second) * frameRate) + timecode.frame;
    if (timecode.dropFrame) {
        if (frameRate != 30) {
            return -1;
        }
        if (timecode.second == 0 && timecode.frame < 2 && (timecode.minute % 10) != 0) {
            return -1;
        }
        count -= 2 * (totalMinutes - (totalMinutes / 10));
    }
    return count;
}

TimecodeStream::Timecode TimecodeStream::fromFrameCount(qint32 frameCount, qint32 frameRate, bool dropFrame)
{
    dropFrame = dropFrame && frameRate == 30;
    const qint32 day = framesPerDay(frameRate, dropFrame);
    qint32 count = ((frameCount % day) + day) % day;

    if (dropFrame) {
        // Put the skipped frame numbers back to get a plain 30-frame count
        const qint32 tenMinutes = count / kDropFramesPerTenMinutes;
        const qint32 remainder = count % kDropFramesPerTenMinutes;
        count += 18 * tenMinutes;
        if (remainder >= 2) {
            count += 2 * ((remainder - 2) / kDropFramesPerMinute);
        }
    }

    Timecode timecode;
    timecode.isValid = true;
    timecode.dropFrame = dropFrame;
    timecode.frame = count % frameRate;
    timecode.second = (count / frameRate) % 60;
    timecode.minute = (count / (frameRate * 60)) % 60;
    timecode.hour = (count / (frameRate * 3600)) % 24;
    return timecode;
}

TimecodeStream TimecodeStream::fromReadings(const QVector<FrameReadings> &readings, qint32 frameRate)
{
    TimecodeStream stream;
    stream.m_frameRate = frameRate;
    const qint32 frameTotal = static_cast<qint32>(readings.size());
    stream.m_frames.resize(frameTotal);

    // File every reading under the count it implies for frame 0, with its
    // drop-frame flag in the low bit: all readings of one unbroken stretch of
    // timecode share that key, whatever is missing in between.
    std::vector<std::array<qint64, 2>> keys(static_cast<size_t>(frameTotal), {-1, -1});
    QHash<qint64, std::vector<qint32>> framesByKey;
    for (qint32 frame = 0; frame < frameTotal; ++frame) {
        for (qint32 field = 0; field < 2; ++field) {
            const Timecode &timecode = readings[frame][field].timecode;
            const qint32 count = toFrameCount(timecode, frameRate);
            if (count < 0) {
                continue;
            }
            const qint32 day = framesPerDay(frameRate, timecode.dropFrame);
            const qint64 key = (((count - frame) % day + day) % day) * 2LL + (timecode.dropFrame ? 1 : 0);
            keys[frame][field] = key;
            if (field == 0 || keys[frame][0] != key) {
                framesByKey[key].push_back(frame);
            }
        }
    }

    // Does another frame near this one hold the same key?
    const auto heldNearby = [&framesByKey](qint64 key, qint32 frame, qint32 window, bool aheadOnly) {
        const auto found = framesByKey.constFind(key);
        if (found == framesByKey.constEnd()) {
            return false;
        }
        const std::vector<qint32> &holders = found.value();
        const auto next = std::upper_bound(holders.begin(), holders.end(), frame);
        if (next != holders.end() && *next - frame <= window) {
            return true;
        }
        if (aheadOnly) {
            return false;
        }
        const auto at = std::lower_bound(holders.begin(), holders.end(), frame);
        return at != holders.begin() && frame - *(at - 1) <= window;
    };

    const qint32 trustWindow = frameRate * 10;
    const qint32 holdWindow = frameRate;

    qint64 running = -1;
    qint64 firstKey = -1;
    for (qint32 frame = 0; frame < frameTotal; ++frame) {
        const std::array<qint64, 2> &frameKeys = keys[static_cast<size_t>(frame)];
        const bool fieldsAgree = frameKeys[0] >= 0 && frameKeys[0] == frameKeys[1];

        // Prefer the field that carries on the running count, then the first
        qint32 readField = -1;
        for (qint32 field = 0; field < 2; ++field) {
            const qint64 key = frameKeys[field];
            if (key < 0 || !(fieldsAgree || heldNearby(key, frame, trustWindow, false))) {
                continue;
            }
            if (key == running) {
                readField = field;
                break;
            }
            if (readField < 0) {
                readField = field;
            }
        }

        // A different count does not take over while the running one is about
        // to be seen again: that is a repeated frame or a stray, not an edit.
        if (readField >= 0 && running >= 0 && frameKeys[readField] != running
            && heldNearby(running, frame, holdWindow, true)) {
            readField = -1;
        }

        if (readField >= 0 && frameKeys[readField] != running) {
            running = frameKeys[readField];
            if (firstKey < 0) {
                firstKey = running;
            }
            Run run;
            run.firstFrame = frame;
            stream.m_runs.append(run);
        }
        if (running < 0) {
            continue;
        }

        Frame &out = stream.m_frames[frame];
        out.timecode = fromFrameCount(static_cast<qint32>(running >> 1) + frame, frameRate, (running & 1) != 0);
        out.run = static_cast<qint32>(stream.m_runs.size()) - 1;
        Run &run = stream.m_runs.last();
        run.length++;
        if (readField >= 0) {
            out.source = Source::Read;
            out.userBits = readings[frame][readField].userBits;
            run.readFrames++;
        } else {
            out.source = Source::Filled;
        }
    }

    // Count back from the first run over the frames ahead of it
    if (!stream.m_runs.isEmpty() && stream.m_runs.first().firstFrame > 0) {
        Run &firstRun = stream.m_runs.first();
        for (qint32 frame = 0; frame < firstRun.firstFrame; ++frame) {
            Frame &out = stream.m_frames[frame];
            out.timecode = fromFrameCount(static_cast<qint32>(firstKey >> 1) + frame, frameRate, (firstKey & 1) != 0);
            out.source = Source::Filled;
            out.run = 0;
        }
        firstRun.length += firstRun.firstFrame;
        firstRun.firstFrame = 0;
    }

    return stream;
}

TimecodeStream TimecodeStream::fromVitc(const TbcMetaData &metaData)
{
    const VideoSystem system = metaData.getVideoParameters().system;
    const qint32 frameTotal = qMax<qint32>(0, metaData.getNumberOfFrames());
    const qint32 fieldTotal = metaData.getNumberOfFields();

    QVector<FrameReadings> readings(frameTotal);
    for (qint32 frame = 0; frame < frameTotal; ++frame) {
        const std::array<qint32, 2> fieldNumbers{metaData.getFirstFieldNumber(frame + 1),
                                                 metaData.getSecondFieldNumber(frame + 1)};
        for (qint32 field = 0; field < 2; ++field) {
            if (fieldNumbers[field] < 1 || fieldNumbers[field] > fieldTotal) {
                continue;
            }
            const TbcMetaData::Vitc &fieldVitc = metaData.getFieldVitc(fieldNumbers[field]);
            if (!fieldVitc.inUse) {
                continue;
            }
            const VitcDecoder::Vitc vitc = VitcDecoder::decode(fieldVitc.vitcData, system);
            if (!vitc.isValid) {
                continue;
            }
            Reading &reading = readings[frame][field];
            reading.timecode.isValid = true;
            reading.timecode.hour = vitc.hour;
            reading.timecode.minute = vitc.minute;
            reading.timecode.second = vitc.second;
            reading.timecode.frame = vitc.frame;
            reading.timecode.dropFrame = vitc.isDropFrame;
            for (qint32 group = 0; group < 8; ++group) {
                reading.userBits |= static_cast<quint32>(vitc.binaryGroups[group]) << (4 * group);
            }
        }
    }
    return fromReadings(readings, frameRateFor(system));
}

TimecodeStream::Timecode TimecodeStream::timecodeAt(qint32 frame) const
{
    if (frame < 0 || frame >= m_frames.size()) {
        return Timecode();
    }
    return m_frames[frame].timecode;
}
