/************************************************************************

    ffmetadata.cpp

    tbc-export-metadata - Export ld-decode metadata into other formats
    Copyright (C) 2019-2023 Adam Sampson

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

#include "ffmetadata.h"

#include "csv.h"
#include "navigation.h"
#include "timecodestream.h"

#include <QtGlobal>
#include <QDebug>
#include <QFile>
#include <QRegularExpression>
#include <QTextStream>
#include <limits>
#include <vector>

#include "tbc/logging.h"

namespace {

struct FfmetadataChapter {
    qint32 startField = 0;
    qint32 endFieldExclusive = 0;
    QString title;
    QString comment;
    bool marker = false;
};

QString escapeFfmetadataValue(const QString &value)
{
    QString sanitized = value;
    sanitized.replace(QRegularExpression(QStringLiteral("[\\r\\n]+")), QStringLiteral(" "));

    QString escaped;
    escaped.reserve(sanitized.size() * 2);
    for (const QChar c : sanitized) {
        if (c == QLatin1Char('\\')
            || c == QLatin1Char(';')
            || c == QLatin1Char('#')
            || c == QLatin1Char('=')) {
            escaped.append(QLatin1Char('\\'));
        }
        escaped.append(c);
    }
    return escaped;
}

bool getFieldRangeForFrames(TbcMetaData &metaData,
                            qint32 startFrameOneBased,
                            qint32 lengthFrames,
                            qint32 *startField,
                            qint32 *endFieldExclusive)
{
    if (!startField || !endFieldExclusive) {
        return false;
    }

    const qint32 totalFrames = metaData.getNumberOfFrames();
    const qint32 totalFields = metaData.getVideoParameters().numberOfSequentialFields;
    if (totalFrames < 1 || totalFields < 1) {
        return false;
    }

    const qint32 resolvedStartFrame = startFrameOneBased > 0 ? startFrameOneBased : 1;
    if (resolvedStartFrame < 1 || resolvedStartFrame > totalFrames) {
        return false;
    }

    const qint32 maxLength = totalFrames - resolvedStartFrame + 1;
    if (maxLength < 1) {
        return false;
    }
    const qint32 resolvedLength = lengthFrames > 0 ? qMin(lengthFrames, maxLength) : maxLength;
    if (resolvedLength < 1) {
        return false;
    }

    const qint32 resolvedEndFrame = resolvedStartFrame + resolvedLength - 1;
    const qint32 startFieldOneBased = metaData.getFirstFieldNumber(resolvedStartFrame);
    const qint32 endFieldOneBased = metaData.getSecondFieldNumber(resolvedEndFrame);
    if (startFieldOneBased < 1 || endFieldOneBased < 1) {
        return false;
    }

    const qint32 resolvedStartField = qMax<qint32>(0, startFieldOneBased - 1);
    const qint32 resolvedEndFieldExclusive = qMin<qint32>(totalFields, endFieldOneBased);
    if (resolvedStartField >= resolvedEndFieldExclusive) {
        return false;
    }

    *startField = resolvedStartField;
    *endFieldExclusive = resolvedEndFieldExclusive;
    return true;
}

bool clipChapterToRange(const FfmetadataChapter &source,
                        qint32 clipStartField,
                        qint32 clipEndFieldExclusive,
                        FfmetadataChapter *result)
{
    if (!result) {
        return false;
    }
    result->startField = qMax(source.startField, clipStartField);
    result->endFieldExclusive = qMin(source.endFieldExclusive, clipEndFieldExclusive);
    result->title = source.title;
    result->comment = source.comment;
    result->marker = source.marker;
    return result->endFieldExclusive > result->startField;
}

void insertMarkerChapterWithoutOverlap(std::vector<FfmetadataChapter> *chapters,
                                       const FfmetadataChapter &markerChapter)
{
    if (!chapters) {
        return;
    }
    if (markerChapter.endFieldExclusive <= markerChapter.startField) {
        return;
    }

    if (chapters->empty()) {
        chapters->push_back(markerChapter);
        return;
    }

    std::vector<FfmetadataChapter> merged;
    merged.reserve(chapters->size() + 2);

    bool inserted = false;
    for (const auto &chapter : *chapters) {
        if (markerChapter.endFieldExclusive <= chapter.startField) {
            if (!inserted) {
                merged.push_back(markerChapter);
                inserted = true;
            }
            merged.push_back(chapter);
            continue;
        }
        if (markerChapter.startField >= chapter.endFieldExclusive) {
            merged.push_back(chapter);
            continue;
        }

        if (chapter.startField < markerChapter.startField) {
            FfmetadataChapter head = chapter;
            head.endFieldExclusive = markerChapter.startField;
            if (head.endFieldExclusive > head.startField) {
                merged.push_back(head);
            }
        }

        if (!inserted) {
            merged.push_back(markerChapter);
            inserted = true;
        }

        if (markerChapter.endFieldExclusive < chapter.endFieldExclusive) {
            FfmetadataChapter tail = chapter;
            tail.startField = markerChapter.endFieldExclusive;
            if (tail.endFieldExclusive > tail.startField) {
                merged.push_back(tail);
            }
        }
    }

    if (!inserted) {
        merged.push_back(markerChapter);
    }

    *chapters = std::move(merged);
}

} // namespace

bool writeFfmetadata(TbcMetaData &metaData,
                     const QString &fileName,
                     const QVector<QPair<qint32, qint32>> &frameRanges,
                     bool includeVitcTimecode)
{
    const auto videoParameters = metaData.getVideoParameters();

    // Select the appropriate timebase to make 0-based field numbers work
    const QString timeBase = (videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM) ? "1/50" : "1001/60000";

    // The parts of the source that are exported, one after the other
    struct Span {
        qint32 startField = 0;
        qint32 endFieldExclusive = 0;
        qint32 outputField = 0;  // where startField is in the output
    };
    std::vector<Span> spans;
    qint32 outputFields = 0;
    for (const QPair<qint32, qint32> &range : frameRanges.isEmpty()
                                                  ? QVector<QPair<qint32, qint32>>{{1, std::numeric_limits<qint32>::max()}}
                                                  : frameRanges) {
        Span span;
        if (!getFieldRangeForFrames(metaData,
                                    range.first,
                                    range.second - range.first + 1,
                                    &span.startField,
                                    &span.endFieldExclusive)) {
            tbcDebug(QStringLiteral("writeFfmetadata: Could not resolve export start/length range"));
            return false;
        }
        span.outputField = outputFields;
        outputFields += span.endFieldExclusive - span.startField;
        spans.push_back(span);
    }

    // The timecode of the first exported frame. It need not have been read
    // from that frame: the stream counts back from the frames that were.
    QString vitcTimecode;
    if (includeVitcTimecode) {
        const TimecodeStream timecodeStream = TimecodeStream::fromVitc(metaData);
        const qint32 firstFrame = (frameRanges.isEmpty() ? 1 : frameRanges.first().first) - 1;
        vitcTimecode = timecodeStream.timecodeAt(firstFrame).toString();
        if (!vitcTimecode.isEmpty()) {
            const qint32 frameCount = (spans.front().endFieldExclusive - spans.front().startField) / 2;
            const qint32 lastFrame = qBound<qint32>(firstFrame, firstFrame + frameCount - 1,
                                                    static_cast<qint32>(timecodeStream.frames().size()) - 1);
            const TimecodeStream::Run &run = timecodeStream.runs()[timecodeStream.frames()[firstFrame].run];
            if (timecodeStream.frames()[lastFrame].run != timecodeStream.frames()[firstFrame].run) {
                qInfo().noquote() << QStringLiteral("VITC timecode is not continuous over the export: the start "
                                                    "timecode %1 holds up to frame %2")
                                         .arg(vitcTimecode)
                                         .arg(run.firstFrame + run.length);
            }
        }
    }

    // The chapters of the whole source: the disc's, and one from each of the
    // user's markers
    const NavigationInfo navInfo(metaData);
    std::vector<FfmetadataChapter> sourceChapters;
    sourceChapters.reserve(navInfo.chapters.size() + 1);
    for (const auto &chapter : navInfo.chapters) {
        FfmetadataChapter candidate;
        candidate.startField = chapter.startField;
        candidate.endFieldExclusive = chapter.endField;
        candidate.title = QStringLiteral("Chapter %1").arg(chapter.number);
        if (candidate.endFieldExclusive > candidate.startField) {
            sourceChapters.push_back(candidate);
        }
    }
    for (const UserMarker &marker : userMarkersFromVideoParameters(videoParameters, metaData.getNumberOfFrames())) {
        FfmetadataChapter markerChapter;
        if (!getFieldRangeForFrames(metaData,
                                    marker.frame,
                                    1,
                                    &markerChapter.startField,
                                    &markerChapter.endFieldExclusive)) {
            continue;
        }
        markerChapter.marker = true;
        markerChapter.comment = marker.comment.trimmed();
        markerChapter.title = markerChapter.comment.isEmpty()
                                  ? QStringLiteral("User Marker (%1)").arg(marker.frame)
                                  : markerChapter.comment;
        insertMarkerChapterWithoutOverlap(&sourceChapters, markerChapter);
    }
    // A marker's chapter runs up to the next chapter: the next marker, the
    // rest of the disc chapter it is in, or the end. A player then shows it
    // for everything it leads into.
    for (size_t index = 0; index < sourceChapters.size(); ++index) {
        if (sourceChapters[index].marker) {
            sourceChapters[index].endFieldExclusive = index + 1 < sourceChapters.size()
                                                           ? sourceChapters[index + 1].startField
                                                           : videoParameters.numberOfSequentialFields;
        }
    }

    // As they fall in the output: fields count from 0 at its start. A
    // chapter that carries on from one part into the next stays one chapter.
    std::vector<FfmetadataChapter> chapters;
    for (const Span &span : spans) {
        for (const FfmetadataChapter &chapter : sourceChapters) {
            FfmetadataChapter clipped;
            if (!clipChapterToRange(chapter, span.startField, span.endFieldExclusive, &clipped)) {
                continue;
            }
            clipped.startField += span.outputField - span.startField;
            clipped.endFieldExclusive += span.outputField - span.startField;
            if (!chapters.empty() && chapters.back().endFieldExclusive == clipped.startField
                && chapters.back().title == clipped.title && chapters.back().comment == clipped.comment) {
                chapters.back().endFieldExclusive = clipped.endFieldExclusive;
            } else {
                chapters.push_back(clipped);
            }
        }
    }

    // What comes before the first chapter gets one of its own: a MOV's
    // chapter track has no gaps, so its first chapter would otherwise read
    // as starting at 0 and a jump to it would land on the wrong frame.
    if (!chapters.empty() && chapters.front().startField > 0) {
        FfmetadataChapter lead;
        lead.endFieldExclusive = chapters.front().startField;
        lead.title = QStringLiteral("Start");
        chapters.insert(chapters.begin(), lead);
    }

    // Open the output file
    QFile file(fileName);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        tbcDebug(QStringLiteral("writeFfmetadata: Could not open file for output"));
        return false;
    }
    QTextStream stream(&file);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    stream.setCodec("UTF-8");
#endif

    // Write the header
    stream << ";FFMETADATA1\n";
    if (!vitcTimecode.isEmpty()) {
        stream << "timecode=" << escapeFfmetadataValue(vitcTimecode) << "\n";
    }

    // Write the chapter changes
    for (const auto &chapter : chapters) {
        stream << "\n";
        stream << "[CHAPTER]\n";
        stream << "TIMEBASE=" << timeBase << "\n";
        stream << "START=" << chapter.startField << "\n";
        stream << "END=" << (chapter.endFieldExclusive - 1) << "\n";
        stream << "title=" << escapeFfmetadataValue(chapter.title) << "\n";
        if (!chapter.comment.isEmpty()) {
            stream << "comment=" << escapeFfmetadataValue(chapter.comment) << "\n";
        }
    }

    if (!navInfo.stopCodes.empty()) {
        // Write the stop codes, as comments
        // XXX Is there a way to represent these properly?
        stream << "\n";
        for (const Span &span : spans) {
            for (qint32 field : navInfo.stopCodes) {
                if (field < span.startField || field >= span.endFieldExclusive) {
                    continue;
                }
                stream << "; Stop code at " << (field - span.startField + span.outputField) << "\n";
            }
        }
    }

    // Done!
    file.close();
    return true;
}
