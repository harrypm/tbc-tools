/************************************************************************

    encoderdialog.h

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

#ifndef ENCODERDIALOG_H
#define ENCODERDIALOG_H

#include <QDialog>
#include <QProcess>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTimer;

// The encoder window: a queue of input files (dropped on the window, or
// added with the file dialog), every encoder option, and the progress of each
// encode. Each file is encoded by running this program's CLI, with the
// command shown before it runs.
class EncoderDialog : public QDialog
{
    Q_OBJECT

public:
    explicit EncoderDialog(QWidget *parent = nullptr);

    void addFiles(const QStringList &files);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void reject() override;

private:
    QStringList argumentsFor(const QString &inputFile, bool dryRun) const;
    QString outputFor(const QString &inputFile, const QString &suffix) const;
    void updateCommand();
    void probeSelected();
    void startEncoding();
    void encodeNext();
    void readEncoderOutput();
    void encoderFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void setRunning(bool running);
    bool confirmStop();

    QListWidget *fileList;
    QPushButton *addButton;
    QPushButton *removeButton;
    QPushButton *clearButton;
    QLineEdit *outputDirEdit;
    QPushButton *outputDirButton;

    QComboBox *systemCombo;
    QComboBox *inputFormatCombo;
    QComboBox *aspectCombo;
    QComboBox *fieldOrderCombo;
    QComboBox *chromaModeCombo;
    QCheckBox *setupCheck;
    QCheckBox *scLockedCheck;
    QSpinBox *fieldOffsetSpin;

    QRadioButton *cvbsRadio;        // --output-mode
    QRadioButton *svideoRadio;
    QRadioButton *jsonRadio;        // --metadata-format
    QRadioButton *dbRadio;

    QComboBox *vitcCombo;
    QLineEdit *vitcLinesEdit;
    QLineEdit *timecodeStartEdit;
    QComboBox *captionsCombo;
    QLineEdit *captionFileEdit;
    QPushButton *captionFileButton;
    QComboBox *subtitlesCombo;      // data: the --cc-subtitles value
    QCheckBox *processVbiCheck;

    QSpinBox *framesSpin;
    QSpinBox *threadsSpin;

    QPlainTextEdit *infoText;
    QPlainTextEdit *commandText;
    QLabel *statusLabel;
    QProgressBar *progressBar;
    QPlainTextEdit *logText;
    QPushButton *encodeButton;
    QPushButton *cancelButton;

    QString encoderProgram;     // this program's CLI, run once per file
    QProcess *encodeProcess;
    QProcess *probeProcess;
    QTimer *probeTimer;
    QString probedFile;
    QByteArray encoderOutput;
    qint32 queueIndex = -1;
    qint32 succeeded = 0;
    qint32 failed = 0;
    bool cancelled = false;
};

#endif
