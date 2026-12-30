/******************************************************************************
 * sqliteio.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2025 Simon Inns
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "sqliteio.h"

#include <QSqlDriver>
#include <QUuid>
#include <QDebug>
#include <QFileInfo>
#include <QSet>
#include <QThread>
#include <QStringList>
#include "tbc/logging.h"

namespace SqliteValue
{
    // Keep legacy "-1 means missing" semantics when SQLite stores NULL
    int toIntOrDefault(const QSqlQuery &query, const char *column, int defaultValue)
    {
        const QVariant value = query.value(column);
        return value.isNull() ? defaultValue : value.toInt();
    }

    qint64 toLongLongOrDefault(const QSqlQuery &query, const char *column, qint64 defaultValue)
    {
        const QVariant value = query.value(column);
        return value.isNull() ? defaultValue : value.toLongLong();
    }

    double toDoubleOrDefault(const QSqlQuery &query, const char *column, double defaultValue)
    {
        const QVariant value = query.value(column);
        return value.isNull() ? defaultValue : value.toDouble();
    }

    bool toBoolOrDefault(const QSqlQuery &query, const char *column, bool defaultValue)
    {
        const QVariant value = query.value(column);
        return value.isNull() ? defaultValue : value.toInt() == 1;
    }
}

// SQL schema as per documentation
static const QString SCHEMA_SQL = R"(
PRAGMA user_version = 7;

CREATE TABLE IF NOT EXISTS capture (
    capture_id INTEGER PRIMARY KEY,
    system TEXT NOT NULL
        CHECK (system IN ('NTSC','PAL','PAL_M')),
    decoder TEXT NOT NULL
        CHECK (decoder IN ('ld-decode','vhs-decode')),
    git_branch TEXT,
    git_commit TEXT,

    video_sample_rate REAL,
    active_video_start INTEGER,
    active_video_end INTEGER,
    first_active_field_line INTEGER,
    last_active_field_line INTEGER,
    first_active_frame_line INTEGER,
    last_active_frame_line INTEGER,
    field_width INTEGER,
    field_height INTEGER,
    number_of_sequential_fields INTEGER,

    colour_burst_start INTEGER,
    colour_burst_end INTEGER,
    is_mapped INTEGER
        CHECK (is_mapped IN (0,1)),
    is_subcarrier_locked INTEGER
        CHECK (is_subcarrier_locked IN (0,1)),
    is_widescreen INTEGER
        CHECK (is_widescreen IN (0,1)),
    white_16b_ire INTEGER,
    black_16b_ire INTEGER,
    blanking_16b_ire INTEGER,
    chroma_decoder TEXT,
    chroma_gain REAL,
    chroma_phase REAL,
    yc_delay_x REAL,
    yc_delay_y REAL,
    chroma_hue REAL,
    luma_gain REAL,
    chroma_deflicker INTEGER,
    deghost TEXT,
    luma_nr REAL,
    ntsc_adaptive INTEGER,
    ntsc_adapt_threshold REAL,
    ntsc_chroma_weight REAL,
    ntsc_phase_compensation INTEGER,
    pal_transform_threshold REAL,
    user_edit_in_selection INTEGER,
    user_edit_out_selection INTEGER,
    user_marker_selection INTEGER,
    user_marker_comment TEXT,
    user_markers_json TEXT,

    capture_notes TEXT
);

CREATE TABLE IF NOT EXISTS pcm_audio_parameters (
    capture_id INTEGER PRIMARY KEY
        REFERENCES capture(capture_id) ON DELETE CASCADE,
    bits INTEGER,
    is_signed INTEGER
        CHECK (is_signed IN (0,1)),
    is_little_endian INTEGER
        CHECK (is_little_endian IN (0,1)),
    sample_rate REAL
);

CREATE TABLE IF NOT EXISTS field_record (
    capture_id INTEGER NOT NULL
        REFERENCES capture(capture_id) ON DELETE CASCADE,
    field_id INTEGER NOT NULL,
    audio_samples INTEGER,
    decode_faults INTEGER,
    disk_loc REAL,
    efm_t_values INTEGER,
    field_phase_id INTEGER,
    file_loc INTEGER,
    is_first_field INTEGER
        CHECK (is_first_field IN (0,1)),
    median_burst_ire REAL,
    pad INTEGER
        CHECK (pad IN (0,1)),
    sync_conf INTEGER,

    -- SECAM line identity (schema version 7) - see TbcMetaData::Field::secamFirstLineIsRed
    secam_first_line_is_red INTEGER
        CHECK (secam_first_line_is_red IN (0,1)),

    ntsc_is_fm_code_data_valid INTEGER
        CHECK (ntsc_is_fm_code_data_valid IN (0,1)),
    ntsc_fm_code_data INTEGER,
    ntsc_field_flag INTEGER
        CHECK (ntsc_field_flag IN (0,1)),
    ntsc_is_video_id_data_valid INTEGER
        CHECK (ntsc_is_video_id_data_valid IN (0,1)),
    ntsc_video_id_data INTEGER,
    ntsc_white_flag INTEGER
        CHECK (ntsc_white_flag IN (0,1)),

    PRIMARY KEY (capture_id, field_id)
);

CREATE TABLE IF NOT EXISTS vits_metrics (
    capture_id INTEGER NOT NULL,
    field_id INTEGER NOT NULL,
    w_snr REAL,
    b_psnr REAL,
    FOREIGN KEY (capture_id, field_id)
        REFERENCES field_record(capture_id, field_id) ON DELETE CASCADE,
    PRIMARY KEY (capture_id, field_id)
);

CREATE TABLE IF NOT EXISTS vbi (
    capture_id INTEGER NOT NULL,
    field_id INTEGER NOT NULL,
    vbi0 INTEGER,
    vbi1 INTEGER,
    vbi2 INTEGER,
    FOREIGN KEY (capture_id, field_id)
        REFERENCES field_record(capture_id, field_id) ON DELETE CASCADE,
    PRIMARY KEY (capture_id, field_id)
);

CREATE TABLE IF NOT EXISTS drop_outs (
    capture_id INTEGER NOT NULL,
    field_id INTEGER NOT NULL,
    startx INTEGER NOT NULL,
    endx INTEGER NOT NULL,
    field_line INTEGER NOT NULL,
    FOREIGN KEY (capture_id, field_id)
        REFERENCES field_record(capture_id, field_id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS vitc (
    capture_id INTEGER NOT NULL,
    field_id INTEGER NOT NULL,
    vitc0 INTEGER,
    vitc1 INTEGER,
    vitc2 INTEGER,
    vitc3 INTEGER,
    vitc4 INTEGER,
    vitc5 INTEGER,
    vitc6 INTEGER,
    vitc7 INTEGER,
    FOREIGN KEY (capture_id, field_id)
        REFERENCES field_record(capture_id, field_id) ON DELETE CASCADE,
    PRIMARY KEY (capture_id, field_id)
);

CREATE TABLE IF NOT EXISTS closed_caption (
    capture_id INTEGER NOT NULL,
    field_id INTEGER NOT NULL,
    data0 INTEGER,
    data1 INTEGER,
    FOREIGN KEY (capture_id, field_id)
        REFERENCES field_record(capture_id, field_id) ON DELETE CASCADE,
    PRIMARY KEY (capture_id, field_id)
);
)";

SqliteReader::SqliteReader(const QString &fileName)
{
    // Create connection name based on filename and thread to avoid cross-thread issues
    QString threadId = QString::number(reinterpret_cast<qintptr>(QThread::currentThread()));
    connectionName = "sqlite_reader_" + QFileInfo(fileName).absoluteFilePath().replace('/', '_') + "_thread_" + threadId;
    
    // Check if connection already exists, if so reuse it
    if (QSqlDatabase::contains(connectionName)) {
        db = QSqlDatabase::database(connectionName);
    } else {
        // Create new database connection
        db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
        db.setDatabaseName(fileName);
        
        if (!db.open()) {
            throwError("Failed to open database: " + db.lastError().text().toStdString());
        }
    }
}

SqliteReader::~SqliteReader()
{
    close();
}

void SqliteReader::close()
{
    // Close the database connection
    if (db.isValid() && db.isOpen()) {
        db.close();
    }
    // Don't remove the connection - this causes a Qt warning
    // Qt will clean up connections when the application exits
}

bool SqliteReader::readCaptureMetadata(int &captureId, QString &system, QString &decoder,
                                     QString &gitBranch, QString &gitCommit,
                                     double &videoSampleRate, int &activeVideoStart, int &activeVideoEnd,
                                     int &firstActiveFieldLine, int &lastActiveFieldLine,
                                     int &firstActiveFrameLine, int &lastActiveFrameLine,
                                     int &fieldWidth, int &fieldHeight, int &numberOfSequentialFields,
                                     int &colourBurstStart, int &colourBurstEnd,
                                     bool &isMapped, bool &isSubcarrierLocked, bool &isWidescreen,
                                     int &white16bIre, int &black16bIre, int &blanking16bIre,
                                     QString &chromaDecoder, double &chromaGain, double &chromaPhase, double &lumaNR,
                                     int &ntscAdaptive, double &ntscAdaptThreshold, double &ntscChromaWeight,
                                     int &ntscPhaseCompensation, double &palTransformThreshold,
                                     int &userEditInSelection, int &userEditOutSelection,
                                     int &userMarkerSelection, QString &userMarkerComment,
                                     QString &userMarkersJson,
                                     QString &captureNotes)
{
    // Check if blanking_16b_ire column exists (for backward compatibility)
    bool hasBlankingColumn = false;
    bool hasChromaDecoderColumn = false;
    bool hasChromaGainColumn = false;
    bool hasChromaPhaseColumn = false;
    bool hasLumaNrColumn = false;
    bool hasNtscAdaptiveColumn = false;
    bool hasNtscAdaptThresholdColumn = false;
    bool hasNtscChromaWeightColumn = false;
    bool hasNtscPhaseCompensationColumn = false;
    bool hasPalTransformThresholdColumn = false;
    bool hasUserEditInSelectionColumn = false;
    bool hasUserEditOutSelectionColumn = false;
    bool hasUserMarkerSelectionColumn = false;
    bool hasUserMarkerCommentColumn = false;
    bool hasUserMarkersJsonColumn = false;
    bool hasFirstActiveFieldLineColumn = false;
    bool hasLastActiveFieldLineColumn = false;
    bool hasFirstActiveFrameLineColumn = false;
    bool hasLastActiveFrameLineColumn = false;
    QSqlQuery checkQuery(db);
    checkQuery.prepare("PRAGMA table_info(capture)");
    if (checkQuery.exec()) {
        while (checkQuery.next()) {
            QString columnName = checkQuery.value("name").toString();
            if (columnName == "blanking_16b_ire") {
                hasBlankingColumn = true;
            } else if (columnName == "chroma_decoder") {
                hasChromaDecoderColumn = true;
            } else if (columnName == "chroma_gain") {
                hasChromaGainColumn = true;
            } else if (columnName == "chroma_phase") {
                hasChromaPhaseColumn = true;
            } else if (columnName == "luma_nr") {
                hasLumaNrColumn = true;
            } else if (columnName == "ntsc_adaptive") {
                hasNtscAdaptiveColumn = true;
            } else if (columnName == "ntsc_adapt_threshold") {
                hasNtscAdaptThresholdColumn = true;
            } else if (columnName == "ntsc_chroma_weight") {
                hasNtscChromaWeightColumn = true;
            } else if (columnName == "ntsc_phase_compensation") {
                hasNtscPhaseCompensationColumn = true;
            } else if (columnName == "pal_transform_threshold") {
                hasPalTransformThresholdColumn = true;
            } else if (columnName == "user_edit_in_selection") {
                hasUserEditInSelectionColumn = true;
            } else if (columnName == "user_edit_out_selection") {
                hasUserEditOutSelectionColumn = true;
            } else if (columnName == "user_marker_selection") {
                hasUserMarkerSelectionColumn = true;
            } else if (columnName == "user_marker_comment") {
                hasUserMarkerCommentColumn = true;
            } else if (columnName == "user_markers_json") {
                hasUserMarkersJsonColumn = true;
            } else if (columnName == "first_active_field_line") {
                hasFirstActiveFieldLineColumn = true;
            } else if (columnName == "last_active_field_line") {
                hasLastActiveFieldLineColumn = true;
            } else if (columnName == "first_active_frame_line") {
                hasFirstActiveFrameLineColumn = true;
            } else if (columnName == "last_active_frame_line") {
                hasLastActiveFrameLineColumn = true;
            }
        }
    }

    QSqlQuery query(db);
    QString queryStr = "SELECT capture_id, system, decoder, git_branch, git_commit, "
                       "video_sample_rate, active_video_start, active_video_end, "
                       "field_width, field_height, number_of_sequential_fields, "
                       "colour_burst_start, colour_burst_end, is_mapped, is_subcarrier_locked, "
                       "is_widescreen, white_16b_ire, black_16b_ire";
    if (hasFirstActiveFieldLineColumn) {
        queryStr += ", first_active_field_line";
    }
    if (hasLastActiveFieldLineColumn) {
        queryStr += ", last_active_field_line";
    }
    if (hasFirstActiveFrameLineColumn) {
        queryStr += ", first_active_frame_line";
    }
    if (hasLastActiveFrameLineColumn) {
        queryStr += ", last_active_frame_line";
    }
    if (hasBlankingColumn) {
        queryStr += ", blanking_16b_ire";
    }
    if (hasChromaDecoderColumn) {
        queryStr += ", chroma_decoder";
    }
    if (hasChromaGainColumn) {
        queryStr += ", chroma_gain";
    }
    if (hasChromaPhaseColumn) {
        queryStr += ", chroma_phase";
    }
    if (hasLumaNrColumn) {
        queryStr += ", luma_nr";
    }
    if (hasNtscAdaptiveColumn) {
        queryStr += ", ntsc_adaptive";
    }
    if (hasNtscAdaptThresholdColumn) {
        queryStr += ", ntsc_adapt_threshold";
    }
    if (hasNtscChromaWeightColumn) {
        queryStr += ", ntsc_chroma_weight";
    }
    if (hasNtscPhaseCompensationColumn) {
        queryStr += ", ntsc_phase_compensation";
    }
    if (hasPalTransformThresholdColumn) {
        queryStr += ", pal_transform_threshold";
    }
    if (hasUserEditInSelectionColumn) {
        queryStr += ", user_edit_in_selection";
    }
    if (hasUserEditOutSelectionColumn) {
        queryStr += ", user_edit_out_selection";
    }
    if (hasUserMarkerSelectionColumn) {
        queryStr += ", user_marker_selection";
    }
    if (hasUserMarkerCommentColumn) {
        queryStr += ", user_marker_comment";
    }
    if (hasUserMarkersJsonColumn) {
        queryStr += ", user_markers_json";
    }
    queryStr += ", capture_notes FROM capture LIMIT 1";
    
    query.prepare(queryStr);

    if (!query.exec()) {
        qCritical() << "Failed to execute capture metadata query:" << query.lastError().text();
        return false;
    }
    
    if (!query.next()) {
        qCritical() << "No capture metadata found in database - capture table may be empty";
        return false;
    }

    captureId = query.value("capture_id").toInt();
    system = query.value("system").toString();
    decoder = query.value("decoder").toString();
    gitBranch = query.value("git_branch").toString();
    gitCommit = query.value("git_commit").toString();
    videoSampleRate = SqliteValue::toDoubleOrDefault(query, "video_sample_rate");
    activeVideoStart = SqliteValue::toIntOrDefault(query, "active_video_start");
    activeVideoEnd = SqliteValue::toIntOrDefault(query, "active_video_end");
    if (hasFirstActiveFieldLineColumn) {
        firstActiveFieldLine = SqliteValue::toIntOrDefault(query, "first_active_field_line");
    } else {
        firstActiveFieldLine = -1;
    }
    if (hasLastActiveFieldLineColumn) {
        lastActiveFieldLine = SqliteValue::toIntOrDefault(query, "last_active_field_line");
    } else {
        lastActiveFieldLine = -1;
    }
    if (hasFirstActiveFrameLineColumn) {
        firstActiveFrameLine = SqliteValue::toIntOrDefault(query, "first_active_frame_line");
    } else {
        firstActiveFrameLine = -1;
    }
    if (hasLastActiveFrameLineColumn) {
        lastActiveFrameLine = SqliteValue::toIntOrDefault(query, "last_active_frame_line");
    } else {
        lastActiveFrameLine = -1;
    }
    fieldWidth = SqliteValue::toIntOrDefault(query, "field_width");
    fieldHeight = SqliteValue::toIntOrDefault(query, "field_height");
    numberOfSequentialFields = SqliteValue::toIntOrDefault(query, "number_of_sequential_fields");
    colourBurstStart = SqliteValue::toIntOrDefault(query, "colour_burst_start");
    colourBurstEnd = SqliteValue::toIntOrDefault(query, "colour_burst_end");
    isMapped = SqliteValue::toBoolOrDefault(query, "is_mapped");
    isSubcarrierLocked = SqliteValue::toBoolOrDefault(query, "is_subcarrier_locked");
    isWidescreen = SqliteValue::toBoolOrDefault(query, "is_widescreen");
    white16bIre = SqliteValue::toIntOrDefault(query, "white_16b_ire");
    black16bIre = SqliteValue::toIntOrDefault(query, "black_16b_ire");
    
    // Handle blanking_16b_ire field (may not exist in old metadata files)
    if (hasBlankingColumn) {
        blanking16bIre = SqliteValue::toIntOrDefault(query, "blanking_16b_ire");
    } else {
        qWarning() << "blanking_16b_ire field not found in metadata - using black_16b_ire value";
        blanking16bIre = black16bIre;
    }

    if (hasChromaDecoderColumn) {
        chromaDecoder = query.value("chroma_decoder").toString();
    } else {
        chromaDecoder.clear();
    }

    if (hasChromaGainColumn) {
        chromaGain = SqliteValue::toDoubleOrDefault(query, "chroma_gain");
    } else {
        chromaGain = -1.0;
    }

    if (hasChromaPhaseColumn) {
        chromaPhase = SqliteValue::toDoubleOrDefault(query, "chroma_phase");
    } else {
        chromaPhase = -1.0;
    }

    if (hasLumaNrColumn) {
        lumaNR = SqliteValue::toDoubleOrDefault(query, "luma_nr");
    } else {
        lumaNR = -1.0;
    }

    if (hasNtscAdaptiveColumn) {
        ntscAdaptive = SqliteValue::toIntOrDefault(query, "ntsc_adaptive");
    } else {
        ntscAdaptive = -1;
    }

    if (hasNtscAdaptThresholdColumn) {
        ntscAdaptThreshold = SqliteValue::toDoubleOrDefault(query, "ntsc_adapt_threshold");
    } else {
        ntscAdaptThreshold = -1.0;
    }

    if (hasNtscChromaWeightColumn) {
        ntscChromaWeight = SqliteValue::toDoubleOrDefault(query, "ntsc_chroma_weight");
    } else {
        ntscChromaWeight = -1.0;
    }

    if (hasNtscPhaseCompensationColumn) {
        ntscPhaseCompensation = SqliteValue::toIntOrDefault(query, "ntsc_phase_compensation");
    } else {
        ntscPhaseCompensation = -1;
    }

    if (hasPalTransformThresholdColumn) {
        palTransformThreshold = SqliteValue::toDoubleOrDefault(query, "pal_transform_threshold");
    } else {
        palTransformThreshold = -1.0;
    }
    if (hasUserEditInSelectionColumn) {
        userEditInSelection = SqliteValue::toIntOrDefault(query, "user_edit_in_selection");
    } else {
        userEditInSelection = -1;
    }
    if (hasUserEditOutSelectionColumn) {
        userEditOutSelection = SqliteValue::toIntOrDefault(query, "user_edit_out_selection");
    } else {
        userEditOutSelection = -1;
    }
    if (hasUserMarkerSelectionColumn) {
        userMarkerSelection = SqliteValue::toIntOrDefault(query, "user_marker_selection");
    } else {
        userMarkerSelection = -1;
    }
    if (hasUserMarkerCommentColumn) {
        userMarkerComment = query.value("user_marker_comment").toString();
    } else {
        userMarkerComment.clear();
    }
    if (hasUserMarkersJsonColumn) {
        userMarkersJson = query.value("user_markers_json").toString();
    } else {
        userMarkersJson.clear();
    }
    
    captureNotes = query.value("capture_notes").toString();

    return true;
}
static bool ensureCaptureColumns(QSqlDatabase &db)
{
    QSqlQuery checkQuery(db);
    if (!checkQuery.exec("PRAGMA table_info(capture)")) {
        qCritical() << "Failed to query capture table columns:" << checkQuery.lastError().text();
        return false;
    }

    QSet<QString> columns;
    while (checkQuery.next()) {
        columns.insert(checkQuery.value("name").toString());
    }

    struct ColumnDef {
        const char *name;
        const char *type;
    };

    const ColumnDef requiredColumns[] = {
        {"chroma_decoder", "TEXT"},
        {"chroma_gain", "REAL"},
        {"chroma_phase", "REAL"},
        {"yc_delay_x", "REAL"},
        {"yc_delay_y", "REAL"},
        {"chroma_hue", "REAL"},
        {"luma_gain", "REAL"},
        {"chroma_deflicker", "INTEGER"},
        {"deghost", "TEXT"},
        {"luma_nr", "REAL"},
        {"first_active_field_line", "INTEGER"},
        {"last_active_field_line", "INTEGER"},
        {"first_active_frame_line", "INTEGER"},
        {"last_active_frame_line", "INTEGER"},
        {"ntsc_adaptive", "INTEGER"},
        {"ntsc_adapt_threshold", "REAL"},
        {"ntsc_chroma_weight", "REAL"},
        {"ntsc_phase_compensation", "INTEGER"},
        {"pal_transform_threshold", "REAL"},
        {"user_edit_in_selection", "INTEGER"},
        {"user_edit_out_selection", "INTEGER"},
        {"user_marker_selection", "INTEGER"},
        {"user_marker_comment", "TEXT"},
        {"user_markers_json", "TEXT"}
    };

    bool altered = false;
    for (const auto &column : requiredColumns) {
        if (!columns.contains(column.name)) {
            QSqlQuery alterQuery(db);
            const QString alterSql = QString("ALTER TABLE capture ADD COLUMN %1 %2")
                                         .arg(column.name)
                                         .arg(column.type);
            if (!alterQuery.exec(alterSql)) {
                qCritical() << "Failed to add capture column" << column.name << ":" << alterQuery.lastError().text();
                return false;
            }
            altered = true;
        }
    }

    if (altered) {
        QSqlQuery versionQuery(db);
        if (!versionQuery.exec("PRAGMA user_version = 6")) {
            qWarning() << "Failed to update SQLite user_version to 6:" << versionQuery.lastError().text();
        }
    }

    return true;
}

// Ensure the field_record table has the secam_first_line_is_red column added
// in schema version 7. Mirrors ensureCaptureColumns: old .tbc.db files written
// by earlier tbc-tools versions lack this column, so ALTER it in place before
// any field write. Idempotent.
static bool ensureFieldRecordColumns(QSqlDatabase &db)
{
    QSqlQuery checkQuery(db);
    if (!checkQuery.exec("PRAGMA table_info(field_record)")) {
        qCritical() << "Failed to query field_record table columns:" << checkQuery.lastError().text();
        return false;
    }

    QSet<QString> columns;
    while (checkQuery.next()) {
        columns.insert(checkQuery.value("name").toString());
    }

    if (!columns.contains("secam_first_line_is_red")) {
        QSqlQuery alterQuery(db);
        if (!alterQuery.exec("ALTER TABLE field_record ADD COLUMN secam_first_line_is_red INTEGER")) {
            qCritical() << "Failed to add field_record column secam_first_line_is_red:" << alterQuery.lastError().text();
            return false;
        }
        QSqlQuery versionQuery(db);
        if (!versionQuery.exec("PRAGMA user_version = 7")) {
            qWarning() << "Failed to update SQLite user_version to 7:" << versionQuery.lastError().text();
        }
    }

    return true;
}

void SqliteReader::readCaptureYcDelay(int captureId, double &ycDelayX, double &ycDelayY, double &chromaHue, double &lumaGain,
                                      bool &chromaDeflicker, QString &deghost)
{
    lumaGain = 1.0;
    chromaDeflicker = false;
    deghost.clear();
    ycDelayX = 0.0;
    ycDelayY = 0.0;
    chromaHue = 0.0;
    bool hasX = false, hasY = false, hasHue = false, hasGain = false, hasDeflicker = false, hasDeghost = false;
    QSqlQuery checkQuery(db);
    if (checkQuery.exec("PRAGMA table_info(capture)")) {
        while (checkQuery.next()) {
            const QString name = checkQuery.value("name").toString();
            if (name == "yc_delay_x") hasX = true;
            if (name == "yc_delay_y") hasY = true;
            if (name == "chroma_hue") hasHue = true;
            if (name == "luma_gain") hasGain = true;
            if (name == "chroma_deflicker") hasDeflicker = true;
            if (name == "deghost") hasDeghost = true;
        }
    }
    if (!hasX || !hasY) return;

    QSqlQuery query(db);
    query.prepare("SELECT yc_delay_x, yc_delay_y FROM capture WHERE capture_id = ?");
    query.addBindValue(captureId);
    if (!query.exec() || !query.next()) return;
    if (!query.value("yc_delay_x").isNull()) ycDelayX = query.value("yc_delay_x").toDouble();
    if (!query.value("yc_delay_y").isNull()) ycDelayY = query.value("yc_delay_y").toDouble();

    if (!hasHue) return;
    QSqlQuery hueQuery(db);
    hueQuery.prepare("SELECT chroma_hue FROM capture WHERE capture_id = ?");
    hueQuery.addBindValue(captureId);
    if (hueQuery.exec() && hueQuery.next() && !hueQuery.value(0).isNull()) chromaHue = hueQuery.value(0).toDouble();

    if (!hasGain) return;
    QSqlQuery gainQuery(db);
    gainQuery.prepare("SELECT luma_gain FROM capture WHERE capture_id = ?");
    gainQuery.addBindValue(captureId);
    if (gainQuery.exec() && gainQuery.next() && !gainQuery.value(0).isNull()) lumaGain = gainQuery.value(0).toDouble();

    if (!hasDeflicker) return;
    QSqlQuery deflickerQuery(db);
    deflickerQuery.prepare("SELECT chroma_deflicker FROM capture WHERE capture_id = ?");
    deflickerQuery.addBindValue(captureId);
    if (deflickerQuery.exec() && deflickerQuery.next() && !deflickerQuery.value(0).isNull()) {
        chromaDeflicker = deflickerQuery.value(0).toInt() != 0;
    }

    if (!hasDeghost) return;
    QSqlQuery deghostQuery(db);
    deghostQuery.prepare("SELECT deghost FROM capture WHERE capture_id = ?");
    deghostQuery.addBindValue(captureId);
    if (deghostQuery.exec() && deghostQuery.next() && !deghostQuery.value(0).isNull()) deghost = deghostQuery.value(0).toString();
}

bool SqliteReader::readPcmAudioParameters(int captureId, int &bits, bool &isSigned,
                                        bool &isLittleEndian, double &sampleRate)
{
    QSqlQuery query(db);
    query.prepare("SELECT bits, is_signed, is_little_endian, sample_rate "
                 "FROM pcm_audio_parameters WHERE capture_id = ?");
    query.addBindValue(captureId);

    if (!query.exec() || !query.next()) {
        return false;
    }

    bits = SqliteValue::toIntOrDefault(query, "bits");
    isSigned = SqliteValue::toBoolOrDefault(query, "is_signed");
    isLittleEndian = SqliteValue::toBoolOrDefault(query, "is_little_endian");
    sampleRate = SqliteValue::toDoubleOrDefault(query, "sample_rate");

    return true;
}

bool SqliteReader::readFields(int captureId, QSqlQuery &fieldsQuery)
{
    fieldsQuery = QSqlQuery(db);

    // secam_first_line_is_red was added in schema version 7; older .tbc.db
    // files do not have the column, so conditionally include it to keep the
    // SELECT valid on both old and new databases. The reader never mutates
    // the database; callers handle the column's absence via record().indexOf.
    bool hasSecamFirstLineIsRed = false;
    {
        QSqlQuery checkQuery(db);
        if (checkQuery.exec("PRAGMA table_info(field_record)")) {
            while (checkQuery.next()) {
                if (checkQuery.value("name").toString() == QStringLiteral("secam_first_line_is_red")) {
                    hasSecamFirstLineIsRed = true;
                    break;
                }
            }
        }
    }

    QString selectSql = "SELECT field_id, audio_samples, decode_faults, disk_loc, "
                        "efm_t_values, field_phase_id, file_loc, is_first_field, "
                        "median_burst_ire, pad, sync_conf, ntsc_is_fm_code_data_valid, "
                        "ntsc_fm_code_data, ntsc_field_flag, ntsc_is_video_id_data_valid, "
                        "ntsc_video_id_data, ntsc_white_flag";
    if (hasSecamFirstLineIsRed) {
        selectSql += QStringLiteral(", secam_first_line_is_red");
    }
    selectSql += " FROM field_record WHERE capture_id = ? ORDER BY field_id";

    fieldsQuery.prepare(selectSql);
    fieldsQuery.addBindValue(captureId);

    return fieldsQuery.exec();
}

bool SqliteReader::readFieldVitsMetrics(int captureId, int fieldId, double &wSnr, double &bPsnr)
{
    QSqlQuery query(db);
    query.prepare("SELECT w_snr, b_psnr FROM vits_metrics WHERE capture_id = ? AND field_id = ?");
    query.addBindValue(captureId);
    query.addBindValue(fieldId);

    if (!query.exec() || !query.next()) {
        return false;
    }

    wSnr = query.value("w_snr").toDouble();
    bPsnr = query.value("b_psnr").toDouble();

    return true;
}

bool SqliteReader::readFieldVbi(int captureId, int fieldId, int &vbi0, int &vbi1, int &vbi2)
{
    QSqlQuery query(db);
    query.prepare("SELECT vbi0, vbi1, vbi2 FROM vbi WHERE capture_id = ? AND field_id = ?");
    query.addBindValue(captureId);
    query.addBindValue(fieldId);

    if (!query.exec() || !query.next()) {
        return false;
    }

    vbi0 = query.value("vbi0").toInt();
    vbi1 = query.value("vbi1").toInt();
    vbi2 = query.value("vbi2").toInt();

    return true;
}

bool SqliteReader::readFieldVitc(int captureId, int fieldId, int vitcData[8])
{
    QSqlQuery query(db);
    query.prepare("SELECT vitc0, vitc1, vitc2, vitc3, vitc4, vitc5, vitc6, vitc7 "
                 "FROM vitc WHERE capture_id = ? AND field_id = ?");
    query.addBindValue(captureId);
    query.addBindValue(fieldId);

    if (!query.exec() || !query.next()) {
        return false;
    }

    vitcData[0] = query.value("vitc0").toInt();
    vitcData[1] = query.value("vitc1").toInt();
    vitcData[2] = query.value("vitc2").toInt();
    vitcData[3] = query.value("vitc3").toInt();
    vitcData[4] = query.value("vitc4").toInt();
    vitcData[5] = query.value("vitc5").toInt();
    vitcData[6] = query.value("vitc6").toInt();
    vitcData[7] = query.value("vitc7").toInt();

    return true;
}

bool SqliteReader::readFieldClosedCaption(int captureId, int fieldId, int &data0, int &data1)
{
    QSqlQuery query(db);
    query.prepare("SELECT data0, data1 FROM closed_caption WHERE capture_id = ? AND field_id = ?");
    query.addBindValue(captureId);
    query.addBindValue(fieldId);

    if (!query.exec() || !query.next()) {
        return false;
    }

    data0 = query.value("data0").toInt();
    data1 = query.value("data1").toInt();

    return true;
}

bool SqliteReader::readFieldDropouts(int captureId, int fieldId, QSqlQuery &dropoutsQuery)
{
    dropoutsQuery = QSqlQuery(db);
    dropoutsQuery.prepare("SELECT startx, endx, field_line FROM drop_outs "
                         "WHERE capture_id = ? AND field_id = ? ORDER BY startx");
    dropoutsQuery.addBindValue(captureId);
    dropoutsQuery.addBindValue(fieldId);

    return dropoutsQuery.exec();
}

// Optimized bulk read methods for better performance
bool SqliteReader::readAllFieldVitsMetrics(int captureId, QSqlQuery &vitsQuery)
{
    vitsQuery = QSqlQuery(db);
    vitsQuery.prepare("SELECT field_id, w_snr, b_psnr FROM vits_metrics "
                     "WHERE capture_id = ? ORDER BY field_id");
    vitsQuery.addBindValue(captureId);
    return vitsQuery.exec();
}

bool SqliteReader::readAllFieldVbi(int captureId, QSqlQuery &vbiQuery)
{
    vbiQuery = QSqlQuery(db);
    vbiQuery.prepare("SELECT field_id, vbi0, vbi1, vbi2 FROM vbi "
                    "WHERE capture_id = ? ORDER BY field_id");
    vbiQuery.addBindValue(captureId);
    return vbiQuery.exec();
}

bool SqliteReader::readAllFieldVitc(int captureId, QSqlQuery &vitcQuery)
{
    vitcQuery = QSqlQuery(db);
    vitcQuery.prepare("SELECT field_id, vitc0, vitc1, vitc2, vitc3, vitc4, vitc5, vitc6, vitc7 FROM vitc "
                     "WHERE capture_id = ? ORDER BY field_id");
    vitcQuery.addBindValue(captureId);
    return vitcQuery.exec();
}

bool SqliteReader::readAllFieldClosedCaptions(int captureId, QSqlQuery &ccQuery)
{
    ccQuery = QSqlQuery(db);
    ccQuery.prepare("SELECT field_id, data0, data1 FROM closed_caption "
                   "WHERE capture_id = ? ORDER BY field_id");
    ccQuery.addBindValue(captureId);
    return ccQuery.exec();
}

bool SqliteReader::readAllFieldDropouts(int captureId, QSqlQuery &dropoutsQuery)
{
    dropoutsQuery = QSqlQuery(db);
    dropoutsQuery.prepare("SELECT field_id, startx, endx, field_line FROM drop_outs "
                         "WHERE capture_id = ? ORDER BY field_id, startx");
    dropoutsQuery.addBindValue(captureId);
    return dropoutsQuery.exec();
}

SqliteWriter::SqliteWriter(const QString &fileName)
{
    // Create connection name based on filename and thread to avoid cross-thread issues
    QString threadId = QString::number(reinterpret_cast<qintptr>(QThread::currentThread()));
    connectionName = "sqlite_writer_" + QFileInfo(fileName).absoluteFilePath().replace('/', '_') + "_thread_" + threadId;
    
    // When creating a writer, we need to ensure any existing reader connections to the same file
    // are closed to avoid database locking issues when overwriting
    QString baseConnectionName = QFileInfo(fileName).absoluteFilePath().replace('/', '_');
    QStringList allConnections = QSqlDatabase::connectionNames();
    for (const QString &connName : allConnections) {
        if (connName.contains(baseConnectionName) && connName.contains("sqlite_reader")) {
            QSqlDatabase existingDb = QSqlDatabase::database(connName);
            if (existingDb.isValid() && existingDb.isOpen()) {
                existingDb.close();
            }
        }
    }
    
    // Check if connection already exists, if so reuse it
    if (QSqlDatabase::contains(connectionName)) {
        db = QSqlDatabase::database(connectionName);
    } else {
        // Create new database connection
        db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
        db.setDatabaseName(fileName);
        
        if (!db.open()) {
            throwError("Failed to open database: " + db.lastError().text().toStdString());
        }
    }
}

SqliteWriter::~SqliteWriter()
{
    close();
}

void SqliteWriter::close()
{
    // Close the database connection
    if (db.isValid() && db.isOpen()) {
        db.close();
    }
    // Don't remove the connection - this causes the warning
    // Qt will clean up connections when the application exits
}

bool SqliteWriter::createSchema()
{
    tbcDebugStream() << "SqliteWriter::createSchema(): Starting schema creation";
    
    // Split schema into individual statements and execute them
    QStringList statements = SCHEMA_SQL.split(";", Qt::SkipEmptyParts);
    
    tbcDebugStream() << "Schema has" << statements.size() << "statements";
    
    for (int i = 0; i < statements.size(); ++i) {
        QString trimmed = statements[i].trimmed();
        if (trimmed.isEmpty()) continue;
        
        tbcDebugStream() << "Executing statement" << i+1 << ":" << trimmed.left(50) << "...";
        
        QSqlQuery query(db);
        if (!query.exec(trimmed)) {
            qCritical() << "Failed to execute statement" << i+1 << ":" << trimmed;
            qCritical() << "SQL Error:" << query.lastError().text();
            qCritical() << "Database connection valid:" << db.isValid() << "open:" << db.isOpen();
            return false;
        }
    }
    
    tbcDebugStream() << "Schema creation completed successfully";

    // New databases already include secam_first_line_is_red via SCHEMA_SQL, but
    // createSchema is also used as the fallback when an existing file could not
    // be read as an update (see TbcMetaData::write). In that fallback case
    // CREATE TABLE IF NOT EXISTS is a no-op on the existing field_record table,
    // so migrate the column explicitly. Idempotent.
    if (!ensureFieldRecordColumns(db)) {
        return false;
    }

    return true;
}

int SqliteWriter::writeCaptureMetadata(const QString &system, const QString &decoder,
                                     const QString &gitBranch, const QString &gitCommit,
                                     double videoSampleRate, int activeVideoStart, int activeVideoEnd,
                                     int firstActiveFieldLine, int lastActiveFieldLine,
                                     int firstActiveFrameLine, int lastActiveFrameLine,
                                     int fieldWidth, int fieldHeight, int numberOfSequentialFields,
                                     int colourBurstStart, int colourBurstEnd,
                                     bool isMapped, bool isSubcarrierLocked, bool isWidescreen,
                                     int white16bIre, int black16bIre, int blanking16bIre,
                                     const QString &chromaDecoder, double chromaGain, double chromaPhase, double lumaNR,
                                     int ntscAdaptive, double ntscAdaptThreshold, double ntscChromaWeight,
                                     int ntscPhaseCompensation, double palTransformThreshold,
                                     int userEditInSelection, int userEditOutSelection,
                                     int userMarkerSelection, const QString &userMarkerComment,
                                     const QString &userMarkersJson,
                                     const QString &captureNotes)
{
    QSqlQuery query(db);
    query.prepare("INSERT INTO capture (system, decoder, git_branch, git_commit, "
                 "video_sample_rate, active_video_start, active_video_end, "
                 "first_active_field_line, last_active_field_line, first_active_frame_line, last_active_frame_line, "
                 "field_width, field_height, number_of_sequential_fields, "
                 "colour_burst_start, colour_burst_end, is_mapped, is_subcarrier_locked, "
                 "is_widescreen, white_16b_ire, black_16b_ire, blanking_16b_ire, "
                 "chroma_decoder, chroma_gain, chroma_phase, luma_nr, "
                 "ntsc_adaptive, ntsc_adapt_threshold, ntsc_chroma_weight, ntsc_phase_compensation, "
                 "pal_transform_threshold, user_edit_in_selection, user_edit_out_selection, "
                 "user_marker_selection, user_marker_comment, user_markers_json, capture_notes) "
                 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");

    query.addBindValue(system);
    query.addBindValue(decoder);
    query.addBindValue(gitBranch.isEmpty() ? QVariant() : gitBranch);
    query.addBindValue(gitCommit.isEmpty() ? QVariant() : gitCommit);
    query.addBindValue(videoSampleRate);
    query.addBindValue(activeVideoStart);
    query.addBindValue(activeVideoEnd);
    query.addBindValue(firstActiveFieldLine);
    query.addBindValue(lastActiveFieldLine);
    query.addBindValue(firstActiveFrameLine);
    query.addBindValue(lastActiveFrameLine);
    query.addBindValue(fieldWidth);
    query.addBindValue(fieldHeight);
    query.addBindValue(numberOfSequentialFields);
    query.addBindValue(colourBurstStart);
    query.addBindValue(colourBurstEnd);
    query.addBindValue(isMapped ? 1 : 0);
    query.addBindValue(isSubcarrierLocked ? 1 : 0);
    query.addBindValue(isWidescreen ? 1 : 0);
    query.addBindValue(white16bIre);
    query.addBindValue(black16bIre);
    query.addBindValue(blanking16bIre);
    query.addBindValue(chromaDecoder.isEmpty() ? QVariant() : chromaDecoder);
    query.addBindValue(chromaGain);
    query.addBindValue(chromaPhase);
    query.addBindValue(lumaNR);
    query.addBindValue(ntscAdaptive);
    query.addBindValue(ntscAdaptThreshold);
    query.addBindValue(ntscChromaWeight);
    query.addBindValue(ntscPhaseCompensation);
    query.addBindValue(palTransformThreshold);
    query.addBindValue(userEditInSelection);
    query.addBindValue(userEditOutSelection);
    query.addBindValue(userMarkerSelection);
    query.addBindValue(userMarkerComment.isEmpty() ? QVariant() : userMarkerComment);
    query.addBindValue(userMarkersJson.isEmpty() ? QVariant() : userMarkersJson);
    query.addBindValue(captureNotes.isEmpty() ? QVariant() : captureNotes);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert capture metadata:" << query.lastError().text();
        return -1;
    }

    return query.lastInsertId().toInt();
}

bool SqliteWriter::updateCaptureMetadata(int captureId, const QString &system, const QString &decoder,
                                       const QString &gitBranch, const QString &gitCommit,
                                       double videoSampleRate, int activeVideoStart, int activeVideoEnd,
                                       int firstActiveFieldLine, int lastActiveFieldLine,
                                       int firstActiveFrameLine, int lastActiveFrameLine,
                                       int fieldWidth, int fieldHeight, int numberOfSequentialFields,
                                       int colourBurstStart, int colourBurstEnd,
                                       bool isMapped, bool isSubcarrierLocked, bool isWidescreen,
                                       int white16bIre, int black16bIre, int blanking16bIre,
                                       const QString &chromaDecoder, double chromaGain, double chromaPhase, double lumaNR,
                                       int ntscAdaptive, double ntscAdaptThreshold, double ntscChromaWeight,
                                       int ntscPhaseCompensation, double palTransformThreshold,
                                       int userEditInSelection, int userEditOutSelection,
                                       int userMarkerSelection, const QString &userMarkerComment,
                                       const QString &userMarkersJson,
                                       const QString &captureNotes)
{
    if (!ensureCaptureColumns(db)) {
        return false;
    }
    if (!ensureFieldRecordColumns(db)) {
        return false;
    }
    QSqlQuery query(db);
    query.prepare("UPDATE capture SET system=?, decoder=?, git_branch=?, git_commit=?, "
                 "video_sample_rate=?, active_video_start=?, active_video_end=?, "
                 "first_active_field_line=?, last_active_field_line=?, first_active_frame_line=?, last_active_frame_line=?, "
                 "field_width=?, field_height=?, number_of_sequential_fields=?, "
                 "colour_burst_start=?, colour_burst_end=?, is_mapped=?, is_subcarrier_locked=?, "
                 "is_widescreen=?, white_16b_ire=?, black_16b_ire=?, blanking_16b_ire=?, "
                 "chroma_decoder=?, chroma_gain=?, chroma_phase=?, luma_nr=?, "
                 "ntsc_adaptive=?, ntsc_adapt_threshold=?, ntsc_chroma_weight=?, ntsc_phase_compensation=?, "
                 "pal_transform_threshold=?, user_edit_in_selection=?, user_edit_out_selection=?, "
                 "user_marker_selection=?, user_marker_comment=?, user_markers_json=?, capture_notes=? "
                 "WHERE capture_id=?");

    query.addBindValue(system);
    query.addBindValue(decoder);
    query.addBindValue(gitBranch.isEmpty() ? QVariant() : gitBranch);
    query.addBindValue(gitCommit.isEmpty() ? QVariant() : gitCommit);
    query.addBindValue(videoSampleRate);
    query.addBindValue(activeVideoStart);
    query.addBindValue(activeVideoEnd);
    query.addBindValue(firstActiveFieldLine);
    query.addBindValue(lastActiveFieldLine);
    query.addBindValue(firstActiveFrameLine);
    query.addBindValue(lastActiveFrameLine);
    query.addBindValue(fieldWidth);
    query.addBindValue(fieldHeight);
    query.addBindValue(numberOfSequentialFields);
    query.addBindValue(colourBurstStart);
    query.addBindValue(colourBurstEnd);
    query.addBindValue(isMapped ? 1 : 0);
    query.addBindValue(isSubcarrierLocked ? 1 : 0);
    query.addBindValue(isWidescreen ? 1 : 0);
    query.addBindValue(white16bIre);
    query.addBindValue(black16bIre);
    query.addBindValue(blanking16bIre);
    query.addBindValue(chromaDecoder.isEmpty() ? QVariant() : chromaDecoder);
    query.addBindValue(chromaGain);
    query.addBindValue(chromaPhase);
    query.addBindValue(lumaNR);
    query.addBindValue(ntscAdaptive);
    query.addBindValue(ntscAdaptThreshold);
    query.addBindValue(ntscChromaWeight);
    query.addBindValue(ntscPhaseCompensation);
    query.addBindValue(palTransformThreshold);
    query.addBindValue(userEditInSelection);
    query.addBindValue(userEditOutSelection);
    query.addBindValue(userMarkerSelection);
    query.addBindValue(userMarkerComment.isEmpty() ? QVariant() : userMarkerComment);
    query.addBindValue(userMarkersJson.isEmpty() ? QVariant() : userMarkersJson);
    query.addBindValue(captureNotes.isEmpty() ? QVariant() : captureNotes);
    query.addBindValue(captureId);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to update capture metadata:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::updateCaptureYcDelay(int captureId, double ycDelayX, double ycDelayY, double chromaHue,
                                        double lumaGain, bool chromaDeflicker, const QString &deghost)
{
    if (!ensureCaptureColumns(db)) return false;
    QSqlQuery query(db);
    query.prepare("UPDATE capture SET yc_delay_x = ?, yc_delay_y = ?, chroma_hue = ?, luma_gain = ?, chroma_deflicker = ?, deghost = ? WHERE capture_id = ?");
    query.addBindValue(ycDelayX);
    query.addBindValue(ycDelayY);
    query.addBindValue(chromaHue);
    query.addBindValue(lumaGain);
    query.addBindValue(chromaDeflicker ? 1 : 0);
    query.addBindValue(deghost.isEmpty() ? QVariant() : QVariant(deghost));
    query.addBindValue(captureId);
    if (!query.exec()) {
        tbcDebugStream() << "Failed to update Y/C delay:" << query.lastError().text();
        return false;
    }
    return true;
}

bool SqliteWriter::writePcmAudioParameters(int captureId, int bits, bool isSigned,
                                         bool isLittleEndian, double sampleRate)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO pcm_audio_parameters (capture_id, bits, is_signed, "
                 "is_little_endian, sample_rate) VALUES (?, ?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(bits);
    query.addBindValue(isSigned ? 1 : 0);
    query.addBindValue(isLittleEndian ? 1 : 0);
    query.addBindValue(sampleRate);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert PCM audio parameters:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeField(int captureId, int fieldId, int audioSamples, int decodeFaults,
                            double diskLoc, int efmTValues, int fieldPhaseId, int fileLoc,
                            bool isFirstField, double medianBurstIre, bool pad, int syncConf,
                            bool ntscIsFmCodeDataValid, int ntscFmCodeData, bool ntscFieldFlag,
                            bool ntscIsVideoIdDataValid, int ntscVideoIdData, bool ntscWhiteFlag,
                            bool secamFirstLineIsRed)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO field_record (capture_id, field_id, audio_samples, decode_faults, "
                 "disk_loc, efm_t_values, field_phase_id, file_loc, is_first_field, "
                 "median_burst_ire, pad, sync_conf, ntsc_is_fm_code_data_valid, "
                 "ntsc_fm_code_data, ntsc_field_flag, ntsc_is_video_id_data_valid, "
                 "ntsc_video_id_data, ntsc_white_flag, secam_first_line_is_red) "
                 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    query.addBindValue(audioSamples);
    query.addBindValue(decodeFaults);
    query.addBindValue(diskLoc);
    query.addBindValue(efmTValues);
    query.addBindValue(fieldPhaseId);
    query.addBindValue(fileLoc);
    query.addBindValue(isFirstField ? 1 : 0);
    query.addBindValue(medianBurstIre);
    query.addBindValue(pad ? 1 : 0);
    query.addBindValue(syncConf);
    query.addBindValue(ntscIsFmCodeDataValid ? 1 : 0);
    query.addBindValue(ntscFmCodeData);
    query.addBindValue(ntscFieldFlag ? 1 : 0);
    query.addBindValue(ntscIsVideoIdDataValid ? 1 : 0);
    query.addBindValue(ntscVideoIdData);
    query.addBindValue(ntscWhiteFlag ? 1 : 0);
    query.addBindValue(secamFirstLineIsRed ? 1 : 0);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert field record:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeFieldVitsMetrics(int captureId, int fieldId, double wSnr, double bPsnr)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO vits_metrics (capture_id, field_id, w_snr, b_psnr) VALUES (?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    query.addBindValue(wSnr);
    query.addBindValue(bPsnr);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert VITS metrics:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeFieldVbi(int captureId, int fieldId, int vbi0, int vbi1, int vbi2)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO vbi (capture_id, field_id, vbi0, vbi1, vbi2) VALUES (?, ?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    query.addBindValue(vbi0);
    query.addBindValue(vbi1);
    query.addBindValue(vbi2);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert VBI:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeFieldVitc(int captureId, int fieldId, const int vitcData[8])
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO vitc (capture_id, field_id, vitc0, vitc1, vitc2, vitc3, "
                 "vitc4, vitc5, vitc6, vitc7) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    for (int i = 0; i < 8; i++) {
        query.addBindValue(vitcData[i]);
    }

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert VITC:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeFieldClosedCaption(int captureId, int fieldId, int data0, int data1)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO closed_caption (capture_id, field_id, data0, data1) VALUES (?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    query.addBindValue(data0);
    query.addBindValue(data1);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert closed caption:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::writeFieldDropouts(int captureId, int fieldId, int startx, int endx, int fieldLine)
{
    QSqlQuery query(db);
    query.prepare("INSERT OR REPLACE INTO drop_outs (capture_id, field_id, startx, endx, field_line) VALUES (?, ?, ?, ?, ?)");

    query.addBindValue(captureId);
    query.addBindValue(fieldId);
    query.addBindValue(startx);
    query.addBindValue(endx);
    query.addBindValue(fieldLine);

    if (!query.exec()) {
        tbcDebugStream() << "Failed to insert dropout:" << query.lastError().text();
        return false;
    }

    return true;
}

bool SqliteWriter::beginTransaction()
{
    return db.transaction();
}

bool SqliteWriter::commitTransaction()
{
    return db.commit();
}

bool SqliteWriter::rollbackTransaction()
{
    return db.rollback();
}
