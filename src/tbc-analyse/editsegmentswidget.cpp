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
#include <cmath>
#include <initializer_list>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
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
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace {

// The timeline, top to bottom: a lane of detection marks, the bar of
// segments, whose bottom rows show what the frames hold, and a ruler of
// frame numbers
constexpr int kMarkLane = 10;
constexpr int kBarHeight = 34;
constexpr int kContentStrip = 5;
constexpr int kRulerLane = 14;
constexpr int kTimelineHeight = kMarkLane + kBarHeight + kRulerLane;
// Zoomed all the way in, the timeline shows this many frames
constexpr qint32 kMinimumViewFrames = 20;
// Frames this wide (pixels) are drawn apart, and the current one filled
constexpr int kFrameTickWidth = 6;

QString signedNumber(qint32 value)
{
    return value > 0 ? QStringLiteral("+%1").arg(value) : QString::number(value);
}

// One line of status at the end of a row of controls. It takes the room
// there is and never asks for more, so a long message cannot make the window
// wider: what does not fit ends in "...", and the tooltip then has it whole.
class StatusLabel : public QLabel
{
public:
    explicit StatusLabel(QWidget *parent) : QLabel(parent)
    {
        setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(contentsRect(), static_cast<int>(alignment()) | Qt::TextSingleLine,
                         fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip) return QLabel::event(event);
        if (fontMetrics().horizontalAdvance(text()) > contentsRect().width()) {
            QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), text(), this);
        } else {
            QToolTip::hideText();
        }
        return true;
    }
};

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
                                                                 xAtFrame(segments.at(index).end + 1) - 1)) {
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
        if (move == 0) {
            lines << tr("Detected: from frame %1 the picture has other edges, its middle within a sample").arg(run.start);
        } else {
            lines << tr("Detected: from frame %1 the middle of the picture is %2 samples to the %3")
                         .arg(run.start).arg(qAbs(move)).arg(move < 0 ? tr("left") : tr("right"));
        }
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
    const bool moved = currentFrame != _currentFrame;
    if (frameCount != _frameCount) {
        frameCount = _frameCount;
        viewFirst = 1;
        viewCount = frameCount;
        emit viewChanged();
    }
    segments = _segments;
    currentFrame = _currentFrame;
    pendingStart = _pendingStart;
    // Zoomed in, the view goes with the current frame: when that leaves it,
    // it is put in the middle
    if (moved && currentFrame >= 1 && (currentFrame < viewFirst || currentFrame >= viewFirst + viewCount)) {
        setView(currentFrame - viewCount / 2, viewCount);
    }
    update();
}

void SegmentTimeline::setView(qint32 first, qint32 frames)
{
    if (frameCount <= 0) return;
    frames = qBound(qMin(frameCount, kMinimumViewFrames), frames, frameCount);
    first = qBound(1, first, frameCount - frames + 1);
    if (first == viewFirst && frames == viewCount) return;
    viewFirst = first;
    viewCount = frames;
    update();
    emit viewChanged();
}

void SegmentTimeline::zoom(double factor, int anchorX)
{
    if (frameCount <= 0 || viewCount <= 0 || width() <= 1) return;
    if (anchorX < 0) {
        const bool shown = currentFrame >= viewFirst && currentFrame < viewFirst + viewCount;
        anchorX = shown ? (xAtFrame(currentFrame) + xAtFrame(currentFrame + 1)) / 2 : width() / 2;
    }
    qint32 frames = qRound(viewCount / factor);
    // a small view still changes at each step
    if (frames == viewCount) frames += factor > 1 ? -1 : 1;
    frames = qBound(qMin(frameCount, kMinimumViewFrames), frames, frameCount);
    const double anchorFrame = viewFirst + static_cast<double>(anchorX) * viewCount / width();
    setView(qRound(anchorFrame - static_cast<double>(anchorX) * frames / width()), frames);
}

int SegmentTimeline::xAtFrame(qint32 frame) const
{
    if (viewCount <= 0) return 0;
    return static_cast<int>(std::floor(static_cast<double>(frame - viewFirst) * width() / viewCount));
}

