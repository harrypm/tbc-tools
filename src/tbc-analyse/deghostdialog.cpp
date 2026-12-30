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
#include <QInputDialog>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <atomic>
#include <cmath>

// ---------------------------------------------------------------------------
// DeghostDialog

DeghostDialog::DeghostDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Deghost"));
    setModal(false);
    buildUi();
    connect(&estimateWatcher, &QFutureWatcher<Deghost::EstimateResult>::finished, this, &DeghostDialog::estimateFinished);
    connect(&autoWatcher, &QFutureWatcher<std::vector<Deghost::EstimateResult>>::finished, this, &DeghostDialog::autoFinished);
    clearSource();
}

DeghostDialog::~DeghostDialog()
{
    estimateWatcher.waitForFinished();
    for (Stage *st : stages) delete st;
}

constexpr double kDefaultDelay1 = 80.0, kDefaultDelay2 = 170.0;   // samples, a new stage's echoes

namespace {
// The arrow keys (and the arrows, and the wheel) step the digit just left of the text cursor:
// put the cursor after any digit to change that decimal place
double digitStep(const QLineEdit *edit, const QString &prefix, const QString &suffix, QChar point, int decimals)
{
    const QString text = edit->text();
    const qsizetype numberLength = text.size() - prefix.size() - suffix.size();
    const QString number = text.mid(prefix.size(), numberLength);
    const qsizetype dp = number.contains(point) ? number.indexOf(point) : number.size();
    qsizetype i = std::clamp<qsizetype>(edit->cursorPosition() - prefix.size(), 0, number.size()) - 1;
    if (i < 0 || !number.at(i).isDigit()) i++;   // nothing to the left: the digit to the right
    if (i >= number.size() || !number.at(i).isDigit()) return std::pow(10.0, -decimals);
    const int exponent = i < dp ? static_cast<int>(dp - i - 1) : -static_cast<int>(i - dp);
    return std::pow(10.0, std::max(exponent, -decimals));
}

class DigitSpinBox : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;
    void stepBy(int steps) override
    {
        const qsizetype fromEnd = lineEdit()->text().size() - lineEdit()->cursorPosition();
        setValue(value() + steps * digitStep(lineEdit(), prefix(), suffix(), locale().decimalPoint().at(0), decimals()));
        lineEdit()->setCursorPosition(static_cast<int>(lineEdit()->text().size() - fromEnd));
    }
};

class DigitIntSpinBox : public QSpinBox
{
public:
    using QSpinBox::QSpinBox;
    void stepBy(int steps) override
    {
        const qsizetype fromEnd = lineEdit()->text().size() - lineEdit()->cursorPosition();
        setValue(value() + steps * static_cast<int>(std::lround(digitStep(lineEdit(), prefix(), suffix(), QChar(), 0))));
        lineEdit()->setCursorPosition(static_cast<int>(lineEdit()->text().size() - fromEnd));
    }
};
} // namespace

