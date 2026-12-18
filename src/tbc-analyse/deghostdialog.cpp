/************************************************************************

    deghostdialog.cpp

    tbc-analyse - TBC output analysis GUI
    Deghost (multipath cancellation) and Y/C delay dialog

    This file is part of tbc-tools.
    SPDX-License-Identifier: GPL-3.0-or-later

************************************************************************/

#include "deghostdialog.h"

#include "tbcmetadata.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QComboBox>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <atomic>
#include <cmath>

// ---------------------------------------------------------------------------
// XYPad

XYPad::XYPad(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(false);
    setCursor(Qt::CrossCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void XYPad::setRanges(double xMin, double xMax, double yMin, double yMax)
{
    x0 = xMin;
    x1 = xMax;
    y0 = yMin;
    y1 = yMax;
    update();
}

void XYPad::setAxisLabels(const QString &xLabel, const QString &yLabel)
{
    xName = xLabel;
    yName = yLabel;
    update();
}

void XYPad::setValue(double x, double y)
{
    current = QPointF(std::clamp(x, x0, x1), std::clamp(y, y0, y1));
    update();
}

QRectF XYPad::plotRect() const
{
    const QFontMetrics fm(font());
    const int numbers = std::max(fm.horizontalAdvance(QString::number(y0, 'g', 4)),
                                 fm.horizontalAdvance(QString::number(y1, 'g', 4)));
    const double left = fm.height() + numbers + 10;
    return QRectF(left, fm.height() / 2.0 + 2, width() - left - 8, height() - 2.5 * fm.height() - 6);
}

QPointF XYPad::toWidget(double x, double y) const
{
    const QRectF r = plotRect();
    return QPointF(r.left() + (x - x0) / (x1 - x0) * r.width(), r.bottom() - (y - y0) / (y1 - y0) * r.height());
}

void XYPad::setFromWidget(const QPointF &p, Qt::KeyboardModifiers mods)
{
    const QRectF r = plotRect();
    double x = x0 + (p.x() - r.left()) / r.width() * (x1 - x0);
    double y = y0 + (r.bottom() - p.y()) / r.height() * (y1 - y0);
    // Shift locks the vertical axis, Ctrl locks the horizontal axis
    if (mods & Qt::ShiftModifier) y = current.y();
    if (mods & Qt::ControlModifier) x = current.x();
    setValue(x, y);
    emit valueChanged(current.x(), current.y());
}

void XYPad::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) setFromWidget(event->position(), event->modifiers());
}

void XYPad::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton) setFromWidget(event->position(), event->modifiers());
}

void XYPad::mouseDoubleClickEvent(QMouseEvent *)
{
    // Back to the origin (or the nearest point of the range to it)
    setValue((x0 <= 0.0 && x1 >= 0.0) ? 0.0 : current.x(), 0.0);
    emit valueChanged(current.x(), current.y());
}

