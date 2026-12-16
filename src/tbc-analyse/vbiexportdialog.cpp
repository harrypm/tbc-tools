#include "vbiexportdialog.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include "exportarguments.h"
#include "tbcsource.h"

VbiExportDialog::VbiExportDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Export VBI"));
    setMinimumWidth(680);

    auto *layout = new QVBoxLayout(this);
    auto *introLabel = new QLabel(tr("Writes the VBI lines of every field as raw 16-bit luma, without the picture: "
                                     "teletext, closed captions, VITC and the other data lines, as they are in the TBC."),
                                  this);
    introLabel->setWordWrap(true);
    layout->addWidget(introLabel);

    auto *grid = new QGridLayout;
    layout->addLayout(grid);

    grid->addWidget(new QLabel(tr("Input TBC"), this), 0, 0);
    inputLineEdit = new QLineEdit(this);
    inputLineEdit->setObjectName(QStringLiteral("inputLineEdit"));
    inputLineEdit->setReadOnly(true);
    grid->addWidget(inputLineEdit, 0, 1, 1, 5);

    grid->addWidget(new QLabel(tr("Output file"), this), 1, 0);
    outputLineEdit = new QLineEdit(this);
    outputLineEdit->setObjectName(QStringLiteral("outputLineEdit"));
    outputLineEdit->setToolTip(tr("The raw file. \".y16\" is added when the name does not end with it."));
    grid->addWidget(outputLineEdit, 1, 1, 1, 4);
    outputBrowseButton = new QPushButton(tr("Browse..."), this);
    outputBrowseButton->setObjectName(QStringLiteral("outputBrowseButton"));
    grid->addWidget(outputBrowseButton, 1, 5);

    grid->addWidget(new QLabel(tr("Field lines"), this), 2, 0);
    firstLineSpinBox = new QSpinBox(this);
    firstLineSpinBox->setObjectName(QStringLiteral("vbiFirstLineSpinBox"));
    firstLineSpinBox->setToolTip(tr("First line of each field to write, counted from 1."));
    grid->addWidget(firstLineSpinBox, 2, 1);
    grid->addWidget(new QLabel(tr("to"), this), 2, 2);
    lastLineSpinBox = new QSpinBox(this);
    lastLineSpinBox->setObjectName(QStringLiteral("vbiLastLineSpinBox"));
    lastLineSpinBox->setToolTip(tr("Last line of each field to write, counted from 1."));
    grid->addWidget(lastLineSpinBox, 2, 3);
    defaultLinesButton = new QPushButton(this);
    defaultLinesButton->setObjectName(QStringLiteral("vbiDefaultLinesButton"));
    defaultLinesButton->setToolTip(tr("From line 6 to the last line before the picture: 22 on 625-line sources, 21 on 525-line sources."));
    grid->addWidget(defaultLinesButton, 2, 5);

    grid->addWidget(new QLabel(tr("Frames"), this), 3, 0);
    inPointSpinBox = new QSpinBox(this);
    inPointSpinBox->setObjectName(QStringLiteral("inPointSpinBox"));
    grid->addWidget(inPointSpinBox, 3, 1);
    grid->addWidget(new QLabel(tr("to"), this), 3, 2);
    outPointSpinBox = new QSpinBox(this);
    outPointSpinBox->setObjectName(QStringLiteral("outPointSpinBox"));
    grid->addWidget(outPointSpinBox, 3, 3);
    wholeSourceButton = new QPushButton(tr("Whole source"), this);
    wholeSourceButton->setObjectName(QStringLiteral("vbiWholeSourceButton"));
    grid->addWidget(wholeSourceButton, 3, 5);
    grid->setColumnStretch(4, 1);
    for (QSpinBox *spinBox : {firstLineSpinBox, lastLineSpinBox, inPointSpinBox, outPointSpinBox}) {
        spinBox->setMinimum(1);
        spinBox->setMinimumWidth(96);
        connect(spinBox, &QSpinBox::valueChanged, this, &VbiExportDialog::updateSummary);
    }

    summaryLabel = new QLabel(this);
    summaryLabel->setObjectName(QStringLiteral("vbiSummaryLabel"));
    layout->addWidget(summaryLabel);

    progressBar = new QProgressBar(this);
    progressBar->setObjectName(QStringLiteral("vbiProgressBar"));
    progressBar->setValue(0);
    layout->addWidget(progressBar);

    statusLabel = new QLabel(this);
    statusLabel->setObjectName(QStringLiteral("statusLabel"));
    layout->addWidget(statusLabel);

    logTextEdit = new QPlainTextEdit(this);
    logTextEdit->setObjectName(QStringLiteral("logTextEdit"));
    logTextEdit->setReadOnly(true);
    logTextEdit->setMinimumHeight(110);
    layout->addWidget(logTextEdit, 1);

    auto *buttonLayout = new QHBoxLayout;
    layout->addLayout(buttonLayout);
    auto *closeButton = new QPushButton(tr("Close"), this);
    closeButton->setObjectName(QStringLiteral("vbiCloseButton"));
    closeButton->setToolTip(tr("Closes this window. An export that is running carries on."));
    buttonLayout->addWidget(closeButton);
    buttonLayout->addStretch(1);
    cancelButton = new QPushButton(tr("Cancel"), this);
    cancelButton->setObjectName(QStringLiteral("cancelButton"));
    buttonLayout->addWidget(cancelButton);
    exportButton = new QPushButton(tr("Export"), this);
    exportButton->setObjectName(QStringLiteral("exportButton"));
    exportButton->setDefault(true);
    buttonLayout->addWidget(exportButton);

    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(exportButton, &QPushButton::clicked, this, &VbiExportDialog::startExport);
    connect(cancelButton, &QPushButton::clicked, this, [this]() {
        cancelRequested = true;
        statusLabel->setText(tr("Cancel requested..."));
    });
    connect(outputBrowseButton, &QPushButton::clicked, this, [this]() {
        const QString chosen = QFileDialog::getSaveFileName(this, tr("VBI output file"), outputLineEdit->text(),
                                                            tr("Raw 16-bit luma (*.y16);;All files (*)"));
        if (!chosen.isEmpty()) {
            outputLineEdit->setText(chosen);
        }
    });
    connect(defaultLinesButton, &QPushButton::clicked, this, [this]() {
        int firstLine = 0;
        int lastLine = 0;
        ExportArguments::defaultVbiLineRange(is625Line, &firstLine, &lastLine);
        firstLineSpinBox->setValue(firstLine);
        lastLineSpinBox->setValue(lastLine);
    });
    connect(wholeSourceButton, &QPushButton::clicked, this, [this]() {
        inPointSpinBox->setValue(inPointSpinBox->minimum());
        outPointSpinBox->setValue(outPointSpinBox->maximum());
    });

    refresh();
}