qint32 SegmentTimeline::frameAtX(int x) const
{
    if (viewCount <= 0 || width() <= 0) return 1;
    const qint32 frame = viewFirst + static_cast<qint32>(std::floor(static_cast<double>(x) * viewCount / width()));
    return qBound(qMax(1, viewFirst), frame, qMin(frameCount, viewFirst + viewCount - 1));
}

void SegmentTimeline::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QRect bar(0, kMarkLane, width() - 1, kBarHeight);
    // Everything outside a segment is cut: draw it as the dark background
    painter.fillRect(bar, palette().color(QPalette::Base).darker(130));
    if (frameCount <= 0 || viewCount <= 0 || width() <= 1) return;

    // The segments, each a block (empty here when it is out of view)
    const QColor colours[2] = {QColor(70, 140, 220), QColor(60, 180, 120)};
    QVector<QRect> blocks(segments.size());
    for (int index = 0; index < segments.size(); ++index) {
        const ExportSegment &segment = segments.at(index);
        if (segment.end < viewFirst || segment.start >= viewFirst + viewCount) continue;
        // (kept within reach of the painter however far it runs out of view)
        blocks[index] = QRect(QPoint(qMax(-4, xAtFrame(segment.start)), bar.top()),
                              QPoint(qMin(width() + 4, qMax(xAtFrame(segment.start) + 2, xAtFrame(segment.end + 1) - 1)),
                                     bar.bottom()));
        const bool current = currentFrame >= segment.start && currentFrame <= segment.end;
        const QColor colour = colours[index % 2];
        painter.fillRect(blocks.at(index), current ? colour.lighter(130) : colour);
        painter.setPen(current ? QPen(Qt::white, 2) : QPen(colour.darker(150), 1));
        painter.drawRect(blocks.at(index).adjusted(0, 0, -1, -1));
    }

    // Zoomed in far enough, each frame shows: a line between it and the next,
    // and the current one filled
    const int frameWidth = width() / viewCount;
    const int frameLeft = xAtFrame(currentFrame);
    const int frameRight = xAtFrame(currentFrame + 1);
    if (frameWidth >= kFrameTickWidth) {
        painter.setPen(QColor(0, 0, 0, 70));
        for (qint32 frame = viewFirst + 1; frame < viewFirst + viewCount; ++frame) {
            painter.drawLine(xAtFrame(frame), bar.top() + 1, xAtFrame(frame), bar.bottom() - kContentStrip);
        }
        painter.fillRect(QRect(QPoint(frameLeft, bar.top()), QPoint(frameRight - 1, bar.bottom())), QColor(230, 40, 40, 90));
    }

    // What the measured frames hold: each measure stands for the frames up to the next
    if (!measures.isEmpty()) {
        const QRect strip(bar.left(), bar.bottom() - kContentStrip + 1, bar.width(), kContentStrip);
        painter.fillRect(QRect(QPoint(qMax(0, xAtFrame(measures.first().frame)), strip.top()),
                               QPoint(qMin(width(), xAtFrame(measures.last().frame + 1) - 1), strip.bottom())),
                         QColor(120, 120, 120));
        for (int index = 0; index < measures.size(); ++index) {
            const PictureAnalysis::FrameClass frameClass = measures.at(index).measure.frameClass;
            if (frameClass == PictureAnalysis::FrameClass::Picture) continue;
            // One rectangle for a stretch of the same kind
            int last = index;
            while (last + 1 < measures.size() && measures.at(last + 1).measure.frameClass == frameClass) ++last;
            const qint32 endFrame = last + 1 < measures.size() ? measures.at(last + 1).frame : measures.at(last).frame;
            if (endFrame < viewFirst || measures.at(index).frame >= viewFirst + viewCount) {
                index = last;
                continue;
            }
            const int left = qMax(0, xAtFrame(measures.at(index).frame));
            painter.fillRect(QRect(QPoint(left, strip.top()),
                                   QPoint(qMin(width(), qMax(left + 1, xAtFrame(endFrame))), strip.bottom())),
                             frameClass == PictureAnalysis::FrameClass::Noise ? QColor(235, 125, 30) : QColor(0, 0, 0));
            index = last;
        }
    }

    // Each segment's number, and how far its active area is moved where
    // there is room, in the part of it that is in view. Written after the
    // frame lines and the current frame's fill, so that it stays readable.
    QFont labelFont = font();
    labelFont.setBold(true);
    painter.setFont(labelFont);
    painter.setPen(Qt::white);
    for (int index = 0; index < segments.size(); ++index) {
        const ExportSegment &segment = segments.at(index);
        const QRect shown = blocks.at(index).intersected(bar);
        QString label = QString::number(index + 1);
        QString offsets;
        if (segment.offsetX != 0) offsets += QStringLiteral("  X%1").arg(signedNumber(segment.offsetX));
        if (segment.offsetY != 0) offsets += QStringLiteral("  Y%1").arg(signedNumber(segment.offsetY));
        const QFontMetrics metrics(labelFont);
        if (metrics.horizontalAdvance(label + offsets) + 8 <= shown.width()) label += offsets;
        if (metrics.horizontalAdvance(label) + 4 <= shown.width()) {
            painter.drawText(shown.adjusted(0, 0, 0, -kContentStrip), Qt::AlignCenter, label);
        }
    }

    // The ruler under the bar: frame numbers at round steps (1, 2, 5, 10,
    // 20, ...), as close together as leaves each number its room. A mark is
    // at the middle of its frame, as the current frame's line is.
    QFont rulerFont = font();
    rulerFont.setPixelSize(kRulerLane - 4);
    painter.setFont(rulerFont);
    const QFontMetrics rulerMetrics(rulerFont);
    const qint64 room = static_cast<qint64>(rulerMetrics.horizontalAdvance(QString::number(frameCount)) + 12) * viewCount;
    qint64 step = 1;
    for (qint64 decade = 1; step * width() < room; decade *= 10) {
        for (const int multiple : {1, 2, 5}) {
            step = decade * multiple;
            if (step * width() >= room) break;
        }
    }
    const QColor rulerColour = palette().color(QPalette::WindowText);
    // Between the numbers, shorter marks where they are not too close to tell apart
    const qint64 smallStep = step % 5 == 0 ? step / 5 : step / 2;
    if (smallStep > 0 && smallStep * width() >= 4 * static_cast<qint64>(viewCount)) {
        painter.setPen(QColor(rulerColour.red(), rulerColour.green(), rulerColour.blue(), 90));
        for (qint64 frame = (viewFirst + smallStep - 1) / smallStep * smallStep; frame < viewFirst + viewCount;
             frame += smallStep) {
            const int x = (xAtFrame(static_cast<qint32>(frame)) + xAtFrame(static_cast<qint32>(frame + 1))) / 2;
            painter.drawLine(x, bar.bottom() + 1, x, bar.bottom() + 2);
        }
    }
    painter.setPen(QColor(rulerColour.red(), rulerColour.green(), rulerColour.blue(), 170));
    for (qint64 frame = (viewFirst + step - 1) / step * step; frame < viewFirst + viewCount; frame += step) {
        const int x = (xAtFrame(static_cast<qint32>(frame)) + xAtFrame(static_cast<qint32>(frame + 1))) / 2;
        painter.drawLine(x, bar.bottom() + 1, x, bar.bottom() + 3);
        // (a number that would be cut off by the end of the timeline is left out)
        const QString number = QString::number(frame);
        const int numberWidth = rulerMetrics.horizontalAdvance(number);
        if (x - numberWidth / 2 < 0 || x + (numberWidth + 1) / 2 > width()) continue;
        painter.drawText(QRect(x - numberWidth / 2 - 2, bar.bottom() + 4, numberWidth + 4, kRulerLane - 4),
                         Qt::AlignHCenter | Qt::AlignVCenter, number);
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
            const int last = xAtFrame(detected.lastFrame + 1) - 1;
            painter.drawLine(last, top, last, bottom);
            painter.drawLine(last, top, last - 5, top);
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
    }

    // A segment that is started, and the current frame: lines from the top
    // of the timeline down to the ruler, the current frame's in the middle of it
    if (pendingStart > 0) {
        painter.setPen(QPen(QColor(255, 220, 0), 2, Qt::DashLine));
        painter.drawLine(xAtFrame(pendingStart), rect().top(), xAtFrame(pendingStart), bar.bottom() + 3);
    }
    painter.setPen(QPen(QColor(230, 40, 40), 2));
    painter.drawLine((frameLeft + frameRight) / 2, rect().top(), (frameLeft + frameRight) / 2, bar.bottom() + 3);
}