void XYPad::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QRectF r = plotRect();

    p.fillRect(r, pal.color(isEnabled() ? QPalette::Base : QPalette::Window));
    QColor gridColour = pal.color(QPalette::Text);
    gridColour.setAlpha(35);
    QColor axisColour = pal.color(QPalette::Text);
    axisColour.setAlpha(110);

    // Grid: 10 divisions each way
    p.setPen(QPen(gridColour, 1));
    for (int i = 1; i < 10; i++) {
        const double gx = r.left() + r.width() * i / 10.0;
        const double gy = r.top() + r.height() * i / 10.0;
        p.drawLine(QPointF(gx, r.top()), QPointF(gx, r.bottom()));
        p.drawLine(QPointF(r.left(), gy), QPointF(r.right(), gy));
    }

    // Zero axes
    p.setPen(QPen(axisColour, 1));
    if (x0 < 0.0 && x1 > 0.0) {
        const double zx = toWidget(0.0, 0.0).x();
        p.drawLine(QPointF(zx, r.top()), QPointF(zx, r.bottom()));
    }
    if (y0 < 0.0 && y1 > 0.0) {
        const double zy = toWidget(0.0, 0.0).y();
        p.drawLine(QPointF(r.left(), zy), QPointF(r.right(), zy));
    }
    p.setPen(QPen(axisColour, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);

    // Axis labels and ranges
    p.setPen(pal.color(isEnabled() ? QPalette::Text : QPalette::PlaceholderText));
    const QFontMetrics fm(font());
    p.drawText(QRectF(r.left(), r.bottom() + 2, r.width(), fm.height()), Qt::AlignHCenter, xName);
    p.drawText(QRectF(r.left(), r.bottom() + 2, r.width(), fm.height()), Qt::AlignLeft, QString::number(x0, 'g', 4));
    p.drawText(QRectF(r.left(), r.bottom() + 2, r.width(), fm.height()), Qt::AlignRight, QString::number(x1, 'g', 4));
    const double numbersRight = r.left() - 4;
    p.drawText(QRectF(0, r.top() - fm.height() / 2.0, numbersRight, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
               QString::number(y1, 'g', 4));
    p.drawText(QRectF(0, r.bottom() - fm.height() / 2.0, numbersRight, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
               QString::number(y0, 'g', 4));
    p.save();
    p.translate(fm.height() - 2, r.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-r.height() / 2, -fm.height(), r.height(), fm.height()), Qt::AlignHCenter, yName);
    p.restore();

    // Point with crosshair
    const QPointF c = toWidget(current.x(), current.y());
    QColor hl = pal.color(QPalette::Highlight);
    if (!isEnabled()) hl.setAlpha(80);
    hl.setAlpha(std::min(hl.alpha(), 120));
    p.setPen(QPen(hl, 1, Qt::DashLine));
    p.drawLine(QPointF(c.x(), r.top()), QPointF(c.x(), r.bottom()));
    p.drawLine(QPointF(r.left(), c.y()), QPointF(r.right(), c.y()));
    hl.setAlpha(isEnabled() ? 255 : 80);
    p.setPen(QPen(pal.color(QPalette::Base), 2));
    p.setBrush(hl);
    p.drawEllipse(c, 6, 6);
}

// ---------------------------------------------------------------------------
// DeghostDialog

DeghostDialog::DeghostDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Deghost"));
    setModal(false);
    buildUi();
    connect(&estimateWatcher, &QFutureWatcher<Deghost::EstimateResult>::finished, this, &DeghostDialog::estimateFinished);
    clearSource();
}

DeghostDialog::~DeghostDialog()
{
    estimateWatcher.waitForFinished();
    for (Stage *st : stages) delete st;
}

static QDoubleSpinBox *makeSpin(QWidget *parent, double min, double max, double step, int decimals, const QString &suffix)
{
    auto *spin = new QDoubleSpinBox(parent);
    spin->setRange(min, max);
    spin->setSingleStep(step);
    spin->setDecimals(decimals);
    spin->setSuffix(suffix);
    spin->setKeyboardTracking(false);
    spin->setAccelerated(true);
    return spin;
}