VbiExportDialog::~VbiExportDialog()
{
    cancelRequested = true;
    exportFuture.waitForFinished();
}

void VbiExportDialog::setSource(TbcSource *source)
{
    tbcSource = source;
    refresh();
}

void VbiExportDialog::refresh()
{
    // The controls belong to the export that is running; it refreshes when done
    if (busy) {
        return;
    }
    const bool loaded = tbcSource && tbcSource->getIsSourceLoaded();
    const bool available = loaded && !tbcSource->getIsMetadataOnly();
    const QString inputFile = available ? tbcSource->getCurrentSourceFilename() : QString();
    const bool changed = inputFile != shownInputFile;
    shownInputFile = inputFile;

    if (available) {
        const TbcMetaData::VideoParameters videoParameters = tbcSource->getVideoParameters();
        is625Line = videoParameters.system == PAL || videoParameters.system == SECAM
                    || videoParameters.system == MESECAM;
        int firstLine = 0;
        int lastLine = 0;
        ExportArguments::defaultVbiLineRange(is625Line, &firstLine, &lastLine);
        const int fieldHeight = qMax(lastLine, videoParameters.fieldHeight);
        const int frames = qMax(1, tbcSource->getNumberOfFrames());
        firstLineSpinBox->setMaximum(fieldHeight);
        lastLineSpinBox->setMaximum(fieldHeight);
        inPointSpinBox->setMaximum(frames);
        outPointSpinBox->setMaximum(frames);
        defaultLinesButton->setText(tr("Default (%1 to %2)").arg(firstLine).arg(lastLine));
        if (changed) {
            firstLineSpinBox->setValue(firstLine);
            lastLineSpinBox->setValue(lastLine);
            inPointSpinBox->setValue(1);
            outPointSpinBox->setValue(frames);
            const QFileInfo inputInfo(inputFile);
            outputLineEdit->setText(QDir::toNativeSeparators(
                inputInfo.absoluteDir().filePath(inputInfo.completeBaseName() + QStringLiteral(".y16"))));
            progressBar->setValue(0);
            logTextEdit->clear();
            statusLabel->setText(tr("Ready to export."));
        }
    } else {
        defaultLinesButton->setText(tr("Default"));
        outputLineEdit->clear();
        progressBar->setValue(0);
        statusLabel->setText(loaded ? tr("This source has no TBC file (metadata only).") : tr("No source loaded."));
    }
    inputLineEdit->setText(QDir::toNativeSeparators(inputFile));
    setBusy(false);
    updateSummary();
}

