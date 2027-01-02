/******************************************************************************
 * TbcMetaData.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2018-2025 Simon Inns
 * SPDX-FileCopyrightText: 2022 Ryan Holtz
 * SPDX-FileCopyrightText: 2022-2023 Adam Sampson
 * SPDX-FileCopyrightText: 2026 Hugo Caille
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "tbcmetadata.h"

#include "cvbsfile.h"
#include "sqliteio.h"
#include "jsonio.h"

#include <cassert>
#include <stdexcept>
#include <QFileInfo>
#include <QSqlRecord>
#include <fstream>
#include <QDebug>
#include <QStringList>
#include <QVariant>
#include "tbc/logging.h"

// Default values used when configuring VideoParameters for a particular video system.
// See the comments in VideoParameters for the meanings of these values.
// For descriptions of the systems, see ITU BT.1700.
struct VideoSystemDefaults {
    VideoSystem system;
    const char *name;
    double fSC;
    qint32 minActiveFrameLine;
    qint32 firstActiveFieldLine;
    qint32 lastActiveFieldLine;
    qint32 firstActiveFrameLine;
    qint32 lastActiveFrameLine;
};

static constexpr VideoSystemDefaults palDefaults {
    PAL,
    "PAL",
    (283.75 * 15625) + 25,
    2,
    22, 308,
    // Interlaced line 44 is PAL line 23 (the first active half-line)
    // Interlaced line 619 is PAL line 623 (the last active half-line)
    44, 620,
};

static constexpr VideoSystemDefaults ntscDefaults {
    NTSC,
    "NTSC",
    315.0e6 / 88.0,
    1,
    20, 263,
    // Interlaced line 40 is NTSC line 21 (the closed-caption line before the first active half-line)
    // Interlaced line 524 is NTSC line 263 (the last active half-line)
    40, 525,
};

static constexpr VideoSystemDefaults palMDefaults {
    PAL_M,
    "PAL_M",
    5.0e6 * (63.0 / 88.0) * (909.0 / 910.0),
    ntscDefaults.minActiveFrameLine,
    ntscDefaults.firstActiveFieldLine, ntscDefaults.lastActiveFieldLine,
    ntscDefaults.firstActiveFrameLine, ntscDefaults.lastActiveFrameLine,
};

// SECAM and MESECAM are both 625-line FM-chroma systems. They have separate
// enum values so the `system` field round-trips the exact name the user wrote
// ("SECAM" vs "MESECAM"), but the decode pipeline treats them identically
// (both -> SecamDecoder). fSC is set to PAL's value as a placeholder — SECAM
// has no single colour subcarrier; the decoder measures the rest carriers itself.
static constexpr VideoSystemDefaults secamDefaults {
    SECAM,
    "SECAM",
    palDefaults.fSC,
    palDefaults.minActiveFrameLine,
    palDefaults.firstActiveFieldLine, palDefaults.lastActiveFieldLine,
    palDefaults.firstActiveFrameLine, palDefaults.lastActiveFrameLine,
};

static constexpr VideoSystemDefaults mesecamDefaults {
    MESECAM,
    "MESECAM",
    palDefaults.fSC,
    palDefaults.minActiveFrameLine,
    palDefaults.firstActiveFieldLine, palDefaults.lastActiveFieldLine,
    palDefaults.firstActiveFrameLine, palDefaults.lastActiveFrameLine,
};

// These must be in the same order as enum VideoSystem
static constexpr VideoSystemDefaults VIDEO_SYSTEM_DEFAULTS[] = {
    palDefaults,
    ntscDefaults,
    palMDefaults,
    secamDefaults,
    mesecamDefaults,
};

// Return appropriate defaults for the selected video system
static const VideoSystemDefaults &getSystemDefaults(const TbcMetaData::VideoParameters &videoParameters)
{
    return VIDEO_SYSTEM_DEFAULTS[videoParameters.system];
}
static QString normaliseVideoSystemName(QString name)
{
    name = name.trimmed().toUpper();
    name.replace('-', '_');
    name.replace(' ', '_');
    return name;
}
static bool isSecamFamilyVideoSystemName(const QString &name)
{
    const QString normalisedName = normaliseVideoSystemName(name);
    return normalisedName == QStringLiteral("SECAM")
           || normalisedName == QStringLiteral("MESECAM");
}

// Look up a video system by name.
// Return true and set system if found; if not found, return false.
bool parseVideoSystemName(QString name, VideoSystem &system)
{
    const QString normalisedName = normaliseVideoSystemName(name);

    // Search VIDEO_SYSTEM_DEFAULTS for a matching (normalised) name
    for (const auto &defaults: VIDEO_SYSTEM_DEFAULTS) {
        if (normalisedName == normaliseVideoSystemName(QString(defaults.name))) {
            system = defaults.system;
            return true;
        }
    }

    // Legacy/alternate metadata aliases:
    // - MPAL/PAL_M/PALM and Nlinha are treated as PAL-M (525-line PAL variants)
    if (normalisedName == "MPAL" ||
        normalisedName == "PALM" ||
        normalisedName == "PAL_M" ||
        normalisedName == "N_LINHA" ||
        normalisedName == "NLINHA" ||
        normalisedName == "PAL_N_LINHA" ||
        normalisedName == "PAL_NLINHA") {
        system = PAL_M;
        return true;
    }

    // NTSC aliases used by some tooling/presets
    if (normalisedName == "NTSCJ" ||
        normalisedName == "NTSC_J") {
        system = NTSC;
        return true;
    }

    // PAL-family aliases currently emitted/accepted by vhs-decode workflows
    // (mapped to PAL line-system defaults in tbc-analyse)
    // NOTE: SECAM and MESECAM are now first-class enum values resolved by
    // the VIDEO_SYSTEM_DEFAULTS loop above, so they are not aliased to PAL here.
    if (normalisedName == "PALN" ||
        normalisedName == "PAL_N" ||
        normalisedName == "405" ||
        normalisedName == "819") {
        system = PAL;
        return true;
    }
    return false;
}

static bool isJsonMetadataFilename(const QString &fileName)
{
    const QStringList parts = QFileInfo(fileName)
                                  .fileName()
                                  .toLower()
                                  .split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if (parts.isEmpty()) return false;

    const QString &last = parts.last();
    if (last == QLatin1String("json")) return true;

    if ((last == QLatin1String("new")
         || last == QLatin1String("bup")
         || last == QLatin1String("bak")
         || last == QLatin1String("tmp"))
        && parts.size() >= 2) {
        return parts.at(parts.size() - 2) == QLatin1String("json");
    }

    return false;
}

// Read VBI from SQLite
void TbcMetaData::Vbi::read(SqliteReader &reader, int captureId, int fieldId)
{
    int vbi0, vbi1, vbi2;
    if (reader.readFieldVbi(captureId, fieldId, vbi0, vbi1, vbi2)) {
        vbiData[0] = vbi0;
        vbiData[1] = vbi1;
        vbiData[2] = vbi2;
        inUse = true;
    } else {
        inUse = false;
    }
}

// Write VBI to SQLite
void TbcMetaData::Vbi::write(SqliteWriter &writer, int captureId, int fieldId) const
{
    if (inUse) {
        writer.writeFieldVbi(captureId, fieldId, vbiData[0], vbiData[1], vbiData[2]);
    }
}

// Read VitsMetrics from SQLite
void TbcMetaData::VitsMetrics::read(SqliteReader &reader, int captureId, int fieldId)
{
    double wSnr, bPsnr;
    if (reader.readFieldVitsMetrics(captureId, fieldId, wSnr, bPsnr)) {
        this->wSNR = wSnr;
        this->bPSNR = bPsnr;
        inUse = true;
    } else {
        inUse = false;
    }
}

// Write VitsMetrics to SQLite
void TbcMetaData::VitsMetrics::write(SqliteWriter &writer, int captureId, int fieldId) const
{
    if (inUse) {
        writer.writeFieldVitsMetrics(captureId, fieldId, wSNR, bPSNR);
    }
}

// Read Ntsc from SQLite (data is read from main field record)
void TbcMetaData::Ntsc::read(SqliteReader &reader, int captureId, int fieldId, ClosedCaption &closedCaption)
{
    // NTSC data is read directly from the field_record table in readFields
    // Closed caption is read separately
    closedCaption.read(reader, captureId, fieldId);
}

// Read Vitc from SQLite
void TbcMetaData::Vitc::read(SqliteReader &reader, int captureId, int fieldId)
{
    int vitcDataArray[8];
    if (reader.readFieldVitc(captureId, fieldId, vitcDataArray)) {
        for (int i = 0; i < 8; i++) {
            vitcData[i] = vitcDataArray[i];
        }
        inUse = true;
    } else {
        inUse = false;
    }
}

// Write Vitc to SQLite
void TbcMetaData::Vitc::write(SqliteWriter &writer, int captureId, int fieldId) const
{
    if (inUse) {
        int vitcDataArray[8];
        for (int i = 0; i < 8; i++) {
            vitcDataArray[i] = vitcData[i];
        }
        writer.writeFieldVitc(captureId, fieldId, vitcDataArray);
    }
}

// Read ClosedCaption from SQLite
void TbcMetaData::ClosedCaption::read(SqliteReader &reader, int captureId, int fieldId)
{
    int data0Val, data1Val;
    if (reader.readFieldClosedCaption(captureId, fieldId, data0Val, data1Val)) {
        data0 = data0Val;
        data1 = data1Val;
        inUse = true;
    } else {
        inUse = false;
    }
}

// Write ClosedCaption to SQLite
void TbcMetaData::ClosedCaption::write(SqliteWriter &writer, int captureId, int fieldId) const
{
    if (inUse) {
        writer.writeFieldClosedCaption(captureId, fieldId, data0, data1);
    }
}

// Write Field to SQLite
void TbcMetaData::Field::write(SqliteWriter &writer, int captureId) const
{
    // Convert seqNo (1-indexed) to fieldId (0-indexed)
    int fieldId = seqNo - 1;
    
    // Write main field record with NTSC data embedded
    writer.writeField(captureId, fieldId, audioSamples, decodeFaults, diskLoc,
                     efmTValues, fieldPhaseID, fileLoc, isFirstField, medianBurstIRE,
                     pad, syncConf, ntsc.isFmCodeDataValid, ntsc.fmCodeData,
                     ntsc.fieldFlag, ntsc.isVideoIdDataValid, ntsc.videoIdData,
                     ntsc.whiteFlag, secamFirstLineIsRed);

    // Write optional field data
    vitsMetrics.write(writer, captureId, fieldId);
    vbi.write(writer, captureId, fieldId);
    vitc.write(writer, captureId, fieldId);
    closedCaption.write(writer, captureId, fieldId);
    dropOuts.write(writer, captureId, fieldId);
}

// Read Vbi from JSON
void TbcMetaData::Vbi::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "vbiData") {
            reader.beginArray();

            // There should be exactly 3 values, but handle more or less
            unsigned int i = 0;
            while (reader.readElement()) {
                int value;
                reader.read(value);

                if (i < vbiData.size()) vbiData[i++] = value;
            }
            while (i < vbiData.size()) vbiData[i++] = 0;

            reader.endArray();
        } else {
            reader.discard();
        }
    }

    reader.endObject();

    inUse = true;
}

// Write Vbi to JSON
void TbcMetaData::Vbi::write(JsonWriter &writer) const
{
    assert(inUse);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("vbiData");
    writer.beginArray();
    for (auto value : vbiData) {
        writer.writeElement();
        writer.write(value);
    }
    writer.endArray();

    writer.endObject();
}

// Read VideoParameters from JSON
void TbcMetaData::VideoParameters::read(JsonReader &reader)
{
    bool isSourcePal = false;
    std::string systemString = "";

    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "activeVideoEnd") reader.read(activeVideoEnd);
        else if (member == "activeVideoStart") reader.read(activeVideoStart);
        else if (member == "black16bIre") reader.read(black16bIre);
        else if (member == "blanking16bIre") reader.read(blanking16bIre);
        else if (member == "chromaDecoder") reader.read(chromaDecoder);
        else if (member == "chromaGain") reader.read(chromaGain);
        else if (member == "chromaPhase") reader.read(chromaPhase);
        else if (member == "colourBurstEnd") reader.read(colourBurstEnd);
        else if (member == "colourBurstStart") reader.read(colourBurstStart);
        else if (member == "fieldHeight") reader.read(fieldHeight);
        else if (member == "fieldWidth") reader.read(fieldWidth);
        else if (member == "firstActiveFieldLine") reader.read(firstActiveFieldLine);
        else if (member == "firstActiveFrameLine") reader.read(firstActiveFrameLine);
        else if (member == "gitBranch") reader.read(gitBranch);
        else if (member == "gitCommit") reader.read(gitCommit);
        else if (member == "isMapped") reader.read(isMapped);
        else if (member == "isSourcePal") reader.read(isSourcePal); // obsolete
        else if (member == "isSubcarrierLocked") reader.read(isSubcarrierLocked);
        else if (member == "isWidescreen") reader.read(isWidescreen);
        else if (member == "lastActiveFieldLine") reader.read(lastActiveFieldLine);
        else if (member == "lastActiveFrameLine") reader.read(lastActiveFrameLine);
        else if (member == "numberOfSequentialFields") reader.read(numberOfSequentialFields);
        else if (member == "sampleRate") reader.read(sampleRate);
        else if (member == "scanType") {
            std::string scanType;
            reader.read(scanType);
            isProgressive = scanType == "progressive";
            if (!isProgressive && scanType != "interlaced") {
                qWarning() << "Unknown videoParameters.scanType" << QString::fromStdString(scanType)
                           << "- reading the fields as interlaced";
            }
        }
        else if (member == "system") reader.read(systemString);
        else if (member == "white16bIre") reader.read(white16bIre);
        else if (member == "lumaNR") reader.read(lumaNR);
        else if (member == "ntscAdaptThreshold") reader.read(ntscAdaptThreshold);
        else if (member == "ntscAdaptive") {
            bool value = false;
            reader.read(value);
            ntscAdaptive = value ? 1 : 0;
        }
        else if (member == "ntscChromaWeight") reader.read(ntscChromaWeight);
        else if (member == "ntscPhaseCompensation") {
            bool value = false;
            reader.read(value);
            ntscPhaseCompensation = value ? 1 : 0;
        }
        else if (member == "palTransformThreshold") reader.read(palTransformThreshold);
        else if (member == "tapeFormat") reader.read(tapeFormat);
        else if (member == "UserEditInSelection" || member == "userEditInSelection") reader.read(userEditInSelection);
        else if (member == "UserEditOutSelection" || member == "userEditOutSelection") reader.read(userEditOutSelection);
        else if (member == "UserMarkerComment" || member == "userMarkerComment") reader.read(userMarkerComment);
        else if (member == "UserMarkersJson" || member == "userMarkersJson") reader.read(userMarkersJson);
        else if (member == "UserSegmentsJson" || member == "userSegmentsJson") reader.read(userSegmentsJson);
        else if (member == "UserMarkerSelection" || member == "userMarkerSelection") reader.read(userMarkerSelection);
        else reader.discard();
    }

    reader.endObject();
    const bool secamFamilySystem =
        isSecamFamilyVideoSystemName(QString::fromStdString(systemString));

    // Work out which video system is being used
    if (systemString == "") {
        // Not specified -- detect based on isSourcePal and fieldHeight
        if (isSourcePal) {
            if (fieldHeight < 300) system = PAL_M;
            else system = PAL;
        } else system = NTSC;
    } else if (!parseVideoSystemName(QString::fromStdString(systemString), system)) {
        reader.throwError("unknown value for videoParameters.system");
    }

    if (blanking16bIre == -1) {
        blanking16bIre = black16bIre;
    }
    if (secamFamilySystem && chromaDecoder.trimmed().isEmpty()) {
        // SECAM/MESECAM carry an FM chroma block that the PAL/NTSC QAM
        // decoders cannot read -- mono would render them black-and-white.
        // Default to the SECAM FM decoder so a source whose metadata has no
        // chromaDecoder string decodes in colour. Matches tbc-video-export's
        // video_system_secam default. Users who want mono can set it
        // explicitly in metadata or via --decoder mono.
        chromaDecoder = QStringLiteral("secam");
    }

    isValid = true;
}

// Write VideoParameters to JSON
void TbcMetaData::VideoParameters::write(JsonWriter &writer) const
{
    assert(isValid);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("activeVideoEnd", activeVideoEnd);
    writer.writeMember("activeVideoStart", activeVideoStart);
    writer.writeMember("black16bIre", black16bIre);
    if (blanking16bIre != -1) {
        writer.writeMember("blanking16bIre", blanking16bIre);
    }
    if (!chromaDecoder.isEmpty()) {
        writer.writeMember("chromaDecoder", chromaDecoder);
    }
    if (chromaGain != -1.0) {
        writer.writeMember("chromaGain", chromaGain);
    }
    if (chromaPhase != -1.0) {
        writer.writeMember("chromaPhase", chromaPhase);
    }
    writer.writeMember("colourBurstEnd", colourBurstEnd);
    writer.writeMember("colourBurstStart", colourBurstStart);
    writer.writeMember("fieldHeight", fieldHeight);
    writer.writeMember("fieldWidth", fieldWidth);
    writer.writeMember("firstActiveFieldLine", firstActiveFieldLine);
    writer.writeMember("firstActiveFrameLine", firstActiveFrameLine);
    if (gitBranch != "") {
        writer.writeMember("gitBranch", gitBranch);
    }
    if (gitCommit != "") {
        writer.writeMember("gitCommit", gitCommit);
    }
    if (userEditInSelection > 0) {
        writer.writeMember("UserEditInSelection", userEditInSelection);
    }
    if (userEditOutSelection > 0) {
        writer.writeMember("UserEditOutSelection", userEditOutSelection);
    }
    if (!userMarkerComment.isEmpty()) {
        writer.writeMember("UserMarkerComment", userMarkerComment);
    }
    if (!userMarkersJson.isEmpty()) {
        writer.writeMember("UserMarkersJson", userMarkersJson);
    }
    if (!userSegmentsJson.isEmpty()) {
        writer.writeMember("UserSegmentsJson", userSegmentsJson);
    }
    if (userMarkerSelection > 0) {
        writer.writeMember("UserMarkerSelection", userMarkerSelection);
    }
    writer.writeMember("isMapped", isMapped);
    writer.writeMember("isSubcarrierLocked", isSubcarrierLocked);
    writer.writeMember("isWidescreen", isWidescreen);
    writer.writeMember("lastActiveFieldLine", lastActiveFieldLine);
    writer.writeMember("lastActiveFrameLine", lastActiveFrameLine);
    writer.writeMember("numberOfSequentialFields", numberOfSequentialFields);
    writer.writeMember("sampleRate", sampleRate);
    if (isProgressive) {
        writer.writeMember("scanType", "progressive");
    }
    writer.writeMember("system", VIDEO_SYSTEM_DEFAULTS[system].name);
    writer.writeMember("white16bIre", white16bIre);
    if (lumaNR != -1.0) {
        writer.writeMember("lumaNR", lumaNR);
    }
    if (ntscAdaptThreshold != -1.0) {
        writer.writeMember("ntscAdaptThreshold", ntscAdaptThreshold);
    }
    if (ntscAdaptive != -1) {
        writer.writeMember("ntscAdaptive", ntscAdaptive == 1);
    }
    if (ntscChromaWeight != -1.0) {
        writer.writeMember("ntscChromaWeight", ntscChromaWeight);
    }
    if (ntscPhaseCompensation != -1) {
        writer.writeMember("ntscPhaseCompensation", ntscPhaseCompensation == 1);
    }
    if (palTransformThreshold != -1.0) {
        writer.writeMember("palTransformThreshold", palTransformThreshold);
    }
    if (tapeFormat != "") {
        writer.writeMember("tapeFormat", tapeFormat);
    }

    writer.endObject();
}

// Read VitsMetrics from JSON
void TbcMetaData::VitsMetrics::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "bPSNR") reader.read(bPSNR);
        else if (member == "wSNR") reader.read(wSNR);
        else reader.discard();
    }

    reader.endObject();

    inUse = true;
}

// Write VitsMetrics to JSON
void TbcMetaData::VitsMetrics::write(JsonWriter &writer) const
{
    assert(inUse);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("bPSNR", bPSNR);
    writer.writeMember("wSNR", wSNR);

    writer.endObject();
}

// Read Ntsc from JSON
void TbcMetaData::Ntsc::read(JsonReader &reader, ClosedCaption &closedCaption)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "isFmCodeDataValid") reader.read(isFmCodeDataValid);
        else if (member == "fmCodeData") reader.read(fmCodeData);
        else if (member == "fieldFlag") reader.read(fieldFlag);
        else if (member == "isVideoIdDataValid") reader.read(isVideoIdDataValid);
        else if (member == "videoIdData") reader.read(videoIdData);
        else if (member == "whiteFlag") reader.read(whiteFlag);
        else if (member == "ccData0") {
            // rev7 and earlier put ccData0/1 here rather than in cc
            reader.read(closedCaption.data0);
            closedCaption.inUse = true;
        } else if (member == "ccData1") {
            reader.read(closedCaption.data1);
            closedCaption.inUse = true;
        } else {
            reader.discard();
        }
    }

    reader.endObject();

    inUse = true;
}

// Write Ntsc to JSON
void TbcMetaData::Ntsc::write(JsonWriter &writer) const
{
    assert(inUse);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("fieldFlag", fieldFlag);
    writer.writeMember("fmCodeData", fmCodeData);
    writer.writeMember("isFmCodeDataValid", isFmCodeDataValid);
    writer.writeMember("isVideoIdDataValid", isVideoIdDataValid);
    writer.writeMember("videoIdData", videoIdData);
    writer.writeMember("whiteFlag", whiteFlag);

    writer.endObject();
}

// Read Vitc from JSON
void TbcMetaData::Vitc::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "vitcData") {
            reader.beginArray();

            // There should be exactly 8 values, but handle more or less
            unsigned int i = 0;
            while (reader.readElement()) {
                int value;
                reader.read(value);

                if (i < vitcData.size()) vitcData[i++] = value;
            }
            while (i < vitcData.size()) vitcData[i++] = 0;

            reader.endArray();
        } else {
            reader.discard();
        }
    }

    reader.endObject();

    inUse = true;
}

// Write Vitc to JSON
void TbcMetaData::Vitc::write(JsonWriter &writer) const
{
    assert(inUse);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("vitcData");
    writer.beginArray();
    for (auto value : vitcData) {
        writer.writeElement();
        writer.write(value);
    }
    writer.endArray();

    writer.endObject();
}

// Read ClosedCaption from JSON
void TbcMetaData::ClosedCaption::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "data0") reader.read(data0);
        else if (member == "data1") reader.read(data1);
        else reader.discard();
    }

    reader.endObject();

    inUse = true;
}

// Write ClosedCaption to JSON
void TbcMetaData::ClosedCaption::write(JsonWriter &writer) const
{
    assert(inUse);

    writer.beginObject();

    // Keep members in alphabetical order
    if (data0 != -1) {
        writer.writeMember("data0", data0);
    }
    if (data1 != -1) {
        writer.writeMember("data1", data1);
    }

    writer.endObject();
}

// Read PcmAudioParameters from JSON
void TbcMetaData::PcmAudioParameters::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "bits") reader.read(bits);
        else if (member == "isLittleEndian") reader.read(isLittleEndian);
        else if (member == "isSigned") reader.read(isSigned);
        else if (member == "sampleRate") reader.read(sampleRate);
        else reader.discard();
    }

    reader.endObject();

    isValid = true;
}

// Write PcmAudioParameters to JSON
void TbcMetaData::PcmAudioParameters::write(JsonWriter &writer) const
{
    assert(isValid);

    writer.beginObject();

    // Keep members in alphabetical order
    writer.writeMember("bits", bits);
    writer.writeMember("isLittleEndian", isLittleEndian);
    writer.writeMember("isSigned", isSigned);
    writer.writeMember("sampleRate", sampleRate);

    writer.endObject();
}

// Read Field from JSON
void TbcMetaData::Field::read(JsonReader &reader)
{
    reader.beginObject();

    std::string member;
    while (reader.readMember(member)) {
        if (member == "audioSamples") reader.read(audioSamples);
        else if (member == "cc") closedCaption.read(reader);
        else if (member == "decodeFaults") reader.read(decodeFaults);
        else if (member == "diskLoc") reader.read(diskLoc);
        else if (member == "dropOuts") dropOuts.read(reader);
        else if (member == "efmTValues") reader.read(efmTValues);
        else if (member == "fieldPhaseID") reader.read(fieldPhaseID);
        else if (member == "fileLoc") reader.read(fileLoc);
        else if (member == "isFirstField") reader.read(isFirstField);
        else if (member == "medianBurstIRE") reader.read(medianBurstIRE);
        else if (member == "ntsc") ntsc.read(reader, closedCaption);
        else if (member == "pad") reader.read(pad);
        else if (member == "secamFirstLineIsRed") reader.read(secamFirstLineIsRed);
        else if (member == "seqNo") reader.read(seqNo);
        else if (member == "syncConf") reader.read(syncConf);
        else if (member == "vbi") vbi.read(reader);
        else if (member == "vitc") vitc.read(reader);
        else if (member == "vitsMetrics") vitsMetrics.read(reader);
        else reader.discard();
    }

    reader.endObject();
}

// Write Field to JSON
void TbcMetaData::Field::write(JsonWriter &writer) const
{
    writer.beginObject();

    // Keep members in alphabetical order
    if (audioSamples != -1) {
        writer.writeMember("audioSamples", audioSamples);
    }
    if (closedCaption.inUse) {
        writer.writeMember("cc");
        closedCaption.write(writer);
    }
    if (decodeFaults != -1) {
        writer.writeMember("decodeFaults", decodeFaults);
    }
    if (diskLoc != -1) {
        writer.writeMember("diskLoc", diskLoc);
    }
    if (!dropOuts.empty()) {
        writer.writeMember("dropOuts");
        dropOuts.write(writer);
    }
    if (efmTValues != -1) {
        writer.writeMember("efmTValues", efmTValues);
    }
    if (fieldPhaseID != -1) {
        writer.writeMember("fieldPhaseID", fieldPhaseID);
    }
    if (fileLoc != -1) {
        writer.writeMember("fileLoc", fileLoc);
    }
    writer.writeMember("isFirstField", isFirstField);
    writer.writeMember("medianBurstIRE", medianBurstIRE);
    if (ntsc.inUse) {
        writer.writeMember("ntsc");
        ntsc.write(writer);
    }
    writer.writeMember("pad", pad);
    writer.writeMember("secamFirstLineIsRed", secamFirstLineIsRed);
    writer.writeMember("seqNo", seqNo);
    writer.writeMember("syncConf", syncConf);
    if (vbi.inUse) {
        writer.writeMember("vbi");
        vbi.write(writer);
    }
    if (vitc.inUse) {
        writer.writeMember("vitc");
        vitc.write(writer);
    }
    if (vitsMetrics.inUse) {
        writer.writeMember("vitsMetrics");
        vitsMetrics.write(writer);
    }

    writer.endObject();
}

TbcMetaData::TbcMetaData()
{
    clear();
}

// Reset the metadata to the defaults
void TbcMetaData::clear()
{
    // Default to the standard still-frame field order (of first field first)
    isFirstFieldFirst = true;

    // Reset the parameters to their defaults
    videoParameters = VideoParameters();
    pcmAudioParameters = PcmAudioParameters();

    fields.clear();
}

// Read all metadata from SQLite file
bool TbcMetaData::read(QString fileName)
{
    if (isJsonMetadataFilename(fileName)) {
        std::ifstream jsonFile(fileName.toStdString());
        if (jsonFile.fail()) {
            qCritical("Opening JSON input file failed: JSON file cannot be opened/does not exist");
            return false;
        }

        clear();

        JsonReader reader(jsonFile);

        try {
            reader.beginObject();

            std::string member;
            while (reader.readMember(member)) {
                if (member == "fields") readFields(reader);
                else if (member == "pcmAudioParameters") pcmAudioParameters.read(reader);
                else if (member == "videoParameters") videoParameters.read(reader);
                else reader.discard();
            }

            reader.endObject();
        } catch (JsonReader::Error &error) {
            qCritical() << "Parsing JSON file failed:" << error.what();
            return false;
        }

        jsonFile.close();

        // Check we saw VideoParameters - if not, we can't do anything useful!
        if (!videoParameters.isValid) {
            qCritical("JSON file invalid: videoParameters object is not defined");
            return false;
        }

        // Check numberOfSequentialFields is consistent
        if (videoParameters.numberOfSequentialFields != fields.size()) {
            qCritical("JSON file invalid: numberOfSequentialFields does not match fields array");
            return false;
        }

        // Now we know the video system, initialise the rest of VideoParameters
        initialiseVideoSystemParameters();

        // Generate the PCM audio map based on the field metadata
        generatePcmAudioMap();

        return true;
    }
    if (CvbsFile::isCvbsMetaFile(fileName)) return readCvbs(fileName);
    if (!QFileInfo::exists(fileName)) {
        qCritical() << "SQLite input file does not exist:" << fileName;
        return false;
    }

    clear();

    try {
        SqliteReader reader(fileName);
        
        int captureId;
        QString system, decoder, gitBranch, gitCommit, captureNotes;
        QString chromaDecoder;
        double videoSampleRate;
        int activeVideoStart, activeVideoEnd, fieldWidth, fieldHeight, numberOfSequentialFields;
        int firstActiveFieldLine, lastActiveFieldLine, firstActiveFrameLine, lastActiveFrameLine;
        int colourBurstStart, colourBurstEnd, white16bIre, black16bIre, blanking16bIre;
        double chromaGain = -1.0;
        double chromaPhase = -1.0;
        double lumaNR = -1.0;
        int ntscAdaptive = -1;
        double ntscAdaptThreshold = -1.0;
        double ntscChromaWeight = -1.0;
        int ntscPhaseCompensation = -1;
        double palTransformThreshold = -1.0;
        int userEditInSelection = -1;
        int userEditOutSelection = -1;
        int userMarkerSelection = -1;
        QString userMarkerComment;
        QString userMarkersJson;
        QString userSegmentsJson;
        bool isMapped, isSubcarrierLocked, isWidescreen;
        bool isProgressive = false;

        // Read capture metadata
        if (!reader.readCaptureMetadata(captureId, system, decoder, gitBranch, gitCommit,
                                       videoSampleRate, activeVideoStart, activeVideoEnd,
                                       firstActiveFieldLine, lastActiveFieldLine,
                                       firstActiveFrameLine, lastActiveFrameLine,
                                       fieldWidth, fieldHeight, numberOfSequentialFields,
                                       colourBurstStart, colourBurstEnd, isMapped,
                                       isSubcarrierLocked, isWidescreen, white16bIre,
                                       black16bIre, blanking16bIre, chromaDecoder, chromaGain,
                                       chromaPhase, lumaNR, ntscAdaptive, ntscAdaptThreshold,
                                       ntscChromaWeight, ntscPhaseCompensation, palTransformThreshold,
                                       userEditInSelection, userEditOutSelection,
                                       userMarkerSelection, userMarkerComment,
                                       userMarkersJson, userSegmentsJson,
                                       captureNotes, isProgressive)) {
            qCritical() << "Failed to read capture metadata from SQLite file";
            return false;
        }

        // Set video parameters
        videoParameters.numberOfSequentialFields = numberOfSequentialFields;
        const bool secamFamilySystem = isSecamFamilyVideoSystemName(system);
        if (!parseVideoSystemName(system, videoParameters.system)) {
            qCritical() << "Unknown video system:" << system;
            return false;
        }
        videoParameters.isSubcarrierLocked = isSubcarrierLocked;
        videoParameters.isWidescreen = isWidescreen;
        videoParameters.isProgressive = isProgressive;
        videoParameters.colourBurstStart = colourBurstStart;
        videoParameters.colourBurstEnd = colourBurstEnd;
        videoParameters.activeVideoStart = activeVideoStart;
        videoParameters.activeVideoEnd = activeVideoEnd;
        videoParameters.firstActiveFieldLine = firstActiveFieldLine;
        videoParameters.lastActiveFieldLine = lastActiveFieldLine;
        videoParameters.firstActiveFrameLine = firstActiveFrameLine;
        videoParameters.lastActiveFrameLine = lastActiveFrameLine;
        videoParameters.white16bIre = white16bIre;
        videoParameters.black16bIre = black16bIre;
        videoParameters.blanking16bIre = blanking16bIre;
        videoParameters.fieldWidth = fieldWidth;
        videoParameters.fieldHeight = fieldHeight;
        videoParameters.sampleRate = videoSampleRate;
        videoParameters.isMapped = isMapped;
        videoParameters.tapeFormat = captureNotes;
        videoParameters.chromaDecoder =
            (secamFamilySystem && chromaDecoder.trimmed().isEmpty())
                ? QStringLiteral("mono")
                : chromaDecoder;
        videoParameters.chromaGain = chromaGain;
        videoParameters.chromaPhase = chromaPhase;
        videoParameters.lumaNR = lumaNR;
        videoParameters.ntscAdaptive = ntscAdaptive;
        videoParameters.ntscAdaptThreshold = ntscAdaptThreshold;
        videoParameters.ntscChromaWeight = ntscChromaWeight;
        videoParameters.ntscPhaseCompensation = ntscPhaseCompensation;
        videoParameters.palTransformThreshold = palTransformThreshold;
        videoParameters.userEditInSelection = userEditInSelection;
        videoParameters.userEditOutSelection = userEditOutSelection;
        videoParameters.userMarkerSelection = userMarkerSelection;
        videoParameters.userMarkerComment = userMarkerComment;
        videoParameters.userMarkersJson = userMarkersJson;
        videoParameters.userSegmentsJson = userSegmentsJson;
        videoParameters.gitBranch = gitBranch;
        videoParameters.gitCommit = gitCommit;
        videoParameters.isValid = true;

        // Read PCM audio parameters if they exist
        int bits;
        bool isSigned, isLittleEndian;
        double audioSampleRate;
        if (reader.readPcmAudioParameters(captureId, bits, isSigned, isLittleEndian, audioSampleRate)) {
            pcmAudioParameters.bits = bits;
            pcmAudioParameters.isSigned = isSigned;
            pcmAudioParameters.isLittleEndian = isLittleEndian;
            pcmAudioParameters.sampleRate = audioSampleRate;
            pcmAudioParameters.isValid = true;
        }

        // Read all fields
        readFields(reader, captureId);

    } catch (SqliteReader::Error &error) {
        qCritical() << "Reading SQLite file failed:" << error.what();
        return false;
    }

    // Now we know the video system, initialise the rest of VideoParameters
    initialiseVideoSystemParameters();

    // Generate the PCM audio map based on the field metadata
    generatePcmAudioMap();

    return true;
}

// Write all metadata out to an SQLite file
bool TbcMetaData::write(QString fileName) const
{
    if (CvbsFile::isCvbsMetaFile(fileName)) {
        // The decoder's CVBS metadata, which decode-orc and the decoder's own
        // tools read too: tbc-tools keeps its metadata beside it instead
        qCritical().noquote() << "Not writing to" << fileName
                              << "- it is CVBS metadata; tbc-tools writes the metadata of <name>.cvbs to <name>.cvbs.db";
        return false;
    }
    if (isJsonMetadataFilename(fileName)) {
        std::ofstream jsonFile(fileName.toStdString());
        if (jsonFile.fail()) {
            qCritical("Opening JSON output file failed");
            return false;
        }

        JsonWriter writer(jsonFile);

        writer.beginObject();

        // Keep members in alphabetical order
        writer.writeMember("fields");
        writeFields(writer);
        if (pcmAudioParameters.isValid) {
            writer.writeMember("pcmAudioParameters");
            pcmAudioParameters.write(writer);
        }
        writer.writeMember("videoParameters");
        videoParameters.write(writer);

        writer.endObject();

        jsonFile.close();

        return true;
    }
    // Check if we're updating an existing file or creating a new one
    bool isUpdate = QFileInfo::exists(fileName);
    int captureId = 1; // Default for new files
    
    if (isUpdate) {
        // Try to read the existing capture_id from the file
        try {
            SqliteReader reader(fileName);
            QString existingSystem, existingDecoder, existingGitBranch, existingGitCommit, existingCaptureNotes;
            QString existingChromaDecoder;
            double existingVideoSampleRate;
            int existingActiveVideoStart, existingActiveVideoEnd, existingFieldWidth, existingFieldHeight;
            int existingFirstActiveFieldLine, existingLastActiveFieldLine, existingFirstActiveFrameLine, existingLastActiveFrameLine;
            int existingNumberOfSequentialFields, existingColourBurstStart, existingColourBurstEnd;
            int existingWhite16bIre, existingBlack16bIre, existingBlanking16bIre;
            double existingChromaGain = -1.0;
            double existingChromaPhase = -1.0;
            double existingLumaNR = -1.0;
            int existingNtscAdaptive = -1;
            double existingNtscAdaptThreshold = -1.0;
            double existingNtscChromaWeight = -1.0;
            int existingNtscPhaseCompensation = -1;
            double existingPalTransformThreshold = -1.0;
            int existingUserEditInSelection = -1;
            int existingUserEditOutSelection = -1;
            int existingUserMarkerSelection = -1;
            QString existingUserMarkerComment;
            QString existingUserMarkersJson;
            QString existingUserSegmentsJson;
            bool existingIsMapped, existingIsSubcarrierLocked, existingIsWidescreen;
            bool existingIsProgressive = false;
            
            if (reader.readCaptureMetadata(captureId, existingSystem, existingDecoder, 
                                         existingGitBranch, existingGitCommit, existingVideoSampleRate,
                                         existingActiveVideoStart, existingActiveVideoEnd, 
                                         existingFirstActiveFieldLine, existingLastActiveFieldLine,
                                         existingFirstActiveFrameLine, existingLastActiveFrameLine,
                                         existingFieldWidth, existingFieldHeight, existingNumberOfSequentialFields,
                                         existingColourBurstStart, existingColourBurstEnd,
                                         existingIsMapped, existingIsSubcarrierLocked, existingIsWidescreen,
                                         existingWhite16bIre, existingBlack16bIre, existingBlanking16bIre,
                                         existingChromaDecoder, existingChromaGain, existingChromaPhase,
                                         existingLumaNR, existingNtscAdaptive, existingNtscAdaptThreshold,
                                         existingNtscChromaWeight, existingNtscPhaseCompensation,
                                         existingPalTransformThreshold,
                                         existingUserEditInSelection, existingUserEditOutSelection,
                                         existingUserMarkerSelection, existingUserMarkerComment,
                                         existingUserMarkersJson, existingUserSegmentsJson,
                                         existingCaptureNotes, existingIsProgressive)) {
                tbcDebugStream() << "Updating existing SQLite file with capture_id:" << captureId;
            } else {
                qWarning() << "Could not read existing capture metadata, treating as new file";
                isUpdate = false;
                captureId = 1;
            }
        } catch (...) {
            qWarning() << "Error reading existing SQLite file, treating as new file";
            isUpdate = false;
            captureId = 1;
        }
    }

    try {
        SqliteWriter writer(fileName);
        
        // Only create schema for new files
        if (!isUpdate) {
            if (!writer.createSchema()) {
                qCritical() << "Failed to create SQLite schema";
                return false;
            }
        }

        if (!writer.beginTransaction()) {
            qCritical() << "Failed to begin transaction";
            return false;
        }

        // Write or update capture metadata
        QString systemName = getVideoSystemDescription();
        if (isUpdate) {
            // Update existing capture metadata
            if (!writer.updateCaptureMetadata(captureId, systemName, "ld-decode", // TODO: make decoder configurable
                                            videoParameters.gitBranch, videoParameters.gitCommit,
                                            videoParameters.sampleRate, videoParameters.activeVideoStart, 
                                            videoParameters.activeVideoEnd,
                                            videoParameters.firstActiveFieldLine, videoParameters.lastActiveFieldLine,
                                            videoParameters.firstActiveFrameLine, videoParameters.lastActiveFrameLine,
                                            videoParameters.fieldWidth,
                                            videoParameters.fieldHeight, videoParameters.numberOfSequentialFields,
                                            videoParameters.colourBurstStart, videoParameters.colourBurstEnd,
                                            videoParameters.isMapped, videoParameters.isSubcarrierLocked,
                                            videoParameters.isWidescreen, videoParameters.white16bIre,
                                            videoParameters.black16bIre, videoParameters.blanking16bIre,
                                            videoParameters.chromaDecoder, videoParameters.chromaGain,
                                            videoParameters.chromaPhase, videoParameters.lumaNR,
                                            videoParameters.ntscAdaptive, videoParameters.ntscAdaptThreshold,
                                            videoParameters.ntscChromaWeight, videoParameters.ntscPhaseCompensation,
                                            videoParameters.palTransformThreshold,
                                            videoParameters.userEditInSelection,
                                            videoParameters.userEditOutSelection,
                                            videoParameters.userMarkerSelection,
                                            videoParameters.userMarkerComment,
                                            videoParameters.userMarkersJson,
                                            videoParameters.userSegmentsJson,
                                            videoParameters.tapeFormat,
                                            videoParameters.isProgressive)) {
                writer.rollbackTransaction();
                return false;
            }
        } else {
            // Create new capture metadata
            captureId = writer.writeCaptureMetadata(
                systemName, "ld-decode", // TODO: make decoder configurable
                videoParameters.gitBranch, videoParameters.gitCommit,
                videoParameters.sampleRate, videoParameters.activeVideoStart, 
                videoParameters.activeVideoEnd, videoParameters.firstActiveFieldLine,
                videoParameters.lastActiveFieldLine, videoParameters.firstActiveFrameLine,
                videoParameters.lastActiveFrameLine, videoParameters.fieldWidth,
                videoParameters.fieldHeight, videoParameters.numberOfSequentialFields,
                videoParameters.colourBurstStart, videoParameters.colourBurstEnd,
                videoParameters.isMapped, videoParameters.isSubcarrierLocked,
                videoParameters.isWidescreen, videoParameters.white16bIre,
                videoParameters.black16bIre, videoParameters.blanking16bIre,
                videoParameters.chromaDecoder, videoParameters.chromaGain,
                videoParameters.chromaPhase, videoParameters.lumaNR,
                videoParameters.ntscAdaptive, videoParameters.ntscAdaptThreshold,
                videoParameters.ntscChromaWeight, videoParameters.ntscPhaseCompensation,
                videoParameters.palTransformThreshold,
                videoParameters.userEditInSelection,
                videoParameters.userEditOutSelection,
                videoParameters.userMarkerSelection,
                videoParameters.userMarkerComment,
                videoParameters.userMarkersJson,
                videoParameters.userSegmentsJson,
                videoParameters.tapeFormat,
                videoParameters.isProgressive);

            if (captureId == -1) {
                writer.rollbackTransaction();
                return false;
            }
        }

        // Write PCM audio parameters if they exist
        if (pcmAudioParameters.isValid) {
            if (!writer.writePcmAudioParameters(captureId, pcmAudioParameters.bits,
                                              pcmAudioParameters.isSigned,
                                              pcmAudioParameters.isLittleEndian,
                                              pcmAudioParameters.sampleRate)) {
                writer.rollbackTransaction();
                return false;
            }
        }

        // Write all fields
        writeFields(writer, captureId);

        if (!writer.commitTransaction()) {
            qCritical() << "Failed to commit transaction";
            return false;
        }

    } catch (SqliteWriter::Error &error) {
        qCritical() << "Writing SQLite file failed:" << error.what();
        return false;
    }

    return true;
}

// Read the metadata of a CVBS file from its <base>.meta: the video parameters
// of a TBC with the same fields (see cvbsfile.h), one field record per field
// and the dropouts of <base>.dropouts.meta
bool TbcMetaData::readCvbs(const QString &fileName)
{
    CvbsFile cvbs;
    QString error;
    if (!cvbs.open(fileName, error)) {
        qCritical().noquote() << error;
        return false;
    }
    QVector<DropOuts> fieldDropOuts;
    if (!cvbs.readDropouts(fieldDropOuts, error)) {
        qWarning().noquote() << error << "- reading the file without its dropouts";
        fieldDropOuts = QVector<DropOuts>(cvbs.frames * 2);
    }

    clear();

    videoParameters.numberOfSequentialFields = cvbs.frames * 2;
    videoParameters.system = cvbs.system;
    videoParameters.fieldWidth = cvbs.fieldWidth();
    videoParameters.fieldHeight = cvbs.fieldHeight();
    videoParameters.white16bIre = cvbs.white16bIre();
    videoParameters.black16bIre = cvbs.black16bIre();
    videoParameters.blanking16bIre = cvbs.blanking16bIre();
    if (cvbs.system == PAL) {
        // 4fSC. The burst and active area are those of an ld-decode TBC: the
        // CVBS lines start at 0H, as the TBC's do.
        videoParameters.sampleRate = 17734475.0;
        videoParameters.colourBurstStart = 98;
        videoParameters.colourBurstEnd = 138;
        videoParameters.activeVideoStart = 185;
        videoParameters.activeVideoEnd = 1107;
        // The samples are subcarrier-locked, but the reader already lines up
        // the second field (see cvbsfile.h); set, this would make
        // tbc-chroma-decoder shift it by two samples again
        videoParameters.isSubcarrierLocked = false;
    } else {
        // 4fSC. The reader cuts the fields as in an ld-decode NTSC TBC (see
        // cvbsfile.h), so the burst and active area are the TBC's.
        videoParameters.sampleRate = 4.0 * 315.0e6 / 88.0;
        videoParameters.colourBurstStart = 74;
        videoParameters.colourBurstEnd = 110;
        videoParameters.activeVideoStart = 134;
        videoParameters.activeVideoEnd = 894;
        videoParameters.isSubcarrierLocked = true;
    }
    // tapeFormat stays empty, as in an ld-decode TBC (capture_notes is free text)
    videoParameters.gitBranch = cvbs.gitBranch;
    videoParameters.gitCommit = cvbs.gitCommit;
    videoParameters.isValid = true;

    // A file starts on the first field of the colour sequence (NTSC colour
    // frame A, PAL sequence frame 1); the field phase IDs follow from that
    const qint32 sequenceFields = cvbs.system == PAL ? 8 : 4;
    fields.reserve(cvbs.frames * 2);
    for (qint32 i = 0; i < cvbs.frames * 2; i++) {
        Field field;
        field.seqNo = i + 1;
        field.isFirstField = (i % 2) == 0;
        field.syncConf = 100;
        field.fieldPhaseID = (i % sequenceFields) + 1;
        field.audioSamples = 0;
        field.dropOuts = fieldDropOuts[i];
        fields.append(field);
    }

    qInfo().noquote() << "Reading CVBS file" << cvbs.cvbsFileName << "-" << (cvbs.system == PAL ? "PAL," : "NTSC,")
                      << cvbs.encodingName + "," << cvbs.frames << "frames from" << (cvbs.decoder.isEmpty() ? QStringLiteral("an unnamed decoder") : cvbs.decoder);
    if (!cvbs.isLocked) {
        qWarning().noquote() << fileName << "declares STANDARD_STABLE_UNLOCKED: the subcarrier phase is not locked"
                             << "to the samples, so the field phase IDs are assumed from the position in the file"
                             << "and NTSC colour may decode wrongly";
    }
    if (!cvbs.isContinuous) {
        qInfo().noquote() << fileName << "declares sequence_continuous = false: the frames hold at least one"
                          << "discontinuity (typically a skip during the decode)";
    }

    initialiseVideoSystemParameters();
    generatePcmAudioMap();
    return true;
}

// Read array of Fields from SQLite (optimized version)
void TbcMetaData::readFields(SqliteReader &reader, int captureId)
{
    QSqlQuery fieldsQuery;
    if (!reader.readFields(captureId, fieldsQuery)) {
        return;
    }

    // Pre-read all optional field data in bulk for performance
    QSqlQuery vitsQuery, vbiQuery, vitcQuery, ccQuery, dropoutsQuery;
    const bool hasVitsTable = reader.readAllFieldVitsMetrics(captureId, vitsQuery);
    const bool hasVbiTable = reader.readAllFieldVbi(captureId, vbiQuery);
    const bool hasVitcTable = reader.readAllFieldVitc(captureId, vitcQuery);
    const bool hasCcTable = reader.readAllFieldClosedCaptions(captureId, ccQuery);
    const bool hasDropoutsTable = reader.readAllFieldDropouts(captureId, dropoutsQuery);

    bool hasVitsRow = hasVitsTable && vitsQuery.next();
    bool hasVbiRow = hasVbiTable && vbiQuery.next();
    bool hasVitcRow = hasVitcTable && vitcQuery.next();
    bool hasCcRow = hasCcTable && ccQuery.next();
    bool hasDropoutRow = hasDropoutsTable && dropoutsQuery.next();

    fields.clear();
    if (videoParameters.numberOfSequentialFields > 0) {
        fields.reserve(videoParameters.numberOfSequentialFields);
    }

    const auto advanceToField = [](QSqlQuery &query, bool *hasRow, int targetFieldId) {
        if (!hasRow) {
            return;
        }
        while (*hasRow && query.value(0).toInt() < targetFieldId) {
            *hasRow = query.next();
        }
    };

    // Process main field records and apply cached data
    while (fieldsQuery.next()) {
        Field field;
        // Note: field_id in database is 0-indexed, but seqNo should be 1-indexed
        int fieldId = fieldsQuery.value("field_id").toInt();
        field.seqNo = fieldId + 1;
        field.isFirstField = SqliteValue::toBoolOrDefault(fieldsQuery, "is_first_field");
        field.syncConf = SqliteValue::toIntOrDefault(fieldsQuery, "sync_conf", 0);
        field.medianBurstIRE = SqliteValue::toDoubleOrDefault(fieldsQuery, "median_burst_ire", 0.0);
        field.fieldPhaseID = SqliteValue::toIntOrDefault(fieldsQuery, "field_phase_id");
        field.audioSamples = SqliteValue::toIntOrDefault(fieldsQuery, "audio_samples");
        field.diskLoc = SqliteValue::toDoubleOrDefault(fieldsQuery, "disk_loc");
        field.fileLoc = SqliteValue::toLongLongOrDefault(fieldsQuery, "file_loc");
        field.decodeFaults = SqliteValue::toIntOrDefault(fieldsQuery, "decode_faults");
        field.efmTValues = SqliteValue::toIntOrDefault(fieldsQuery, "efm_t_values");
        field.pad = SqliteValue::toBoolOrDefault(fieldsQuery, "pad");
        // secam_first_line_is_red was added in schema version 7; on older
        // .tbc.db files the column is absent from the SELECT (see
        // SqliteReader::readFields) and indexOf returns -1, leaving the
        // struct default (false).
        {
            const int secamCol = fieldsQuery.record().indexOf("secam_first_line_is_red");
            field.secamFirstLineIsRed = (secamCol >= 0) ? (fieldsQuery.value(secamCol).toInt() == 1) : false;
        }

        // Read NTSC data from the main field record
        field.ntsc.isFmCodeDataValid = fieldsQuery.value("ntsc_is_fm_code_data_valid").toInt() == 1;
        field.ntsc.fmCodeData = fieldsQuery.value("ntsc_fm_code_data").toInt();
        field.ntsc.fieldFlag = fieldsQuery.value("ntsc_field_flag").toInt() == 1;
        field.ntsc.isVideoIdDataValid = fieldsQuery.value("ntsc_is_video_id_data_valid").toInt() == 1;
        field.ntsc.videoIdData = fieldsQuery.value("ntsc_video_id_data").toInt();
        field.ntsc.whiteFlag = fieldsQuery.value("ntsc_white_flag").toInt() == 1;
        field.ntsc.inUse = field.ntsc.isFmCodeDataValid || field.ntsc.isVideoIdDataValid;
        // Apply optional VITS metrics row (if present for this field)
        advanceToField(vitsQuery, &hasVitsRow, fieldId);
        if (hasVitsRow && vitsQuery.value(0).toInt() == fieldId) {
            field.vitsMetrics.wSNR = vitsQuery.value(1).toDouble();
            field.vitsMetrics.bPSNR = vitsQuery.value(2).toDouble();
            field.vitsMetrics.inUse = true;
            do {
                hasVitsRow = vitsQuery.next();
            } while (hasVitsRow && vitsQuery.value(0).toInt() == fieldId);
        }

        // Apply optional VBI row
        advanceToField(vbiQuery, &hasVbiRow, fieldId);
        if (hasVbiRow && vbiQuery.value(0).toInt() == fieldId) {
            field.vbi.vbiData[0] = vbiQuery.value(1).toInt();
            field.vbi.vbiData[1] = vbiQuery.value(2).toInt();
            field.vbi.vbiData[2] = vbiQuery.value(3).toInt();
            field.vbi.inUse = true;
            do {
                hasVbiRow = vbiQuery.next();
            } while (hasVbiRow && vbiQuery.value(0).toInt() == fieldId);
        }

        // Apply optional VITC row
        advanceToField(vitcQuery, &hasVitcRow, fieldId);
        if (hasVitcRow && vitcQuery.value(0).toInt() == fieldId) {
            for (int i = 0; i < 8; i++) {
                field.vitc.vitcData[i] = vitcQuery.value(i + 1).toInt();
            }
            field.vitc.inUse = true;
            do {
                hasVitcRow = vitcQuery.next();
            } while (hasVitcRow && vitcQuery.value(0).toInt() == fieldId);
        }

        // Apply optional closed-caption row
        advanceToField(ccQuery, &hasCcRow, fieldId);
        if (hasCcRow && ccQuery.value(0).toInt() == fieldId) {
            field.closedCaption.data0 = ccQuery.value(1).toInt();
            field.closedCaption.data1 = ccQuery.value(2).toInt();
            field.closedCaption.inUse = true;
            do {
                hasCcRow = ccQuery.next();
            } while (hasCcRow && ccQuery.value(0).toInt() == fieldId);
        }

        // Apply optional dropout rows
        advanceToField(dropoutsQuery, &hasDropoutRow, fieldId);
        if (hasDropoutRow && dropoutsQuery.value(0).toInt() == fieldId) {
            field.dropOuts.clear();
            do {
                field.dropOuts.append(dropoutsQuery.value(1).toInt(),
                                      dropoutsQuery.value(2).toInt(),
                                      dropoutsQuery.value(3).toInt());
                hasDropoutRow = dropoutsQuery.next();
            } while (hasDropoutRow && dropoutsQuery.value(0).toInt() == fieldId);
        }

        fields.push_back(field);
    }
}

// Write array of Fields to SQLite
void TbcMetaData::writeFields(SqliteWriter &writer, int captureId) const
{
    for (const Field &field : fields) {
        field.write(writer, captureId);
    }
}

// Read array of Fields from JSON
void TbcMetaData::readFields(JsonReader &reader)
{
    reader.beginArray();

    // The field count is known when videoParameters preceded this array;
    // either way the list is left without growth slack, which is otherwise
    // up to as much again for every field of a long capture
    if (videoParameters.numberOfSequentialFields > 0) {
        fields.reserve(videoParameters.numberOfSequentialFields);
    }

    while (reader.readElement()) {
        Field field;
        field.read(reader);
        fields.push_back(field);
    }
    fields.squeeze();

    reader.endArray();
}

// Write array of Fields to JSON
void TbcMetaData::writeFields(JsonWriter &writer) const
{
    writer.beginArray();

    for (const Field &field : fields) {
        writer.writeElement();
        field.write(writer);
    }

    writer.endArray();
}

// This method returns the videoParameters metadata
const TbcMetaData::VideoParameters &TbcMetaData::getVideoParameters() const
{
    if (!videoParameters.isValid) {
        throw std::runtime_error("VideoParameters not initialized - metadata file may not have been read successfully");
    }
    return videoParameters;
}

// This method sets the videoParameters metadata
void TbcMetaData::setVideoParameters(const TbcMetaData::VideoParameters &_videoParameters)
{
    videoParameters = _videoParameters;
    videoParameters.isValid = true;
}

// This method returns the pcmAudioParameters metadata
const TbcMetaData::PcmAudioParameters &TbcMetaData::getPcmAudioParameters() const
{
    if (!pcmAudioParameters.isValid) {
        throw std::runtime_error("PcmAudioParameters not initialized - metadata file may not have been read successfully");
    }
    return pcmAudioParameters;
}

// This method sets the pcmAudioParameters metadata
void TbcMetaData::setPcmAudioParameters(const TbcMetaData::PcmAudioParameters &_pcmAudioParameters)
{
    pcmAudioParameters = _pcmAudioParameters;
    pcmAudioParameters.isValid = true;
}

// Based on the video system selected, set default values for the members of
// VideoParameters that aren't obtained from the metadata.
void TbcMetaData::initialiseVideoSystemParameters()
{
    const VideoSystemDefaults &defaults = getSystemDefaults(videoParameters);
    videoParameters.fSC = defaults.fSC;
    // Preserve serialized line parameters when present, otherwise defaults will
    // be applied by processLineParameters().
    // Set default LineParameters
    TbcMetaData::LineParameters lineParameters;
    lineParameters.firstActiveFieldLine = videoParameters.firstActiveFieldLine;
    lineParameters.lastActiveFieldLine = videoParameters.lastActiveFieldLine;
    lineParameters.firstActiveFrameLine = videoParameters.firstActiveFrameLine;
    lineParameters.lastActiveFrameLine = videoParameters.lastActiveFrameLine;
    processLineParameters(lineParameters);
}

// Validate LineParameters and apply them to the VideoParameters
void TbcMetaData::processLineParameters(TbcMetaData::LineParameters &lineParameters)
{
    lineParameters.applyTo(videoParameters);
}

// Validate and apply to a set of VideoParameters
void TbcMetaData::LineParameters::applyTo(TbcMetaData::VideoParameters &videoParameters)
{
    const bool firstFieldLineExists = firstActiveFieldLine != -1;
    const bool lastFieldLineExists = lastActiveFieldLine != -1;
    const bool firstFrameLineExists = firstActiveFrameLine != -1;
    const bool lastFrameLineExists = lastActiveFrameLine != -1;

    const VideoSystemDefaults &defaults = getSystemDefaults(videoParameters);
    const qint32 minFirstFrameLine = defaults.minActiveFrameLine;
    const qint32 defaultFirstFieldLine = defaults.firstActiveFieldLine;
    const qint32 defaultLastFieldLine = defaults.lastActiveFieldLine;
    const qint32 defaultFirstFrameLine = defaults.firstActiveFrameLine;
    const qint32 defaultLastFrameLine = defaults.lastActiveFrameLine;

    // Validate and potentially fix the first active field line.
    if (firstActiveFieldLine < 1 || firstActiveFieldLine > defaultLastFieldLine) {
        if (firstFieldLineExists) {
            qInfo().nospace() << "Specified first active field line " << firstActiveFieldLine << " out of bounds (1 to "
                              << defaultLastFieldLine << "), resetting to default (" << defaultFirstFieldLine << ").";
        }
        firstActiveFieldLine = defaultFirstFieldLine;
    }

    // Validate and potentially fix the last active field line.
    if (lastActiveFieldLine < 1 || lastActiveFieldLine > defaultLastFieldLine) {
        if (lastFieldLineExists) {
            qInfo().nospace() << "Specified last active field line " << lastActiveFieldLine << " out of bounds (1 to "
                              << defaultLastFieldLine << "), resetting to default (" << defaultLastFieldLine << ").";
        }
        lastActiveFieldLine = defaultLastFieldLine;
    }

    // Range-check the first and last active field lines.
    if (firstActiveFieldLine > lastActiveFieldLine) {
       qInfo().nospace() << "Specified last active field line " << lastActiveFieldLine << " is before specified first active field line"
                         << firstActiveFieldLine << ", resetting to defaults (" << defaultFirstFieldLine << "-" << defaultLastFieldLine << ").";
        firstActiveFieldLine = defaultFirstFieldLine;
        lastActiveFieldLine = defaultLastFieldLine;
    }

    // Validate and potentially fix the first active frame line.
    if (firstActiveFrameLine < minFirstFrameLine || firstActiveFrameLine > defaultLastFrameLine) {
        if (firstFrameLineExists) {
            qInfo().nospace() << "Specified first active frame line " << firstActiveFrameLine << " out of bounds (" << minFirstFrameLine << " to "
                              << defaultLastFrameLine << "), resetting to default (" << defaultFirstFrameLine << ").";
        }
        firstActiveFrameLine = defaultFirstFrameLine;
    }

    // Validate and potentially fix the last active frame line.
    if (lastActiveFrameLine < minFirstFrameLine || lastActiveFrameLine > defaultLastFrameLine) {
        if (lastFrameLineExists) {
            qInfo().nospace() << "Specified last active frame line " << lastActiveFrameLine << " out of bounds (" << minFirstFrameLine << " to "
                              << defaultLastFrameLine << "), resetting to default (" << defaultLastFrameLine << ").";
        }
        lastActiveFrameLine = defaultLastFrameLine;
    }

    // Range-check the first and last active frame lines.
    if (firstActiveFrameLine > lastActiveFrameLine) {
        qInfo().nospace() << "Specified last active frame line " << lastActiveFrameLine << " is before specified first active frame line"
                          << firstActiveFrameLine << ", resetting to defaults (" << defaultFirstFrameLine << "-" << defaultLastFrameLine << ").";
        firstActiveFrameLine = defaultFirstFrameLine;
        lastActiveFrameLine = defaultLastFrameLine;
    }

    // Store the new values back into videoParameters
    videoParameters.firstActiveFieldLine = firstActiveFieldLine;
    videoParameters.lastActiveFieldLine = lastActiveFieldLine;
    videoParameters.firstActiveFrameLine = firstActiveFrameLine;
    videoParameters.lastActiveFrameLine = lastActiveFrameLine;
}

// This method gets the metadata for the specified sequential field number (indexed from 1 (not 0!))
const TbcMetaData::Field &TbcMetaData::getField(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getField(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber];
}

// This method gets the VITS metrics metadata for the specified sequential field number
const TbcMetaData::VitsMetrics &TbcMetaData::getFieldVitsMetrics(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldVitsMetrics(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].vitsMetrics;
}

// This method gets the VBI metadata for the specified sequential field number
const TbcMetaData::Vbi &TbcMetaData::getFieldVbi(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldVbi(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].vbi;
}

// This method gets the NTSC metadata for the specified sequential field number
const TbcMetaData::Ntsc &TbcMetaData::getFieldNtsc(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldNtsc(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].ntsc;
}

// This method gets the VITC metadata for the specified sequential field number
const TbcMetaData::Vitc &TbcMetaData::getFieldVitc(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldVitc(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].vitc;
}

// This method gets the Closed Caption metadata for the specified sequential field number
const TbcMetaData::ClosedCaption &TbcMetaData::getFieldClosedCaption(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldClosedCaption(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].closedCaption;
}

// This method gets the drop-out metadata for the specified sequential field number
const DropOuts &TbcMetaData::getFieldDropOuts(qint32 sequentialFieldNumber) const
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldDropOuts(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    return fields[fieldNumber].dropOuts;
}

// This method sets the field metadata for a field
void TbcMetaData::updateField(const TbcMetaData::Field &field, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldVitsMetrics(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber] = field;
}

// This method sets the field VBI metadata for a field
void TbcMetaData::updateFieldVitsMetrics(const TbcMetaData::VitsMetrics &vitsMetrics, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldVitsMetrics(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].vitsMetrics = vitsMetrics;
}

// This method sets the field VBI metadata for a field
void TbcMetaData::updateFieldVbi(const TbcMetaData::Vbi &vbi, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldVbi(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].vbi = vbi;
}

// This method sets the field NTSC metadata for a field
void TbcMetaData::updateFieldNtsc(const TbcMetaData::Ntsc &ntsc, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldNtsc(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].ntsc = ntsc;
}

// This method sets the VITC metadata for a field
void TbcMetaData::updateFieldVitc(const TbcMetaData::Vitc &vitc, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldVitc(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].vitc = vitc;
}

// This method sets the Closed Caption metadata for a field
void TbcMetaData::updateFieldClosedCaption(const TbcMetaData::ClosedCaption &closedCaption, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldClosedCaption(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].closedCaption = closedCaption;
}

// This method sets the field dropout metadata for a field
void TbcMetaData::updateFieldDropOuts(const DropOuts &dropOuts, qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::updateFieldDropOuts(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].dropOuts = dropOuts;
}

// This method clears the field dropout metadata for a field
void TbcMetaData::clearFieldDropOuts(qint32 sequentialFieldNumber)
{
    qint32 fieldNumber = sequentialFieldNumber - 1;
    if (fieldNumber < 0 || fieldNumber >= getNumberOfFields()) {
        qCritical() << "TbcMetaData::clearFieldDropOuts(): Requested field number" << sequentialFieldNumber << "out of bounds!";
    }

    fields[fieldNumber].dropOuts.clear();
}

// This method appends a new field to the existing metadata
void TbcMetaData::appendField(const TbcMetaData::Field &field)
{
    // Ensure sequential numbering stays contiguous when writing out
    TbcMetaData::Field fieldCopy = field;
    fieldCopy.seqNo = fields.size() + 1;
    fields.append(fieldCopy);

    videoParameters.numberOfSequentialFields = fields.size();
}

// Method to get the available number of fields (according to the metadata)
qint32 TbcMetaData::getNumberOfFields() const
{
    return fields.size();
}

// Method to set the available number of fields
// XXX This is unnecessary given appendField
void TbcMetaData::setNumberOfFields(qint32 numberOfFields)
{
    videoParameters.numberOfSequentialFields = numberOfFields;
}

// A note about fields, frames and still-frames:
//
// There is a lot of confusing terminology around fields and the order in which
// they should be combined to make a 'frame'.  Basically, (taking NTSC as an example)
// a frame consists of frame lines numbered from 1 to 525.  A frame is made from two
// fields, one field contains field lines 1 to 262.5 and another 263 to 525 (although
// for convenence the 'half-lines' are usually treated as one full line and ignored
// so both fields contain a total of 263 lines of which 1 is ignored).
//
// When a frame is created, the field containing field lines 1-263 is interlaced
// with the field containing 263-525 creating a frame with field lines 1, 263, 2, 264
// and so on.  This 'frame' is then considered to contain frame lines 1-525.
//
// The field containing the first line of the frame is called the 'first field' and
// the field containing the second line of the frame is called the 'second field'.
//
// However, other names exist:
//
// Even/Odd - where the 'odd' field contains the odd line numbers 1, 3, 5, etc. This is
// the same as the 'first' field so odd = first and even = second.
//
// Upper/lower - where the 'upper' field contains the upper-part of each combination.
// This is the same as the first field so upper = first and lower = second.
//
// With a standard TV, as long as one field is first and the other is second, the only
// thing a TV requires is that the sequence of fields is constant.  They are simply
// displayed one set of fields after another to form a frame which is part of a
// moving image.
//
// This is an issue for 'still-frames' as, if the video sequence consists of
// still images (rather than motion), pausing at any given point can result in a
// frame containing a first field from one image and a second field from another
// as there is no concept of 'frame' in the video (just a sequence of first and
// second fields).
//
// Since digital formats are frame based (not field) this is an issue, as there
// is no way (from the video data) to tell how to combine fields into a
// still-frame (rather than just 'a frame').  The LaserDisc mastering could be
// in the order first field/second field = still-frame or second field/first field
// = still frame.
//
// This is why the following methods use the "isFirstFieldFirst" flag (which is
// a little confusing in itself).
//
// There are two ways to determine the 'isFirstFieldFirst'.  The first method is by
// user observation (it's pretty clear on a still-frame when it is wrong), the other
// (used by LaserDisc players) is to look for a CAV picture number in the VBI data
// of the field.  The IEC specification states that the picture number should only be
// in the first field of a frame. (Note: CLV discs don't really have to follow this
// as there are no 'still-frames' allowed by the original format).
//
// This gets even more confusing for NTSC discs using pull-down, where the sequence
// of fields making up the frames isn't even, so some field-pairs aren't considered
// to contain the first field of a still-frame (and when pausing the LaserDisc
// player will never use certain fields to render the still-frame).  Wikipedia is
// your friend if you want to learn more about it.
//
// Determining the correct setting of 'isFirstFieldFirst' is therefore outside of
// the shared-library scope.

// Method to get the available number of still-frames
qint32 TbcMetaData::getNumberOfFrames() const
{
    qint32 frameOffset = 0;

    // If the first field in the TBC input isn't the expected first field,
    // skip it when counting the number of still-frames
    if (isFirstFieldFirst) {
        // Expecting first field first
        if (!getField(1).isFirstField) frameOffset = 1;
    } else {
        // Expecting second field first
        if (getField(1).isFirstField) frameOffset = 1;
    }

    return (getNumberOfFields() / 2) - frameOffset;
}

// Method to get the first and second field numbers based on the frame number
// If field = 1 return the firstField, otherwise return second field
qint32 TbcMetaData::getFieldNumber(qint32 frameNumber, qint32 field) const
{
    qint32 firstFieldNumber = 0;
    qint32 secondFieldNumber = 0;

    // Verify the frame number
    if (frameNumber < 1) {
        qCritical() << "Invalid frame number, cannot determine fields";
        return -1;
    }

    // Calculate the first and last fields based on the position in the TBC
    if (isFirstFieldFirst) {
        // Expecting TBC file to provide still-frames as first field / second field
        firstFieldNumber = (frameNumber * 2) - 1;
        secondFieldNumber = firstFieldNumber + 1;
    } else {
        // Expecting TBC file to provide still-frames as second field / first field
        secondFieldNumber = (frameNumber * 2) - 1;
        firstFieldNumber = secondFieldNumber + 1;
    }

    // If the field number pointed to by firstFieldNumber doesn't have
    // isFirstField set, move forward field by field until the current
    // field does
    while (!getField(firstFieldNumber).isFirstField) {
        firstFieldNumber++;
        secondFieldNumber++;

        // Give up if we reach the end of the available fields
        if (firstFieldNumber > getNumberOfFields() || secondFieldNumber > getNumberOfFields()) {
            qCritical() << "Attempting to get field number failed - no isFirstField in metadata before end of file";
            firstFieldNumber = -1;
            secondFieldNumber = -1;
            break;
        }
    }

    // Range check the first field number
    if (firstFieldNumber > getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldNumber(): First field number exceed the available number of fields!";
        firstFieldNumber = -1;
        secondFieldNumber = -1;
    }

    // Range check the second field number
    if (secondFieldNumber > getNumberOfFields()) {
        qCritical() << "TbcMetaData::getFieldNumber(): Second field number exceed the available number of fields!";
        firstFieldNumber = -1;
        secondFieldNumber = -1;
    }

    // Test for a buggy TBC file...
    if (getField(secondFieldNumber).isFirstField) {
        qCritical() << "TbcMetaData::getFieldNumber(): Both of the determined fields have isFirstField set - the TBC source video is probably broken...";
    }

    if (field == 1) return firstFieldNumber; else return secondFieldNumber;
}

// Method to get the first field number based on the frame number
qint32 TbcMetaData::getFirstFieldNumber(qint32 frameNumber) const
{
    return getFieldNumber(frameNumber, 1);
}

// Method to get the second field number based on the frame number
qint32 TbcMetaData::getSecondFieldNumber(qint32 frameNumber) const
{
    return getFieldNumber(frameNumber, 2);
}

// Method to set the isFirstFieldFirst flag
void TbcMetaData::setIsFirstFieldFirst(bool flag)
{
    isFirstFieldFirst = flag;
}

// Method to get the isFirstFieldFirst flag
bool TbcMetaData::getIsFirstFieldFirst() const
{
    return isFirstFieldFirst;
}

// Method to convert a CLV time code into an equivalent frame number (to make
// processing the timecodes easier)
qint32 TbcMetaData::convertClvTimecodeToFrameNumber(TbcMetaData::ClvTimecode clvTimeCode)
{
    // Calculate the frame number
    qint32 frameNumber = 0;
    VideoParameters videoParameters = getVideoParameters();

    // Check for invalid CLV timecode
    if (clvTimeCode.hours == -1 || clvTimeCode.minutes == -1 || clvTimeCode.seconds == -1 || clvTimeCode.pictureNumber == -1) {
        return -1;
    }

    if (clvTimeCode.hours != -1) {
        if (videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM) frameNumber += clvTimeCode.hours * 3600 * 25;
        else frameNumber += clvTimeCode.hours * 3600 * 30;
    }

    if (clvTimeCode.minutes != -1) {
        if (videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM) frameNumber += clvTimeCode.minutes * 60 * 25;
        else frameNumber += clvTimeCode.minutes * 60 * 30;
    }

    if (clvTimeCode.seconds != -1) {
        if (videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM) frameNumber += clvTimeCode.seconds * 25;
        else frameNumber += clvTimeCode.seconds * 30;
    }

    if (clvTimeCode.pictureNumber != -1) {
        frameNumber += clvTimeCode.pictureNumber;
    }

    return frameNumber;
}

// Method to convert a frame number into an equivalent CLV timecode
TbcMetaData::ClvTimecode TbcMetaData::convertFrameNumberToClvTimecode(qint32 frameNumber)
{
    ClvTimecode clvTimecode;

    clvTimecode.hours = 0;
    clvTimecode.minutes = 0;
    clvTimecode.seconds = 0;
    clvTimecode.pictureNumber = 0;

    if (getVideoParameters().system == PAL || getVideoParameters().system == SECAM || getVideoParameters().system == MESECAM) {
        clvTimecode.hours = frameNumber / (3600 * 25);
        frameNumber -= clvTimecode.hours * (3600 * 25);

        clvTimecode.minutes = frameNumber / (60 * 25);
        frameNumber -= clvTimecode.minutes * (60 * 25);

        clvTimecode.seconds = frameNumber / 25;
        frameNumber -= clvTimecode.seconds * 25;

        clvTimecode.pictureNumber = frameNumber;
    } else {
        clvTimecode.hours = frameNumber / (3600 * 30);
        frameNumber -= clvTimecode.hours * (3600 * 30);

        clvTimecode.minutes = frameNumber / (60 * 30);
        frameNumber -= clvTimecode.minutes * (60 * 30);

        clvTimecode.seconds = frameNumber / 30;
        frameNumber -= clvTimecode.seconds * 30;

        clvTimecode.pictureNumber = frameNumber;
    }

    return clvTimecode;
}

// Method to return a description string for the current video format
QString TbcMetaData::getVideoSystemDescription() const
{
    return getSystemDefaults(videoParameters).name;
}

// Private method to generate a map of the PCM audio data (used by the sourceAudio library)
// Note: That the map unit is "stereo sample pairs"; so each unit represents 2 16-bit samples
// for a total of 4 bytes per unit.
void TbcMetaData::generatePcmAudioMap()
{
    pcmAudioFieldStartSampleMap.clear();
    pcmAudioFieldLengthMap.clear();

    tbcDebugStream() << "TbcMetaData::generatePcmAudioMap(): Generating PCM audio map...";

    // Get the number of fields and resize the maps
    qint32 numberOfFields = getVideoParameters().numberOfSequentialFields;
    pcmAudioFieldStartSampleMap.resize(numberOfFields + 1);
    pcmAudioFieldLengthMap.resize(numberOfFields + 1);

    for (qint32 fieldNo = 0; fieldNo < numberOfFields; fieldNo++) {
        // Each audio sample is 16 bit - and there are 2 samples per stereo pair
        pcmAudioFieldLengthMap[fieldNo] = static_cast<qint32>(getField(fieldNo+1).audioSamples);

        if (fieldNo == 0) {
            // First field starts at 0 units
            pcmAudioFieldStartSampleMap[fieldNo] = 0;
        } else {
            // Every following field's start position is the start+length of the previous
            pcmAudioFieldStartSampleMap[fieldNo] = pcmAudioFieldStartSampleMap[fieldNo - 1] + pcmAudioFieldLengthMap[fieldNo - 1];
        }
    }
}

// Method to get the start sample location of the specified sequential field number
qint32 TbcMetaData::getFieldPcmAudioStart(qint32 sequentialFieldNumber) const
{
    if (pcmAudioFieldStartSampleMap.size() < sequentialFieldNumber) return -1;
    // Field numbers are 1 indexed, but our map is 0 indexed
    return pcmAudioFieldStartSampleMap[sequentialFieldNumber - 1];
}

// Method to get the sample length of the specified sequential field number
qint32 TbcMetaData::getFieldPcmAudioLength(qint32 sequentialFieldNumber) const
{
    if (pcmAudioFieldLengthMap.size() < sequentialFieldNumber) return -1;
    // Field numbers are 1 indexed, but our map is 0 indexed
    return pcmAudioFieldLengthMap[sequentialFieldNumber - 1];
}