void DeghostDialog::buildUi()
{
    auto *mainLayout = new QVBoxLayout(this);

    changeTimer = new QTimer(this);
    changeTimer->setSingleShot(true);
    changeTimer->setInterval(40);
    connect(changeTimer, &QTimer::timeout, this, &DeghostDialog::settingsChanged);

    // ---- Deghost: one tab per stage, each applied on the result of the one before
    deghostGroup = new QGroupBox(tr("Deghost (multipath / antenna ghost cancellation)"), this);
    auto *dg = new QVBoxLayout(deghostGroup);
    tabs = new QTabWidget(deghostGroup);
    tabs->setTabsClosable(true);
    tabs->setMovable(false);
    addStageButton = new QToolButton(tabs);
    addStageButton->setText(QStringLiteral("+"));
    addStageButton->setToolTip(tr("Add a deghost stage: it works on the result of the stages before it, "
                                  "so Detect in the new stage measures the ghost that is left"));
    tabs->setCornerWidget(addStageButton, Qt::TopRightCorner);
    dg->addWidget(tabs, 1);
    mainLayout->addWidget(deghostGroup, 1);

    // ---- Buttons
    auto *buttons = new QHBoxLayout();
    writeButton = new QPushButton(tr("Write Corrected TBC..."), this);
    writeButton->setToolTip(tr("Write a new .tbc with these corrections baked in (metadata and chroma TBC "
                               "are carried over), so the normal export uses them"));
    auto *closeButton = new QPushButton(tr("Close"), this);
    buttons->addWidget(writeButton);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    mainLayout->addLayout(buttons);

    mainLayout->setSizeConstraint(QLayout::SetMinimumSize);
    resize(600, 920);

    connect(closeButton, &QPushButton::clicked, this, &QDialog::hide);
    connect(writeButton, &QPushButton::clicked, this, [this]() { writeTbc(false); });
    connect(addStageButton, &QToolButton::clicked, this, [this]() {
        Stage *st = addStage();
        tabs->setCurrentWidget(st->page);
        updateEnables();
    });
    connect(tabs, &QTabWidget::tabCloseRequested, this, [this](int index) { removeStage(index); });

    addStage();
}

DeghostDialog::Stage *DeghostDialog::addStage()
{
    auto *st = new Stage;
    st->page = new QWidget(tabs);
    auto *dg = new QVBoxLayout(st->page);
    st->on = new QCheckBox(tr("Enable"), st->page);
    dg->addWidget(st->on);

    auto *detectRow = new QHBoxLayout();
    st->detectHere = new QPushButton(tr("Detect Here"), st->page);
    st->detectHere->setToolTip(tr("Measure the ghost from the blank VBI lines around the current field "
                                  "(after the stages before this one)"));
    st->range = new QSpinBox(st->page);
    st->range->setRange(60, 100000);
    st->range->setSingleStep(300);
    st->range->setValue(1800);
    st->range->setPrefix(QStringLiteral("± "));
    st->range->setSuffix(tr(" fields"));
    st->range->setToolTip(tr("How many fields around the current position to measure"));
    st->detectAll = new QPushButton(tr("Detect Whole Tape"), st->page);
    st->measureOn = new QComboBox(st->page);
    st->measureOn->addItem(tr("Measure on: VBI (picture if none)"));
    st->measureOn->addItem(tr("Measure on: whole picture"));
    st->measureOn->setToolTip(tr("Where Detect measures the ghost. The blank VBI lines are the cleanest "
                                 "reference; when a capture has none (or they mislead, as with short "
                                 "close-in echoes) the whole picture is used: the echo that leaves its "
                                 "spectrum and the end of every sync pulse flattest."));
    detectRow->addWidget(st->detectHere);
    detectRow->addWidget(st->range);
    detectRow->addStretch(1);
    detectRow->addWidget(st->detectAll);
    detectRow->addWidget(st->measureOn);
    dg->addLayout(detectRow);

    st->status = new QLabel(st->page);
    st->status->setWordWrap(true);
    dg->addWidget(st->status);

    st->pad = new XYPad(st->page);
    st->pad->setRanges(5.0, 300.0, -0.5, 0.5);
    st->pad->setAxisLabels(tr("Delay (samples)"), tr("Amplitude"));
    st->pad->setToolTip(tr("Drag to set the main echo. Shift: horizontal only, Ctrl: vertical only, "
                           "double-click: amplitude 0"));
    st->pad->setMinimumHeight(180);
    dg->addWidget(st->pad, 1);

    auto *grid = new QGridLayout();
    st->tau = makeSpin(st->page, 5.0, 300.0, 0.05, 2, tr(" samples"));
    st->amp = makeSpin(st->page, -0.6, 0.6, 0.001, 3, QString());
    grid->addWidget(new QLabel(tr("Echo 1 delay:"), st->page), 0, 0);
    grid->addWidget(st->tau, 0, 1);
    grid->addWidget(new QLabel(tr("amplitude:"), st->page), 0, 2);
    grid->addWidget(st->amp, 0, 3);
    st->echo2 = new QCheckBox(tr("Echo 2 delay:"), st->page);
    st->tau2 = makeSpin(st->page, 5.0, 600.0, 0.05, 2, tr(" samples"));
    st->amp2 = makeSpin(st->page, -0.6, 0.6, 0.001, 3, QString());
    grid->addWidget(st->echo2, 1, 0);
    grid->addWidget(st->tau2, 1, 1);
    grid->addWidget(new QLabel(tr("amplitude:"), st->page), 1, 2);
    grid->addWidget(st->amp2, 1, 3);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(3, 1);
    dg->addLayout(grid);

    st->refined = new QCheckBox(tr("Use the refined FIR kernel from detection (editing the values switches it off)"),
                                st->page);
    dg->addWidget(st->refined);

    stages.push_back(st);
    tabs->addTab(st->page, QString());
    renumberTabs();
    resetStage(*st);

    connect(st->detectHere, &QPushButton::clicked, this, [this, st]() { startEstimate(*st, false); });
    connect(st->detectAll, &QPushButton::clicked, this, [this, st]() { startEstimate(*st, true); });
    connect(st->on, &QCheckBox::toggled, this, [this, st]() {
        if (updating) return;
        updateStatus(*st);
        emitChanged();
    });
    connect(st->pad, &XYPad::valueChanged, this, [this, st](double x, double y) {
        if (updating) return;
        updating = true;
        st->tau->setValue(x);
        st->amp->setValue(y);
        updating = false;
        manualEdited(*st);
    });
    for (QDoubleSpinBox *sp : {st->tau, st->amp, st->tau2, st->amp2}) {
        connect(sp, &QDoubleSpinBox::valueChanged, this, [this, st]() {
            if (updating) return;
            syncPad(*st);
            manualEdited(*st);
        });
    }
    connect(st->echo2, &QCheckBox::toggled, this, [this, st]() {
        if (updating) return;
        manualEdited(*st);
    });
    connect(st->refined, &QCheckBox::toggled, this, [this, st]() {
        if (updating) return;
        updateStatus(*st);
        emitChanged();
    });
    return st;
}