static QDoubleSpinBox *makeSpin(QWidget *parent, double min, double max, double step, int decimals, const QString &suffix)
{
    auto *spin = new DigitSpinBox(parent);
    spin->setRange(min, max);
    spin->setSingleStep(step);
    spin->setDecimals(decimals);
    spin->setSuffix(suffix);
    spin->setKeyboardTracking(false);
    spin->setToolTip(QCoreApplication::translate("DeghostDialog", "Up/Down change the digit left of the cursor"));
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
    auto *autoRow = new QHBoxLayout();
    autoButton = new QPushButton(tr("Auto Deghost"), this);
    autoButton->setToolTip(tr("Measure the whole tape, add a stage for what it finds, measure what is left "
                              "after it, and so on until no significant ghost is left (up to 5 stages). "
                              "Replaces the current stages."));
    autoMeasureOn = new QComboBox(this);
    autoMeasureOn->addItem(tr("Measure on: VBI (picture if none)"));
    autoMeasureOn->addItem(tr("Measure on: whole picture"));
    detectorCombo = new QComboBox(this);
    detectorCombo->addItem(tr("Detector: classical"));
    detectorCombo->addItem(tr("Detector: neural (experimental)"));
    detectorCombo->setToolTip(tr("Classical: searches every delay and amplitude. Neural: a trained network proposes "
                                 "the echoes (subtler ones too) and the classical score checks each one. "
                                 "Neural always measures on the whole picture. Used by Auto Deghost and by every Detect button."));
    autoRow->addWidget(autoButton);
    autoRow->addWidget(autoMeasureOn);
    autoRow->addWidget(detectorCombo);
    onOffButton = new QPushButton(tr("Deghost: ON"), this);
    onOffButton->setCheckable(true);
    onOffButton->setChecked(true);
    onOffButton->setShortcut(QKeySequence(tr("Ctrl+B")));
    onOffButton->setToolTip(tr("Switch all deghost stages off and on, to compare (Ctrl+B). "
                               "The stages are kept, and Write Corrected TBC still applies them."));
    connect(onOffButton, &QPushButton::toggled, this, [this](bool on) {
        onOffButton->setText(on ? tr("Deghost: ON") : tr("Deghost: OFF"));
        emitChanged();
    });
    autoRow->addWidget(onOffButton);
    exportCheck = new QCheckBox(tr("Apply when exporting"), this);
    exportCheck->setToolTip(tr("Saves the stages in the metadata (File > Save Metadata), so the decoder and the "
                               "video export apply them to the original TBC; no corrected TBC needed."));
    connect(exportCheck, &QCheckBox::toggled, this, &DeghostDialog::emitChanged);
    autoRow->addWidget(exportCheck);
    autoRow->addStretch(1);
    mainLayout->addLayout(autoRow);

    // Presets: the stages saved under a name, to use again on other captures
    auto *presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(tr("Preset:"), this));
    presetCombo = new QComboBox(this);
    presetCombo->setMinimumContentsLength(18);
    presetCombo->setToolTip(tr("Load saved stages. The delays and amplitudes are kept; the blanking level is "
                               "measured again on this TBC."));
    connect(presetCombo, &QComboBox::activated, this, &DeghostDialog::loadPreset);
    presetRow->addWidget(presetCombo);
    auto *presetSave = new QPushButton(tr("Save preset..."), this);
    presetSave->setToolTip(tr("Save the stages that are switched on under a name"));
    connect(presetSave, &QPushButton::clicked, this, &DeghostDialog::savePreset);
    presetRow->addWidget(presetSave);
    presetDelete = new QPushButton(tr("Delete"), this);
    connect(presetDelete, &QPushButton::clicked, this, &DeghostDialog::deletePreset);
    presetRow->addWidget(presetDelete);
    presetRow->addStretch(1);
    // How strongly the highlights colour the picture (the colour's opacity on white)
    presetRow->addWidget(new QLabel(tr("Highlight strength:"), this));
    highlightStrength = new QSlider(Qt::Horizontal, this);
    highlightStrength->setRange(5, 100);
    highlightStrength->setValue(70);
    highlightStrength->setMinimumWidth(120);
    auto *strengthLabel = new QLabel(QStringLiteral("70%"), this);
    strengthLabel->setMinimumWidth(strengthLabel->fontMetrics().horizontalAdvance(QStringLiteral("100%")));
    highlightStrength->setToolTip(tr("How strong the highlight colours are: lower lets the picture show through"));
    connect(highlightStrength, &QSlider::valueChanged, this, [this, strengthLabel](int v) {
        strengthLabel->setText(QStringLiteral("%1%").arg(v));
        emitChanged();
    });
    presetRow->addWidget(highlightStrength);
    presetRow->addWidget(strengthLabel);
    mainLayout->addLayout(presetRow);
    refreshPresets();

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
    connect(autoButton, &QPushButton::clicked, this, &DeghostDialog::startAuto);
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

    // Each echo on its own sliders, its numbers beside them. Negative delays are pre-echoes (a copy
    // that arrives before the picture); the line delay moves the copy whole lines down (or up) the field
    auto *sliders = new QGridLayout();
    auto makeSlider = [&](int row, const QString &label, int min, int max, const QString &tip) {
        auto *s = new QSlider(Qt::Horizontal, st->page);
        s->setRange(min, max);
        s->setToolTip(tip);
        sliders->addWidget(new QLabel(label, st->page), row, 0);
        sliders->addWidget(s, row, 1);
        return s;
    };
    auto makeLines = [&]() {
        auto *sp = new DigitIntSpinBox(st->page);
        sp->setRange(-300, 300);
        sp->setSuffix(tr(" lines"));
        sp->setKeyboardTracking(false);
        sp->setToolTip(tr("Whole field lines added to the delay (negative: the copy is above). "
                          "Up/Down change the digit left of the cursor"));
        return sp;
    };
    // A reset beside each number: back to the stage's default (what resetStage sets)
    auto addReset = [&](int row, std::function<void()> reset) {
        auto *b = new QToolButton(st->page);
        b->setText(tr("Reset"));
        b->setToolTip(tr("Back to the default"));
        connect(b, &QToolButton::clicked, this, reset);
        sliders->addWidget(b, row, 3);
    };
    auto makeEcho = [&](int row, const QString &echo, double defaultDelay, QSlider *&delay, QSlider *&lines,
                        QSlider *&amp, QDoubleSpinBox *&tauBox, QSpinBox *&linesBox, QDoubleSpinBox *&ampBox) {
        delay = makeSlider(row, tr("Horizontal delay (samples):"), -6000, 6000,
                           tr("%1 delay along the line, -300 to 300 samples (negative: pre-echo)").arg(echo));
        lines = makeSlider(row + 1, tr("Vertical delay (lines):"), -300, 300,
                           tr("%1 delay in whole field lines, -300 to 300 (negative: the copy is above)").arg(echo));
        amp = makeSlider(row + 2, tr("Amplitude:"), -950, 950, tr("%1 amplitude, -0.95 to 0.95").arg(echo));
        tauBox = makeSpin(st->page, -1200.0, 1200.0, 0.05, 2, tr(" samples"));  // negative = pre-echo
        linesBox = makeLines();
        ampBox = makeSpin(st->page, -0.95, 0.95, 0.001, 3, QString());  // the inverse IIR needs |amp| < 1
        sliders->addWidget(tauBox, row, 2);
        sliders->addWidget(linesBox, row + 1, 2);
        sliders->addWidget(ampBox, row + 2, 2);
        QDoubleSpinBox *t = tauBox, *a = ampBox;
        QSpinBox *l = linesBox;
        addReset(row, [t, defaultDelay]() { t->setValue(defaultDelay); });
        addReset(row + 1, [l]() { l->setValue(0); });
        addReset(row + 2, [a]() { a->setValue(0.0); });
    };
    auto *echo1Label = new QLabel(tr("<b>Echo 1</b>"), st->page);
    sliders->addWidget(echo1Label, 0, 0, 1, 2);
    auto makeHighlight = [&](const QColor &colour, const QString &name) {
        auto *c = new QCheckBox(tr("Highlight (%1)").arg(name), st->page);
        c->setStyleSheet(QStringLiteral("QCheckBox { color: %1; font-weight: bold; }").arg(colour.name()));
        c->setToolTip(tr("Lay this echo's luma copy over the picture in %1, to line the delay up with the ghost "
                         "on screen (only while this window is open)").arg(name));
        c->setProperty("highlightColour", colour);
        connect(c, &QCheckBox::toggled, this, &DeghostDialog::emitChanged);
        return c;
    };
    st->highlight1 = makeHighlight(QColor(0x39, 0xff, 0x14), tr("fluorescent green"));
    sliders->addWidget(st->highlight1, 0, 2, 1, 2);
    makeEcho(1, tr("Echo 1"), kDefaultDelay1, st->delaySlider, st->linesSlider, st->ampSlider, st->tau, st->lines, st->amp);
    st->echo2 = new QCheckBox(tr("Echo 2 (a second copy, corrected together with echo 1)"), st->page);
    sliders->addWidget(st->echo2, 4, 0, 1, 2);
    st->highlight2 = makeHighlight(QColor(0xff, 0x00, 0xff), tr("fluorescent magenta"));
    sliders->addWidget(st->highlight2, 4, 2, 1, 2);
    makeEcho(5, tr("Echo 2"), kDefaultDelay2, st->delaySlider2, st->linesSlider2, st->ampSlider2, st->tau2, st->lines2, st->amp2);
    sliders->setColumnStretch(1, 1);
    dg->addLayout(sliders);
    dg->addStretch(1);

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
    for (QSlider *s : {st->delaySlider, st->linesSlider, st->ampSlider}) {
        connect(s, &QSlider::valueChanged, this, [this, st]() {
            if (updating) return;
            updating = true;
            st->tau->setValue(st->delaySlider->value() / 20.0);
            st->lines->setValue(st->linesSlider->value());
            st->amp->setValue(st->ampSlider->value() / 1000.0);
            updating = false;
            manualEdited(*st);
        });
    }
    for (QSlider *s : {st->delaySlider2, st->linesSlider2, st->ampSlider2}) {
        connect(s, &QSlider::valueChanged, this, [this, st]() {
            if (updating) return;
            updating = true;
            st->tau2->setValue(st->delaySlider2->value() / 20.0);
            st->lines2->setValue(st->linesSlider2->value());
            st->amp2->setValue(st->ampSlider2->value() / 1000.0);
            st->echo2->setChecked(true);   // moving its sliders means using it
            updating = false;
            manualEdited(*st);
        });
    }
    for (QDoubleSpinBox *sp : {st->tau, st->amp, st->tau2, st->amp2}) {
        connect(sp, &QDoubleSpinBox::valueChanged, this, [this, st]() {
            if (updating) return;
            syncPad(*st);
            manualEdited(*st);
        });
    }
    for (QSpinBox *sp : {st->lines, st->lines2}) {
        connect(sp, &QSpinBox::valueChanged, this, [this, st]() {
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
    st.tau->setValue(kDefaultDelay1);
    st.lines->setValue(0);
    st.lines2->setValue(0);
    st.amp->setValue(0.0);
    st.echo2->setChecked(false);
    st.tau2->setValue(kDefaultDelay2);
    st.amp2->setValue(0.0);
    st.refined->setChecked(false);
    updating = false;
    syncPad(st);
    updateStatus(st);
}

void DeghostDialog::syncPad(Stage &st)
{
    const bool was = updating;
    updating = true;
    st.delaySlider->setValue(static_cast<int>(std::lround(st.tau->value() * 20.0)));
    st.linesSlider->setValue(st.lines->value());
    st.ampSlider->setValue(static_cast<int>(std::lround(st.amp->value() * 1000.0)));
    st.delaySlider2->setValue(static_cast<int>(std::lround(st.tau2->value() * 20.0)));
    st.linesSlider2->setValue(st.lines2->value());
    st.ampSlider2->setValue(static_cast<int>(std::lround(st.amp2->value() * 1000.0)));
    updating = was;
}

void DeghostDialog::setDelay(QDoubleSpinBox *samples, QSpinBox *lines, double delay) const
{
    // Detection gives delays within +-360 samples; a longer one (a preset, the metadata) is whole
    // lines plus the rest
    qint32 l = 0;
    if (geometry.fieldWidth > 0 && std::abs(delay) > samples->maximum()) {
        l = static_cast<qint32>(std::lround(delay / geometry.fieldWidth));
    }
    lines->setValue(l);
    samples->setValue(delay - static_cast<double>(lines->value()) * geometry.fieldWidth);
}

void DeghostDialog::emitChanged()
{
    // Throttle, not debounce: restarting the timer on every move kept the preview still while dragging
    if (!changeTimer->isActive()) changeTimer->start();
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
            s.kernels.push_back(Deghost::kernelFromEcho({st.tau->value() + st.lines->value() * geometry.fieldWidth, st.amp->value()}));
        }
        if (st.echo2->isChecked() && std::abs(st.amp2->value()) > 0.0) {
            s.kernels.push_back(Deghost::kernelFromEcho({st.tau2->value() + st.lines2->value() * geometry.fieldWidth, st.amp2->value()}));
        }
    }
    return s;
}

