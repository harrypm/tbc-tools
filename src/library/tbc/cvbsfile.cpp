/******************************************************************************
 * cvbsfile.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2027 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "cvbsfile.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>

#include "logging.h"

namespace {

// Frame geometry of the two standards (CVBS file format spec: EBU Tech. 3280
// for PAL, SMPTE 244M for NTSC)
constexpr qint32 kPalFrameSamples = 709379;
constexpr qint32 kPalLineSamples = 1135;
constexpr qint32 kPalFieldLines = 313;
constexpr qint32 kNtscFrameSamples = 477750;
constexpr qint32 kNtscLineSamples = 910;
constexpr qint32 kNtscFieldLines = 263;
// NTSC fields start this many samples before the frame line (see cvbsfile.h)
constexpr qint32 kNtscFieldOrigin = -2;

// Metadata schema versions of CVBS file format spec v1.6.0 (11) to v1.8.x (12)
constexpr qint32 kMinUserVersion = 11;
constexpr qint32 kMaxUserVersion = 12;

// A read-only SQLite connection of its own, removed again when done: the
// metadata is read from whichever thread opens a source.
class ReadOnlyDatabase
{
public:
    explicit ReadOnlyDatabase(const QString &fileName)
        : name(QStringLiteral("cvbs_meta_") + QUuid::createUuid().toString(QUuid::WithoutBraces))
    {
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        db.setDatabaseName(fileName);
        db.open();
    }
    ~ReadOnlyDatabase()
    {
        db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
    ReadOnlyDatabase(const ReadOnlyDatabase &) = delete;
    ReadOnlyDatabase &operator=(const ReadOnlyDatabase &) = delete;

    QSqlDatabase db;

private:
    const QString name;
};

QString basePathOf(const QString &fileName)
{
    const QFileInfo info(fileName);
    return QDir(info.absolutePath()).filePath(info.completeBaseName());
}

} // namespace

bool CvbsFile::isCvbsFile(const QString &fileName)
{
    return QFileInfo(fileName).suffix().compare(QLatin1String("cvbs"), Qt::CaseInsensitive) == 0;
}

bool CvbsFile::isCvbsMetaFile(const QString &fileName)
{
    return QFileInfo(fileName).suffix().compare(QLatin1String("meta"), Qt::CaseInsensitive) == 0;
}

QString CvbsFile::metaFileFor(const QString &cvbsFileName)
{
    if (!isCvbsFile(cvbsFileName)) return QString();
    return basePathOf(cvbsFileName) + QStringLiteral(".meta");
}

QString CvbsFile::tbcMetadataFileFor(const QString &cvbsFileName)
{
    return cvbsFileName + QStringLiteral(".db");
}

bool CvbsFile::open(const QString &metaFile, QString &error)
{
    metaFileName = metaFile;
    cvbsFileName = basePathOf(metaFile) + QStringLiteral(".cvbs");

    if (!QFileInfo::exists(metaFile)) {
        error = QStringLiteral("CVBS metadata file %1 does not exist").arg(metaFile);
        return false;
    }

    qint64 rowFrames = 0;
    {
        ReadOnlyDatabase meta(metaFile);
        if (!meta.db.isOpen()) {
            error = QStringLiteral("Could not open CVBS metadata file %1: %2")
                        .arg(metaFile, meta.db.lastError().text());
            return false;
        }

        QSqlQuery query(meta.db);
        if (query.exec(QStringLiteral("PRAGMA user_version")) && query.next()) {
            userVersion = query.value(0).toInt();
        }
        if (!meta.db.tables().contains(QStringLiteral("cvbs_file"))) {
            error = QStringLiteral("%1 is not CVBS metadata (it has no cvbs_file table)").arg(metaFile);
            return false;
        }
        if (userVersion < kMinUserVersion) {
            error = QStringLiteral("%1 has metadata schema user_version %2, which predates CVBS file format "
                                   "spec v1.6.0 (user_version %3); decode it again with a current ld-decode")
                        .arg(metaFile).arg(userVersion).arg(kMinUserVersion);
            return false;
        }
        if (userVersion > kMaxUserVersion) {
            qWarning().noquote() << metaFile << "has metadata schema user_version" << userVersion
                                 << "- newer than tbc-tools knows (" + QString::number(kMaxUserVersion)
                                        + "); reading it as version" << kMaxUserVersion;
        }

        // SELECT * and find the columns by name: the provenance columns came
        // with later spec versions
        if (!query.exec(QStringLiteral("SELECT * FROM cvbs_file ORDER BY cvbs_file_id LIMIT 1")) || !query.next()) {
            error = QStringLiteral("%1 has no cvbs_file row").arg(metaFile);
            return false;
        }
        const QSqlRecord record = query.record();
        const auto text = [&](const char *column) {
            const int index = record.indexOf(QLatin1String(column));
            return index < 0 ? QString() : query.value(index).toString();
        };
        const auto number = [&](const char *column, qint64 fallback) {
            const int index = record.indexOf(QLatin1String(column));
            return (index < 0 || query.isNull(index)) ? fallback : query.value(index).toLongLong();
        };

        const QString preset = text("preset");
        if (preset == QLatin1String("PAL")) {
            system = PAL;
        } else if (preset == QLatin1String("NTSC")) {
            system = NTSC;
        } else {
            error = QStringLiteral("%1 declares the %2 video standard; tbc-tools reads PAL and NTSC CVBS files")
                        .arg(metaFile, preset.isEmpty() ? QStringLiteral("(empty)") : preset);
            return false;
        }

        encodingName = text("sample_encoding_preset");
        if (encodingName == QLatin1String("CVBS_U10_4FSC")) {
            encoding = Encoding::U10;
        } else if (encodingName == QLatin1String("CVBS_U16_4FSC")) {
            encoding = Encoding::U16;
        } else {
            error = QStringLiteral("%1 uses sample encoding %2; tbc-tools reads CVBS_U10_4FSC and CVBS_U16_4FSC")
                        .arg(metaFile, encodingName);
            return false;
        }

        signalState = text("signal_state_preset");
        if (signalState != QLatin1String("STANDARD_STABLE_LOCKED")
            && signalState != QLatin1String("STANDARD_STABLE_UNLOCKED")) {
            error = QStringLiteral("%1 has signal_state_preset %2; only STANDARD_STABLE_LOCKED and "
                                   "STANDARD_STABLE_UNLOCKED (time-base-stable 4fSC samples) can be read")
                        .arg(metaFile, signalState);
            return false;
        }
        isLocked = signalState == QLatin1String("STANDARD_STABLE_LOCKED");

        const QString signalType = text("signal_type");
        if (!signalType.isEmpty() && signalType != QLatin1String("composite")) {
            error = QStringLiteral("%1 has signal_type %2; tbc-tools reads composite CVBS files")
                        .arg(metaFile, signalType);
            return false;
        }

        rowFrames = number("number_of_sequential_frames", 0);
        blackLevel = static_cast<qint32>(number("black_level", -1));
        isContinuous = number("sequence_continuous", 1) != 0;
        decoder = text("decoder");
        gitBranch = text("git_branch");
        gitCommit = text("git_commit");
        captureNotes = text("capture_notes");
    }

    // The frames themselves
    const QFileInfo cvbsInfo(cvbsFileName);
    if (!cvbsInfo.exists()) {
        error = QStringLiteral("CVBS data file %1 (for %2) does not exist").arg(cvbsFileName, metaFile);
        return false;
    }
    const qint64 words = cvbsInfo.size() / 2;
    if (rowFrames > 0) {
        if (words < rowFrames * frameSamples()) {
            error = QStringLiteral("%1 has %2 samples but its metadata declares %3 frames (%4 samples)")
                        .arg(cvbsFileName).arg(words).arg(rowFrames).arg(rowFrames * frameSamples());
            return false;
        }
    } else {
        rowFrames = words / frameSamples();
    }
    if (rowFrames < 1) {
        error = QStringLiteral("%1 is too short for one complete frame").arg(cvbsFileName);
        return false;
    }
    if (rowFrames > (1LL << 30)) {
        error = QStringLiteral("%1 declares too many frames (%2)").arg(metaFile).arg(rowFrames);
        return false;
    }
    frames = static_cast<qint32>(rowFrames);

    const qint64 trailing = words - static_cast<qint64>(frames) * frameSamples();
    if (trailing > 0) {
        tbcDebugStream() << "CvbsFile::open():" << trailing << "samples after the last complete frame of"
                         << cvbsFileName << "are not read";
    }
    return true;
}

bool CvbsFile::readDropouts(QVector<DropOuts> &fieldDropOuts, QString &error) const
{
    fieldDropOuts.clear();
    fieldDropOuts.resize(frames * 2);

    const QString dropoutsFile = basePathOf(metaFileName) + QStringLiteral(".dropouts.meta");
    if (!QFileInfo::exists(dropoutsFile)) return true;

    ReadOnlyDatabase sidecar(dropoutsFile);
    if (!sidecar.db.isOpen()) {
        error = QStringLiteral("Could not open CVBS dropout file %1: %2").arg(dropoutsFile, sidecar.db.lastError().text());
        return false;
    }
    QSqlQuery query(sidecar.db);
    if (!query.exec(QStringLiteral("SELECT frame_id, sample_start, sample_count FROM dropout_run "
                                   "WHERE cvbs_file_id = (SELECT MIN(cvbs_file_id) FROM dropout_run) "
                                   "ORDER BY frame_id, sample_start"))) {
        error = QStringLiteral("Could not read dropout_run from %1: %2").arg(dropoutsFile, query.lastError().text());
        return false;
    }

    // Where the two fields start within a frame, as fieldStart() lays them out
    const qint32 width = fieldWidth();
    const qint32 height = fieldHeight();
    const qint64 fieldSamples = static_cast<qint64>(width) * height;
    const qint64 firstFieldStart = fieldStart(0);
    const qint64 secondFieldStart = fieldStart(1);

    while (query.next()) {
        const qint64 frame = query.value(0).toLongLong();
        qint64 sample = query.value(1).toLongLong();
        qint64 count = query.value(2).toLongLong();
        if (frame < 0 || frame >= frames || sample < 0 || sample >= frameSamples() || count < 1) continue;

        // The run's position in its field
        qint32 field = static_cast<qint32>(frame * 2);
        qint64 position = sample - firstFieldStart;
        if (sample >= secondFieldStart) {
            field++;
            position = sample - secondFieldStart;
        } else if (position >= fieldSamples) {
            // PAL's two samples between the fields belong to no field line
            count -= secondFieldStart - sample;
            if (count < 1) continue;
            field++;
            position = 0;
        }

        // Split the run at line ends; TBC field lines count from 1
        while (count > 0) {
            const qint64 line = position / width;
            if (line >= height) break;
            const qint32 x = static_cast<qint32>(position % width);
            const qint32 length = static_cast<qint32>(qMin<qint64>(count, width - x));
            fieldDropOuts[field].append(x, x + length, static_cast<qint32>(line) + 1);
            position += length;
            count -= length;
        }
    }
    return true;
}

qint32 CvbsFile::frameSamples() const
{
    return system == PAL ? kPalFrameSamples : kNtscFrameSamples;
}

qint32 CvbsFile::fieldWidth() const
{
    return system == PAL ? kPalLineSamples : kNtscLineSamples;
}

qint32 CvbsFile::fieldHeight() const
{
    return system == PAL ? kPalFieldLines : kNtscFieldLines;
}

qint64 CvbsFile::fieldStart(qint32 fieldIndex) const
{
    const qint64 frameStart = static_cast<qint64>(fieldIndex / 2) * frameSamples();
    if (system == PAL) {
        if (fieldIndex % 2 == 0) return frameStart;
        return frameStart + static_cast<qint64>(kPalFieldLines) * kPalLineSamples + 2;
    }
    const qint64 lineStart = fieldIndex % 2 == 0 ? 0 : static_cast<qint64>(kNtscFieldLines) * kNtscLineSamples;
    return frameStart + lineStart + kNtscFieldOrigin;
}

// CVBS file format spec levels (10-bit code x 64): PAL sync 4, blanking and
// black 256, white 844; NTSC sync 16, blanking 240, black 282 (7.5 IRE setup,
// or the file's black_level, 240 for NTSC-J), white 800.
qint32 CvbsFile::white16bIre() const
{
    return (system == PAL ? 844 : 800) * 64;
}

qint32 CvbsFile::black16bIre() const
{
    if (system == PAL) return 256 * 64;
    return (blackLevel >= 0 ? blackLevel : 282) * 64;
}

qint32 CvbsFile::blanking16bIre() const
{
    return (system == PAL ? 256 : 240) * 64;
}