void DeghostDialog::removeStage(int index)
{
    if (index <= 0 || index >= static_cast<int>(stages.size())) return;  // the first stage stays
    Stage *st = stages[index];
    if (estimating == st) return;  // still measuring
    tabs->removeTab(index);
    st->page->deleteLater();
    stages.erase(stages.begin() + index);
    delete st;
    renumberTabs();
    for (Stage *s : stages) updateStatus(*s);
    emitChanged();
}

void DeghostDialog::renumberTabs()
{
    for (int i = 0; i < static_cast<int>(stages.size()); i++) {
        tabs->setTabText(i, tr("Stage %1").arg(i + 1));
        // The first stage cannot be closed
        if (QWidget *closeButton = tabs->tabBar()->tabButton(i, QTabBar::RightSide)) closeButton->setVisible(i > 0);
    }
}

int DeghostDialog::indexOf(const Stage *stage) const
{
    for (int i = 0; i < static_cast<int>(stages.size()); i++) {
        if (stages[i] == stage) return i;
    }
    return -1;
}

void DeghostDialog::resetStage(Stage &st)
{
    updating = true;
    st.reference = 0.0;
    st.haveRefined = false;
    st.refinedKernels.clear();
    st.on->setChecked(false);
    st.tau->setValue(80.0);
    st.amp->setValue(0.0);
    st.echo2->setChecked(false);
    st.tau2->setValue(170.0);
    st.amp2->setValue(0.0);
    st.refined->setChecked(false);
    updating = false;
    syncPad(st);
    updateStatus(st);
}

void DeghostDialog::syncPad(Stage &st)
{
    st.pad->setValue(st.tau->value(), st.amp->value());
}