Deghost::Chain DeghostDialog::settings() const
{
    // Switched off shows the picture without any stage, for comparing; the stages stay as they are
    if (onOffButton && !onOffButton->isChecked()) return {};
    return activeStages();
}

QVector<QPair<double, QColor>> DeghostDialog::highlights() const
{
    QVector<QPair<double, QColor>> list;
    if (!isVisible()) return list;
    // The strength rides in the colour's alpha
    auto withStrength = [this](QColor c) {
        c.setAlphaF(highlightStrength->value() / 100.0);
        return c;
    };
    for (const Stage *st : stages) {
        if (st->highlight1->isChecked())
            list.append({st->tau->value() + st->lines->value() * geometry.fieldWidth, withStrength(st->highlight1->property("highlightColour").value<QColor>())});
        if (st->highlight2->isChecked())
            list.append({st->tau2->value() + st->lines2->value() * geometry.fieldWidth, withStrength(st->highlight2->property("highlightColour").value<QColor>())});
    }
    return list;
}

void DeghostDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    emitChanged();   // the highlights come back
}

void DeghostDialog::hideEvent(QHideEvent *event)
{
    QDialog::hideEvent(event);
    emitChanged();   // the highlights go away with the window
}

QString DeghostDialog::exportStages() const
{
    return exportCheck && exportCheck->isChecked() ? Deghost::chainToString(activeStages()) : QString();
}