void VbiExportDialog::updateSummary()
{
    if (shownInputFile.isEmpty() || !tbcSource) {
        summaryLabel->clear();
        return;
    }
    const qint64 fields = 2 * qMax<qint64>(0, outPointSpinBox->value() - inPointSpinBox->value() + 1);
    const qint64 lines = qAbs(lastLineSpinBox->value() - firstLineSpinBox->value()) + 1;
    const qint64 width = tbcSource->getVideoParameters().fieldWidth;
    summaryLabel->setText(tr("%1 fields, %2 lines of %3 samples each: %4")
                              .arg(locale().toString(fields))
                              .arg(lines)
                              .arg(width)
                              .arg(locale().formattedDataSize(fields * lines * width * 2)));
}

void VbiExportDialog::setBusy(bool busyNow)
{
    busy = busyNow;
    const bool editable = !busy && !shownInputFile.isEmpty();
    for (QWidget *control : std::initializer_list<QWidget *>{outputLineEdit, outputBrowseButton, firstLineSpinBox,
                                                             lastLineSpinBox, defaultLinesButton, inPointSpinBox,
                                                             outPointSpinBox, wholeSourceButton, exportButton}) {
        control->setEnabled(editable);
    }
    cancelButton->setEnabled(busy);
}

void VbiExportDialog::report(const QString &message)
{
    logTextEdit->appendPlainText(message);
}

