/******************************************************************************
 * picturescan.cpp
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "picturescan.h"

#include <QElapsedTimer>
#include <QFile>
#include <QMap>
#include <QThread>

#include "sourcevideo.h"

using PictureAnalysis::FrameMeasure;
using PictureAnalysis::Options;
using PictureAnalysis::Result;
using PictureAnalysis::Sample;
using PictureAnalysis::Scope;

PictureScan::PictureScan(QObject *parent) : QObject(parent)
{
}

PictureScan::~PictureScan()
{
    stopThread();
}

void PictureScan::stopThread()
{
    if (thread == nullptr) return;
    shared->cancel = true;
    thread->wait();
    // Its queued result, if any, is from an older generation and is dropped
    ++generation;
    thread->deleteLater();
    thread = nullptr;
}

void PictureScan::setSource(const Source &newSource)
{
    stopThread();
    source = newSource;
    measuredSamples.clear();
    lastResult = Result();
    lastWholeResult = Result();
    wholeResultValid = false;
}

bool PictureScan::hasSource() const
{
    return !source.filename.isEmpty() && !source.firstFields.isEmpty() && source.geometry.isValid();
}

// One measure a second on a long capture; every frame of a short one.
// TBC_ANALYSE_DETECT_STRIDE sets it, to test the coarse pass on a short file.
qint32 PictureScan::stride() const
{
    bool ok = false;
    const int forced = qEnvironmentVariableIntValue("TBC_ANALYSE_DETECT_STRIDE", &ok);
    if (ok && forced >= 1) return forced;
    return qBound(1, static_cast<qint32>(source.firstFields.size() / 400), 25);
}

bool PictureScan::hasWholeResultFor(const Options &options) const
{
    return wholeResultValid && lastWholeOptions.minimumShift == options.minimumShift
           && lastWholeOptions.blackIsContent == options.blackIsContent
           && lastWholeOptions.minimumRunFrames == options.minimumRunFrames;
}

void PictureScan::cancel()
{
    if (thread != nullptr) shared->cancel = true;
}

void PictureScan::start(const Options &options, Scope scope)
{
    if (thread != nullptr || !hasSource()) return;

    shared = std::make_shared<Shared>();
    const quint64 scanGeneration = ++generation;
    const std::shared_ptr<Shared> state = shared;
    const Source scanSource = source;
    const QVector<Sample> known = measuredSamples;
    const qint32 scanStride = stride();

    thread = QThread::create([this, state, scanGeneration, scanSource, known, scanStride, options, scope]() {
        const PictureAnalysis::FieldGeometry &geometry = scanSource.geometry;
        const qint32 frames = static_cast<qint32>(scanSource.firstFields.size());
        const qint32 fieldLength = geometry.fieldWidth * geometry.fieldHeight;

        QMap<qint32, FrameMeasure> measures;
        for (const Sample &sample : known) measures.insert(sample.frame, sample.measure);
        Result result;
        bool completed = false;

        // Its own file handle: playback in the window is not disturbed
        SourceVideo video;
        if (video.open(scanSource.filename, fieldLength)) {
            QElapsedTimer sinceProgress;
            sinceProgress.start();
            completed = PictureAnalysis::scanSource(
                frames, scanStride, options, scope, &measures, &result,
                [&](qint32 frame, FrameMeasure *measure) {
                    // one field of the frame
                    const qint32 fieldNumber = scanSource.firstFields.at(frame - 1);
                    if (fieldNumber < 1 || fieldNumber > video.getNumberOfAvailableFields()) return false;
                    const SourceVideo::Data field = video.getVideoField(fieldNumber);
                    if (field.size() != fieldLength) return false;
                    *measure = PictureAnalysis::measureField(field.constData(), geometry);
                    return true;
                },
                [&]() { return state->cancel.load(); },
                [&](int done, int total) {
                    // the first and last frame are found without knowing how much is read
                    if (scope != Scope::Whole || sinceProgress.elapsed() < 100) return;
                    sinceProgress.restart();
                    QMetaObject::invokeMethod(this, [this, scanGeneration, done, total]() {
                        if (scanGeneration == generation) emit progress(done, total);
                    }, Qt::QueuedConnection);
                });
            video.close();
        }

        QVector<Sample> samples;
        samples.reserve(measures.size());
        for (auto it = measures.constBegin(); it != measures.constEnd(); ++it) samples.append({it.key(), it.value()});
        // For looking at what was measured (and tuning): one line per frame
        const QByteArray dumpPath = qgetenv("TBC_ANALYSE_DETECT_DUMP");
        if (!dumpPath.isEmpty()) {
            QFile dump(QString::fromLocal8Bit(dumpPath));
            if (dump.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                dump.write("frame,class,left,right\n");
                for (const Sample &sample : samples) {
                    dump.write(QByteArray::number(sample.frame) + ','
                               + QByteArray::number(static_cast<int>(sample.measure.frameClass)) + ','
                               + (sample.measure.hasLeft ? QByteArray::number(sample.measure.left, 'f', 2) : QByteArray()) + ','
                               + (sample.measure.hasRight ? QByteArray::number(sample.measure.right, 'f', 2) : QByteArray())
                               + '\n');
                }
            }
        }
        QMetaObject::invokeMethod(this, [this, scanGeneration, completed, samples, result, options, scope]() {
            if (scanGeneration != generation) return;  // stopped, or another source since
            thread->wait();
            thread->deleteLater();
            thread = nullptr;
            // Measures are kept even from a cancelled scan
            measuredSamples = samples;
            if (completed) {
                lastResult = result;
                if (scope == Scope::Whole) {
                    lastWholeResult = result;
                    lastWholeOptions = options;
                    wholeResultValid = true;
                }
            }
            emit finished(completed);
        }, Qt::QueuedConnection);
    });
    thread->start();
}
