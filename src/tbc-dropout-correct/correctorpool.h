/************************************************************************

    correctorpool.h

    tbc-dropout-correct - Dropout correction for ld-decode
    Copyright (C) 2018-2020 Simon Inns
    Copyright (C) 2019-2020 Adam Sampson

    This file is part of tbc-tools.

    tbc-dropout-correct is free software: you can redistribute it and/or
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

#ifndef CORRECTORPOOL_H
#define CORRECTORPOOL_H

#include <QObject>
#include <QAtomicInt>
#include <QElapsedTimer>
#include <QMutex>
#include <QThread>

#include "sourcevideo.h"
#include "tbcmetadata.h"
#include "dropoutcorrect.h"

class CorrectorPool : public QObject
{
    Q_OBJECT
public:
    explicit CorrectorPool(QString _outputFilename, QString _outputJsonFilename,
                           qint32 _maxThreads, QVector<TbcMetaData *> &_metaData, QVector<SourceVideo *> &_sourceVideos,
                           bool _reverse, bool _intraField, bool _overCorrect, bool _chromaOnly, QObject *parent = nullptr);

    bool process();
    bool isChromaOnly() const { return chromaOnly; }
    // Process frames [startFrame, startFrame + length) only (length -1 = to the end)
    void setFrameRange(qint32 _startFrame, qint32 _length);

    // Member functions used by worker threads
    bool getInputFrame(qint32& frameNumber,
                       QVector<qint32> &firstFieldNumber, QVector<SourceVideo::Data> &firstFieldVideoData, QVector<TbcMetaData::Field> &firstFieldMetadata,
                       QVector<qint32> &secondFieldNumber, QVector<SourceVideo::Data> &secondFieldVideoData, QVector<TbcMetaData::Field> &secondFieldMetadata,
                       QVector<TbcMetaData::VideoParameters> &videoParameters,
                       bool& _reverse, bool& _intraField, bool& _overCorrect, QVector<qint32> &availableSourcesForFrame, QVector<double> &sourceFrameQuality);

    bool setOutputFrame(qint32 frameNumber,
                        SourceVideo::Data firstTargetFieldData, SourceVideo::Data secondTargetFieldData,
                        qint32 firstFieldSeqNo, qint32 secondFieldSeqNo,
                        qint32 sameSourceReplacement, qint32 multiSourceReplacement, qint32 multiSourceCorrection, qint32 totalReplacementDistance);

    // Reporting methods
    qint32 getSameSourceConcealmentTotal();
    qint32 getMultiSourceConcealmentTotal();
    qint32 getMultiSourceCorrectionTotal();

private:
    QString outputFilename;
    QString outputMetadataFilename;
    qint32 maxThreads;
    bool reverse;
    bool intraField;
    bool overCorrect;
    const bool chromaOnly;
    QElapsedTimer totalTimer;

    // Atomic abort flag shared by worker threads; workers watch this, and shut
    // down as soon as possible if it becomes true
    QAtomicInt abort;

    // Input stream information (all guarded by inputMutex while threads are running)
    QMutex inputMutex;
    qint32 inputFrameNumber;
    qint32 lastFrameNumber;
    qint32 rangeStartFrame = 1;
    qint32 rangeLength = -1;
    QVector<TbcMetaData *> &metaData;
    QVector<SourceVideo *> &sourceVideos;

    // Output stream information (all guarded by outputMutex while threads are running)
    QMutex outputMutex;

    struct OutputFrame {
        SourceVideo::Data firstTargetFieldData;
        SourceVideo::Data secondTargetFieldData;
        qint32 firstFieldSeqNo;
        qint32 secondFieldSeqNo;

        // Statistics
        qint32 sameSourceConcealment;
        qint32 multiSourceConcealment;
        qint32 multiSourceCorrection;
        qint32 totalReplacementDistance;
    };

    qint32 outputFrameNumber;
    QMap<qint32, OutputFrame> pendingOutputFrames;
    QFile targetVideo;

    // Local source information
    QVector<bool> sourceDiscTypeCav;
    QVector<qint32> sourceMinimumVbiFrame;
    QVector<qint32> sourceMaximumVbiFrame;

    // Reporting information
    qint32 sameSourceConcealmentTotal;
    qint32 multiSourceConcealmentTotal;
    qint32 multiSourceCorrectionTotal;

    bool setMinAndMaxVbiFrames();
    qint32 convertSequentialFrameNumberToVbi(qint32 sequentialFrameNumber, qint32 sourceNumber);
    qint32 convertVbiFrameNumberToSequential(qint32 vbiFrameNumber, qint32 sourceNumber);
    QVector<qint32> getAvailableSourcesForFrame(qint32 vbiFrameNumber);
    bool writeOutputField(const SourceVideo::Data &fieldData);
};

#endif // CORRECTORPOOL_H
