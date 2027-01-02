/******************************************************************************
 * tbcmetadata.h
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

#ifndef TBCMETADATA_H
#define TBCMETADATA_H

#include <QString>
#include <QVector>
#include <QTemporaryFile>
#include <QDebug>
#include <array>

#include "dropouts.h"

class SqliteReader;
class SqliteWriter;
class JsonReader;
class JsonWriter;

// The video system (combination of a line standard and a colour standard)
// Note: If you update this, be sure to update VIDEO_SYSTEM_DEFAULTS also
enum VideoSystem {
    PAL = 0,    // 625-line PAL
    NTSC,       // 525-line NTSC
    PAL_M,      // 525-line PAL
    SECAM,      // 625-line SECAM (FM chroma)
    MESECAM,    // 625-line MESECAM (FM chroma, VHS-style) — same decode as SECAM
};

bool parseVideoSystemName(QString name, VideoSystem &system);

class TbcMetaData
{

public:
    // VBI Metadata definition
    struct Vbi {
        bool inUse = false;
        std::array<qint32, 3> vbiData { 0, 0, 0 };

        void read(SqliteReader &reader, int captureId, int fieldId);
        void write(SqliteWriter &writer, int captureId, int fieldId) const;
        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // Video metadata definition
    struct VideoParameters {
        // -- Members stored in the metadata --

        qint32 numberOfSequentialFields = -1;

        VideoSystem system = NTSC;
        bool isSubcarrierLocked = false;
        bool isWidescreen = false;
        // Each field is a whole picture (240p/288p progressive video), not
        // one half of an interlaced frame: videoParameters.scanType
        // "progressive". Metadata without scanType is interlaced.
        bool isProgressive = false;

        qint32 colourBurstStart = -1;
        qint32 colourBurstEnd = -1;
        qint32 activeVideoStart = -1;
        qint32 activeVideoEnd = -1;

        qint32 white16bIre = -1;
        qint32 black16bIre = -1;
        qint32 blanking16bIre = -1;

        qint32 fieldWidth = -1;
        qint32 fieldHeight = -1;
        double sampleRate = -1.0;

        bool isMapped = false;
        QString tapeFormat = "";
        QString chromaDecoder = "";
        double chromaGain = -1.0;
        double chromaPhase = -1.0;
        double lumaNR = -1.0;
        qint32 ntscAdaptive = -1;
        double ntscAdaptThreshold = -1.0;
        double ntscChromaWeight = -1.0;
        qint32 ntscPhaseCompensation = -1;
        double palTransformThreshold = -1.0;

        QString gitBranch;
        QString gitCommit;
        qint32 userEditInSelection = -1;
        qint32 userEditOutSelection = -1;
        qint32 userMarkerSelection = -1;
        QString userMarkerComment;
        QString userMarkersJson;
        // Export segments (JSON array of {start, end[, framing]}), see tbc-video-export
        QString userSegmentsJson;

        // -- Members set by the library --

        // Colour subcarrier frequency in Hz
        double fSC = -1.0;

        // The range of active lines within a frame.
        // This is the same information represented in two different ways, for
        // field- and frame-based processing respectively; the field range
        // should cover the active lines in both fields of a frame.
        // These are half-open ranges, where lines are numbered sequentially
        // from 1 within each field or interlaced frame.
        qint32 firstActiveFieldLine = -1;
        qint32 lastActiveFieldLine = -1;
        qint32 firstActiveFrameLine = -1;
        qint32 lastActiveFrameLine = -1;

        // Flags if our data has been initialized yet
        bool isValid = false;

        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;

        // True for tape captures. vhs-decode records the tape format (VHS,
        // U-matic, ...); ld-decode leaves it empty for LaserDisc.
        bool isTapeSource() const {
            const QString format = tapeFormat.trimmed().toLower();
            return !format.isEmpty() && format != QLatin1String("ld") && format != QLatin1String("laserdisc")
                   && format != QLatin1String("laser disc");
        }
    };

    // Specification for customising the range of active lines in VideoParameters.
    // -1 for any of these means to use the default for the standard.
    struct LineParameters {
        qint32 firstActiveFieldLine = -1;
        qint32 lastActiveFieldLine = -1;
        qint32 firstActiveFrameLine = -1;
        qint32 lastActiveFrameLine = -1;

        void applyTo(VideoParameters &videoParameters);
    };

    // VITS metrics metadata definition
    struct VitsMetrics {
        bool inUse = false;
        double wSNR = 0.0;
        double bPSNR = 0.0;

        void read(SqliteReader &reader, int captureId, int fieldId);
        void write(SqliteWriter &writer, int captureId, int fieldId) const;
        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // NTSC Specific metadata definition
    struct ClosedCaption;
    struct Ntsc {
        bool inUse = false;
        bool isFmCodeDataValid = false;
        qint32 fmCodeData = 0;
        bool fieldFlag = false;
        bool isVideoIdDataValid = false;
        qint32 videoIdData = 0;
        bool whiteFlag = false;

        void read(SqliteReader &reader, int captureId, int fieldId, ClosedCaption &closedCaption);
        void read(JsonReader &reader, ClosedCaption &closedCaption);
        void write(JsonWriter &writer) const;
    };

    // VITC timecode definition
    struct Vitc {
        bool inUse = false;

        // Just the VITC data, without the sync bits or CRC.
        // vitcData[0]'s LSB is bit 2; vitcData[7]'s MSB is bit 79.
        std::array<qint32, 8> vitcData;

        void read(SqliteReader &reader, int captureId, int fieldId);
        void write(SqliteWriter &writer, int captureId, int fieldId) const;
        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // Closed Caption definition
    struct ClosedCaption {
        bool inUse = false;

        qint32 data0 = -1;
        qint32 data1 = -1;

        void read(SqliteReader &reader, int captureId, int fieldId);
        void write(SqliteWriter &writer, int captureId, int fieldId) const;
        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // PCM sound metadata definition
    struct PcmAudioParameters {
        double sampleRate = -1.0;
        bool isLittleEndian = false;
        bool isSigned = false;
        qint32 bits = -1;

        // Flags if our data has been initialized yet
        bool isValid = false;

        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // Field metadata definition
    struct Field {
        qint32 seqNo = 0;   // Note: This is the unique primary-key
        bool isFirstField = false;
        qint32 syncConf = 0;
        double medianBurstIRE = 0.0;
        qint32 fieldPhaseID = -1;
        qint32 audioSamples = -1;

        VitsMetrics vitsMetrics;
        Vbi vbi;
        Ntsc ntsc;
        Vitc vitc;
        ClosedCaption closedCaption;
        DropOuts dropOuts;
        bool pad = false;
        // SECAM: true when this field's first active line carries D'R (the R-Y
        // line). Used by the pre-demodulated Dr/Db SECAM decoder (see
        // secampredemoddecoder.h) for line identity, since that path has no FM
        // rest carrier to auto-detect it from. Round-tripped with the rest of
        // the field metadata; harmless (unused) for non-SECAM sources.
        bool secamFirstLineIsRed = false;

        double diskLoc = -1;
        qint64 fileLoc = -1;
        qint32 decodeFaults = -1;
        qint32 efmTValues = -1;

        void write(SqliteWriter &writer, int captureId) const;
        void read(JsonReader &reader);
        void write(JsonWriter &writer) const;
    };

    // CLV timecode (used by frame number conversion methods)
    struct ClvTimecode {
        qint32 hours;
        qint32 minutes;
        qint32 seconds;
        qint32 pictureNumber;
    };

    TbcMetaData();

    // Prevent copying or assignment
    TbcMetaData(const TbcMetaData &) = delete;
    TbcMetaData& operator=(const TbcMetaData &) = delete;

    void clear();
    bool read(QString fileName);
    bool write(QString fileName) const;
    void readFields(JsonReader &reader);
    void writeFields(JsonWriter &writer) const;
    void readFields(SqliteReader &reader, int captureId);
    void writeFields(SqliteWriter &writer, int captureId) const;

    const VideoParameters &getVideoParameters() const;
    void setVideoParameters(const VideoParameters &videoParameters);

    const PcmAudioParameters &getPcmAudioParameters() const;
    // False when the metadata has no PCM audio (a CVBS file, whose audio is a
    // separate WAV): getPcmAudioParameters() then throws
    bool hasPcmAudioParameters() const { return pcmAudioParameters.isValid; }
    void setPcmAudioParameters(const PcmAudioParameters &pcmAudioParam);

    // Handle line parameters
    void processLineParameters(TbcMetaData::LineParameters &_lineParameters);

    // Get field metadata
    const Field &getField(qint32 sequentialFieldNumber) const;
    const VitsMetrics &getFieldVitsMetrics(qint32 sequentialFieldNumber) const;
    const Vbi &getFieldVbi(qint32 sequentialFieldNumber) const;
    const Ntsc &getFieldNtsc(qint32 sequentialFieldNumber) const;
    const Vitc &getFieldVitc(qint32 sequentialFieldNumber) const;
    const ClosedCaption &getFieldClosedCaption(qint32 sequentialFieldNumber) const;
    const DropOuts &getFieldDropOuts(qint32 sequentialFieldNumber) const;

    // Set field metadata
    void updateField(const Field &field, qint32 sequentialFieldNumber);
    void updateFieldVitsMetrics(const TbcMetaData::VitsMetrics &vitsMetrics, qint32 sequentialFieldNumber);
    void updateFieldVbi(const TbcMetaData::Vbi &vbi, qint32 sequentialFieldNumber);
    void updateFieldNtsc(const TbcMetaData::Ntsc &ntsc, qint32 sequentialFieldNumber);
    void updateFieldVitc(const TbcMetaData::Vitc &vitc, qint32 sequentialFieldNumber);
    void updateFieldClosedCaption(const TbcMetaData::ClosedCaption &closedCaption, qint32 sequentialFieldNumber);
    void updateFieldDropOuts(const DropOuts &dropOuts, qint32 sequentialFieldNumber);
    void clearFieldDropOuts(qint32 sequentialFieldNumber);

    void appendField(const Field &field);

    void setNumberOfFields(qint32 numberOfFields);
    qint32 getNumberOfFields() const;
    qint32 getNumberOfFrames() const;
    qint32 getFirstFieldNumber(qint32 frameNumber) const;
    qint32 getSecondFieldNumber(qint32 frameNumber) const;

    void setIsFirstFieldFirst(bool flag);
    bool getIsFirstFieldFirst() const;

    qint32 convertClvTimecodeToFrameNumber(TbcMetaData::ClvTimecode clvTimeCode);
    TbcMetaData::ClvTimecode convertFrameNumberToClvTimecode(qint32 clvFrameNumber);

    // PCM Analogue audio helper methods
    qint32 getFieldPcmAudioStart(qint32 sequentialFieldNumber) const;
    qint32 getFieldPcmAudioLength(qint32 sequentialFieldNumber) const;

    // Video system helper methods
    QString getVideoSystemDescription() const;

private:
    bool isFirstFieldFirst;
    VideoParameters videoParameters;
    PcmAudioParameters pcmAudioParameters;
    QVector<Field> fields;
    QVector<qint32> pcmAudioFieldStartSampleMap;
    QVector<qint32> pcmAudioFieldLengthMap;

    void initialiseVideoSystemParameters();
    qint32 getFieldNumber(qint32 frameNumber, qint32 field) const;
    void generatePcmAudioMap();
    // The metadata of a CVBS file (<base>.meta, see cvbsfile.h)
    bool readCvbs(const QString &fileName);
};

#endif // TBCMETADATA_H