void SegmentTimeline::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && frameCount > 0) emit frameClicked(frameAtX(event->position().toPoint().x()));
}

void SegmentTimeline::mouseMoveEvent(QMouseEvent *event)
{
    // (frameAtX keeps a drag past either end on the frames shown)
    if ((event->buttons() & Qt::LeftButton) && frameCount > 0) emit frameClicked(frameAtX(event->position().toPoint().x()));
}

// The wheel zooms about the pointer; with Shift, or turned sideways, it moves
// along the timeline
void SegmentTimeline::wheelEvent(QWheelEvent *event)
{
    const QPoint delta = event->angleDelta();
    if (frameCount <= 0 || delta.isNull()) {
        event->ignore();
        return;
    }
    const bool sideways = qAbs(delta.x()) > qAbs(delta.y());
    if (sideways || (event->modifiers() & Qt::ShiftModifier)) {
        const double notches = (sideways ? delta.x() : delta.y()) / 120.0;
        const qint32 step = qMax(1, viewCount / 8);
        setView(viewFirst - qRound(notches * step), viewCount);
    } else {
        zoom(std::pow(1.5, delta.y() / 120.0), event->position().toPoint().x());
    }
    event->accept();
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

    // Under it: where the timeline is in the source when zoomed in, and the zoom
    auto *zoomRow = new QHBoxLayout();
    // (clear of the window's edge at the right, as the rows under it are)
    zoomRow->setContentsMargins(0, 0, 10, 0);
    zoomRow->setSpacing(6);
    timelineScroll = new QScrollBar(Qt::Horizontal, this);
    timelineScroll->setObjectName(QStringLiteral("timelineScrollBar"));
    timelineScroll->setToolTip(tr("The part of the source the timeline shows"));
    zoomRow->addWidget(timelineScroll, 1);
    timelineViewLabel = new QLabel(this);
    timelineViewLabel->setObjectName(QStringLiteral("timelineViewLabel"));
    zoomRow->addWidget(timelineViewLabel);
    const QString wheelTip = tr("The mouse wheel over the timeline zooms about the pointer; with Shift it moves along.");
    const auto addZoomButton = [this, zoomRow](const QString &text, const QString &name, const QString &tip) {
        auto *button = new QToolButton(this);
        button->setText(text);
        button->setObjectName(name);
        button->setToolTip(tip);
        button->setAutoRepeat(true);
        button->setMinimumWidth(button->fontMetrics().horizontalAdvance(text) + 16);  // room around its text
        zoomRow->addWidget(button);
        return button;
    };
    zoomOutButton = addZoomButton(QStringLiteral("\u2212"), QStringLiteral("timelineZoomOutButton"),
                                  tr("Zoom the timeline out.\n%1").arg(wheelTip));
    zoomInButton = addZoomButton(QStringLiteral("+"), QStringLiteral("timelineZoomInButton"),
                                 tr("Zoom the timeline in on the current frame, down to %1 frames across.\n%2")
                                     .arg(kMinimumViewFrames).arg(wheelTip));
    zoomAllButton = addZoomButton(tr("All"), QStringLiteral("timelineZoomAllButton"), tr("Show the whole source"));
    zoomAllButton->setAutoRepeat(false);
    layout->addLayout(zoomRow);
    connect(zoomOutButton, &QToolButton::clicked, this, [this]() { timeline->zoom(0.5); });
    connect(zoomInButton, &QToolButton::clicked, this, [this]() { timeline->zoom(2.0); });
    connect(zoomAllButton, &QToolButton::clicked, this, [this]() { timeline->setView(1, frameCount); });
    connect(timelineScroll, &QScrollBar::valueChanged, this,
            [this](int value) { timeline->setView(value, timeline->viewFrames()); });
    connect(timeline, &SegmentTimeline::viewChanged, this, &EditSegmentsWidget::refreshTimelineView);

    // The controls: two rows that share their columns. Each has what it is
    // for at the left, its buttons, its settings, and what it has to say at
    // the right.
    auto *controls = new QGridLayout();
    controls->setContentsMargins(6, 2, 10, 6);
    controls->setHorizontalSpacing(6);
    controls->setVerticalSpacing(4);
    enum Column { TitleColumn, FirstButtonColumn, MoveColumn = FirstButtonColumn + 3, SettingsColumn, StatusColumn };
    controls->setColumnStretch(StatusColumn, 1);
    const QStringList rowTitles = {tr("Segments"), tr("Detect")};
    for (int row = 0; row < rowTitles.size(); ++row) {
        auto *title = new QLabel(rowTitles.at(row), this);
        QFont titleFont = title->font();
        titleFont.setBold(true);
        title->setFont(titleFont);
        controls->addWidget(title, row, TitleColumn);
    }
    // (a group of controls in one cell, set apart from the column before it)
    const auto addGroup = [controls](int row, int column, int columns = 1) {
        auto *group = new QHBoxLayout();
        group->setContentsMargins(10, 0, 0, 0);
        group->setSpacing(6);
        controls->addLayout(group, row, column, 1, columns);
        return group;
    };

    // Segments: make and remove them, go from one cut to the next, and
    // adjust the one under the current frame
    startButton = new QPushButton(tr("Segment start"), this);
    startButton->setObjectName(QStringLiteral("segmentStartButton"));
    startButton->setToolTip(tr("Start a segment at the current frame"));
    endButton = new QPushButton(tr("Segment end"), this);
    endButton->setObjectName(QStringLiteral("segmentEndButton"));
    endButton->setToolTip(tr("End the segment at the current frame"));
    removeButton = new QPushButton(tr("Remove"), this);
    removeButton->setObjectName(QStringLiteral("segmentRemoveButton"));
    removeButton->setToolTip(tr("Remove the segment at the current frame"));
    controls->addWidget(startButton, 0, FirstButtonColumn);
    controls->addWidget(endButton, 0, FirstButtonColumn + 1);
    controls->addWidget(removeButton, 0, FirstButtonColumn + 2);

    // To look at each cut: the last frame of one segment, the first of the next
    QHBoxLayout *boundaries = addGroup(0, MoveColumn);
    previousBoundaryButton = new QPushButton(tr("< Boundary"), this);
    previousBoundaryButton->setObjectName(QStringLiteral("previousBoundaryButton"));
    previousBoundaryButton->setToolTip(tr("Go to the segment start or end before the current frame"));
    nextBoundaryButton = new QPushButton(tr("Boundary >"), this);
    nextBoundaryButton->setObjectName(QStringLiteral("nextBoundaryButton"));
    nextBoundaryButton->setToolTip(tr("Go to the segment start or end after the current frame"));
    boundaries->addWidget(previousBoundaryButton);
    boundaries->addWidget(nextBoundaryButton);

    // Range of the segment under the playhead (its framing is set by dragging the
    // active area, or in the Video Parameters dialog)
    QHBoxLayout *segmentSettings = addGroup(0, SettingsColumn);
    const auto addSpin = [this, segmentSettings](const QString &label, qint32 minimum, qint32 maximum, qint32 step) {
        if (!segmentSettings->isEmpty()) segmentSettings->addSpacing(6);  // each label goes with the box after it
        segmentSettings->addWidget(new QLabel(label, this));
        auto *spin = new QSpinBox(this);
        spin->setRange(minimum, maximum);
        spin->setSingleStep(step);
        segmentSettings->addWidget(spin);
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
    segmentSettings->addStretch();
    summaryLabel = new StatusLabel(this);
    summaryLabel->setObjectName(QStringLiteral("segmentSummaryLabel"));
    controls->addWidget(summaryLabel, 0, StatusColumn);

    // Detection: all three work from one scan of the source, kept between uses
    scan = new PictureScan(this);
    autoSegmentButton = new QPushButton(tr("Auto segment"), this);
    autoSegmentButton->setObjectName(QStringLiteral("autoSegmentButton"));
    autoSegmentButton->setToolTip(tr("Make the segments from the picture itself: from its first frame to its last, with a "
                                     "new segment each time the picture moves left or right (another recording or "
                                     "source).\n"
                                     "Each segment's X offset puts the active area in the middle of its picture, so "
                                     "the black at the left and at the right of it is the same."));
    firstFrameButton = new QPushButton(tr("Find first frame"), this);
    firstFrameButton->setObjectName(QStringLiteral("findFirstFrameButton"));
    firstFrameButton->setToolTip(tr("Go to the first frame of the content, after the static and black before it"));
    lastFrameButton = new QPushButton(tr("Find last frame"), this);
    lastFrameButton->setObjectName(QStringLiteral("findLastFrameButton"));
    lastFrameButton->setToolTip(tr("Go to the last frame of the content, before the black and static after it"));
    controls->addWidget(autoSegmentButton, 1, FirstButtonColumn);
    controls->addWidget(firstFrameButton, 1, FirstButtonColumn + 1);
    controls->addWidget(lastFrameButton, 1, FirstButtonColumn + 2);

    QHBoxLayout *content = addGroup(1, MoveColumn);
    content->addWidget(new QLabel(tr("Content"), this));
    contentCombo = new QComboBox(this);
    contentCombo->setObjectName(QStringLiteral("detectContentComboBox"));
    contentCombo->addItem(tr("Picture"));
    contentCombo->addItem(tr("Picture and black"));
    contentCombo->setToolTip(tr("What the first and last frame are the first and last of.\n"
                                "Picture: black and static at the ends are left out.\n"
                                "Picture and black: only static is left out."));
    content->addWidget(contentCombo, 1);

    // (this row has less to set than the one above, so what it has to say
    // starts where its settings end and gets the room that leaves)
    QHBoxLayout *detectSettings = addGroup(1, SettingsColumn, 2);
    detectSettings->addWidget(new QLabel(tr("Minimum shift"), this));
    minimumShiftSpin = new QDoubleSpinBox(this);
    minimumShiftSpin->setObjectName(QStringLiteral("detectMinimumShiftSpinBox"));
    minimumShiftSpin->setRange(1.0, 100.0);
    minimumShiftSpin->setDecimals(0);
    minimumShiftSpin->setValue(1.0);
    minimumShiftSpin->setSuffix(tr(" samples"));
    minimumShiftSpin->setToolTip(tr("How far the picture must move for a new segment, measured at the middle of its left "
                                    "and right edges. At 1, the black on the two sides of a segment stays within about "
                                    "2 samples of equal; a higher number makes fewer segments and lets it get more uneven.\n"
                                    "A move that lasts under 12 frames is taken for a dropout and ignored."));
    detectSettings->addWidget(minimumShiftSpin);
    detectSettings->addSpacing(10);
    markersButton = new QPushButton(tr("Markers from segments"), this);
    markersButton->setObjectName(QStringLiteral("segmentMarkersButton"));
    markersButton->setToolTip(tr("Put a marker on the first frame of each segment, named \"Segment 1\", \"Segment 2\", ...\n"
                                 "Markers show on the position slider, and the skip buttons beside Play jump from one "
                                 "to the next. An export with metadata writes them as chapters.\n"
                                 "Pressing this again replaces the markers it made before; markers you added or renamed "
                                 "yourself stay."));
    detectSettings->addWidget(markersButton);
    connect(markersButton, &QPushButton::clicked, this, [this]() {
        QVector<qint32> segmentStarts;
        for (const ExportSegment &segment : segments) segmentStarts.append(segment.start);
        emit markersRequested(segmentStarts);
        scanLabel->setText(tr("Markers set on the %1 segment starts: the skip buttons beside Play jump between them.")
                               .arg(segmentStarts.size()));
    });

    // What the detection is doing, and what it found
    detectSettings->addSpacing(10);
    scanProgress = new QProgressBar(this);
    scanProgress->setMaximumWidth(220);
    scanProgress->setTextVisible(true);
    scanProgress->hide();
    detectSettings->addWidget(scanProgress);
    cancelScanButton = new QPushButton(tr("Cancel"), this);
    cancelScanButton->hide();
    detectSettings->addWidget(cancelScanButton);
    scanLabel = new StatusLabel(this);
    scanLabel->setObjectName(QStringLiteral("detectStatusLabel"));
    detectSettings->addWidget(scanLabel, 1);
    layout->addLayout(controls);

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
    refreshTimelineView();
}

void EditSegmentsWidget::setSource(qint32 _frameCount, const QString &segmentsJson)
{
    frameCount = _frameCount;
    pendingStart = 0;
    segments.clear();
    timeline->setView(1, frameCount);  // a new source is shown whole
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
    setActiveArea(source.geometry.activeVideoStart, source.geometry.activeVideoEnd);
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
    // Each run's active area goes in the middle of its picture, so that the
    // black left and right of it is the same. An edge of the picture is where
    // its level is halfway up, and sample n reaches from n - 0.5 to n + 0.5,
    // so the area reaches from its start - 0.5 to its end - 0.5.
    const double areaMiddle = (activeAreaStart + activeAreaEnd - 1) / 2.0;
    bool placed = false;
    for (const PictureAnalysis::Run &run : result.runs) placed = placed || run.hasEdges;
    placed = placed && activeAreaEnd > activeAreaStart;
    // Up and down is not detected: the segments keep what the one shown has
    const int shown = segmentAt(currentFrame);
    const qint32 offsetY = shown >= 0 ? segments.at(shown).offsetY : 0;

    QVector<ExportSegment> detected;
    for (const PictureAnalysis::Run &run : result.runs) {
        ExportSegment segment;
        segment.start = run.start;
        segment.end = run.end;
        segment.offsetX = placed ? qRound(run.position - areaMiddle) : 0;
        segment.offsetY = offsetY;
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

void EditSegmentsWidget::setActiveArea(qint32 start, qint32 end)
{
    activeAreaStart = start;
    activeAreaEnd = end;
}

// The scroll bar and the zoom buttons, from what the timeline shows
void EditSegmentsWidget::refreshTimelineView()
{
    const qint32 first = timeline->viewFirstFrame();
    const qint32 frames = timeline->viewFrames();
    const bool zoomed = frameCount > 0 && frames < frameCount;
    {
        const QSignalBlocker blocker(timelineScroll);
        timelineScroll->setRange(1, qMax(1, frameCount - frames + 1));
        timelineScroll->setPageStep(qMax(1, frames));
        timelineScroll->setSingleStep(qMax(1, frames / 20));
        timelineScroll->setValue(first);
    }
    timelineScroll->setEnabled(zoomed);
    timelineViewLabel->setText(zoomed ? tr("Frames %1 to %2").arg(first).arg(first + frames - 1) : QString());
    zoomOutButton->setEnabled(zoomed);
    zoomAllButton->setEnabled(zoomed);
    zoomInButton->setEnabled(frameCount > 0 && frames > qMin(frameCount, kMinimumViewFrames));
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
    markersButton->setEnabled(!segments.isEmpty());
    const bool canDetect = frameCount > 0 && scan->hasSource() && !scan->isRunning();
    for (QWidget *control : std::initializer_list<QWidget *>{autoSegmentButton, firstFrameButton, lastFrameButton,
                                                             contentCombo, minimumShiftSpin}) {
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