QString DeghostDialog::presetDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/deghost-presets");
}

void DeghostDialog::refreshPresets(const QString &select)
{
    presetCombo->clear();
    presetCombo->addItem(tr("(choose a preset)"));
    const QStringList files = QDir(presetDir()).entryList({QStringLiteral("*.deghost")}, QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QString &f : files) presetCombo->addItem(QFileInfo(f).completeBaseName());
    if (!select.isEmpty()) presetCombo->setCurrentText(select);
    presetDelete->setEnabled(files.size() > 0);
}

void DeghostDialog::savePreset()
{
    const QString text = Deghost::chainToString(activeStages());
    if (text.isEmpty()) {
        QMessageBox::information(this, tr("Save preset"), tr("No stage is switched on: nothing to save."));
        return;
    }
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("Save preset"), tr("Preset name:"), QLineEdit::Normal,
                                         presetCombo->currentIndex() > 0 ? presetCombo->currentText() : QString(), &ok)
                       .trimmed();
    name.replace(QRegularExpression(QStringLiteral("[/\\:*?\"<>|]")), QStringLiteral("_"));
    if (!ok || name.isEmpty()) return;
    QDir().mkpath(presetDir());
    const QString path = presetDir() + QLatin1Char('/') + name + QStringLiteral(".deghost");
    if (QFile::exists(path)
        && QMessageBox::question(this, tr("Save preset"), tr("Replace the preset \"%1\"?").arg(name)) != QMessageBox::Yes) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text) || file.write(text.toUtf8()) < 0) {
        QMessageBox::warning(this, tr("Save preset"), tr("Could not write %1").arg(path));
        return;
    }
    refreshPresets(name);
}

