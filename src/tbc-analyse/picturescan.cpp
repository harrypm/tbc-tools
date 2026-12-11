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
#include <QMap>
#include <QThread>

#include "sourcevideo.h"

using PictureAnalysis::FrameMeasure;
using PictureAnalysis::Options;
using PictureAnalysis::Result;
using PictureAnalysis::Sample;

namespace {

// Passes of "measure what the analysis asked for": each settles the
// boundaries of the one before, so few are needed
constexpr int kMaximumPasses = 8;

QVector<Sample> toSamples(const QMap<qint32, FrameMeasure> &measures)
{
    QVector<Sample> samples;
    samples.reserve(measures.size());
    for (auto it = measures.constBegin(); it != measures.constEnd(); ++it) samples.append({it.key(), it.value()});
    return samples;
}

} // namespace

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
    resultValid = false;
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

bool PictureScan::hasResultFor(const Options &options) const
{
    return resultValid && lastOptions.minimumShift == options.minimumShift
           && lastOptions.blackIsContent == options.blackIsContent
           && lastOptions.minimumRunFrames == options.minimumRunFrames;
}

void PictureScan::cancel()
{
    if (thread != nullptr) shared->cancel = true;
}

void PictureScan::start(const Options &options)
{
    if (thread != nullptr || !hasSource()) return;

    shared = std::make_shared<Shared>();
    const quint64 scanGeneration = ++generation;
    const std::shared_ptr<Shared> state = shared;
    const Source scanSource = source;
    const QVector<Sample> known = measuredSamples;
    const qint32 scanStride = stride();

    thread = QThread::create([this, state, scanGeneration, scanSource, known, scanStride, options]() {
        const PictureAnalysis::FieldGeometry &geometry = scanSource.geometry;
        const qint32 frames = static_cast<qint32>(scanSource.firstFields.size());
        const qint32 fieldLength = geometry.fieldWidth * geometry.fieldHeight;

        QMap<qint32, FrameMeasure> measures;
        for (const Sample &sample : known) measures.insert(sample.frame, sample.measure);
        Result result;
        bool completed = false;

        SourceVideo video;
        if (video.open(scanSource.filename, fieldLength)) {
            QVector<qint32> pending;
            for (qint32 frame = 1; frame <= frames; frame += scanStride) {
                if (!measures.contains(frame)) pending.append(frame);
            }
            if (!measures.contains(frames) && (pending.isEmpty() || pending.last() != frames)) pending.append(frames);

            int done = 0;
            int total = pending.size();
            QElapsedTimer sinceProgress;
            sinceProgress.start();
            for (int pass = 0; pass < kMaximumPasses && !state->cancel; ++pass) {
                for (const qint32 frame : pending) {
                    if (state->cancel) break;
                    FrameMeasure measure;
                    const qint32 fieldNumber = scanSource.firstFields.at(frame - 1);
                    if (fieldNumber >= 1 && fieldNumber <= video.getNumberOfAvailableFields()) {
                        const SourceVideo::Data field = video.getVideoField(fieldNumber);
                        if (field.size() == fieldLength) measure = PictureAnalysis::measureField(field.constData(), geometry);
                    }
                    measures.insert(frame, measure);
                    ++done;
                    if (sinceProgress.elapsed() >= 100) {
                        sinceProgress.restart();
                        QMetaObject::invokeMethod(this, [this, scanGeneration, done, total]() {
                            if (scanGeneration == generation) emit progress(done, total);
                        }, Qt::QueuedConnection);
                    }
                }
                if (state->cancel) break;

                result = PictureAnalysis::analyse(toSamples(measures), options);
                pending.clear();
                for (const auto &range : result.unresolved) {
                    for (qint32 frame = range.first; frame <= range.second; ++frame) {
                        if (frame >= 1 && frame <= frames && !measures.contains(frame)) pending.append(frame);
                    }
                }
                if (pending.isEmpty()) {
                    completed = true;
                    break;
                }
                total += pending.size();
            }
            video.close();
        }

        const QVector<Sample> samples = toSamples(measures);
        QMetaObject::invokeMethod(this, [this, scanGeneration, completed, samples, result, options]() {
            if (scanGeneration != generation) return;  // stopped, or another source since
            thread->wait();
            thread->deleteLater();
            thread = nullptr;
            // Measures are kept even from a cancelled scan
            measuredSamples = samples;
            if (completed) {
                lastResult = result;
                lastOptions = options;
                resultValid = true;
            }
            emit finished(completed);
        }, Qt::QueuedConnection);
    });
    thread->start();
}