void VbiExportDialog::startExport()
{
    if (busy || shownInputFile.isEmpty() || !tbcSource) {
        return;
    }
    const auto refuse = [this](const QString &message) {
        statusLabel->setText(message);
        QMessageBox::warning(this, tr("Export VBI"), message);
    };

    const TbcMetaData::VideoParameters videoParameters = tbcSource->getVideoParameters();
    VbiExport::Job job;
    job.inputFile = shownInputFile;
    job.fieldWidth = videoParameters.fieldWidth;
    job.fieldHeight = videoParameters.fieldHeight;
    job.firstLine = firstLineSpinBox->value();
    job.lastLine = lastLineSpinBox->value();
    if (job.fieldWidth < 1
        || !ExportArguments::clampVbiLineRange(&job.firstLine, &job.lastLine, job.fieldHeight)) {
        refuse(tr("The source metadata does not give a usable field size (%1 x %2).")
                   .arg(job.fieldWidth)
                   .arg(job.fieldHeight));
        return;
    }
    firstLineSpinBox->setValue(job.firstLine);
    lastLineSpinBox->setValue(job.lastLine);

    const int firstFrame = inPointSpinBox->value();
    const int lastFrame = outPointSpinBox->value();
    if (lastFrame < firstFrame) {
        refuse(tr("The last frame is before the first frame."));
        return;
    }
    const qint32 missingFields = VbiExport::appendFrameFields(*tbcSource, firstFrame, lastFrame, &job.fieldNumbers);
    if (job.fieldNumbers.isEmpty()) {
        refuse(tr("The metadata has no fields for frames %1 to %2.").arg(firstFrame).arg(lastFrame));
        return;
    }

    job.outputPath = QDir::fromNativeSeparators(outputLineEdit->text().trimmed());
    if (job.outputPath.isEmpty()) {
        refuse(tr("Give an output file."));
        return;
    }
    if (!job.outputPath.endsWith(QStringLiteral(".y16"), Qt::CaseInsensitive)) {
        job.outputPath += QStringLiteral(".y16");
        outputLineEdit->setText(QDir::toNativeSeparators(job.outputPath));
    }
    if (QFileInfo::exists(job.outputPath)
        && QMessageBox::question(this, tr("Output already exists"),
                                 tr("This file already exists:\n%1\n\nOverwrite it?")
                                     .arg(QDir::toNativeSeparators(job.outputPath)),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
               != QMessageBox::Yes) {
        statusLabel->setText(tr("Export cancelled: output already exists."));
        return;
    }

    logTextEdit->clear();
    report(tr("Frames %1 to %2, field lines %3-%4: %5 fields of %6 lines x %7 samples.")
               .arg(firstFrame)
               .arg(lastFrame)
               .arg(job.firstLine)
               .arg(job.lastLine)
               .arg(job.fieldNumbers.size())
               .arg(job.lastLine - job.firstLine + 1)
               .arg(job.fieldWidth));
    if (missingFields > 0) {
        report(tr("%1 field(s) of these frames are not in the metadata and are left out.").arg(missingFields));
    }
    report(tr("Output: %1").arg(QDir::toNativeSeparators(job.outputPath)));
    progressBar->setRange(0, job.fieldNumbers.size());
    progressBar->setValue(0);
    statusLabel->setText(tr("Exporting..."));
    setBusy(true);

    cancelRequested = false;
    const QString playbackHint = VbiExport::playbackHint(job, is625Line);
    exportFuture = QtConcurrent::run([this, job, playbackHint]() {
        const VbiExport::Result result = VbiExport::run(job, cancelRequested, [this](qint32 done, qint32 total) {
            QMetaObject::invokeMethod(this, [this, done, total]() {
                progressBar->setValue(done);
                statusLabel->setText(tr("Field %1 of %2").arg(done).arg(total));
            });
        });
        QMetaObject::invokeMethod(this, [this, job, result, playbackHint]() {
            busy = false;
            if (result.ok) {
                report(tr("VBI export complete: %1 of %2 field(s), %3 bytes written.")
                           .arg(result.writtenFields)
                           .arg(result.totalFields)
                           .arg(result.writtenBytes));
                if (result.skippedFields > 0) {
                    report(tr("%1 field(s) were left out: the metadata lists more fields than the TBC file holds.")
                               .arg(result.skippedFields));
                }
                report(tr("To view it: %1").arg(playbackHint));
                statusLabel->setText(tr("Export complete."));
            } else if (result.cancelled) {
                report(tr("VBI export cancelled. The part that was written was kept: %1")
                           .arg(QDir::toNativeSeparators(job.outputPath)));
                statusLabel->setText(tr("Export cancelled."));
            } else {
                report(result.detail);
                statusLabel->setText(tr("VBI export could not complete."));
                QMessageBox::warning(this, tr("Export VBI"), result.detail);
            }
            refresh();
        });
    });
}
