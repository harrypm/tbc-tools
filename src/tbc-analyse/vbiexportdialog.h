#ifndef VBIEXPORTDIALOG_H
#define VBIEXPORTDIALOG_H

#include <QDialog>
#include <QFuture>

#include <atomic>

#include "vbiexport.h"

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class TbcSource;

// Tools > Export VBI...: the VBI lines of the loaded TBC written as raw
// 16-bit luma (.y16), on its own page, apart from the video export.
class VbiExportDialog : public QDialog
{
    Q_OBJECT

public:
    explicit VbiExportDialog(QWidget *parent = nullptr);
    ~VbiExportDialog() override;

    // The source was loaded, changed or closed
    void setSource(TbcSource *source);

private:
    void refresh();
    void updateSummary();
    void setBusy(bool busy);
    void startExport();
    void report(const QString &message);

    TbcSource *tbcSource = nullptr;
    QString shownInputFile;
    bool busy = false;
    bool is625Line = true;
    QFuture<void> exportFuture;
    std::atomic<bool> cancelRequested{false};

    QLineEdit *inputLineEdit = nullptr;
    QLineEdit *outputLineEdit = nullptr;
    QPushButton *outputBrowseButton = nullptr;
    QSpinBox *firstLineSpinBox = nullptr;
    QSpinBox *lastLineSpinBox = nullptr;
    QPushButton *defaultLinesButton = nullptr;
    QSpinBox *inPointSpinBox = nullptr;
    QSpinBox *outPointSpinBox = nullptr;
    QPushButton *wholeSourceButton = nullptr;
    QLabel *summaryLabel = nullptr;
    QProgressBar *progressBar = nullptr;
    QLabel *statusLabel = nullptr;
    QPlainTextEdit *logTextEdit = nullptr;
    QPushButton *exportButton = nullptr;
    QPushButton *cancelButton = nullptr;
};

#endif // VBIEXPORTDIALOG_H