void DeghostDialog::emitChanged()
{
    changeTimer->start();
}

void DeghostDialog::manualEdited(Stage &st)
{
    if (st.refined->isChecked()) {
        updating = true;
        st.refined->setChecked(false);
        updating = false;
    }
    if (st.reference <= 0.0 && !lumaFile.isEmpty()) {
        // The blanking level the ghost is referenced to (the same for every stage)
        double ref = 0.0;
        for (Stage *other : stages) {
            if (other->reference > 0.0) ref = other->reference;
        }
        if (ref <= 0.0) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            ref = Deghost::measureReference(lumaFile, geometry, 0, fields);
            QApplication::restoreOverrideCursor();
        }
        st.reference = ref;
    }
    if (!st.on->isChecked() && std::abs(st.amp->value()) > 0.0) {
        updating = true;
        st.on->setChecked(true);
        updating = false;
    }
    updateStatus(st);
    emitChanged();
}

Deghost::Settings DeghostDialog::stageSettings(const Stage &st) const
{
    Deghost::Settings s;
    s.reference = st.reference;
    s.deghostEnabled = st.on->isChecked() && !lumaFile.isEmpty() && st.reference > 0.0;
    if (st.refined->isChecked() && st.haveRefined) {
        s.kernels = st.refinedKernels;
    } else {
        if (std::abs(st.amp->value()) > 0.0) {
            s.kernels.push_back(Deghost::kernelFromEcho({st.tau->value(), st.amp->value()}));
        }
        if (st.echo2->isChecked() && std::abs(st.amp2->value()) > 0.0) {
            s.kernels.push_back(Deghost::kernelFromEcho({st.tau2->value(), st.amp2->value()}));
        }
    }
    return s;
}

Deghost::Chain DeghostDialog::settings() const
{
    Deghost::Chain chain;
    for (const Stage *st : stages) {
        Deghost::Settings s = stageSettings(*st);
        if (s.deghostActive()) chain.push_back(std::move(s));
    }
    return chain;
}

Deghost::Chain DeghostDialog::chainBefore(const Stage &stage) const
{
    Deghost::Chain chain;
    for (const Stage *st : stages) {
        if (st == &stage) break;
        Deghost::Settings s = stageSettings(*st);
        if (s.deghostActive()) chain.push_back(std::move(s));
    }
    return chain;
}

void DeghostDialog::setSource(const QString &lumaTbc, const QString &chromaTbc, const QString &metadata,
                              const Deghost::Geometry &geo, qint32 numberOfFields)
{
    estimateWatcher.waitForFinished();
    estimating = nullptr;
    lumaFile = lumaTbc;
    chromaFile = chromaTbc;
    metadataFile = metadata;
    geometry = geo;
    fields = numberOfFields;

    // A new source starts uncorrected (a corrected TBC must not be corrected twice), one stage
    while (stages.size() > 1) {
        Stage *st = stages.back();
        tabs->removeTab(static_cast<int>(stages.size()) - 1);
        st->page->deleteLater();
        stages.pop_back();
        delete st;
    }
    renumberTabs();
    for (Stage *st : stages) resetStage(*st);
    updateEnables();
}

void DeghostDialog::clearSource()
{
    setSource(QString(), QString(), QString(), Deghost::Geometry(), 0);
}

void DeghostDialog::updateEnables()
{
    const bool haveSource = !lumaFile.isEmpty();
    const bool busy = estimateWatcher.isRunning();
    deghostGroup->setEnabled(haveSource);
    addStageButton->setEnabled(haveSource);
    for (Stage *st : stages) {
        st->detectHere->setEnabled(haveSource && !busy);
        st->detectAll->setEnabled(haveSource && !busy);
        st->measureOn->setEnabled(haveSource && !busy);
        st->refined->setEnabled(st->haveRefined);
    }
    writeButton->setEnabled(haveSource && !busy);
}