void DeghostDialog::deletePreset()
{
    if (presetCombo->currentIndex() <= 0) {
        QMessageBox::information(this, tr("Delete preset"), tr("Choose the preset to delete in the list first."));
        return;
    }
    const QString name = presetCombo->currentText();
    if (QMessageBox::question(this, tr("Delete preset"), tr("Delete the preset \"%1\"?").arg(name)) != QMessageBox::Yes) return;
    QFile::moveToTrash(presetDir() + QLatin1Char('/') + name + QStringLiteral(".deghost"));
    refreshPresets();
}

void DeghostDialog::loadPreset(int index)
{
    if (index <= 0 || lumaFile.isEmpty()) return;
    const QString name = presetCombo->itemText(index);
    QFile file(presetDir() + QLatin1Char('/') + name + QStringLiteral(".deghost"));
    Deghost::Chain chain;
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) chain = Deghost::chainFromString(QString::fromUtf8(file.readAll()).trimmed());
    if (chain.empty()) {
        QMessageBox::warning(this, tr("Load preset"), tr("The preset \"%1\" could not be read.").arg(name));
        return;
    }
    // The blanking level belongs to the capture, not to the ghost
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const double ref = Deghost::measureReference(lumaFile, geometry, 0, fields);
    QApplication::restoreOverrideCursor();
    if (ref > 0.0) {
        for (Deghost::Settings &s : chain) s.reference = ref;
    }
    showChain(chain, tr("From the preset \"%1\".").arg(name));
}

void DeghostDialog::loadStages(const QString &text)
{
    const Deghost::Chain chain = Deghost::chainFromString(text);
    if (chain.empty()) return;
    showChain(chain, tr("Loaded from the metadata (applied when exporting)."));
    exportCheck->setChecked(true);
}

void DeghostDialog::showChain(const Deghost::Chain &chain, const QString &status)
{
    if (chain.empty()) return;
    while (stages.size() > 1) removeStage(static_cast<int>(stages.size()) - 1);
    resetStage(*stages[0]);
    for (size_t k = 0; k < chain.size(); k++) {
        Stage *st = k == 0 ? stages[0] : addStage();
        Deghost::EstimateResult r;
        r.reference = chain[k].reference;
        r.kernels = chain[k].kernels;
        for (const Deghost::Kernel &kernel : r.kernels) r.echoes.push_back({kernel.delay(), kernel.gain()});
        applyEstimate(*st, r);
        st->status->setText(status);
    }
    tabs->setCurrentIndex(0);
    updateEnables();
    emitChanged();
}

