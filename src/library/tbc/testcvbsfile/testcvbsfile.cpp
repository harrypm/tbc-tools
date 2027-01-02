/******************************************************************************
 * testcvbsfile.cpp
 * tbc-tools TBC library
 *
 * Unit tests for reading CVBS files (<name>.cvbs + <name>.meta, see
 * cvbsfile.h) through TbcMetaData and SourceVideo: field layout, sample
 * scaling, synthesised metadata, dropouts, the write guard and the files
 * that must be refused. The files are synthetic: every sample holds a value
 * derived from its position in the .cvbs, so a field read from the wrong
 * place shows.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2027 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

// The checks below are assert()s: keep them in Release builds (-DNDEBUG),
// where they would otherwise compile to nothing and the test always pass.
#undef NDEBUG

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QVariant>
#include <array>
#include <cassert>
#include <iostream>

#include "cvbsfile.h"
#include "sourcevideo.h"
#include "tbcmetadata.h"

namespace {

constexpr qint64 kNtscFrame = 477750;
constexpr qint64 kPalFrame = 709379;
constexpr qint32 kNtscField = 910 * 263;
constexpr qint32 kPalField = 1135 * 313;

// The 10-bit code stored at a .cvbs sample index (U10 files)
quint16 codeAt(qint64 index)
{
    return static_cast<quint16>(4 + index % 1000);
}

// The word stored at a .cvbs sample index (U16 files)
quint16 wordAt(qint64 index)
{
    return static_cast<quint16>((index * 7) & 0xFFFF);
}

struct CvbsSpec {
    QString preset = QStringLiteral("NTSC");
    QString encoding = QStringLiteral("CVBS_U10_4FSC");
    QString state = QStringLiteral("STANDARD_STABLE_LOCKED");
    qint32 userVersion = 11;
    qint32 frames = 2;
    qint32 declaredFrames = -1;  // number_of_sequential_frames; -1 = frames
    QVariant blackLevel;         // NULL unless set
};

void execOrDie(QSqlQuery &query, const QString &sql)
{
    if (!query.exec(sql)) {
        std::cerr << "SQL failed: " << sql.toStdString() << "\n";
        assert(false);
    }
}

// Write <dir>/<name>.cvbs and .meta; returns the .cvbs path
QString writeCvbs(const QTemporaryDir &dir, const QString &name, const CvbsSpec &spec)
{
    const bool pal = spec.preset == QLatin1String("PAL");
    const qint64 samples = (pal ? kPalFrame : kNtscFrame) * spec.frames;
    const bool u10 = spec.encoding == QLatin1String("CVBS_U10_4FSC");
    QVector<quint16> words(static_cast<int>(samples));
    for (qint64 i = 0; i < samples; i++) words[static_cast<int>(i)] = u10 ? codeAt(i) : wordAt(i);

    const QString cvbsPath = dir.filePath(name + QStringLiteral(".cvbs"));
    QFile cvbs(cvbsPath);
    assert(cvbs.open(QIODevice::WriteOnly));
    cvbs.write(reinterpret_cast<const char *>(words.constData()), samples * 2);
    cvbs.close();

    const QString connection = QUuid::createUuid().toString();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(dir.filePath(name + QStringLiteral(".meta")));
        assert(db.open());
        QSqlQuery query(db);
        execOrDie(query, QStringLiteral("PRAGMA user_version = %1").arg(spec.userVersion));
        execOrDie(query, QStringLiteral(
            "CREATE TABLE cvbs_file (cvbs_file_id INTEGER PRIMARY KEY, preset TEXT, sample_encoding_preset TEXT, "
            "signal_state_preset TEXT, sequence_continuous INTEGER, signal_type TEXT, decoder TEXT, git_branch TEXT, "
            "git_commit TEXT, number_of_sequential_frames INTEGER, black_level INTEGER, "
            "has_nonstandard_values INTEGER, capture_notes TEXT)"));
        query.prepare(QStringLiteral(
            "INSERT INTO cvbs_file VALUES (1, ?, ?, ?, 1, 'composite', 'ld-decode', 'main', 'abc1234', ?, ?, NULL, '')"));
        query.addBindValue(spec.preset);
        query.addBindValue(spec.encoding);
        query.addBindValue(spec.state);
        query.addBindValue(spec.declaredFrames < 0 ? spec.frames : spec.declaredFrames);
        query.addBindValue(spec.blackLevel);
        assert(query.exec());
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return cvbsPath;
}

// Write <dir>/<name>.dropouts.meta with runs (frame_id, sample_start, sample_count)
void writeDropouts(const QTemporaryDir &dir, const QString &name, const QVector<std::array<qint64, 3>> &runs)
{
    const QString connection = QUuid::createUuid().toString();
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(dir.filePath(name + QStringLiteral(".dropouts.meta")));
        assert(db.open());
        QSqlQuery query(db);
        execOrDie(query, QStringLiteral("PRAGMA user_version = 5"));
        execOrDie(query, QStringLiteral("CREATE TABLE dropout_run (cvbs_file_id INTEGER, frame_id INTEGER, "
                                        "sample_start INTEGER, sample_count INTEGER, severity INTEGER)"));
        for (const auto &run : runs) {
            query.prepare(QStringLiteral("INSERT INTO dropout_run VALUES (1, ?, ?, ?, 100)"));
            query.addBindValue(run[0]);
            query.addBindValue(run[1]);
            query.addBindValue(run[2]);
            assert(query.exec());
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
}

QString metaOf(const QString &cvbsPath)
{
    return CvbsFile::metaFileFor(cvbsPath);
}

// Messages from the library, so a refusal can be checked for its reason
QStringList messages;

void recordMessage(QtMsgType, const QMessageLogContext &, const QString &message)
{
    messages << message;
}

bool hasDropOut(const DropOuts &dropOuts, qint32 startx, qint32 endx, qint32 fieldLine)
{
    for (qint32 i = 0; i < dropOuts.size(); i++) {
        if (dropOuts.startx(i) == startx && dropOuts.endx(i) == endx && dropOuts.fieldLine(i) == fieldLine) return true;
    }
    return false;
}

} // namespace

void testPaths()
{
    std::cerr << "Testing paths\n";
    assert(CvbsFile::isCvbsFile(QStringLiteral("/a/b.cvbs")));
    assert(CvbsFile::isCvbsFile(QStringLiteral("/a/b.CVBS")));
    assert(!CvbsFile::isCvbsFile(QStringLiteral("/a/b.tbc")));
    assert(CvbsFile::isCvbsMetaFile(QStringLiteral("/a/b.meta")));
    assert(!CvbsFile::isCvbsMetaFile(QStringLiteral("/a/b.tbc.db")));
    assert(CvbsFile::metaFileFor(QStringLiteral("/a/cap.v2.cvbs")) == QStringLiteral("/a/cap.v2.meta"));
    assert(CvbsFile::metaFileFor(QStringLiteral("/a/cap.tbc")).isEmpty());
    assert(CvbsFile::tbcMetadataFileFor(QStringLiteral("/a/cap.cvbs")) == QStringLiteral("/a/cap.cvbs.db"));
}

// NTSC U10: fields start two samples before their frame line (TBC grid)
void testNtscU10()
{
    std::cerr << "Testing NTSC CVBS_U10_4FSC\n";
    QTemporaryDir dir;
    assert(dir.isValid());
    CvbsSpec spec;
    const QString cvbsPath = writeCvbs(dir, QStringLiteral("ntsc"), spec);
    writeDropouts(dir, QStringLiteral("ntsc"), {
        {0, 30324, 35},                    // field 1 line 34 x 296-331 (as ld-decode's TBC has it)
        {0, 5448, 20},                     // runs over a line end: field 1 lines 6 and 7
        {0, 263 * 910 - 2 + 3 * 910 + 5, 4}, // field 2 line 4 x 5-9
        {1, 100, 3},                       // second frame: field 3
        {5, 0, 10},                        // frame past the end: ignored
    });

    TbcMetaData metaData;
    assert(metaData.read(metaOf(cvbsPath)));
    const TbcMetaData::VideoParameters &vp = metaData.getVideoParameters();
    assert(vp.isValid);
    assert(vp.system == NTSC);
    assert(vp.fieldWidth == 910 && vp.fieldHeight == 263);
    assert(vp.numberOfSequentialFields == 4 && metaData.getNumberOfFields() == 4);
    assert(vp.colourBurstStart == 74 && vp.colourBurstEnd == 110);
    assert(vp.activeVideoStart == 134 && vp.activeVideoEnd == 894);
    assert(vp.white16bIre == 800 * 64 && vp.black16bIre == 282 * 64 && vp.blanking16bIre == 240 * 64);
    assert(vp.isSubcarrierLocked);
    assert(vp.gitBranch == QStringLiteral("main") && vp.gitCommit == QStringLiteral("abc1234"));
    assert(vp.firstActiveFieldLine > 0 && vp.fSC > 3.5e6);
    assert(!metaData.hasPcmAudioParameters());
    for (qint32 seq = 1; seq <= 4; seq++) {
        assert(metaData.getField(seq).isFirstField == (seq % 2 == 1));
        assert(metaData.getField(seq).fieldPhaseID == seq);
    }

    // Dropouts
    assert(hasDropOut(metaData.getFieldDropOuts(1), 296, 331, 34));
    assert(hasDropOut(metaData.getFieldDropOuts(1), 900, 910, 6));
    assert(hasDropOut(metaData.getFieldDropOuts(1), 0, 10, 7));
    assert(metaData.getFieldDropOuts(1).size() == 3);
    assert(hasDropOut(metaData.getFieldDropOuts(2), 5, 9, 4) && metaData.getFieldDropOuts(2).size() == 1);
    assert(hasDropOut(metaData.getFieldDropOuts(3), 102, 105, 1) && metaData.getFieldDropOuts(3).size() == 1);
    assert(metaData.getFieldDropOuts(4).size() == 0);

    // Samples
    SourceVideo video;
    assert(video.open(cvbsPath, vp.fieldWidth * vp.fieldHeight));
    assert(video.getNumberOfAvailableFields() == 4);
    const quint16 blanking = static_cast<quint16>(vp.blanking16bIre);
    const qint64 fieldStarts[4] = {-2, 263 * 910 - 2, kNtscFrame - 2, kNtscFrame + 263 * 910 - 2};
    for (qint32 field = 0; field < 4; field++) {
        const SourceVideo::Data data = video.getVideoField(field + 1);
        assert(data.size() == kNtscField);
        for (qint32 i = 0; i < kNtscField; i++) {
            const qint64 index = fieldStarts[field] + i;
            const quint16 expected = (index < 0 || index >= 2 * kNtscFrame)
                                         ? blanking : static_cast<quint16>(codeAt(index) * 64);
            if (data[i] != expected) {
                std::cerr << "field " << field << " sample " << i << ": " << data[i] << " != " << expected << "\n";
                assert(false);
            }
        }
    }
    // A range of lines is the same samples
    const SourceVideo::Data whole = video.getVideoField(2);
    assert(video.getVideoField(2, 10, 11) == whole.mid(9 * 910, 2 * 910));
    video.close();

    // A field size that is not the standard's is refused
    SourceVideo wrongSize;
    assert(!wrongSize.open(cvbsPath, 910 * 262));
}

// PAL U16: 1135-sample lines, the second field two samples after frame line 313
void testPalU16()
{
    std::cerr << "Testing PAL CVBS_U16_4FSC\n";
    QTemporaryDir dir;
    assert(dir.isValid());
    CvbsSpec spec;
    spec.preset = QStringLiteral("PAL");
    spec.encoding = QStringLiteral("CVBS_U16_4FSC");
    const QString cvbsPath = writeCvbs(dir, QStringLiteral("pal"), spec);
    writeDropouts(dir, QStringLiteral("pal"), {
        {0, kPalField, 5},      // the two samples between the fields, then field 2 line 1 x 0-3
        // field 2's last line starts two samples before the end of the frame
        // and runs on into the next one
        {0, kPalField + 2 + 1135 * 312, 10},
    });

    TbcMetaData metaData;
    assert(metaData.read(metaOf(cvbsPath)));
    const TbcMetaData::VideoParameters &vp = metaData.getVideoParameters();
    assert(vp.system == PAL);
    assert(vp.fieldWidth == 1135 && vp.fieldHeight == 313);
    assert(vp.sampleRate == 17734475.0);
    assert(vp.colourBurstStart == 98 && vp.activeVideoStart == 185 && vp.activeVideoEnd == 1107);
    assert(vp.white16bIre == 844 * 64 && vp.black16bIre == 256 * 64 && vp.blanking16bIre == 256 * 64);
    // The reader aligns the second field itself
    assert(!vp.isSubcarrierLocked);
    for (qint32 seq = 1; seq <= 4; seq++) assert(metaData.getField(seq).fieldPhaseID == seq);

    assert(hasDropOut(metaData.getFieldDropOuts(2), 0, 3, 1));
    assert(hasDropOut(metaData.getFieldDropOuts(2), 0, 10, 313));
    assert(metaData.getFieldDropOuts(2).size() == 2);
    assert(metaData.getFieldDropOuts(1).size() == 0);

    SourceVideo video;
    assert(video.open(cvbsPath, vp.fieldWidth * vp.fieldHeight));
    const qint64 fieldStarts[4] = {0, kPalField + 2, kPalFrame, kPalFrame + kPalField + 2};
    for (qint32 field = 0; field < 4; field++) {
        const SourceVideo::Data data = video.getVideoField(field + 1);
        for (qint32 i = 0; i < kPalField; i++) {
            const qint64 index = fieldStarts[field] + i;
            const quint16 expected = index >= 2 * kPalFrame ? static_cast<quint16>(vp.blanking16bIre) : wordAt(index);
            if (data[i] != expected) {
                std::cerr << "field " << field << " sample " << i << ": " << data[i] << " != " << expected << "\n";
                assert(false);
            }
        }
    }
}

// U10 words are signed: out-of-range codes clip to the 16-bit range
void testU10Clamp()
{
    std::cerr << "Testing CVBS_U10_4FSC clamping\n";
    QTemporaryDir dir;
    assert(dir.isValid());
    CvbsSpec spec;
    spec.frames = 1;
    const QString cvbsPath = writeCvbs(dir, QStringLiteral("clamp"), spec);
    {
        QFile cvbs(cvbsPath);
        assert(cvbs.open(QIODevice::ReadWrite));
        const qint16 words[3] = {1100, -5, 1023};  // PAL pilot burst style code, below zero, top code
        cvbs.seek(100 * 2);
        cvbs.write(reinterpret_cast<const char *>(words), sizeof(words));
    }
    TbcMetaData metaData;
    assert(metaData.read(metaOf(cvbsPath)));
    SourceVideo video;
    assert(video.open(cvbsPath, kNtscField));
    const SourceVideo::Data data = video.getVideoField(1);
    // field sample = file sample + 2
    assert(data[102] == 65535 && data[103] == 0 && data[104] == 1023 * 64);
}

void testMetadataVariants()
{
    std::cerr << "Testing metadata variants\n";
    QTemporaryDir dir;
    assert(dir.isValid());

    // NTSC-J style black level, unlocked signal, schema v12, PAL phase IDs
    CvbsSpec spec;
    spec.blackLevel = 240;
    spec.state = QStringLiteral("STANDARD_STABLE_UNLOCKED");
    spec.userVersion = 12;
    messages.clear();
    TbcMetaData ntscJ;
    assert(ntscJ.read(metaOf(writeCvbs(dir, QStringLiteral("ntscj"), spec))));
    assert(messages.join(QLatin1Char('\n')).contains(QStringLiteral("declares STANDARD_STABLE_UNLOCKED")));
    assert(ntscJ.getVideoParameters().black16bIre == 240 * 64);
    assert(ntscJ.getFieldDropOuts(1).size() == 0);  // no .dropouts.meta

    CvbsSpec pal;
    pal.preset = QStringLiteral("PAL");
    pal.frames = 5;
    TbcMetaData palMeta;
    assert(palMeta.read(metaOf(writeCvbs(dir, QStringLiteral("pal8"), pal))));
    for (qint32 seq = 1; seq <= 10; seq++) assert(palMeta.getField(seq).fieldPhaseID == ((seq - 1) % 8) + 1);

    // A file longer than the declared frames reads the declared frames
    CvbsSpec longer;
    longer.frames = 3;
    longer.declaredFrames = 2;
    TbcMetaData longerMeta;
    assert(longerMeta.read(metaOf(writeCvbs(dir, QStringLiteral("longer"), longer))));
    assert(longerMeta.getNumberOfFields() == 4);
}

// tbc-tools never writes the decoder's .meta
void testWriteGuard()
{
    std::cerr << "Testing the .meta write guard\n";
    QTemporaryDir dir;
    assert(dir.isValid());
    const QString meta = metaOf(writeCvbs(dir, QStringLiteral("guard"), CvbsSpec()));
    QFile before(meta);
    assert(before.open(QIODevice::ReadOnly));
    const QByteArray original = before.readAll();
    before.close();

    TbcMetaData metaData;
    assert(metaData.read(meta));
    assert(!metaData.write(meta));
    QFile after(meta);
    assert(after.open(QIODevice::ReadOnly));
    assert(after.readAll() == original);

    // ... but writes <name>.cvbs.db, which reads back as the same metadata
    const QString db = dir.filePath(QStringLiteral("guard.cvbs.db"));
    assert(metaData.write(db));
    TbcMetaData reread;
    assert(reread.read(db));
    assert(reread.getNumberOfFields() == 4);
    assert(reread.getVideoParameters().colourBurstStart == 74);
    assert(reread.getField(3).fieldPhaseID == 3);
    assert(!reread.hasPcmAudioParameters());
}

void testRefused()
{
    std::cerr << "Testing refused files\n";
    QTemporaryDir dir;
    assert(dir.isValid());
    // Refused, for the given reason
    const auto refused = [&](const QString &name, const CvbsSpec &spec, const QString &reason) {
        messages.clear();
        TbcMetaData metaData;
        const bool read = metaData.read(metaOf(writeCvbs(dir, name, spec)));
        if (!messages.join(QLatin1Char('\n')).contains(reason)) {
            std::cerr << name.toStdString() << ": no message with '" << reason.toStdString() << "' in:\n"
                      << messages.join(QLatin1Char('\n')).toStdString() << "\n";
            return false;
        }
        return !read;
    };

    CvbsSpec old;
    old.userVersion = 10;
    assert(refused(QStringLiteral("old"), old, QStringLiteral("predates CVBS file format")));
    CvbsSpec palM;
    palM.preset = QStringLiteral("PAL_M");
    assert(refused(QStringLiteral("palm"), palM, QStringLiteral("declares the PAL_M video standard")));
    CvbsSpec s16;
    s16.encoding = QStringLiteral("CVBS_S16_4FSC");
    assert(refused(QStringLiteral("s16"), s16, QStringLiteral("uses sample encoding CVBS_S16_4FSC")));
    CvbsSpec unstable;
    unstable.state = QStringLiteral("NONSTANDARD_UNSTABLE");
    assert(refused(QStringLiteral("unstable"), unstable, QStringLiteral("has signal_state_preset NONSTANDARD_UNSTABLE")));
    CvbsSpec shortFile;
    shortFile.declaredFrames = 3;  // the file holds two
    assert(refused(QStringLiteral("short"), shortFile, QStringLiteral("its metadata declares 3 frames")));

    // No .cvbs beside the .meta
    const QString cvbsPath = writeCvbs(dir, QStringLiteral("missing"), CvbsSpec());
    assert(QFile::remove(cvbsPath));
    messages.clear();
    TbcMetaData missing;
    assert(!missing.read(metaOf(cvbsPath)));
    assert(messages.join(QLatin1Char('\n')).contains(QStringLiteral("does not exist")));
    SourceVideo video;
    assert(!video.open(cvbsPath, kNtscField));
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    qInstallMessageHandler(recordMessage);
    testPaths();
    testNtscU10();
    testPalU16();
    testU10Clamp();
    testMetadataVariants();
    testWriteGuard();
    testRefused();
    std::cerr << "All CVBS file tests passed\n";
    return 0;
}
