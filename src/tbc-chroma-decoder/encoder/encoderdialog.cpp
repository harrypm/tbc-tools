/************************************************************************

    encoderdialog.cpp

    tbc-chroma-encoder - Composite video encoder
    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-chroma-encoder is free software: you can redistribute it and/or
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

#include "encoderdialog.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace {

// The CLI's progress lines: "Progress: <done>/<total or ?> frames"
const QRegularExpression progressPattern(QStringLiteral("Progress: (\\d+)/(\\d+|\\?)"));

// A combo box of choices whose first entry is the default
QComboBox *makeChoice(QWidget *parent, const QStringList &values, const QString &toolTip)
{
    QComboBox *combo = new QComboBox(parent);
    combo->addItems(values);
    combo->setToolTip(toolTip);
    return combo;
}

// One argument as it would be typed in a shell
QString quoted(const QString &argument)
{
    if (!argument.isEmpty() && !argument.contains(QRegularExpression(QStringLiteral("[\\s\"';&|<>()$`\\\\]")))) {
        return argument;
    }
#if defined(Q_OS_WIN)
    return QStringLiteral("\"%1\"").arg(QString(argument).replace(QStringLiteral("\""), QStringLiteral("\\\"")));
#else
    return QStringLiteral("'%1'").arg(QString(argument).replace(QStringLiteral("'"), QStringLiteral("'\"'\"'")));
#endif
}

// Child processes of the window get no console window of their own
void hideConsole(QProcess *process)
{
#if defined(Q_OS_WIN)
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *arguments) {
        arguments->flags |= 0x08000000; // CREATE_NO_WINDOW
    });
#else
    Q_UNUSED(process);
#endif
}

} // namespace

EncoderDialog::EncoderDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("tbc-chroma-encoder"));
    setAcceptDrops(true);

    // Each file is encoded by this program's CLI. The Linux AppImage and
    // folder packages start a tool with a wrapper in their bin directory that
    // runs <bin>/.<name>.real through the bundled loader, which makes the
    // loader the running file: run the wrapper there.
    encoderProgram = QCoreApplication::applicationFilePath();
    const QString bundledBinDir = qEnvironmentVariable("TBC_TOOLS_APP_BIN_DIR");
    const QFileInfo wrapper(QDir(bundledBinDir).filePath(QStringLiteral("tbc-chroma-encoder")));
    if (!bundledBinDir.isEmpty() && wrapper.isFile() && wrapper.isExecutable()
        && QFileInfo::exists(QDir(bundledBinDir).filePath(QStringLiteral(".tbc-chroma-encoder.real")))) {
        encoderProgram = wrapper.absoluteFilePath();
    }

    // The files, options and selected file scroll on a screen too small for
    // them; the progress, log and buttons stay in view below
    QVBoxLayout *dialogLayout = new QVBoxLayout(this);
    dialogLayout->setContentsMargins(8, 8, 8, 8);
    QScrollArea *scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    QWidget *content = new QWidget(scrollArea);
    QVBoxLayout *mainLayout = new QVBoxLayout(content);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    const qint32 lineHeight = fontMetrics().lineSpacing();

    // --- Files ---
    QGroupBox *filesGroup = new QGroupBox(tr("Input files (drop video files, or a caption file: .scc, .srt, .ass, .ssa, .vtt, anywhere on this window)"), content);
    QGridLayout *filesLayout = new QGridLayout(filesGroup);
    fileList = new QListWidget(filesGroup);
    fileList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    fileList->setToolTip(tr("Video files to encode, in order. Timecode and CTA-608 captions they carry go into the VBI."));
    // Five lines, and a share of any height the window is given
    fileList->setMinimumHeight(5 * lineHeight + 2 * fileList->frameWidth());
    filesLayout->addWidget(fileList, 0, 0, 4, 1);
    filesLayout->setRowStretch(3, 1);
    addButton = new QPushButton(tr("Add files..."), filesGroup);
    removeButton = new QPushButton(tr("Remove"), filesGroup);
    clearButton = new QPushButton(tr("Clear"), filesGroup);
    filesLayout->addWidget(addButton, 0, 1);
    filesLayout->addWidget(removeButton, 1, 1);
    filesLayout->addWidget(clearButton, 2, 1);
    QHBoxLayout *outputRow = new QHBoxLayout();
    outputDirEdit = new QLineEdit(filesGroup);
    outputDirEdit->setPlaceholderText(tr("Beside each input file"));
    outputDirEdit->setToolTip(tr("Folder for the TBC and metadata files (each named after its input)"));
    outputDirButton = new QPushButton(tr("Browse..."), filesGroup);
    outputRow->addWidget(new QLabel(tr("Output folder:"), filesGroup));
    outputRow->addWidget(outputDirEdit, 1);
    outputRow->addWidget(outputDirButton);
    filesLayout->addLayout(outputRow, 4, 0, 1, 2);
    mainLayout->addWidget(filesGroup, 1);

    // --- Output mode and metadata format ---
    QHBoxLayout *outputBoxesRow = new QHBoxLayout();
    QGroupBox *outputModeGroup = new QGroupBox(tr("Output mode"), content);
    QHBoxLayout *outputModeLayout = new QHBoxLayout(outputModeGroup);
    cvbsRadio = new QRadioButton(tr("CVBS / Composite"), outputModeGroup);
    cvbsRadio->setToolTip(tr("--output-mode cvbs: one composite TBC, <name>.tbc"));
    cvbsRadio->setChecked(true);
    svideoRadio = new QRadioButton(tr("S-Video (Y/C)"), outputModeGroup);
    svideoRadio->setToolTip(tr("--output-mode svideo: luma with syncs and VBI in <name>.tbc, chroma in <name>_chroma.tbc, as vhs-decode writes them"));
    outputModeLayout->addWidget(cvbsRadio);
    outputModeLayout->addWidget(svideoRadio);
    outputModeLayout->addStretch(1);
    outputBoxesRow->addWidget(outputModeGroup, 1);
    QGroupBox *metadataGroup = new QGroupBox(tr("Metadata"), content);
    QHBoxLayout *metadataLayout = new QHBoxLayout(metadataGroup);
    jsonRadio = new QRadioButton(tr("JSON (.tbc.json)"), metadataGroup);
    jsonRadio->setToolTip(tr("--metadata-format json: <name>.tbc.json, the format ld-decode and vhs-decode write"));
    jsonRadio->setChecked(true);
    dbRadio = new QRadioButton(tr("SQLite (.tbc.db)"), metadataGroup);
    dbRadio->setToolTip(tr("--metadata-format db: <name>.tbc.db, an SQLite database"));
    metadataLayout->addWidget(jsonRadio);
    metadataLayout->addWidget(dbRadio);
    metadataLayout->addStretch(1);
    outputBoxesRow->addWidget(metadataGroup, 1);
    mainLayout->addLayout(outputBoxesRow);

    QHBoxLayout *optionsRow = new QHBoxLayout();

    // --- Video options ---
    QGroupBox *videoGroup = new QGroupBox(tr("Video"), content);
    QFormLayout *videoForm = new QFormLayout(videoGroup);
    systemCombo = makeChoice(videoGroup, {QStringLiteral("auto"), QStringLiteral("pal"), QStringLiteral("ntsc")},
                             tr("--system: auto picks PAL for 25/50 Hz video and NTSC for 30/60 Hz and film rates"));
    videoForm->addRow(tr("System:"), systemCombo);
    inputFormatCombo = makeChoice(videoGroup, {tr("video file"), QStringLiteral("rgb"), QStringLiteral("yuv")},
                                  tr("--input-format: raw RGB48 or YUV444P16 frames of the active area (758x486 NTSC, 928x576 PAL) instead of a video file"));
    videoForm->addRow(tr("Input:"), inputFormatCombo);
    aspectCombo = makeChoice(videoGroup, {QStringLiteral("auto"), QStringLiteral("fit"), QStringLiteral("crop"), QStringLiteral("stretch")},
                             tr("--aspect: how non-4:3 video fills the 4:3 picture. auto: fit, but anamorphic 16:9 SD stays anamorphic"));
    videoForm->addRow(tr("Aspect:"), aspectCombo);
    fieldOrderCombo = makeChoice(videoGroup, {QStringLiteral("auto"), QStringLiteral("tff"), QStringLiteral("bff"), QStringLiteral("progressive")},
                                 tr("--field-order: the input's field order (auto: as the file is flagged)"));
    videoForm->addRow(tr("Field order:"), fieldOrderCombo);
    chromaModeCombo = makeChoice(videoGroup, {QStringLiteral("wideband-yuv"), QStringLiteral("wideband-yiq"), QStringLiteral("narrowband-q")},
                                 tr("--chroma-mode (NTSC)"));
    videoForm->addRow(tr("NTSC chroma:"), chromaModeCombo);
    setupCheck = new QCheckBox(tr("7.5 IRE setup (off: NTSC-J)"), videoGroup);
    setupCheck->setChecked(true);
    setupCheck->setToolTip(tr("Unticked: --no-setup"));
    videoForm->addRow(tr("NTSC:"), setupCheck);
    scLockedCheck = new QCheckBox(tr("Subcarrier-locked samples"), videoGroup);
    scLockedCheck->setToolTip(tr("--sc-locked (PAL; default line-locked)"));
    videoForm->addRow(tr("PAL:"), scLockedCheck);
    fieldOffsetSpin = new QSpinBox(videoGroup);
    fieldOffsetSpin->setRange(0, 6);
    fieldOffsetSpin->setSingleStep(2);
    fieldOffsetSpin->setToolTip(tr("--field-offset: first field's place in the colour sequence (0 or 2 for NTSC; 0, 2, 4 or 6 for PAL)"));
    videoForm->addRow(tr("Field offset:"), fieldOffsetSpin);
    optionsRow->addWidget(videoGroup);

    // --- VBI options ---
    QGroupBox *vbiGroup = new QGroupBox(tr("VBI"), content);
    QFormLayout *vbiForm = new QFormLayout(vbiGroup);
    vitcCombo = makeChoice(vbiGroup, {QStringLiteral("auto"), QStringLiteral("on"), QStringLiteral("off")},
                           tr("--vitc: auto inserts VITC when the input has timecode (DV subcode, SMPTE 12M, GOP or a timecode track) or a start is given"));
    vbiForm->addRow(tr("VITC:"), vitcCombo);
    vitcLinesEdit = new QLineEdit(vbiGroup);
    vitcLinesEdit->setPlaceholderText(tr("14,16 (NTSC) / 19,21 (PAL)"));
    vitcLinesEdit->setToolTip(tr("--vitc-lines: field lines carrying VITC, comma-separated"));
    vbiForm->addRow(tr("VITC lines:"), vitcLinesEdit);
    timecodeStartEdit = new QLineEdit(vbiGroup);
    timecodeStartEdit->setPlaceholderText(tr("From the input (HH:MM:SS:FF, ; for drop frame)"));
    timecodeStartEdit->setToolTip(tr("--timecode-start: timecode of the first frame, counting on from there"));
    vbiForm->addRow(tr("Start timecode:"), timecodeStartEdit);
    captionsCombo = makeChoice(vbiGroup, {QStringLiteral("auto"), QStringLiteral("on"), QStringLiteral("off")},
                               tr("--cc: auto inserts CTA-608 captions on line 21 (NTSC) / 22 (PAL) when the input has them (A/53, a c608 track), "
                                  "a caption file is beside it (.scc, .srt, .ass, .ssa, .vtt), or it has text subtitles"));
    vbiForm->addRow(tr("Captions:"), captionsCombo);
    QHBoxLayout *captionRow = new QHBoxLayout();
    captionFileEdit = new QLineEdit(vbiGroup);
    captionFileEdit->setPlaceholderText(tr("From the input, or <name>.scc/.srt beside it"));
    captionFileEdit->setToolTip(tr("--cc-file: Scenarist SCC captions, or text subtitles sent as pop-on captions (.srt, .ass, .ssa, .vtt, "
                                   "or a video file's first subtitle track, such as the original of an upscaled file); used for every queued file"));
    captionFileButton = new QPushButton(tr("Browse..."), vbiGroup);
    captionRow->addWidget(captionFileEdit, 1);
    captionRow->addWidget(captionFileButton);
    vbiForm->addRow(tr("Caption file:"), captionRow);
    subtitlesCombo = new QComboBox(vbiGroup);
    subtitlesCombo->addItem(QStringLiteral("auto"), QStringLiteral("auto"));
    subtitlesCombo->addItem(QStringLiteral("off"), QStringLiteral("off"));
    for (qint32 track = 1; track <= 9; track++) {
        subtitlesCombo->addItem(QString::number(track), QString::number(track));
    }
    subtitlesCombo->setToolTip(tr("--cc-subtitles: a text subtitle track (SRT, ASS, WebVTT, MP4 timed text) sent as pop-on captions. "
                                  "auto: when the file has no captions and no caption file is beside it (a text track: complete rather than forced-only, then English, SDH, the default). "
                                  "The numbers are the selected file's subtitle tracks."));
    vbiForm->addRow(tr("Subtitles:"), subtitlesCombo);
    processVbiCheck = new QCheckBox(tr("Read the VBI back with tbc-process-vbi"), vbiGroup);
    processVbiCheck->setChecked(true);
    processVbiCheck->setToolTip(tr("--process-vbi: fill the TBC's metadata with the VITC and captions decoded from the signal"));
    vbiForm->addRow(QString(), processVbiCheck);
    framesSpin = new QSpinBox(vbiGroup);
    framesSpin->setRange(0, 99999999);
    framesSpin->setSpecialValueText(tr("all"));
    framesSpin->setToolTip(tr("--frames: encode at most this many frames"));
    vbiForm->addRow(tr("Frames:"), framesSpin);
    threadsSpin = new QSpinBox(vbiGroup);
    threadsSpin->setRange(0, 1024);
    threadsSpin->setSpecialValueText(tr("auto"));
    threadsSpin->setToolTip(tr("--threads: encoding threads (auto: one per logical CPU)"));
    vbiForm->addRow(tr("Threads:"), threadsSpin);
    optionsRow->addWidget(vbiGroup);
    mainLayout->addLayout(optionsRow);

    // --- Selected file and command ---
    QGroupBox *infoGroup = new QGroupBox(tr("Selected file"), content);
    QVBoxLayout *infoLayout = new QVBoxLayout(infoGroup);
    infoText = new QPlainTextEdit(infoGroup);
    infoText->setReadOnly(true);
    infoText->setPlaceholderText(tr("Select a file to see what it holds and how it will be converted"));
    // Nine lines, and most of any height the window is given
    infoText->setMinimumHeight(9 * lineHeight + 2 * infoText->frameWidth() + 8);
    infoLayout->addWidget(infoText, 1);
    infoLayout->addWidget(new QLabel(tr("Command:"), infoGroup));
    commandText = new QPlainTextEdit(infoGroup);
    commandText->setReadOnly(true);
    commandText->setFixedHeight(3 * lineHeight + 2 * commandText->frameWidth() + 8);
    infoLayout->addWidget(commandText);
    mainLayout->addWidget(infoGroup, 2);
    scrollArea->setWidget(content);
    dialogLayout->addWidget(scrollArea, 1);

    // --- Progress ---
    statusLabel = new QLabel(tr("Ready."), this);
    statusLabel->setWordWrap(true);
    dialogLayout->addWidget(statusLabel);
    progressBar = new QProgressBar(this);
    progressBar->setRange(0, 1);
    progressBar->setValue(0);
    dialogLayout->addWidget(progressBar);
    logText = new QPlainTextEdit(this);
    logText->setReadOnly(true);
    logText->setFixedHeight(5 * lineHeight + 2 * logText->frameWidth() + 8);
    dialogLayout->addWidget(logText);

    QHBoxLayout *buttonRow = new QHBoxLayout();
    buttonRow->addStretch(1);
    encodeButton = new QPushButton(tr("Encode"), this);
    encodeButton->setDefault(true);
    cancelButton = new QPushButton(tr("Cancel"), this);
    QPushButton *closeButton = new QPushButton(tr("Close"), this);
    buttonRow->addWidget(encodeButton);
    buttonRow->addWidget(cancelButton);
    buttonRow->addWidget(closeButton);
    dialogLayout->addLayout(buttonRow);

    encodeProcess = new QProcess(this);
    encodeProcess->setProcessChannelMode(QProcess::MergedChannels);
    hideConsole(encodeProcess);
    probeProcess = new QProcess(this);
    probeProcess->setProcessChannelMode(QProcess::MergedChannels);
    hideConsole(probeProcess);
    probeTimer = new QTimer(this);
    probeTimer->setSingleShot(true);
    probeTimer->setInterval(300);

    // --- Behaviour ---
    connect(addButton, &QPushButton::clicked, this, [this]() {
        addFiles(QFileDialog::getOpenFileNames(this, tr("Add video files"), QString(),
                                               tr("Video files (*.mp4 *.mov *.mkv *.avi *.dv *.dif *.mpg *.mpeg *.m2v *.vob *.ts *.m2ts *.mts *.mxf *.wmv *.webm *.m4v *.3gp *.y4m);;All files (*)")));
    });
    connect(removeButton, &QPushButton::clicked, this, [this]() {
        qDeleteAll(fileList->selectedItems());
        updateCommand();
    });
    connect(clearButton, &QPushButton::clicked, this, [this]() {
        fileList->clear();
        updateCommand();
    });
    connect(outputDirButton, &QPushButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Output folder"), outputDirEdit->text());
        if (!dir.isEmpty()) {
            outputDirEdit->setText(QDir::toNativeSeparators(dir));
        }
    });
    connect(captionFileButton, &QPushButton::clicked, this, [this]() {
        const QString file = QFileDialog::getOpenFileName(this, tr("Caption file"), QString(),
                                                          tr("Captions and subtitles (*.scc *.srt *.ass *.ssa *.vtt);;"
                                                             "Video files with subtitles (*.mkv *.mp4 *.m4v *.mov *.webm *.ts *.m2ts);;All files (*)"));
        if (!file.isEmpty()) {
            captionFileEdit->setText(QDir::toNativeSeparators(file));
        }
    });

    // Every option change shows in the command; those that change the plan
    // describe the selected file again
    for (QComboBox *combo : {systemCombo, inputFormatCombo, aspectCombo, fieldOrderCombo, chromaModeCombo, vitcCombo, captionsCombo, subtitlesCombo}) {
        connect(combo, &QComboBox::currentIndexChanged, this, [this]() {
            updateCommand();
            probeTimer->start();
        });
    }
    for (QCheckBox *check : {setupCheck, scLockedCheck, processVbiCheck}) {
        connect(check, &QCheckBox::toggled, this, [this]() { updateCommand(); });
    }
    // (each pair toggles together: one of each is enough)
    for (QRadioButton *radio : {svideoRadio, dbRadio}) {
        connect(radio, &QRadioButton::toggled, this, [this]() {
            updateCommand();
            probeTimer->start();
        });
    }
    for (QSpinBox *spin : {fieldOffsetSpin, framesSpin, threadsSpin}) {
        connect(spin, &QSpinBox::valueChanged, this, [this]() { updateCommand(); });
    }
    for (QLineEdit *edit : {outputDirEdit, vitcLinesEdit, timecodeStartEdit, captionFileEdit}) {
        connect(edit, &QLineEdit::textChanged, this, [this]() {
            updateCommand();
            probeTimer->start();
        });
    }
    connect(fileList, &QListWidget::currentRowChanged, this, [this]() {
        updateCommand();
        probeTimer->start();
    });
    connect(probeTimer, &QTimer::timeout, this, &EncoderDialog::probeSelected);
    connect(probeProcess, &QProcess::finished, this, [this]() {
        const QString output = QString::fromUtf8(probeProcess->readAll());
        QStringList lines;
        QStringList subtitleTracks;
        for (QString line : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            lines << line.remove(QRegularExpression(QStringLiteral("^(Info|Warning|Critical): ")));
            if (line.startsWith(QStringLiteral("Subtitle tracks: "))) {
                subtitleTracks = line.mid(17).split(QStringLiteral("; "));
            }
        }
        infoText->setPlainText(QDir::toNativeSeparators(probedFile) + QStringLiteral("\n") + lines.join(QLatin1Char('\n')));

        // Name the track numbers after the selected file's subtitle tracks,
        // keeping the choice (a number is passed, whichever file it is for)
        const QSignalBlocker blocker(subtitlesCombo);
        const QString chosen = subtitlesCombo->currentData().toString();
        while (subtitlesCombo->count() > 2) {
            subtitlesCombo->removeItem(2);
        }
        const qint32 trackCount = std::max({9, static_cast<qint32>(subtitleTracks.size()), chosen.toInt()});
        for (qint32 track = 1; track <= trackCount; track++) {
            subtitlesCombo->addItem(track <= subtitleTracks.size() ? subtitleTracks[track - 1] : QString::number(track),
                                    QString::number(track));
        }
        subtitlesCombo->setCurrentIndex(std::max(0, subtitlesCombo->findData(chosen)));
        // Options may have changed while it ran
        if (probeTimer->isActive() == false && fileList->currentItem() != nullptr
            && fileList->currentItem()->data(Qt::UserRole).toString() != probedFile) {
            probeTimer->start();
        }
    });

    connect(encodeButton, &QPushButton::clicked, this, &EncoderDialog::startEncoding);
    connect(cancelButton, &QPushButton::clicked, this, [this]() {
        if (encodeProcess->state() != QProcess::NotRunning) {
            cancelled = true;
            encodeProcess->kill();
        }
    });
    connect(closeButton, &QPushButton::clicked, this, &EncoderDialog::close);
    connect(encodeProcess, &QProcess::readyRead, this, &EncoderDialog::readEncoderOutput);
    connect(encodeProcess, &QProcess::finished, this, &EncoderDialog::encoderFinished);
    connect(encodeProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            logText->appendPlainText(tr("Cannot run %1: %2").arg(encoderProgram, encodeProcess->errorString()));
            encoderFinished(-1, QProcess::CrashExit);
        }
    });

    // Files dropped on any part of the window go to the dialog, not into a
    // text field under the pointer
    for (QWidget *child : findChildren<QWidget *>()) {
        child->setAcceptDrops(false);
    }

    setRunning(false);
    updateCommand();

    // Open showing everything at its smallest, as far as the screen allows
    const QRect screenArea = screen()->availableGeometry();
    const qint32 belowHeight = sizeHint().height() - scrollArea->sizeHint().height();
    resize(qMin(qMax(900, content->minimumSizeHint().width() + 40), screenArea.width() - 40),
           qMin(content->minimumSizeHint().height() + belowHeight, screenArea.height() - 60));
}

void EncoderDialog::addFiles(const QStringList &files)
{
    for (const QString &file : files) {
        const QFileInfo info(file);
        if (!info.isFile()) {
            continue;
        }
        // A caption or subtitle file sets the caption file rather than
        // joining the queue
        static const QStringList captionSuffixes {QStringLiteral("scc"), QStringLiteral("srt"), QStringLiteral("ass"),
                                                  QStringLiteral("ssa"), QStringLiteral("vtt")};
        if (captionSuffixes.contains(info.suffix().toLower())) {
            captionFileEdit->setText(QDir::toNativeSeparators(info.absoluteFilePath()));
            continue;
        }
        const QString path = info.absoluteFilePath();
        bool queued = false;
        for (qint32 row = 0; row < fileList->count(); row++) {
            queued = queued || fileList->item(row)->data(Qt::UserRole).toString() == path;
        }
        if (queued) {
            continue;
        }
        QListWidgetItem *item = new QListWidgetItem(QDir::toNativeSeparators(path), fileList);
        item->setData(Qt::UserRole, path);
    }
    if (fileList->currentRow() < 0 && fileList->count() > 0) {
        fileList->setCurrentRow(0);
    }
    updateCommand();
}

void EncoderDialog::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls() && encodeProcess->state() == QProcess::NotRunning) {
        event->acceptProposedAction();
    }
}

void EncoderDialog::dropEvent(QDropEvent *event)
{
    QStringList files;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            files << url.toLocalFile();
        }
    }
    addFiles(files);
    event->acceptProposedAction();
}

bool EncoderDialog::confirmStop()
{
    if (encodeProcess->state() == QProcess::NotRunning) {
        return true;
    }
    if (QMessageBox::question(this, windowTitle(), tr("Stop encoding and close?")) != QMessageBox::Yes) {
        return false;
    }
    cancelled = true;
    encodeProcess->kill();
    encodeProcess->waitForFinished(-1);
    return true;
}

void EncoderDialog::closeEvent(QCloseEvent *event)
{
    if (confirmStop()) {
        event->accept();
    } else {
        event->ignore();
    }
}

void EncoderDialog::reject()
{
    // Escape closes the window too
    if (confirmStop()) {
        QDialog::reject();
    }
}

QString EncoderDialog::outputFor(const QString &inputFile, const QString &suffix) const
{
    const QFileInfo inputInfo(inputFile);
    const QString dir = outputDirEdit->text().trimmed().isEmpty() ? inputInfo.absolutePath()
                                                                  : QDir::fromNativeSeparators(outputDirEdit->text().trimmed());
    return QDir(dir).filePath(inputInfo.completeBaseName() + suffix);
}

QStringList EncoderDialog::argumentsFor(const QString &inputFile, bool dryRun) const
{
    // Options are passed when they differ from the CLI's defaults
    QStringList arguments;
    if (dryRun) {
        arguments << QStringLiteral("--dry-run");
    }
    if (svideoRadio->isChecked()) {
        arguments << QStringLiteral("--output-mode") << QStringLiteral("svideo");
    }
    if (dbRadio->isChecked()) {
        arguments << QStringLiteral("--metadata-format") << QStringLiteral("db");
    }
    if (systemCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--system") << systemCombo->currentText();
    }
    if (inputFormatCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--input-format") << inputFormatCombo->currentText();
    }
    if (aspectCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--aspect") << aspectCombo->currentText();
    }
    if (fieldOrderCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--field-order") << fieldOrderCombo->currentText();
    }
    if (chromaModeCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--chroma-mode") << chromaModeCombo->currentText();
    }
    if (!setupCheck->isChecked()) {
        arguments << QStringLiteral("--no-setup");
    }
    if (scLockedCheck->isChecked()) {
        arguments << QStringLiteral("--sc-locked");
    }
    if (fieldOffsetSpin->value() != 0) {
        arguments << QStringLiteral("--field-offset") << QString::number(fieldOffsetSpin->value());
    }
    if (vitcCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--vitc") << vitcCombo->currentText();
    }
    if (!vitcLinesEdit->text().trimmed().isEmpty()) {
        arguments << QStringLiteral("--vitc-lines") << vitcLinesEdit->text().trimmed();
    }
    if (!timecodeStartEdit->text().trimmed().isEmpty()) {
        arguments << QStringLiteral("--timecode-start") << timecodeStartEdit->text().trimmed();
    }
    if (captionsCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--cc") << captionsCombo->currentText();
    }
    if (!captionFileEdit->text().trimmed().isEmpty()) {
        arguments << QStringLiteral("--cc-file") << QDir::fromNativeSeparators(captionFileEdit->text().trimmed());
    }
    if (subtitlesCombo->currentIndex() > 0) {
        arguments << QStringLiteral("--cc-subtitles") << subtitlesCombo->currentData().toString();
    }
    if (processVbiCheck->isChecked() && !dryRun) {
        arguments << QStringLiteral("--process-vbi");
    }
    if (framesSpin->value() > 0) {
        arguments << QStringLiteral("--frames") << QString::number(framesSpin->value());
    }
    if (threadsSpin->value() > 0) {
        arguments << QStringLiteral("--threads") << QString::number(threadsSpin->value());
    }
    arguments << inputFile << outputFor(inputFile, QStringLiteral(".tbc"));
    return arguments;
}

void EncoderDialog::updateCommand()
{
    QListWidgetItem *item = fileList->currentItem();
    if (item == nullptr && fileList->count() > 0) {
        item = fileList->item(0);
    }
    if (item == nullptr) {
        commandText->setPlainText(tr("(add a file to see the command)"));
        return;
    }
    QStringList parts {quoted(QDir::toNativeSeparators(encoderProgram))};
    for (const QString &argument : argumentsFor(item->data(Qt::UserRole).toString(), false)) {
        parts << quoted(argument);
    }
    commandText->setPlainText(parts.join(QLatin1Char(' ')));
}

void EncoderDialog::probeSelected()
{
    QListWidgetItem *item = fileList->currentItem();
    if (item == nullptr) {
        infoText->clear();
        return;
    }
    if (probeProcess->state() != QProcess::NotRunning) {
        // Describe it again when this run ends
        return;
    }
    probedFile = item->data(Qt::UserRole).toString();
    infoText->setPlainText(tr("Reading %1...").arg(QDir::toNativeSeparators(probedFile)));
    probeProcess->start(encoderProgram, argumentsFor(probedFile, true));
}

void EncoderDialog::setRunning(bool running)
{
    for (QWidget *widget : std::initializer_list<QWidget *> {
             addButton, removeButton, clearButton, outputDirEdit, outputDirButton, systemCombo, inputFormatCombo,
             aspectCombo, fieldOrderCombo, chromaModeCombo, setupCheck, scLockedCheck, fieldOffsetSpin,
             cvbsRadio, svideoRadio, jsonRadio, dbRadio, vitcCombo, vitcLinesEdit, timecodeStartEdit, captionsCombo,
             captionFileEdit, captionFileButton, subtitlesCombo, processVbiCheck, framesSpin, threadsSpin, encodeButton}) {
        widget->setEnabled(!running);
    }
    cancelButton->setEnabled(running);
}

void EncoderDialog::startEncoding()
{
    if (fileList->count() == 0) {
        statusLabel->setText(tr("Add some video files first (drop them on this window)."));
        return;
    }

    // Ask once about overwriting, and about removing what an earlier encode
    // to the same TBC left that other tools would read with the new one (as
    // the encoder does): metadata in the other format, a chroma TBC beside a
    // composite one
    QStringList overwrittenSuffixes {QStringLiteral(".tbc")};
    QStringList removedSuffixes {dbRadio->isChecked() ? QStringLiteral(".tbc.json") : QStringLiteral(".tbc.db")};
    (svideoRadio->isChecked() ? overwrittenSuffixes : removedSuffixes) << QStringLiteral("_chroma.tbc");
    QStringList existing;
    QStringList removed;
    for (qint32 row = 0; row < fileList->count(); row++) {
        const QString inputFile = fileList->item(row)->data(Qt::UserRole).toString();
        for (const QString &suffix : overwrittenSuffixes) {
            if (QFileInfo::exists(outputFor(inputFile, suffix))) {
                existing << QDir::toNativeSeparators(outputFor(inputFile, suffix));
            }
        }
        for (const QString &suffix : removedSuffixes) {
            if (QFileInfo::exists(outputFor(inputFile, suffix))) {
                removed << QDir::toNativeSeparators(outputFor(inputFile, suffix));
            }
        }
    }
    if (!existing.isEmpty() || !removed.isEmpty()) {
        QString question;
        if (!existing.isEmpty()) {
            question += tr("These files already exist and will be overwritten:\n\n%1\n\n").arg(existing.join(QLatin1Char('\n')));
        }
        if (!removed.isEmpty()) {
            question += tr("These files from an earlier encode would be read with the new TBC, and will be removed:\n\n%1\n\n")
                            .arg(removed.join(QLatin1Char('\n')));
        }
        if (QMessageBox::question(this, windowTitle(), question + tr("Continue?")) != QMessageBox::Yes) {
            return;
        }
    }

    for (qint32 row = 0; row < fileList->count(); row++) {
        QListWidgetItem *item = fileList->item(row);
        item->setText(QDir::toNativeSeparators(item->data(Qt::UserRole).toString()));
    }
    logText->clear();
    succeeded = 0;
    failed = 0;
    cancelled = false;
    queueIndex = 0;
    setRunning(true);
    encodeNext();
}

void EncoderDialog::encodeNext()
{
    if (cancelled || queueIndex >= fileList->count()) {
        setRunning(false);
        progressBar->setRange(0, 1);
        progressBar->setValue(cancelled ? 0 : 1);
        statusLabel->setText(cancelled ? tr("Cancelled. %1 encoded, %2 failed.").arg(succeeded).arg(failed)
                                       : tr("Finished: %1 encoded, %2 failed.").arg(succeeded).arg(failed));
        queueIndex = -1;
        return;
    }

    QListWidgetItem *item = fileList->item(queueIndex);
    const QString inputFile = item->data(Qt::UserRole).toString();
    const QStringList arguments = argumentsFor(inputFile, false);
    fileList->setCurrentRow(queueIndex);

    QStringList parts {quoted(QDir::toNativeSeparators(encoderProgram))};
    for (const QString &argument : arguments) {
        parts << quoted(argument);
    }
    logText->appendPlainText(QStringLiteral("$ ") + parts.join(QLatin1Char(' ')));
    statusLabel->setText(tr("Encoding %1 of %2: %3").arg(queueIndex + 1).arg(fileList->count())
                             .arg(QFileInfo(inputFile).fileName()));
    progressBar->setRange(0, 0);
    item->setText(QDir::toNativeSeparators(inputFile) + tr("  [encoding]"));

    encoderOutput.clear();
    encodeProcess->start(encoderProgram, arguments);
}

void EncoderDialog::readEncoderOutput()
{
    encoderOutput += encodeProcess->readAll();
    qint32 newline;
    while ((newline = encoderOutput.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(encoderOutput.left(newline)).trimmed();
        encoderOutput.remove(0, newline + 1);
        const QRegularExpressionMatch match = progressPattern.match(line);
        if (match.hasMatch()) {
            const qint64 done = match.captured(1).toLongLong();
            const qint64 total = match.captured(2).toLongLong();
            if (total > 0) {
                progressBar->setRange(0, 1000);
                progressBar->setValue(static_cast<int>(qMin<qint64>(1000, (1000 * done) / total)));
                progressBar->setFormat(tr("%1 / %2 frames").arg(done).arg(total));
            } else {
                progressBar->setRange(0, 0);
            }
            continue;
        }
        if (!line.isEmpty()) {
            logText->appendPlainText(line);
        }
    }
}

void EncoderDialog::encoderFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (queueIndex < 0 || queueIndex >= fileList->count()) {
        return;
    }
    readEncoderOutput();
    if (!encoderOutput.isEmpty()) {
        logText->appendPlainText(QString::fromUtf8(encoderOutput).trimmed());
        encoderOutput.clear();
    }

    QListWidgetItem *item = fileList->item(queueIndex);
    const QString inputFile = QDir::toNativeSeparators(item->data(Qt::UserRole).toString());
    const bool ok = !cancelled && exitStatus == QProcess::NormalExit && exitCode == 0;
    if (ok) {
        succeeded++;
        item->setText(inputFile + tr("  [done]"));
        logText->appendPlainText(tr("Done: %1").arg(QDir::toNativeSeparators(outputFor(item->data(Qt::UserRole).toString(), QStringLiteral(".tbc")))));
    } else {
        failed++;
        item->setText(inputFile + (cancelled ? tr("  [cancelled - partial output left in place]") : tr("  [failed]")));
        logText->appendPlainText(cancelled ? tr("Cancelled.") : tr("Failed (exit code %1).").arg(exitCode));
    }
    progressBar->setFormat(QStringLiteral("%p%"));
    queueIndex++;
    encodeNext();
}