Deghost::Chain DeghostDialog::activeStages() const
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
    const bool busy = estimateWatcher.isRunning() || autoWatcher.isRunning();
    deghostGroup->setEnabled(haveSource && !autoWatcher.isRunning());
    addStageButton->setEnabled(haveSource);
    autoButton->setEnabled(haveSource && !busy);
    autoMeasureOn->setEnabled(haveSource && !busy);
    detectorCombo->setEnabled(haveSource && !busy);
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
    options.neural = detectorCombo->currentIndex() == 1;
    estimating = &st;
    estimateWatcher.setFuture(QtConcurrent::run([file, geo, f0, f1, options]() {
        return Deghost::estimate(file, geo, f0, f1, options);
    }));
    updateEnables();
    updateStatus(st);
}

void DeghostDialog::startAuto()
{
    if (lumaFile.isEmpty() || estimateWatcher.isRunning() || autoWatcher.isRunning()) return;
    const QString file = lumaFile;
    const Deghost::Geometry geo = geometry;
    const qint32 f1 = fields;
    Deghost::EstimateOptions options;
    options.sampleFields = 600;
    options.wholePictureOnly = autoMeasureOn->currentIndex() == 1;
    options.neural = detectorCombo->currentIndex() == 1;
    autoWatcher.setFuture(QtConcurrent::run([file, geo, f1, options]() {
        return Deghost::autoDeghost(file, geo, 0, f1, options);
    }));
    autoButton->setText(tr("Analysing the tape..."));
    updateEnables();
}

void DeghostDialog::autoFinished()
{
    const std::vector<Deghost::EstimateResult> results = autoWatcher.result();
    autoButton->setText(tr("Auto Deghost"));
    // Replace the stages: keep the first one, drop the rest, then one stage per level found
    while (stages.size() > 1) removeStage(static_cast<int>(stages.size()) - 1);
    resetStage(*stages[0]);
    stages[0]->measureOn->setCurrentIndex(autoMeasureOn->currentIndex());
    if (results.empty()) {
        updateEnables();
        updateStatus(*stages[0]);
        stages[0]->status->setText(tr("Auto Deghost: no significant ghost found."));
        emitChanged();
        return;
    }
    for (size_t k = 0; k < results.size(); k++) {
        Stage *st = k == 0 ? stages[0] : addStage();
        st->measureOn->setCurrentIndex(autoMeasureOn->currentIndex());
        applyEstimate(*st, results[k]);
        st->status->setText(tr("Auto, level %1 of %2: ").arg(k + 1).arg(results.size()) + st->status->text());
    }
    tabs->setCurrentIndex(0);
    updateEnables();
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
        setDelay(st.tau, st.lines, r.echoes[0].tau);
        st.amp->setValue(r.echoes[0].amp);
    } else {
        st.amp->setValue(0.0);
    }
    st.echo2->setChecked(r.echoes.size() > 1);
    if (r.echoes.size() > 1) {
        setDelay(st.tau2, st.lines2, r.echoes[1].tau);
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
    const Deghost::Chain s = activeStages();   // the on/off switch is only for viewing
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
            if (!Deghost::isIdentity(s)) vp.deghost.clear();   // already applied to the samples
            metaOut.setVideoParameters(vp);
            metaOut.setPcmAudioParameters(metaIn.getPcmAudioParameters());
            for (qint32 f = f0; f < f1; f++) metaOut.appendField(metaIn.getField(f + 1));
            if (!metaOut.write(outMeta)) return tr("Could not write the metadata %1").arg(outMeta);
        } else {
            if (meta.isEmpty() || !QFile::copy(meta, outMeta)) return tr("Could not copy the metadata %1").arg(meta);
            // Stages saved for export are now in the samples: the decoder must not apply them again
            TbcMetaData metaOut;
            if (!Deghost::isIdentity(s) && metaOut.read(outMeta) && !metaOut.getVideoParameters().deghost.isEmpty()) {
                TbcMetaData::VideoParameters vp = metaOut.getVideoParameters();
                vp.deghost.clear();
                metaOut.setVideoParameters(vp);
                if (!metaOut.write(outMeta)) return tr("Could not write the metadata %1").arg(outMeta);
            }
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
