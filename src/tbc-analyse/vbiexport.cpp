#include "vbiexport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QtEndian>

#include "sourcevideo.h"
#include "tbcsource.h"

namespace VbiExport {

qint32 appendFrameFields(const TbcSource &source, int firstFrame, int lastFrame, QVector<qint32> *fieldNumbers)
{
    qint32 missing = 0;
    for (int frame = firstFrame; frame <= lastFrame; ++frame) {
        for (const qint32 field : {source.getFrameFirstFieldNumber(frame), source.getFrameSecondFieldNumber(frame)}) {
            if (field > 0) {
                fieldNumbers->append(field);
            } else {
                ++missing;
            }
        }
    }
    return missing;
}

Result run(const Job &job, const std::atomic<bool> &cancelRequested,
           const std::function<void(qint32, qint32)> &progress)
{
    Result result;
    result.totalFields = job.fieldNumbers.size();

    QFile output(job.outputPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.detail = QCoreApplication::translate("VbiExport", "Could not open the output file for writing: %1")
                            .arg(output.errorString());
        return result;
    }
    SourceVideo sourceVideo;
    if (!sourceVideo.open(job.inputFile, job.fieldWidth * job.fieldHeight, job.fieldWidth)) {
        result.detail = QCoreApplication::translate("VbiExport", "Could not open the source TBC: %1").arg(job.inputFile);
        return result;
    }

    const qint32 availableFields = sourceVideo.getNumberOfAvailableFields();
    const qint32 progressInterval = qMax<qint32>(1, result.totalFields / 100);
    for (qint32 index = 0; index < result.totalFields; ++index) {
        if (cancelRequested.load()) {
            result.cancelled = true;
            break;
        }
        const qint32 fieldNumber = job.fieldNumbers.at(index);
        if (fieldNumber < 1 || (availableFields != -1 && fieldNumber > availableFields)) {
            result.skippedFields++;
            continue;
        }
        SourceVideo::Data lines = sourceVideo.getVideoField(fieldNumber, job.firstLine, job.lastLine);
#if Q_BYTE_ORDER == Q_BIG_ENDIAN
        for (quint16 &sample : lines) {
            sample = qToLittleEndian(sample);
        }
#endif
        const qint64 byteCount = static_cast<qint64>(lines.size()) * 2;
        if (output.write(reinterpret_cast<const char *>(lines.constData()), byteCount) != byteCount) {
            result.detail = QCoreApplication::translate("VbiExport", "Writing the VBI lines stopped early: %1")
                                .arg(output.errorString());
            break;
        }
        result.writtenFields++;
        result.writtenBytes += byteCount;
        if (progress && ((result.writtenFields % progressInterval) == 0 || index + 1 == result.totalFields)) {
            progress(result.writtenFields, result.totalFields);
        }
    }
    sourceVideo.close();
    output.close();

    result.ok = !result.cancelled && result.detail.isEmpty() && result.writtenFields > 0;
    if (!result.ok && !result.cancelled && result.detail.isEmpty()) {
        result.detail = QCoreApplication::translate("VbiExport", "No VBI data was written (%1 of %2 field(s) were skipped).")
                            .arg(result.skippedFields)
                            .arg(result.totalFields);
    }
    return result;
}

QString playbackHint(const Job &job, bool is625LineSystem)
{
    return QStringLiteral("ffplay -f rawvideo -pixel_format gray16le -framerate %1 -video_size %2x%3 -i \"%4\"")
        .arg(is625LineSystem ? QStringLiteral("50") : QStringLiteral("59.94"))
        .arg(job.fieldWidth)
        .arg(job.lastLine - job.firstLine + 1)
        .arg(QDir::toNativeSeparators(job.outputPath));
}

}