void DeghostDialog::updateStatus(Stage &st)
{
    const int index = indexOf(&st);
    const QString after = index > 0 ? tr(" (works on the result of stage %1)").arg(index) : QString();
    if (lumaFile.isEmpty()) {
        st.status->setText(tr("No source loaded."));
        return;
    }
    if (estimating == &st && estimateWatcher.isRunning()) {
        st.status->setText(tr("Measuring...") + after);
    } else if (!st.on->isChecked()) {
        st.status->setText(tr("Off. Use Detect to measure the ghost from the blank VBI lines, "
                              "or drag the point to set it by eye.")
                           + after);
    } else {
        const Deghost::Settings s = stageSettings(st);
        QStringList parts;
        for (const Deghost::Kernel &k : s.kernels) {
            parts << tr("delay %1 samples, amplitude %2").arg(k.delay(), 0, 'f', 1).arg(k.gain(), 0, 'f', 3);
        }
        QString text = parts.isEmpty() ? tr("On, but no echo is set.") : tr("Cancelling: ") + parts.join(QStringLiteral("; "));
        text += tr(" | reference %1").arg(st.reference, 0, 'f', 0);
        if (st.refined->isChecked() && st.haveRefined) text += tr(" | refined kernel");
        st.status->setText(text + after);
    }
}

void DeghostDialog::startEstimate(Stage &st, bool wholeTape)
{
    if (lumaFile.isEmpty() || estimateWatcher.isRunning()) return;
    qint32 f0 = 0, f1 = fields;
    if (!wholeTape) {
        const qint32 here = currentField ? std::max(0, currentField() - 1) : 0;
        const qint32 half = st.range->value();
        f0 = std::max(0, here - half);
        f1 = std::min(fields, here + half);
    }
    const QString file = lumaFile;
    const Deghost::Geometry geo = geometry;
    Deghost::EstimateOptions options;
    if (wholeTape) options.sampleFields = 600;
    options.before = chainBefore(st);  // measure what the earlier stages left
    options.wholePictureOnly = st.measureOn->currentIndex() == 1;
    estimating = &st;
    estimateWatcher.setFuture(QtConcurrent::run([file, geo, f0, f1, options]() {
        return Deghost::estimate(file, geo, f0, f1, options);
    }));
    updateEnables();
    updateStatus(st);
}

void DeghostDialog::estimateFinished()
{
    Stage *st = estimating;
    estimating = nullptr;
    const Deghost::EstimateResult r = estimateWatcher.result();
    updateEnables();
    if (!st || indexOf(st) < 0) return;
    if (!r.ok) {
        updateStatus(*st);
        st->status->setText(tr("Detection failed: %1").arg(r.message));
        return;
    }
    applyEstimate(*st, r);
}

void DeghostDialog::applyEstimate(Stage &st, const Deghost::EstimateResult &r)
{
    st.reference = r.reference;
    st.refinedKernels = r.kernels;
    st.haveRefined = !r.kernels.empty();

    updating = true;
    if (!r.echoes.empty()) {
        st.tau->setValue(r.echoes[0].tau);
        st.amp->setValue(r.echoes[0].amp);
    } else {
        st.amp->setValue(0.0);
    }
    st.echo2->setChecked(r.echoes.size() > 1);
    if (r.echoes.size() > 1) {
        st.tau2->setValue(r.echoes[1].tau);
        st.amp2->setValue(r.echoes[1].amp);
    }
    st.refined->setChecked(st.haveRefined);
    st.on->setChecked(st.haveRefined);
    updating = false;
    syncPad(st);
    updateEnables();
    updateStatus(st);

    if (r.wholePicture) {
        const QString where = st.measureOn->currentIndex() == 1
                                  ? tr("measured on the whole picture (%1 lines)").arg(r.linesUsed)
                                  : tr("no usable VBI: measured on the whole picture (%1 lines)").arg(r.linesUsed);
        if (r.kernels.empty()) {
            st.status->setText(tr("No significant ghost found, %1.").arg(where));
        } else {
            st.status->setText(st.status->text()
                               + tr(" | %1, %2% of the echo ripple left").arg(where).arg(r.residualPercent, 0, 'f', 1));
        }
    } else if (r.kernels.empty()) {
        st.status->setText(tr("No significant ghost found (%1 VBI lines measured).").arg(r.linesUsed));
    } else {
        st.status->setText(st.status->text()
                           + tr(" | residual %1% of the original ghost on %2 VBI lines")
                                 .arg(r.residualPercent, 0, 'f', 1)
                                 .arg(r.linesUsed));
        if (r.pictureEchoes > 0) {
            QStringList list;
            for (size_t k = r.echoes.size() - r.pictureEchoes; k < r.echoes.size(); k++) {
                list << tr("%1 samples, %2").arg(r.echoes[k].tau, 0, 'f', 2).arg(r.echoes[k].amp, 0, 'f', 3);
            }
            st.status->setText(st.status->text()
                               + tr(" | found only in the picture (not in the VBI): %1").arg(list.join(QStringLiteral("; "))));
        }
    }
    emitChanged();
}

