/******************************************************************************
 * editsegmentswidget.h
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef EDITSEGMENTSWIDGET_H
#define EDITSEGMENTSWIDGET_H

#include <QVector>
#include <QWidget>

#include "picturescan.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QVBoxLayout;

// One export segment: an inclusive frame range and the framing offsets
// (samples, frame lines) applied to the global active area for it
struct ExportSegment {
    qint32 start = 1;
    qint32 end = 1;
    qint32 offsetX = 0;
    qint32 offsetY = 0;
};

// Horizontal timeline of the export segments across the whole source
class SegmentTimeline : public QWidget
{
    Q_OBJECT

public:
    explicit SegmentTimeline(QWidget *parent = nullptr);
    void setState(qint32 frameCount, const QVector<ExportSegment> &segments, qint32 currentFrame,
                  qint32 pendingStart);
    // What a scan found in the frames it measured (shown as a strip: black, static)
    void setMeasures(const QVector<PictureAnalysis::Sample> &measures);
    // What the detection found, marked above the segments whatever is done
    // to them since: the first and last frame of content and each frame the
    // picture moves at
    void setDetected(const PictureAnalysis::Result &detected);
    QSize sizeHint() const override;

signals:
    void frameClicked(qint32 frame);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    qint32 frameCount = 0;
    QVector<ExportSegment> segments;
    qint32 currentFrame = 0;
    qint32 pendingStart = 0;
    QVector<PictureAnalysis::Sample> measures;
    PictureAnalysis::Result detected;
    QString describe(int x) const;
    qint32 frameAtX(int x) const;
    int xAtFrame(qint32 frame) const;
};

// Edit tab: the picture (shared with the Viewer), a segment timeline and the
// controls to make and adjust segments. Segments are exported in order and
// joined into one file; the frames between them are cut. Stored as the
// metadata's UserSegmentsJson.
//
// The second row of controls works from a scan of the source (PictureScan):
// it finds the first and last frame of picture, and makes the segments that
// follow the picture when it moves sideways.
class EditSegmentsWidget : public QWidget
{
    Q_OBJECT

public:
    explicit EditSegmentsWidget(QWidget *parent = nullptr);

    // Where the main window places the shared picture view
    QVBoxLayout *viewerSlot() const { return viewerLayout; }

    // Load the segments of a newly loaded source (frameCount 0 = no source)
    void setSource(qint32 frameCount, const QString &segmentsJson);
    // The file the detection reads (after setSource, which clears it)
    void setScanSource(const PictureScan::Source &source);
    bool isScanRunning() const { return scan->isRunning(); }
    qint32 currentFrameNumber() const { return currentFrame; }
    // The segments as stored in the metadata (empty when there are none)
    QString segmentsJson() const;
    void setCurrentFrame(qint32 frame);
    // The segment containing |frame|, or -1
    int segmentAt(qint32 frame) const;
    const ExportSegment &segment(int index) const { return segments.at(index); }
    void setSegmentOffsets(int index, qint32 offsetX, qint32 offsetY);

signals:
    // The list changed: the new UserSegmentsJson (empty when there are none)
    void segmentsChanged(const QString &segmentsJson);
    void goToFrameRequested(qint32 frame);

private:
    QVBoxLayout *viewerLayout = nullptr;
    SegmentTimeline *timeline = nullptr;
    QPushButton *startButton = nullptr;
    QPushButton *endButton = nullptr;
    QPushButton *removeButton = nullptr;
    QPushButton *previousBoundaryButton = nullptr;
    QPushButton *nextBoundaryButton = nullptr;
    QSpinBox *startSpin = nullptr;
    QSpinBox *endSpin = nullptr;
    QSpinBox *offsetXSpin = nullptr;
    QSpinBox *offsetYSpin = nullptr;
    QLabel *summaryLabel = nullptr;

    // Detection
    enum class ScanAction { None, AutoSegment, FirstFrame, LastFrame };
    PictureScan *scan = nullptr;
    ScanAction pendingAction = ScanAction::None;
    // What the detections found so far, as marked on the timeline
    PictureAnalysis::Result detectedMarks;
    QPushButton *autoSegmentButton = nullptr;
    QPushButton *firstFrameButton = nullptr;
    QPushButton *lastFrameButton = nullptr;
    QComboBox *contentCombo = nullptr;
    QDoubleSpinBox *minimumShiftSpin = nullptr;
    QProgressBar *scanProgress = nullptr;
    QPushButton *cancelScanButton = nullptr;
    QLabel *scanLabel = nullptr;

    QVector<ExportSegment> segments;
    qint32 frameCount = 0;
    qint32 currentFrame = 0;
    qint32 pendingStart = 0;
    bool updatingControls = false;

    void segmentsEdited();
    void refresh();
    void goToBoundary(bool forward);
    PictureAnalysis::Options scanOptions() const;
    void runScanAction(ScanAction action);
    void applyScanAction(ScanAction action, const PictureAnalysis::Result &result);
    void applyAutoSegment(const PictureAnalysis::Result &result);
};

#endif // EDITSEGMENTSWIDGET_H
