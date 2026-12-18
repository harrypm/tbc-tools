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
#include <QPair>
#include <QPointF>
#include <QWidget>
#include <functional>

class QCheckBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QComboBox;
class QTabWidget;
class QTimer;
class QToolButton;

// 2D pad: drag the point to set an (x, y) pair
class XYPad : public QWidget
{
    Q_OBJECT
public:
    explicit XYPad(QWidget *parent = nullptr);
    void setRanges(double xMin, double xMax, double yMin, double yMax);
    void setAxisLabels(const QString &xLabel, const QString &yLabel);
    void setValue(double x, double y);
    QPointF value() const { return current; }
    QSize sizeHint() const override { return QSize(320, 200); }
    QSize minimumSizeHint() const override { return QSize(220, 140); }

signals:
    void valueChanged(double x, double y);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    QRectF plotRect() const;
    QPointF toWidget(double x, double y) const;
    void setFromWidget(const QPointF &p, Qt::KeyboardModifiers mods);

    double x0 = 0.0, x1 = 1.0, y0 = 0.0, y1 = 1.0;
    QString xName, yName;
    QPointF current;
};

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
    // Supplies the field currently shown (1-based), for "detect here"
    void setCurrentFieldProvider(std::function<qint32()> provider) { currentField = std::move(provider); }
    // Supplies the timeline In/Out points (1-based frames), for cutting
    void setInOutProvider(std::function<QPair<int, int>()> provider) { inOutProvider = std::move(provider); }

    // All deghost stages, in the order they are applied
    Deghost::Chain settings() const;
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
        XYPad *pad = nullptr;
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
    QTimer *changeTimer = nullptr;

    QFutureWatcher<Deghost::EstimateResult> estimateWatcher;
};

#endif // DEGHOSTDIALOG_H