void DeghostDialog::writeCut()
{
    writeTbc(true);
}

void DeghostDialog::writeTbc(bool cutting)
{
    if (lumaFile.isEmpty()) return;
    QWidget *dialogParent = isVisible() ? static_cast<QWidget *>(this) : parentWidget();
    const Deghost::Chain s = settings();
    const bool correcting = !Deghost::isIdentity(s);
    cutting = cutting && static_cast<bool>(inOutProvider);
    if (!correcting && !cutting) {
        QMessageBox::information(dialogParent, cutting ? tr("Cut") : windowTitle(), tr("Nothing to write: no correction is switched on."));
        return;
    }
    QPair<int, int> inOut(1, 1);
    if (cutting) {
        inOut = inOutProvider();
        if (inOut.second < inOut.first) {
            QMessageBox::warning(dialogParent, cutting ? tr("Cut") : windowTitle(), tr("The Out point is before the In point."));
            return;
        }
    }

    const QFileInfo in(lumaFile);
    const QString suffix = correcting ? (cutting ? QStringLiteral("_corrected_cut") : QStringLiteral("_corrected"))
                                      : QStringLiteral("_cut");
    const QString suggested = in.dir().filePath(in.completeBaseName() + suffix + QStringLiteral(".tbc"));
    QString title = tr("Write Corrected TBC");
    if (cutting) {
        title = tr("Cut frames %1 to %2 (%3 frames)").arg(inOut.first).arg(inOut.second).arg(inOut.second - inOut.first + 1);
        if (correcting) title += tr(" with deghost");
    }
    QString out = QFileDialog::getSaveFileName(dialogParent, title, suggested, tr("TBC files (*.tbc)"));
    if (out.isEmpty()) return;
    if (!out.endsWith(QStringLiteral(".tbc"), Qt::CaseInsensitive)) out += QStringLiteral(".tbc");
    if (QFileInfo(out).absoluteFilePath() == in.absoluteFilePath()
        || (!chromaFile.isEmpty() && QFileInfo(out).absoluteFilePath() == QFileInfo(chromaFile).absoluteFilePath())) {
        QMessageBox::warning(dialogParent, cutting ? tr("Cut") : windowTitle(), tr("Choose a different file name from the source."));
        return;
    }
    const QString outChroma = out.left(out.size() - 4) + QStringLiteral("_chroma.tbc");

    QProgressDialog progress(tr("Writing TBC..."), tr("Cancel"), 0, 1000, dialogParent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setValue(0);

    std::atomic<qint32> done{0}, total{1}, stage{0};
    std::atomic<bool> cancel{false};
    const QString inFile = lumaFile, chroma = chromaFile, meta = metadataFile;
    const Deghost::Geometry geo = geometry;
    const int stages = (cutting && !chroma.isEmpty()) ? 2 : 1;

    auto worker = [&, inFile, chroma, meta, geo, s, out, outChroma, cutting, inOut]() -> QString {
        auto report = [&](qint32 d, qint32 t) {
            done = d;
            total = t;
            return !cancel.load();
        };

        // Field range: whole frames from the In point's first field to the Out point's second field
        qint32 f0 = 0, f1 = -1;
        TbcMetaData metaIn;
        if (cutting) {
            if (meta.isEmpty() || !metaIn.read(meta)) return tr("Could not read the metadata %1").arg(meta);
            const qint32 a = metaIn.getFirstFieldNumber(inOut.first);
            const qint32 b = metaIn.getSecondFieldNumber(inOut.second);
            const qint32 c = metaIn.getSecondFieldNumber(inOut.first);
            const qint32 d = metaIn.getFirstFieldNumber(inOut.second);
            if (a < 1 || b < 1) return tr("Could not map the In/Out frames to fields");
            f0 = std::min({a, b, c, d}) - 1;
            f1 = std::max({a, b, c, d});
        }

        QString error;
        stage = 0;
        if (!Deghost::writeCorrectedTbc(inFile, out, geo, s, report, &error, f0, f1)) return error;

        // Chroma: untouched. Whole file: link (Unix) or copy. Cut: copy the same field range.
        if (!chroma.isEmpty() && QFileInfo::exists(chroma)) {
            QFile::remove(outChroma);
            if (cutting) {
                stage = 1;
                if (!Deghost::writeCorrectedTbc(chroma, outChroma, geo, Deghost::Chain(), report, &error, f0, f1)) {
                    return error;
                }
            } else {
#ifdef Q_OS_UNIX
                QFile::link(QFileInfo(chroma).absoluteFilePath(), outChroma);
#else
                QFile::copy(chroma, outChroma);
#endif
            }
        }

        // Metadata
        const bool metaIsJson = meta.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive);
        const QString outMeta = out + (metaIsJson ? QStringLiteral(".json") : QStringLiteral(".db"));
        QFile::remove(outMeta);
        if (cutting) {
            TbcMetaData metaOut;
            TbcMetaData::VideoParameters vp = metaIn.getVideoParameters();
            metaOut.setVideoParameters(vp);
            metaOut.setPcmAudioParameters(metaIn.getPcmAudioParameters());
            for (qint32 f = f0; f < f1; f++) metaOut.appendField(metaIn.getField(f + 1));
            if (!metaOut.write(outMeta)) return tr("Could not write the metadata %1").arg(outMeta);
        } else {
            if (meta.isEmpty() || !QFile::copy(meta, outMeta)) return tr("Could not copy the metadata %1").arg(meta);
        }
        return QString();
    };

    QFutureWatcher<QString> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcher<QString>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run(worker));

    QTimer poll;
    connect(&poll, &QTimer::timeout, this, [&]() {
        const qint32 t = std::max(1, total.load());
        const QString what = stage.load() == 0 ? tr("luma") : tr("chroma");
        progress.setLabelText(tr("Writing %1... %2 / %3 fields").arg(what).arg(done.load()).arg(t));
        progress.setValue(static_cast<int>(1000.0 * (stage.load() + static_cast<double>(done.load()) / t) / stages));
        if (progress.wasCanceled()) cancel = true;
    });
    poll.start(200);
    loop.exec();
    poll.stop();
    progress.setValue(1000);

    const QString error = watcher.result();
    if (!error.isEmpty()) {
        QMessageBox::warning(dialogParent, title, tr("Writing failed: %1").arg(error));
        return;
    }
    QString note;
    if (cutting) note = tr("\n\nAudio files (.flac/.pcm/.wav) beside the TBC are not cut.");
    const auto answer = QMessageBox::question(dialogParent, title,
                                              tr("Wrote %1.%2\n\nOpen it now?").arg(QFileInfo(out).fileName(), note));
    if (answer == QMessageBox::Yes) emit openTbcRequested(out);
}
