/************************************************************************

    deghostdialog.h

    tbc-analyse - TBC output analysis GUI
    Deghost (multipath cancellation) dialog

    This file is part of tbc-tools.
    SPDX-License-Identifier: GPL-3.0-or-later

************************************************************************/

#ifndef DEGHOSTDIALOG_H
#define DEGHOSTDIALOG_H

#include "deghost.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QColor>
#include <QPair>
#include <QPointF>
#include <QWidget>
#include <functional>

class QCheckBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;
class QComboBox;
class QTabWidget;
class QTimer;
class QToolButton;

class DeghostDialog : public QDialog
{
    Q_OBJECT
public:
    explicit DeghostDialog(QWidget *parent = nullptr);
    ~DeghostDialog() override;

    // Called when a source is (re)loaded
    void setSource(const QString &lumaTbc, const QString &chromaTbc, const QString &metadataFile,
                   const Deghost::Geometry &geometry, qint32 numberOfFields);
    void clearSource();
    // Stages saved in the metadata (Deghost::chainToString): shown as the stages, with
    // "Apply when exporting" on; empty leaves the stages as they are
    void loadStages(const QString &text);
    // What to save in the metadata: the stages while "Apply when exporting" is on, else empty
    QString exportStages() const;
    // Echo delays (samples) and colours to mark on the picture while the dialog is open
    QVector<QPair<double, QColor>> highlights() const;

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

public:
    // Supplies the field currently shown (1-based), for "detect here"
    void setCurrentFieldProvider(std::function<qint32()> provider) { currentField = std::move(provider); }
    // Supplies the timeline In/Out points (1-based frames), for cutting
    void setInOutProvider(std::function<QPair<int, int>()> provider) { inOutProvider = std::move(provider); }

    // All deghost stages, in the order they are applied
    Deghost::Chain settings() const;   // empty while switched off for comparing
    // Writes the In/Out range (with the active corrections baked in)
    void writeCut();

signals:
    void settingsChanged();
    void openTbcRequested(const QString &fileName);

private:
    // One deghost stage (one tab). Each stage works on the output of the stages before it.
    struct Stage {
        QWidget *page = nullptr;
        QCheckBox *on = nullptr;
        QSlider *delaySlider = nullptr;   // echo 1, in 0.05 samples
        QSlider *linesSlider = nullptr;
        QSlider *ampSlider = nullptr;     // echo 1, in 0.001
        QSlider *delaySlider2 = nullptr;  // the same for echo 2
        QCheckBox *highlight1 = nullptr;  // mark where each echo's copy falls
        QCheckBox *highlight2 = nullptr;
        QSlider *linesSlider2 = nullptr;
        QSlider *ampSlider2 = nullptr;
        QSpinBox *lines = nullptr;        // whole field lines added to the delay
        QSpinBox *lines2 = nullptr;
        QDoubleSpinBox *tau = nullptr;
        QDoubleSpinBox *amp = nullptr;
        QCheckBox *echo2 = nullptr;
        QDoubleSpinBox *tau2 = nullptr;
        QDoubleSpinBox *amp2 = nullptr;
        QCheckBox *refined = nullptr;
        QPushButton *detectHere = nullptr;
        QPushButton *detectAll = nullptr;
        QSpinBox *range = nullptr;
        QComboBox *measureOn = nullptr;
        QLabel *status = nullptr;

        double reference = 0.0;
        std::vector<Deghost::Kernel> refinedKernels;  // from the last detection
        bool haveRefined = false;
    };

    void buildUi();
    Stage *addStage();
    void removeStage(int index);
    void renumberTabs();
    int indexOf(const Stage *stage) const;
    Deghost::Settings stageSettings(const Stage &stage) const;
    Deghost::Chain chainBefore(const Stage &stage) const;
    void resetStage(Stage &stage);
    void emitChanged();
    void startEstimate(Stage &stage, bool wholeTape);
    void estimateFinished();
    void applyEstimate(Stage &stage, const Deghost::EstimateResult &r);
    void manualEdited(Stage &stage);
    void updateEnables();
    void updateStatus(Stage &stage);
    void writeTbc(bool cutting);
    void syncPad(Stage &stage);
    // Splits a delay in samples into whole lines and samples for the two boxes
    void setDelay(QDoubleSpinBox *samples, QSpinBox *lines, double delay) const;
    void startAuto();
    Deghost::Chain activeStages() const;
    void autoFinished();

    // Source
    QString lumaFile, chromaFile, metadataFile;
    Deghost::Geometry geometry;
    qint32 fields = 0;
    std::function<qint32()> currentField;
    std::function<QPair<int, int>()> inOutProvider;
    bool updating = false;

    // Deghost UI
    QGroupBox *deghostGroup = nullptr;
    QTabWidget *tabs = nullptr;
    QToolButton *addStageButton = nullptr;
    std::vector<Stage *> stages;
    Stage *estimating = nullptr;

    QPushButton *writeButton = nullptr;
    QPushButton *autoButton = nullptr;
    QComboBox *autoMeasureOn = nullptr;
    QComboBox *detectorCombo = nullptr;
    QPushButton *onOffButton = nullptr;
    QCheckBox *exportCheck = nullptr;
    QComboBox *presetCombo = nullptr;
    QSlider *highlightStrength = nullptr;   // percent
    QPushButton *presetDelete = nullptr;
    static QString presetDir();
    void refreshPresets(const QString &select = QString());
    void savePreset();
    void deletePreset();
    void loadPreset(int index);
    void showChain(const Deghost::Chain &chain, const QString &status);
    QTimer *changeTimer = nullptr;

    QFutureWatcher<Deghost::EstimateResult> estimateWatcher;
    QFutureWatcher<std::vector<Deghost::EstimateResult>> autoWatcher;
};

#endif // DEGHOSTDIALOG_H
