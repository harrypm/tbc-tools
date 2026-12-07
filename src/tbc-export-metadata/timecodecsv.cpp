/******************************************************************************
 * timecodecsv.cpp
 * tbc-export-metadata - Export ld-decode metadata into other formats
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "timecodecsv.h"

#include <QDebug>
#include <QFile>
#include <QTextStream>

#include "tbc/logging.h"
#include "timecodestream.h"

bool writeTimecodeCsv(const TbcMetaData &metaData,
                      const QString &fileName,
                      qint32 startFrameOneBased,
                      qint32 lengthFrames)
{
    const TimecodeStream stream = TimecodeStream::fromVitc(metaData);
    const qint32 frameTotal = static_cast<qint32>(stream.frames().size());
    const qint32 firstFrame = qMax<qint32>(1, startFrameOneBased) - 1;
    if (firstFrame >= frameTotal) {
        tbcDebug(QStringLiteral("writeTimecodeCsv: Start frame is beyond the end of the input"));
        return false;
    }
    const qint32 endFrame = lengthFrames > 0 ? qMin(frameTotal, firstFrame + lengthFrames) : frameTotal;

    QFile file(fileName);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        tbcDebug(QStringLiteral("writeTimecodeCsv: Could not open file for output"));
        return false;
    }
    QTextStream out(&file);

    out << "frame,timecode,source,run,userBits\n";
    for (qint32 frame = firstFrame; frame < endFrame; ++frame) {
        const TimecodeStream::Frame &entry = stream.frames()[frame];
        out << (frame + 1) << ',' << entry.timecode.toString() << ',';
        switch (entry.source) {
        case TimecodeStream::Source::Read:
            out << "vitc," << (entry.run + 1) << ','
                << QStringLiteral("%1").arg(entry.userBits, 8, 16, QLatin1Char('0'));
            break;
        case TimecodeStream::Source::Filled:
            out << "filled," << (entry.run + 1) << ',';
            break;
        case TimecodeStream::Source::None:
            out << "none,,";
            break;
        }
        out << '\n';
    }
    file.close();

    if (!stream.hasTimecode()) {
        qInfo() << "No usable VITC timecode found; the timecode CSV has no timecodes in it";
        return true;
    }
    for (const TimecodeStream::Run &run : stream.runs()) {
        qInfo().noquote() << QStringLiteral("Timecode run: frames %1-%2, %3 to %4, %5 of %6 frames read from VITC")
                                 .arg(run.firstFrame + 1)
                                 .arg(run.firstFrame + run.length)
                                 .arg(stream.timecodeAt(run.firstFrame).toString(),
                                      stream.timecodeAt(run.firstFrame + run.length - 1).toString())
                                 .arg(run.readFrames)
                                 .arg(run.length);
    }
    return true;
}
