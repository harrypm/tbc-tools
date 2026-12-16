#ifndef VBIEXPORT_H
#define VBIEXPORT_H

#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

class TbcSource;

// Native VBI export: the VBI field lines of the luma TBC written as raw
// 16-bit little-endian samples, one fieldWidth x lines strip per field. A
// port of the tbc2vbi.py crop (gist.github.com/sunflowers33d) that takes
// the geometry from the source metadata.
namespace VbiExport {

struct Job {
    QString inputFile;
    QString outputPath;
    int fieldWidth = 0;
    int fieldHeight = 0;
    // 1-based field lines, inclusive
    int firstLine = 0;
    int lastLine = 0;
    // Sequential field numbers in output order
    QVector<qint32> fieldNumbers;
};

struct Result {
    bool ok = false;
    bool cancelled = false;
    QString detail;
    qint32 writtenFields = 0;
    qint32 totalFields = 0;
    qint32 skippedFields = 0;
    qint64 writtenBytes = 0;
};

// Appends the fields of frames firstFrame..lastFrame (1-based, inclusive).
// Returns how many of them the metadata does not have. GUI thread only.
qint32 appendFrameFields(const TbcSource &source, int firstFrame, int lastFrame, QVector<qint32> *fieldNumbers);

// Blocking; for a worker thread. progress(done, total) is called from it.
Result run(const Job &job, const std::atomic<bool> &cancelRequested,
           const std::function<void(qint32, qint32)> &progress);

// The raw file has no header: the ffplay command that shows it
QString playbackHint(const Job &job, bool is625LineSystem);

}

#endif // VBIEXPORT_H
