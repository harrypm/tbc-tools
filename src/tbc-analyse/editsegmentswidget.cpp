/******************************************************************************
 * editsegmentswidget.cpp
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "editsegmentswidget.h"

#include <algorithm>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QToolTip>
#include <QVBoxLayout>

namespace {

// The timeline, top to bottom: a lane of detection marks, then the bar of
// segments, whose bottom rows show what the frames hold
constexpr int kTimelineHeight = 46;
constexpr int kMarkLane = 10;
constexpr int kContentStrip = 5;

QString signedNumber(qint32 value)
{
    return value > 0 ? QStringLiteral("+%1").arg(value) : QString::number(value);
}

} // namespace

// --- SegmentTimeline -------------------------------------------------------

SegmentTimeline::SegmentTimeline(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(kTimelineHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
}

void SegmentTimeline::setDetected(const PictureAnalysis::Result &_detected)
{
    detected = _detected;
    update();
}

// What is under the pointer: the frame, its segment, what it holds and any
// detection mark there
QString SegmentTimeline::describe(int x) const
{
    if (frameCount <= 0) return QString();
    const qint32 frame = frameAtX(x);
    QStringList lines;
    lines << tr("Frame %1").arg(frame);

    int inSegment = -1;
    for (int index = 0; index < segments.size(); ++index) {
        // a narrow block is still under the pointer across its drawn width
        if (x >= xAtFrame(segments.at(index).start) && x <= qMax(xAtFrame(segments.at(index).start) + 2,
                                                                 xAtFrame(segments.at(index).end))) {
            inSegment = index;
        }
    }
    if (inSegment >= 0) {
        const ExportSegment &segment = segments.at(inSegment);
        lines << tr("Segment %1: frames %2 to %3 (%4 frames)")
                     .arg(inSegment + 1).arg(segment.start).arg(segment.end).arg(segment.end - segment.start + 1);
        lines << tr("Active area moved by X %1, Y %2").arg(signedNumber(segment.offsetX), signedNumber(segment.offsetY));
    } else if (!segments.isEmpty()) {
        lines << tr("Not in a segment: cut from the export");
    }

    if (!measures.isEmpty()) {
        // the measure that stands for this frame
        auto after = std::upper_bound(measures.cbegin(), measures.cend(), frame,
                                      [](qint32 value, const PictureAnalysis::Sample &sample) { return value < sample.frame; });
        if (after != measures.cbegin()) {
            switch ((after - 1)->measure.frameClass) {
            case PictureAnalysis::FrameClass::Picture: lines << tr("Holds: picture"); break;
            case PictureAnalysis::FrameClass::Black: lines << tr("Holds: black"); break;
            case PictureAnalysis::FrameClass::Noise: lines << tr("Holds: static"); break;
            }
        }
    }

    const auto near = [this, x](qint32 markFrame) { return qAbs(xAtFrame(markFrame) - x) <= 4; };
    if (detected.firstFrame > 0 && near(detected.firstFrame)) {
        lines << tr("Detected: first frame of content, %1").arg(detected.firstFrame);
    }
    if (detected.lastFrame > 0 && near(detected.lastFrame)) {
        lines << tr("Detected: last frame of content, %1").arg(detected.lastFrame);
    }
    for (int index = 1; index < detected.runs.size(); ++index) {
        const PictureAnalysis::Run &run = detected.runs.at(index);
        if (!near(run.start)) continue;
        const qint32 move = qRound(run.position - detected.runs.at(index - 1).position);
        lines << tr("Detected: from frame %1 the picture sits %2 samples to the %3")
                     .arg(run.start).arg(qAbs(move)).arg(move < 0 ? tr("left") : tr("right"));
        if (run.hasEdges) {
            lines << tr("Its edges: samples %1 and %2 (before: %3 and %4)")
                         .arg(run.left, 0, 'f', 1).arg(run.right, 0, 'f', 1)
                         .arg(detected.runs.at(index - 1).left, 0, 'f', 1)
                         .arg(detected.runs.at(index - 1).right, 0, 'f', 1);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

bool SegmentTimeline::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const QString text = describe(help->pos().x());
        if (text.isEmpty()) {
            QToolTip::hideText();
        } else {
            // the rectangle makes the tip follow the pointer along the timeline
            QToolTip::showText(help->globalPos(), text, this, QRect(help->pos().x() - 2, 0, 5, height()));
        }
        return true;
    }
    return QWidget::event(event);
}

void SegmentTimeline::setMeasures(const QVector<PictureAnalysis::Sample> &_measures)
{
    measures = _measures;
    update();
}

QSize SegmentTimeline::sizeHint() const
{
    return QSize(400, kTimelineHeight);
}

void SegmentTimeline::setState(qint32 _frameCount, const QVector<ExportSegment> &_segments, qint32 _currentFrame,
                               qint32 _pendingStart)
{
    frameCount = _frameCount;
    segments = _segments;
    currentFrame = _currentFrame;
    pendingStart = _pendingStart;
    update();
}

int SegmentTimeline::xAtFrame(qint32 frame) const
{
    if (frameCount <= 1) return 0;
    return static_cast<int>(static_cast<qint64>(frame - 1) * (width() - 1) / (frameCount - 1));
}

qint32 SegmentTimeline::frameAtX(int x) const
{
    if (frameCount <= 1 || width() <= 1) return 1;
    return qBound(1, 1 + static_cast<qint32>(static_cast<qint64>(x) * (frameCount - 1) / (width() - 1)), frameCount);
}

void SegmentTimeline::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QRect bar = rect().adjusted(0, kMarkLane, -1, -2);
    // Everything outside a segment is cut: draw it as the dark background
    painter.fillRect(bar, palette().color(QPalette::Base).darker(130));
    if (frameCount <= 0) return;

    const QColor colours[2] = {QColor(70, 140, 220), QColor(60, 180, 120)};
    QFont font = painter.font();
    font.setBold(true);
    painter.setFont(font);
    for (int index = 0; index < segments.size(); ++index) {
        const ExportSegment &segment = segments.at(index);
        const QRect block(QPoint(xAtFrame(segment.start), bar.top()), QPoint(qMax(xAtFrame(segment.start) + 2,
                                                                                    xAtFrame(segment.end)), bar.bottom()));
        const bool current = currentFrame >= segment.start && currentFrame <= segment.end;
        QColor colour = colours[index % 2];
        painter.fillRect(block, current ? colour.lighter(130) : colour);
        painter.setPen(current ? QPen(Qt::white, 2) : QPen(colour.darker(150), 1));
        painter.drawRect(block.adjusted(0, 0, -1, -1));
        // Its number, and how far its active area is moved where there is room
        QString label = QString::number(index + 1);
        QString offsets;
        if (segment.offsetX != 0) offsets += QStringLiteral("  X%1").arg(signedNumber(segment.offsetX));
        if (segment.offsetY != 0) offsets += QStringLiteral("  Y%1").arg(signedNumber(segment.offsetY));
        const QFontMetrics metrics(painter.font());
        if (metrics.horizontalAdvance(label + offsets) + 8 <= block.width()) label += offsets;
        if (metrics.horizontalAdvance(label) + 4 <= block.width()) {
            painter.setPen(Qt::white);
            painter.drawText(block.adjusted(0, 0, 0, -kContentStrip), Qt::AlignCenter, label);
        }
    }

    // What the measured frames hold: each measure stands for the frames up to the next
    if (!measures.isEmpty()) {
        const QRect strip(bar.left(), bar.bottom() - kContentStrip + 1, bar.width(), kContentStrip);
        painter.fillRect(QRect(QPoint(xAtFrame(measures.first().frame), strip.top()),
                               QPoint(xAtFrame(measures.last().frame), strip.bottom())), QColor(120, 120, 120));
        for (int index = 0; index < measures.size(); ++index) {
            const PictureAnalysis::FrameClass frameClass = measures.at(index).measure.frameClass;
            if (frameClass == PictureAnalysis::FrameClass::Picture) continue;
            // One rectangle for a stretch of the same kind
            int last = index;
            while (last + 1 < measures.size() && measures.at(last + 1).measure.frameClass == frameClass) ++last;
            const qint32 endFrame = last + 1 < measures.size() ? measures.at(last + 1).frame : measures.at(last).frame;
            const int left = xAtFrame(measures.at(index).frame);
            painter.fillRect(QRect(QPoint(left, strip.top()), QPoint(qMax(left + 1, xAtFrame(endFrame)), strip.bottom())),
                             frameClass == PictureAnalysis::FrameClass::Noise ? QColor(235, 125, 30) : QColor(0, 0, 0));
            index = last;
        }
    }

    // Detection marks, in the lane above the bar: they stay where the
    // detection put them, so an adjusted segment can be compared with it
    if (detected.firstFrame > 0 || detected.lastFrame > 0) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        const int top = rect().top() + 1;
        const int bottom = bar.top() - 1;
        // Each frame the picture moves at: a triangle pointing at it
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 200, 0));
        for (int index = 1; index < detected.runs.size(); ++index) {
            const int x = xAtFrame(detected.runs.at(index).start);
            const QPoint triangle[3] = {QPoint(x - 5, top), QPoint(x + 5, top), QPoint(x, bottom)};
            painter.drawPolygon(triangle, 3);
        }
        // The content: a bracket at its first and at its last frame
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(240, 240, 240), 2));
        if (detected.firstFrame > 0) {
            const int first = xAtFrame(detected.firstFrame);
            painter.drawLine(first, top, first, bottom);
            painter.drawLine(first, top, first + 5, top);
        }
        if (detected.lastFrame > 0) {
            const int last = xAtFrame(detected.lastFrame);
            painter.drawLine(last, top, last, bottom);
            painter.drawLine(last, top, last - 5, top);
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
    }

    if (pendingStart > 0) {
        painter.setPen(QPen(QColor(255, 220, 0), 2, Qt::DashLine));
        painter.drawLine(xAtFrame(pendingStart), rect().top(), xAtFrame(pendingStart), rect().bottom());
    }
    painter.setPen(QPen(QColor(230, 40, 40), 2));
    painter.drawLine(xAtFrame(currentFrame), rect().top(), xAtFrame(currentFrame), rect().bottom());
}

void SegmentTimeline::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && frameCount > 0) emit frameClicked(frameAtX(event->position().toPoint().x()));
}

void SegmentTimeline::mouseMoveEvent(QMouseEvent *event)
{
    if ((event->buttons() & Qt::LeftButton) && frameCount > 0) emit frameClicked(frameAtX(event->position().toPoint().x()));
}

// --- EditSegmentsWidget ----------------------------------------------------

EditSegmentsWidget::EditSegmentsWidget(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    // The shared picture view goes here while the Edit tab is shown
    viewerLayout = new QVBoxLayout();
    viewerLayout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(viewerLayout, 1);

    timeline = new SegmentTimeline(this);
    layout->addWidget(timeline);

    auto *controls = new QHBoxLayout();
    startButton = new QPushButton(tr("Segment start"), this);
    startButton->setObjectName(QStringLiteral("segmentStartButton"));
    startButton->setToolTip(tr("Start a segment at the current frame"));
    endButton = new QPushButton(tr("Segment end"), this);
    endButton->setObjectName(QStringLiteral("segmentEndButton"));
    endButton->setToolTip(tr("End the segment at the current frame"));
    removeButton = new QPushButton(tr("Remove"), this);
    removeButton->setObjectName(QStringLiteral("segmentRemoveButton"));
    removeButton->setToolTip(tr("Remove the segment at the current frame"));
    controls->addWidget(startButton);
    controls->addWidget(endButton);
    controls->addWidget(removeButton);
    controls->addSpacing(16);

    // To look at each cut: the last frame of one segment, the first of the next
    previousBoundaryButton = new QPushButton(tr("< Boundary"), this);
    previousBoundaryButton->setObjectName(QStringLiteral("previousBoundaryButton"));
    previousBoundaryButton->setToolTip(tr("Go to the segment start or end before the current frame"));
    nextBoundaryButton = new QPushButton(tr("Boundary >"), this);
    nextBoundaryButton->setObjectName(QStringLiteral("nextBoundaryButton"));
    nextBoundaryButton->setToolTip(tr("Go to the segment start or end after the current frame"));
    controls->addWidget(previousBoundaryButton);
    controls->addWidget(nextBoundaryButton);
    controls->addSpacing(16);

    // Range of the segment under the playhead (its framing is set by dragging the
    // active area, or in the Video Parameters dialog)
    const auto addSpin = [this, controls](const QString &label, qint32 minimum, qint32 maximum, qint32 step) {
        controls->addWidget(new QLabel(label, this));
        auto *spin = new QSpinBox(this);
        spin->setRange(minimum, maximum);
        spin->setSingleStep(step);
        controls->addWidget(spin);
        return spin;
    };
    startSpin = addSpin(tr("Start"), 1, 1, 1);
    startSpin->setObjectName(QStringLiteral("segmentStartSpinBox"));
    startSpin->setKeyboardTracking(false);  // a typed number counts when it is finished, not at each digit
    endSpin = addSpin(tr("End"), 1, 1, 1);
    endSpin->setObjectName(QStringLiteral("segmentEndSpinBox"));
    endSpin->setKeyboardTracking(false);
    const QString boundaryTip = tr("Where the segment under the current frame starts and ends. A segment that touches "
                                   "the next one keeps touching it: the boundary between them moves.");
    startSpin->setToolTip(boundaryTip);
    endSpin->setToolTip(boundaryTip);
    // The same offsets as dragging the active area sets
    offsetXSpin = addSpin(tr("X offset"), -4000, 4000, 1);
    offsetXSpin->setObjectName(QStringLiteral("segmentOffsetXSpinBox"));
    offsetXSpin->setToolTip(tr("Samples the active area is moved right (left if negative) for this segment"));
    offsetYSpin = addSpin(tr("Y offset"), -600, 600, 2);
    offsetYSpin->setObjectName(QStringLiteral("segmentOffsetYSpinBox"));
    offsetYSpin->setToolTip(tr("Frame lines the active area is moved down (up if negative) for this segment. "
                               "Even only: an odd shift would swap the fields."));
    controls->addStretch();
    summaryLabel = new QLabel(this);
    controls->addWidget(summaryLabel);
    layout->addLayout(controls);

    // Detection: all three work from one scan of the source, kept between uses
    scan = new PictureScan(this);
    auto *detection = new QHBoxLayout();
    autoSegmentButton = new QPushButton(tr("Auto segment"), this);
    autoSegmentButton->setObjectName(QStringLiteral("autoSegmentButton"));
    autoSegmentButton->setToolTip(tr("Make the segments from the picture itself: from its first frame to its last, with a "
                                     "new segment each time the picture moves left or right (another recording or "
                                     "source), offset to follow it.\n"
                                     "The frame you are on keeps the active area it shows; the other segments are "
                                     "moved to match it."));
    firstFrameButton = new QPushButton(tr("Find first frame"), this);
    firstFrameButton->setObjectName(QStringLiteral("findFirstFrameButton"));
    firstFrameButton->setToolTip(tr("Go to the first frame of the content, after the static and black before it"));
    lastFrameButton = new QPushButton(tr("Find last frame"), this);
    lastFrameButton->setObjectName(QStringLiteral("findLastFrameButton"));
    lastFrameButton->setToolTip(tr("Go to the last frame of the content, before the black and static after it"));
    detection->addWidget(autoSegmentButton);
    detection->addWidget(firstFrameButton);
    detection->addWidget(lastFrameButton);
    detection->addSpacing(16);

    detection->addWidget(new QLabel(tr("Content"), this));
    contentCombo = new QComboBox(this);
    contentCombo->setObjectName(QStringLiteral("detectContentComboBox"));
    contentCombo->addItem(tr("Picture"));
    contentCombo->addItem(tr("Picture and black"));
    contentCombo->setToolTip(tr("What the first and last frame are the first and last of.\n"
                                "Picture: black and static at the ends are left out.\n"
                                "Picture and black: only static is left out."));
    detection->addWidget(contentCombo);

    detection->addWidget(new QLabel(tr("Minimum shift"), this));
    minimumShiftSpin = new QDoubleSpinBox(this);
    minimumShiftSpin->setObjectName(QStringLiteral("detectMinimumShiftSpinBox"));
    minimumShiftSpin->setRange(1.0, 100.0);
    minimumShiftSpin->setDecimals(0);
    minimumShiftSpin->setValue(2.0);
    minimumShiftSpin->setSuffix(tr(" samples"));
    minimumShiftSpin->setToolTip(tr("How far the left edge of the picture must move, with the right edge going the same way, for a new segment.\n"
                                    "A move that lasts under 12 frames is taken for a dropout and ignored."));
    detection->addWidget(minimumShiftSpin);
    detection->addSpacing(16);

    scanProgress = new QProgressBar(this);
    scanProgress->setMaximumWidth(220);
    scanProgress->setTextVisible(true);
    scanProgress->hide();
    detection->addWidget(scanProgress);
    cancelScanButton = new QPushButton(tr("Cancel"), this);
    cancelScanButton->hide();
    detection->addWidget(cancelScanButton);
    scanLabel = new QLabel(this);
    scanLabel->setObjectName(QStringLiteral("detectStatusLabel"));
    detection->addWidget(scanLabel);
    detection->addStretch();
    layout->addLayout(detection);

    connect(autoSegmentButton, &QPushButton::clicked, this, [this]() { runScanAction(ScanAction::AutoSegment); });
    connect(firstFrameButton, &QPushButton::clicked, this, [this]() { runScanAction(ScanAction::FirstFrame); });
    connect(lastFrameButton, &QPushButton::clicked, this, [this]() { runScanAction(ScanAction::LastFrame); });
    connect(cancelScanButton, &QPushButton::clicked, scan, &PictureScan::cancel);
    connect(scan, &PictureScan::progress, this, [this](int done, int total) {
        scanProgress->setRange(0, qMax(1, total));
        scanProgress->setValue(done);
    });
    connect(scan, &PictureScan::finished, this, [this](bool completed) {
        scanProgress->hide();
        cancelScanButton->hide();
        timeline->setMeasures(scan->samples());
        const ScanAction action = pendingAction;
        pendingAction = ScanAction::None;
        refresh();
        if (completed) {
            // each detection marks what it found, and leaves the other marks as they were
            const PictureAnalysis::Result &found = scan->result();
            if (action == ScanAction::AutoSegment) {
                detectedMarks = found;
            } else if (action == ScanAction::FirstFrame) {
                detectedMarks.firstFrame = found.firstFrame;
            } else if (action == ScanAction::LastFrame) {
                detectedMarks.lastFrame = found.lastFrame;
            }
            timeline->setDetected(detectedMarks);
            applyScanAction(action, found);
        } else {
            scanLabel->setText(tr("Detection stopped"));
        }
    });

    connect(timeline, &SegmentTimeline::frameClicked, this, &EditSegmentsWidget::goToFrameRequested);
    connect(startButton, &QPushButton::clicked, this, [this]() {
        pendingStart = currentFrame;
        refresh();
    });
    connect(endButton, &QPushButton::clicked, this, [this]() {
        if (pendingStart <= 0) return;
        ExportSegment segment;
        segment.start = qMin(pendingStart, currentFrame);
        segment.end = qMax(pendingStart, currentFrame);
        segments.append(segment);
        pendingStart = 0;
        segmentsEdited();
    });
    connect(removeButton, &QPushButton::clicked, this, [this]() {
        const int index = segmentAt(currentFrame);
        if (index < 0) return;
        segments.removeAt(index);
        segmentsEdited();
    });
    connect(previousBoundaryButton, &QPushButton::clicked, this, [this]() { goToBoundary(false); });
    connect(nextBoundaryButton, &QPushButton::clicked, this, [this]() { goToBoundary(true); });
    for (QSpinBox *spin : {offsetXSpin, offsetYSpin}) {
        connect(spin, &QSpinBox::valueChanged, this, [this]() {
            const int index = segmentAt(currentFrame);
            if (updatingControls || index < 0) return;
            setSegmentOffsets(index, offsetXSpin->value(), offsetYSpin->value());
        });
    }
    for (QSpinBox *spin : {startSpin, endSpin}) {
        connect(spin, &QSpinBox::valueChanged, this, [this]() {
            const int index = segmentAt(currentFrame);
            if (updatingControls || index < 0) return;
            qint32 start = qMin(startSpin->value(), endSpin->value());
            qint32 end = qMax(startSpin->value(), endSpin->value());
            // Segments are in frame order. One that touches its neighbour
            // keeps touching it (the boundary moves, no frame is dropped or
            // doubled), and none runs into the next.
            if (index > 0) {
                ExportSegment &before = segments[index - 1];
                if (before.end == segments.at(index).start - 1) {
                    start = qMax(start, before.start + 1);
                    before.end = start - 1;
                } else {
                    start = qMax(start, before.end + 1);
                }
            }
            if (index + 1 < segments.size()) {
                ExportSegment &after = segments[index + 1];
                if (after.start == segments.at(index).end + 1) {
                    end = qMin(end, after.end - 1);
                    after.start = end + 1;
                } else {
                    end = qMin(end, after.start - 1);
                }
            }
            end = qMax(end, start);
            segments[index].start = start;
            segments[index].end = end;
            segmentsEdited();
            // Keep editing this segment if its range no longer covers the playhead
            if (segmentAt(currentFrame) < 0) emit goToFrameRequested(currentFrame < start ? start : end);
        });
    }

    setSource(0, QString());
}

void EditSegmentsWidget::setSource(qint32 _frameCount, const QString &segmentsJson)
{
    frameCount = _frameCount;
    pendingStart = 0;
    segments.clear();
    // Measures belong to the source that is gone
    scan->setSource(PictureScan::Source());
    pendingAction = ScanAction::None;
    timeline->setMeasures({});
    detectedMarks = PictureAnalysis::Result();
    timeline->setDetected(detectedMarks);
    scanProgress->hide();
    cancelScanButton->hide();
    scanLabel->clear();
    for (const QJsonValue &value : QJsonDocument::fromJson(segmentsJson.toUtf8()).array()) {
        const QJsonObject object = value.toObject();
        ExportSegment segment;
        segment.start = object.value(QStringLiteral("start")).toInt();
        segment.end = object.value(QStringLiteral("end")).toInt();
        segment.offsetX = object.value(QStringLiteral("offsetX")).toInt();
        segment.offsetY = object.value(QStringLiteral("offsetY")).toInt();
        if (segment.start >= 1 && segment.end >= segment.start) segments.append(segment);
    }
    std::stable_sort(segments.begin(), segments.end(),
                     [](const ExportSegment &a, const ExportSegment &b) { return a.start < b.start; });
    refresh();
}

void EditSegmentsWidget::setScanSource(const PictureScan::Source &source)
{
    scan->setSource(source);
    refresh();
}

PictureAnalysis::Options EditSegmentsWidget::scanOptions() const
{
    PictureAnalysis::Options options;
    options.minimumShift = minimumShiftSpin->value();
    options.blackIsContent = contentCombo->currentIndex() == 1;
    return options;
}

// Do |action| now if the scan already answers the options, else after scanning
void EditSegmentsWidget::runScanAction(ScanAction action)
{
    if (!scan->hasSource() || scan->isRunning()) return;
    const PictureAnalysis::Options options = scanOptions();
    // A whole-source scan already answers all three; the first and last
    // frame are otherwise found from the ends of the source, without it
    if (scan->hasWholeResultFor(options)) {
        if (action == ScanAction::FirstFrame) detectedMarks.firstFrame = scan->wholeResult().firstFrame;
        if (action == ScanAction::LastFrame) detectedMarks.lastFrame = scan->wholeResult().lastFrame;
        if (action == ScanAction::AutoSegment) detectedMarks = scan->wholeResult();
        timeline->setDetected(detectedMarks);
        applyScanAction(action, scan->wholeResult());
        return;
    }
    pendingAction = action;
    scanProgress->setRange(0, 0);
    scanProgress->show();
    cancelScanButton->show();
    scanLabel->setText(action == ScanAction::AutoSegment ? tr("Reading the picture...")
                       : action == ScanAction::FirstFrame ? tr("Looking from the start...")
                                                          : tr("Looking from the end..."));
    scan->start(options, action == ScanAction::AutoSegment ? PictureAnalysis::Scope::Whole
                         : action == ScanAction::FirstFrame ? PictureAnalysis::Scope::FirstFrame
                                                            : PictureAnalysis::Scope::LastFrame);
    refresh();
}

void EditSegmentsWidget::applyScanAction(ScanAction action, const PictureAnalysis::Result &result)
{
    const QString content = contentCombo->currentIndex() == 1 ? tr("picture or black") : tr("picture");
    // the end the action looks for is 0 when there is none
    if ((action == ScanAction::LastFrame ? result.lastFrame : result.firstFrame) <= 0) {
        scanLabel->setText(tr("No %1 found").arg(content));
        return;
    }
    switch (action) {
    case ScanAction::AutoSegment:
        applyAutoSegment(result);
        break;
    case ScanAction::FirstFrame:
        scanLabel->setText(tr("First frame of %1: %2").arg(content).arg(result.firstFrame));
        emit goToFrameRequested(result.firstFrame);
        break;
    case ScanAction::LastFrame:
        scanLabel->setText(tr("Last frame of %1: %2").arg(content).arg(result.lastFrame));
        emit goToFrameRequested(result.lastFrame);
        break;
    case ScanAction::None:
        break;
    }
}

void EditSegmentsWidget::applyAutoSegment(const PictureAnalysis::Result &result)
{
    // The frame under the playhead keeps the active area it shows, and the
    // other runs are offset against its run. Outside the content, the longest
    // run keeps the global area.
    int reference = -1;
    qint32 baseX = 0;
    qint32 baseY = 0;
    for (int index = 0; index < result.runs.size(); ++index) {
        if (currentFrame >= result.runs.at(index).start && currentFrame <= result.runs.at(index).end) reference = index;
    }
    if (reference >= 0) {
        if (const int shown = segmentAt(currentFrame); shown >= 0) {
            baseX = segments.at(shown).offsetX;
            baseY = segments.at(shown).offsetY;
        }
    } else {
        reference = 0;
        for (int index = 1; index < result.runs.size(); ++index) {
            const PictureAnalysis::Run &run = result.runs.at(index);
            const PictureAnalysis::Run &longest = result.runs.at(reference);
            if (run.end - run.start > longest.end - longest.start) reference = index;
        }
    }

    QVector<ExportSegment> detected;
    for (const PictureAnalysis::Run &run : result.runs) {
        ExportSegment segment;
        segment.start = run.start;
        segment.end = run.end;
        segment.offsetX = baseX + qRound(run.position - result.runs.at(reference).position);
        segment.offsetY = baseY;
        detected.append(segment);
    }
    // The whole source in one piece with the global area needs no segment
    if (detected.size() == 1 && detected.first().start <= 1 && detected.first().end >= frameCount
        && detected.first().offsetX == 0 && detected.first().offsetY == 0) {
        detected.clear();
    }

    if (!segments.isEmpty()
        && QMessageBox::question(this, tr("Auto segment"),
                                 tr("Replace the segments there are (%1) with the detected ones?").arg(segments.size()))
               != QMessageBox::Yes) {
        scanLabel->setText(tr("Segments left as they were"));
        return;
    }
    segments = detected;
    pendingStart = 0;
    segmentsEdited();
    if (detected.isEmpty()) {
        scanLabel->setText(tr("The picture runs from the first frame to the last and does not move: no segments needed"));
    } else {
        scanLabel->setText(tr("Segments made: %1, frames %2 to %3")
                               .arg(detected.size()).arg(result.firstFrame).arg(result.lastFrame));
    }
}

// The nearest segment start or end on that side of the current frame
void EditSegmentsWidget::goToBoundary(bool forward)
{
    qint32 target = 0;
    for (const ExportSegment &segment : segments) {
        for (const qint32 boundary : {segment.start, segment.end}) {
            if (forward ? (boundary > currentFrame && (target == 0 || boundary < target))
                        : (boundary < currentFrame && boundary > target)) {
                target = boundary;
            }
        }
    }
    if (target > 0) emit goToFrameRequested(target);
}

void EditSegmentsWidget::setCurrentFrame(qint32 frame)
{
    if (currentFrame == frame) return;
    currentFrame = frame;
    refresh();
}

int EditSegmentsWidget::segmentAt(qint32 frame) const
{
    for (int index = 0; index < segments.size(); ++index) {
        if (frame >= segments.at(index).start && frame <= segments.at(index).end) return index;
    }
    return -1;
}

void EditSegmentsWidget::setSegmentOffsets(int index, qint32 offsetX, qint32 offsetY)
{
    if (index < 0 || index >= segments.size()) return;
    offsetY -= offsetY % 2;
    if (segments.at(index).offsetX == offsetX && segments.at(index).offsetY == offsetY) {
        refresh();  // an odd number typed in goes back to the even one used
        return;
    }
    segments[index].offsetX = offsetX;
    segments[index].offsetY = offsetY;
    segmentsEdited();
}

void EditSegmentsWidget::segmentsEdited()
{
    // Timeline order is the export order
    std::stable_sort(segments.begin(), segments.end(),
                     [](const ExportSegment &a, const ExportSegment &b) { return a.start < b.start; });
    refresh();
    emit segmentsChanged(segmentsJson());
}

QString EditSegmentsWidget::segmentsJson() const
{
    QJsonArray array;
    for (const ExportSegment &segment : segments) {
        QJsonObject object;
        object.insert(QStringLiteral("start"), segment.start);
        object.insert(QStringLiteral("end"), segment.end);
        if (segment.offsetX != 0) object.insert(QStringLiteral("offsetX"), segment.offsetX);
        if (segment.offsetY != 0) object.insert(QStringLiteral("offsetY"), segment.offsetY);
        array.append(object);
    }
    return array.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

void EditSegmentsWidget::refresh()
{
    timeline->setState(frameCount, segments, currentFrame, pendingStart);

    const int index = segmentAt(currentFrame);
    startButton->setEnabled(frameCount > 0);
    endButton->setEnabled(pendingStart > 0);
    removeButton->setEnabled(index >= 0);
    const bool canDetect = frameCount > 0 && scan->hasSource() && !scan->isRunning();
    for (QWidget *control : {static_cast<QWidget *>(autoSegmentButton), static_cast<QWidget *>(firstFrameButton),
                             static_cast<QWidget *>(lastFrameButton), static_cast<QWidget *>(contentCombo),
                             static_cast<QWidget *>(minimumShiftSpin)}) {
        control->setEnabled(canDetect);
    }

    updatingControls = true;
    for (QSpinBox *spin : {startSpin, endSpin, offsetXSpin, offsetYSpin}) spin->setEnabled(index >= 0);
    if (index >= 0) {
        const ExportSegment &segment = segments.at(index);
        // The arrow keys only go where the segment can: its start between the
        // end of the segment before (or the first frame) and its own end, its
        // end between its start and the start of the next (or the last frame).
        // A neighbour that touches gives up one frame and keeps touching.
        qint32 lowest = 1;
        if (index > 0) {
            const ExportSegment &before = segments.at(index - 1);
            lowest = before.end == segment.start - 1 ? before.start + 1 : before.end + 1;
        }
        qint32 highest = qMax(1, frameCount);
        if (index + 1 < segments.size()) {
            const ExportSegment &after = segments.at(index + 1);
            highest = after.start == segment.end + 1 ? after.end - 1 : after.start - 1;
        }
        startSpin->setRange(lowest, segment.end);
        endSpin->setRange(segment.start, qMax(segment.end, highest));
        startSpin->setValue(segment.start);
        endSpin->setValue(segment.end);
        offsetXSpin->setValue(segment.offsetX);
        offsetYSpin->setValue(segment.offsetY);
    } else {
        startSpin->setRange(1, qMax(1, frameCount));
        endSpin->setRange(1, qMax(1, frameCount));
        offsetXSpin->setValue(0);
        offsetYSpin->setValue(0);
    }
    updatingControls = false;
    bool boundaryBefore = false;
    bool boundaryAfter = false;
    for (const ExportSegment &segment : segments) {
        boundaryBefore = boundaryBefore || segment.start < currentFrame;
        boundaryAfter = boundaryAfter || segment.end > currentFrame;
    }
    previousBoundaryButton->setEnabled(boundaryBefore);
    nextBoundaryButton->setEnabled(boundaryAfter);

    qint64 totalFrames = 0;
    for (const ExportSegment &segment : segments) totalFrames += segment.end - segment.start + 1;
    if (segments.isEmpty()) {
        summaryLabel->setText(pendingStart > 0 ? tr("Segment starts at %1").arg(pendingStart)
                                               : tr("No segments: the export uses the in/out range"));
    } else {
        summaryLabel->setText((index >= 0 ? tr("Segment %1 of %2").arg(index + 1).arg(segments.size())
                                          : tr("%n segment(s)", "", segments.size()))
                              + tr(", %1 frames exported").arg(totalFrames));
    }
}
