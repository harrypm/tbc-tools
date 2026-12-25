/************************************************************************

    closedcaptions.cpp

    tbc-export-metadata - Export ld-decode metadata into other formats
    Copyright (C) 2019-2020 Adam Sampson
    Copyright (C) 2021 Simon Inns
    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-export-metadata is free software: you can redistribute it and/or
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

#include "closedcaptions.h"

#include <QtGlobal>
#include <QFile>
#include <QTextStream>
#include "tbc/logging.h"

// Generate an SCC timestamp for a 0-based frame index. 525-line video gets
// SMPTE drop-frame timecode (HH:MM:SS;FF), which tracks real time at 29.97
// frames per second as SCC players expect; 625-line video gets 25 fps
// non-drop timecode (HH:MM:SS:FF).
QString generateTimeStamp(qint32 frameIndex, VideoSystem system)
{
    const bool is625 = (system == PAL || system == SECAM || system == MESECAM);
    qint64 frames = qMax<qint64>(0, frameIndex);
    qint32 framesPerSecond = 25;
    QChar separator = QLatin1Char(':');

    if (!is625) {
        // Drop frame numbers 0 and 1 of every minute except each tenth minute
        framesPerSecond = 30;
        separator = QLatin1Char(';');
        const qint64 framesPer10Minutes = 17982;  // 10 * 60 * 30 - 9 * 2
        const qint64 framesPerMinute = 1798;      // 60 * 30 - 2
        const qint64 tens = frames / framesPer10Minutes;
        const qint64 remainder = frames % framesPer10Minutes;
        frames += 18 * tens;
        if (remainder > 2) frames += 2 * ((remainder - 2) / framesPerMinute);
    }

    const qint64 ff = frames % framesPerSecond;
    const qint64 ss = (frames / framesPerSecond) % 60;
    const qint64 mm = (frames / (framesPerSecond * 60)) % 60;
    const qint64 hh = frames / (framesPerSecond * 3600);

    return QString("%1:%2:%3%4%5").arg(hh, 2, 10, QLatin1Char('0'))
                                  .arg(mm, 2, 10, QLatin1Char('0'))
                                  .arg(ss, 2, 10, QLatin1Char('0'))
                                  .arg(separator)
                                  .arg(ff, 2, 10, QLatin1Char('0'));
}

// Check a 7-bit field 1 CC data byte: returns it when it can occur on field 1
// (null 0x00, control codes 0x10-0x1F, characters 0x20-0x7F) and -1 when it
// was not decoded or is outside that set (0x01-0x0F is XDS, field 2 only).
qint32 sanityCheckData(qint32 dataByte)
{
    if (dataByte < 0 || dataByte > 0x7F) return -1;
    if (dataByte >= 0x01 && dataByte <= 0x0F) return -1;
    return dataByte;
}

// Restore the odd parity bit (bit 7) SCC carries for every byte
static qint32 withOddParity(qint32 dataByte)
{
    qint32 ones = 0;
    for (qint32 bit = 0; bit < 7; bit++) ones += (dataByte >> bit) & 1;
    return (ones % 2 == 0) ? (dataByte | 0x80) : dataByte;
}

// Write the field 1 caption stream (CC1/CC2, line 21 of the first field of
// each frame) as Scenarist SCC V1.0: one byte pair per frame, parity bits
// included, a new timestamped line wherever the stream resumes after nulls
// or frames without a decodable pair. A pair with one failed byte keeps its
// frame slot with that byte as null (0x80) so the following pairs in the line
// stay on their frames.
// Format description: http://www.theneitherworld.com/mcpoodle/SCC_TOOLS/DOCS/SCC_FORMAT.HTML
bool writeClosedCaptions(TbcMetaData &metaData, const QString &fileName)
{
    const auto videoParameters = metaData.getVideoParameters();

    QFile file(fileName);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        tbcDebug(QStringLiteral("writeClosedCaptions: Could not open file for output"));
        return false;
    }
    QTextStream stream(&file);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    stream.setCodec("UTF-8");
#endif

    stream << "Scenarist_SCC V1.0";

    bool lineOpen = false;
    qint32 pairsWritten = 0;
    QString debugCaption;
    const qint32 numberOfFrames = metaData.getNumberOfFrames();
    for (qint32 frame = 1; frame <= numberOfFrames; frame++) {
        const qint32 fieldNumber = metaData.getFirstFieldNumber(frame);
        if (fieldNumber < 1) continue;
        const TbcMetaData::ClosedCaption &cc = metaData.getFieldClosedCaption(fieldNumber);

        const qint32 data0 = cc.inUse ? sanityCheckData(cc.data0) : -1;
        const qint32 data1 = cc.inUse ? sanityCheckData(cc.data1) : -1;
        const bool hasData = (data0 > 0) || (data1 > 0);

        if (!hasData) {
            // Nulls, no line 21 signal, or nothing decodable: the stream pauses
            if (lineOpen) tbcDebugStream() << debugCaption + "]";
            lineOpen = false;
            continue;
        }

        if (!lineOpen) {
            const QString timeStamp = generateTimeStamp(frame - 1, videoParameters.system);
            stream << "\n\n" << timeStamp << "\t";
            debugCaption = "writeClosedCaptions(): Caption data at " + timeStamp + " : [";
            lineOpen = true;
        } else {
            stream << " ";
        }

        const qint32 byte0 = (data0 > 0) ? withOddParity(data0) : 0x80;
        const qint32 byte1 = (data1 > 0) ? withOddParity(data1) : 0x80;
        stream << QString("%1%2").arg(byte0, 2, 16, QLatin1Char('0')).arg(byte1, 2, 16, QLatin1Char('0'));
        pairsWritten++;

        if (data0 >= 0x20) debugCaption += QChar(static_cast<char16_t>(data0));
        else debugCaption += QLatin1Char(' ');
        if (data0 >= 0x20 && data1 >= 0x20) debugCaption += QChar(static_cast<char16_t>(data1));
    }
    if (lineOpen) tbcDebugStream() << debugCaption + "]";

    stream << "\n\n";
    file.close();

    tbcDebugStream() << "writeClosedCaptions(): Wrote" << pairsWritten << "byte pairs from" << numberOfFrames << "frames";
    return true;
}
