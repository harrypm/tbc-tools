/************************************************************************

    decoderpool.cpp

    tbc-chroma-decoder - Colourisation filter for ld-decode
    Copyright (C) 2018-2019 Simon Inns
    Copyright (C) 2021 Phillip Blucas
    Copyright (C) 2021 Adam Sampson

    This file is part of tbc-tools.

    tbc-chroma-decoder is free software: you can redistribute it and/or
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

#include "decoderpool.h"
#include "chromadeflicker.h"

namespace {
void applyFullFrameDecodeBounds(TbcMetaData::VideoParameters &videoParameters)
{
    const qint32 frameHeight = (videoParameters.fieldHeight * 2) - 1;
    constexpr qint32 horizontalMargin = 16;

    // The whole line less a margin at each end, but never narrower than the
    // active area: tbc-chroma-encoder NTSC TBCs made before its line origin
    // moved carry active video up to sample 905 of 910, which a fixed
    // fieldWidth - 16 end left undecoded (issue #31). Normal decodes already
    // reach activeVideoEnd, so decoding up to it here is no riskier.
    qint32 decodeStart = horizontalMargin;
    qint32 decodeEnd = videoParameters.fieldWidth - horizontalMargin;
    if (videoParameters.activeVideoStart >= 0 && videoParameters.activeVideoEnd > videoParameters.activeVideoStart) {
        decodeStart = qMax(0, qMin(decodeStart, videoParameters.activeVideoStart));
        decodeEnd = qMin(videoParameters.fieldWidth, qMax(decodeEnd, videoParameters.activeVideoEnd));
    }
    if (decodeEnd <= decodeStart) {
        decodeStart = 0;
        decodeEnd = videoParameters.fieldWidth;
    }

    videoParameters.activeVideoStart = decodeStart;
    videoParameters.activeVideoEnd = decodeEnd;
    videoParameters.firstActiveFieldLine = 0;
    videoParameters.lastActiveFieldLine = videoParameters.fieldHeight;
    videoParameters.firstActiveFrameLine = 0;
    videoParameters.lastActiveFrameLine = frameHeight;
}
}

DecoderPool::DecoderPool(Decoder &_decoder, QString _inputFileName,
                         TbcMetaData &_metaData,
                         OutputWriter::Configuration &_outputConfig, QString _outputFileName,
                         qint32 _startFrame, qint32 _length, qint32 _maxThreads)
    : decoder(_decoder), inputFileName(_inputFileName),
      outputConfig(_outputConfig), outputFileName(_outputFileName),
      startFrame(_startFrame), length(_length), maxThreads(_maxThreads),
      abort(false), metaData(_metaData)
{
}

Decoder& DecoderPool::getDecoder() { return decoder; }

bool DecoderPool::process()
{
    TbcMetaData::VideoParameters videoParameters = metaData.getVideoParameters();
    if (outputConfig.fullFrameDecode) {
        applyFullFrameDecodeBounds(videoParameters);
    }

    // Configure the OutputWriter, adjusting videoParameters
    outputWriter.updateConfiguration(videoParameters, outputConfig);
    outputWriter.printOutputInfo();

    // Configure the decoder, and check that it can accept this video
    if (!decoder.configure(videoParameters)) {
        return false;
    }

    // Get the decoder's lookbehind/lookahead requirements
    decoderLookBehind = decoder.getLookBehind();
    decoderLookAhead = decoder.getLookAhead();

    // Open the source video file
    if (!sourceVideo.open(inputFileName, videoParameters.fieldWidth * videoParameters.fieldHeight)) {
        // Could not open source video file
        qInfo() << "Unable to open ld-decode video file";
        return false;
    }
    // Chroma deflicker needs to look across the file first, so not on piped input
    deflickerErrors.clear();
    if (videoParameters.chromaDeflicker) {
        if (inputFileName == "-") {
            qInfo() << "Chroma deflicker: not available on piped input, skipped";
        } else {
            deflickerErrors = ChromaDeflicker::measure(sourceVideo, metaData);
            QStringList parts;
            for (qint32 p = 1; p < deflickerErrors.size(); p++) parts << QString("%1: %2").arg(p).arg(deflickerErrors[p], 0, 'f', 1);
            qInfo() << "Chroma deflicker: hue error per field phase (degrees)" << parts.join(", ");
        }
    }
    // Deghost stages saved in the metadata by tbc-analyse (luma or composite input only: see getInputFrames)
    deghostChain = Deghost::chainFromString(videoParameters.deghost);
    deghostInputChecked = false;
    if (!videoParameters.deghost.isEmpty() && deghostChain.empty()) qInfo() << "Deghost: unreadable stages in the metadata, skipped";
    // Read straight through in shared-disk blocks (no effect on piped input)
    sourceVideo.setChunkedReads(true);

    // Optional luma guide (same geometry as the input)
    if (!guideFileName.isEmpty()) {
        if (!guideVideo.open(guideFileName, videoParameters.fieldWidth * videoParameters.fieldHeight)) {
            qInfo() << "Unable to open luma guide file" << guideFileName;
            return false;
        }
        guideOpen = true;
    }

    // If no startFrame parameter was specified, set the start frame to 1
    if (startFrame == -1) startFrame = 1;

    // A piped input that starts mid-TBC: position the reader at its first field
    if (inputStartFrame > 1) {
        if (startFrame - decoderLookBehind < inputStartFrame) {
            qCritical() << "The input starts at frame" << inputStartFrame << "but decoding from frame" << startFrame
                        << "needs frame" << startFrame - decoderLookBehind;
            return false;
        }
        sourceVideo.setStreamStartField(qMin(metaData.getFirstFieldNumber(inputStartFrame),
                                             metaData.getSecondFieldNumber(inputStartFrame)));
    }

    if (startFrame > metaData.getNumberOfFrames()) {
        qInfo() << "Specified start frame is out of bounds, only" << metaData.getNumberOfFrames() << "frames available";
        return false;
    }

    // If no length parameter was specified set the length to the number of available frames
    if (length == -1) {
        length = metaData.getNumberOfFrames() - (startFrame - 1);
    } else {
        if (length + (startFrame - 1) > metaData.getNumberOfFrames()) {
            qInfo() << "Specified length of" << length << "exceeds the number of available frames, setting to" << metaData.getNumberOfFrames() - (startFrame - 1);
            length = metaData.getNumberOfFrames() - (startFrame - 1);
        }
    }

    // Open the output file
    if (outputFileName == "-") {
        // No output filename, use stdout instead
        if (!targetVideo.open(stdout, QIODevice::WriteOnly)) {
            // Failed to open stdout
            qCritical() << "Could not open stdout for output";
            sourceVideo.close();
            return false;
        }
        qInfo() << "Writing output to stdout";
    } else {
        // Open output file
        targetVideo.setFileName(outputFileName);
        if (!targetVideo.open(QIODevice::WriteOnly)) {
            // Failed to open output file
            qCritical() << "Could not open" << outputFileName << "for output";
            sourceVideo.close();
            return false;
        }
    }

    // Write the stream header (if there is one)
    const QByteArray streamHeader = outputWriter.getStreamHeader();
    if (streamHeader.size() != 0 && targetVideo.write(streamHeader) == -1) {
        qCritical() << "Writing to the output video file failed";
        return false;
    }

    qInfo() << "Using" << maxThreads << "threads";
    qInfo() << "Processing from start frame #" << startFrame << "with a length of" << length << "frames";

    // Initialise processing state
    inputFrameNumber = startFrame;
    outputFrameNumber = startFrame;
    lastFrameNumber = length + (startFrame - 1);
    totalTimer.start();

    // Start a vector of filtering threads to process the video
    QVector<QThread *> threads;
    threads.resize(maxThreads);
    for (qint32 i = 0; i < maxThreads; i++) {
        threads[i] = decoder.makeThread(abort, *this);
        threads[i]->start(QThread::LowPriority);
    }

    // Wait for the workers to finish
    for (qint32 i = 0; i < maxThreads; i++) {
        threads[i]->wait();
        delete threads[i];
    }

    // Did any of the threads abort?
    if (abort) {
        sourceVideo.close();
        targetVideo.close();
        return false;
    }

    // Check we've processed all the frames, now the workers have finished
    if (inputFrameNumber != (lastFrameNumber + 1) || outputFrameNumber != (lastFrameNumber + 1)
        || !pendingOutputFrames.empty()) {
        qCritical() << "Incorrect state at end of processing";
        sourceVideo.close();
        targetVideo.close();
        return false;
    }

    double totalSecs = (static_cast<double>(totalTimer.elapsed()) / 1000.0);
    qInfo() << "Processing complete -" << length << "frames in" << totalSecs << "seconds (" <<
               length / totalSecs << "FPS )";

    // Close the source video
    sourceVideo.close();

    // Close the target video
    targetVideo.close();

    return true;
}

bool DecoderPool::getInputFrames(qint32 &startFrameNumber, QVector<SourceField> &fields, qint32 &startIndex, qint32 &endIndex)
{
    QMutexLocker locker(&inputMutex);

    // Work out a reasonable batch size to provide work for all threads.
    // This assumes that the synchronisation to get a new batch is less
    // expensive than computing a single frame, so a batch size of 1 is
    // reasonable.
    const qint32 maxBatchSize = qMin(DEFAULT_BATCH_SIZE, qMax(1, length / maxThreads));

    // Work out how many frames will be in this batch
    qint32 batchFrames = qMin(maxBatchSize, lastFrameNumber + 1 - inputFrameNumber);
    if (batchFrames == 0) {
        // No more input frames
        return false;
    }

    // Advance the frame number
    startFrameNumber = inputFrameNumber;
    inputFrameNumber += batchFrames;

    // Load the fields
    SourceField::loadFields(sourceVideo, metaData,
                            startFrameNumber, batchFrames, decoderLookBehind, decoderLookAhead,
                            fields, startIndex, endIndex);

    if (!deghostChain.empty()) {
        const qint32 fieldWidth = metaData.getVideoParameters().fieldWidth;
        // Once, on the first real field (piped input too): a chroma-only TBC has no sync, so its
        // blanking sits near the 32767 offset, and deghost belongs to the luma
        for (const SourceField &f : fields) {
            if (deghostInputChecked || f.fieldNumber < 1 || fieldWidth <= 0) continue;
            const qint32 lines = static_cast<qint32>(f.data.size() / fieldWidth);
            if (lines < 8) continue;
            double level = 0.0;
            for (qint32 y = lines / 4; y < lines * 3 / 4; y++) level += f.data[static_cast<qsizetype>(y) * fieldWidth + 20];
            deghostInputChecked = true;
            if (level / (lines * 3 / 4 - lines / 4) >= 24000.0) {
                qInfo() << "Deghost: chroma-only input, the stages apply to the luma TBC only";
                deghostChain.clear();
            } else {
                qInfo() << "Deghost:" << deghostChain.size() << "stage(s) from the metadata";
            }
        }
        for (SourceField &f : fields) Deghost::processField(f.data, fieldWidth, deghostChain);
    }

    if (!deflickerErrors.isEmpty()) {
        const TbcMetaData::VideoParameters &vp = metaData.getVideoParameters();
        for (SourceField &f : fields) {
            if (f.fieldNumber < 1) continue;   // padding before the start
            std::vector<double> degrees, gains;
            deflickerStabiliser.correction(sourceVideo, metaData, deflickerErrors, f.fieldNumber, degrees, gains);
            ChromaDeflicker::rotateField(f.data, vp, degrees, gains);
        }
    }

    if (guideOpen) {
        const TbcMetaData::VideoParameters &vp = metaData.getVideoParameters();
        for (qint32 i = 0; i < fields.size(); i++) {
            if (fields[i].fieldNumber < 1) continue;
            fields[i].guide = guideVideo.getVideoField(fields[i].fieldNumber);
            // Same second-field realignment as SourceField::loadFields applies to the input
            if (!fields[i].field.isFirstField && vp.isSubcarrierLocked
                && (vp.system == PAL || vp.system == PAL_M || vp.system == SECAM || vp.system == MESECAM)) {
                fields[i].guide.remove(0, 2);
                for (int j = 0; j < 2; j++) fields[i].guide.append(static_cast<quint16>(vp.black16bIre));
            }
        }
    }

    return true;
}

bool DecoderPool::putOutputFrames(qint32 startFrameNumber, const QVector<OutputFrame> &outputFrames)
{
    QMutexLocker locker(&outputMutex);

    for (qint32 i = 0; i < outputFrames.size(); i++) {
        if (!putOutputFrame(startFrameNumber + i, outputFrames[i])) {
            return false;
        }
    }

    return true;
}

// Write one output frame. You must hold outputMutex to call this.
//
// The worker threads will complete frames in an arbitrary order, so we can't
// just write the frames to the output file directly. Instead, we keep a map of
// frames that haven't yet been written; when a new frame comes in, we check
// whether we can now write some of them out.
//
// Returns true on success, false on failure.
bool DecoderPool::putOutputFrame(qint32 frameNumber, const OutputFrame &outputFrame)
{
    // Put this frame into the map
    pendingOutputFrames[frameNumber] = outputFrame;

    // Write out as many frames as possible
    while (pendingOutputFrames.contains(outputFrameNumber)) {
        const OutputFrame& outputData = pendingOutputFrames.value(outputFrameNumber);

        // Write the frame header (if there is one)
        const QByteArray frameHeader = outputWriter.getFrameHeader();
        if (frameHeader.size() != 0 && targetVideo.write(frameHeader) == -1) {
            qCritical() << "Writing to the output video file failed";
            return false;
        }

        // Write the frame data
        if (targetVideo.write(reinterpret_cast<const char *>(outputData.data()), outputData.size() * 2) == -1) {
            qCritical() << "Writing to the output video file failed";
            return false;
        }

        pendingOutputFrames.remove(outputFrameNumber);
        outputFrameNumber++;

        const qint32 outputCount = outputFrameNumber - startFrame;
        if ((outputCount % 32) == 0) {
            // Show an update to the user
            double fps = outputCount / (static_cast<double>(totalTimer.elapsed()) / 1000.0);
            qInfo() << outputCount << "frames processed -" << fps << "FPS";
        }
    }

    return true;
}
