/******************************************************************************
 * picturescan.h
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef PICTURESCAN_H
#define PICTURESCAN_H

#include <atomic>
#include <memory>
#include <QObject>
#include <QString>
#include <QVector>

#include "pictureanalysis.h"

class QThread;

// Measures the frames of a TBC file in a thread of its own (with its own file
// handle, so playback is not disturbed) and analyses them.
//
// It reads one field of a frame in every |stride| first, then every frame
// around each boundary the analysis found, so a long capture takes a small
// part of a full read. Measures are kept: a later start() with other options
// reads only what is still missing.
class PictureScan : public QObject
{
    Q_OBJECT

public:
    struct Source {
        QString filename;  // the (luma) TBC file
        PictureAnalysis::FieldGeometry geometry;
        QVector<qint32> firstFields;  // field number of each frame's first field, [frame - 1]
    };

    explicit PictureScan(QObject *parent = nullptr);
    ~PictureScan() override;

    // A new source (or none): stops a running scan and forgets the measures
    void setSource(const Source &source);
    bool hasSource() const;
    qint32 stride() const;

    void start(const PictureAnalysis::Options &options);
    void cancel();
    bool isRunning() const { return thread != nullptr; }

    // Of the last scan that completed
    const QVector<PictureAnalysis::Sample> &samples() const { return measuredSamples; }
    const PictureAnalysis::Result &result() const { return lastResult; }
    // Whether result() answers |options| in full
    bool hasResultFor(const PictureAnalysis::Options &options) const;

signals:
    void progress(int done, int total);
    // completed: false when cancelled or the file could not be read
    void finished(bool completed);

private:
    struct Shared {
        std::atomic<bool> cancel{false};
    };

    Source source;
    QVector<PictureAnalysis::Sample> measuredSamples;
    PictureAnalysis::Result lastResult;
    PictureAnalysis::Options lastOptions;
    bool resultValid = false;

    QThread *thread = nullptr;
    std::shared_ptr<Shared> shared;
    quint64 generation = 0;

    void stopThread();
};

#endif // PICTURESCAN_H
