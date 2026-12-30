/************************************************************************

    e2eexportdriver.h

    Headless end-to-end driver for the tbc-analyse Export tab.

    Drives the real MainWindow + ExportDialog exactly as a user would:
    waits for the source to load, sets Export-tab widgets by objectName
    (refusing widgets the user could not touch because they are disabled),
    clicks Export, auto-answers modal message boxes while recording them,
    waits for the run to finish and writes a JSON result. Used by
    scripts/test-export-e2e.py (run with QT_QPA_PLATFORM=offscreen) against
    build trees and unpacked release packages alike. A spec can also ask
    for pictures of the window and its dialogs (docs/releases/README.md).

    Mode::Capture (--doc-capture <spec>) runs a list of steps instead of an
    export: set widgets, trigger menu actions, click buttons, pick tabs,
    wait, and save pictures of the main window, the viewer or any scope /
    tool window, then exits. Controls are named by objectName, by
    "text=<button text>" or by "<Class>:<n>"; a "describe" step lists them.
    The wiki's scripted examples use it so every screenshot can be made
    again after a GUI change.

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

************************************************************************/

#ifndef E2EEXPORTDRIVER_H
#define E2EEXPORTDRIVER_H

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

class ExportDialog;
class QWidget;

class E2EExportDriver : public QObject
{
    Q_OBJECT

public:
    enum class Mode {
        Export,      // apply the spec and run an export
        ListOptions, // dump every Export-tab control and its choices
        Capture      // run the spec's steps and save pictures (--doc-capture)
    };

    // specOrOutputPath: the spec JSON (Export) or the output JSON (ListOptions)
    E2EExportDriver(QWidget *mainWindow, Mode mode, const QString &specOrOutputPath,
                    QObject *parent = nullptr);

    void start();

private:
    enum class State { WaitingForSource, Running, Done };

    void tick();
    void handleModal();
    bool applySpec(QString *errorMessage);
    // Set one control under root by objectName, refusing what a user could
    // not set (disabled widget or combo item). Shared by Export and Capture.
    bool setControl(QWidget *root, const QString &name, const QJsonValue &value, QString *errorMessage);
    void runCaptureStep();
    QJsonObject describeControls() const;
    void finish(bool ok, const QString &reason);

    QWidget *mainWindow;
    Mode mode;
    QString path;
    QJsonObject spec;
    QPointer<ExportDialog> dialog;
    // What the spec drives: the Export tab, or with "page": "vbi" the
    // Tools > Export VBI... window
    QPointer<QWidget> page;
    QTimer timer;
    QElapsedTimer clock;
    State state = State::WaitingForSource;
    bool clickInProgress = false;
    bool showingDialog = false;  // a dialog the spec opened for its picture
    qint64 timeoutMs = 900000;
    QJsonArray modals;
    // The dialog clears its log panes when a run ends, so lines are
    // captured as they are appended rather than read back afterwards.
    QStringList capturedLog;
    QStringList capturedProxyLog;
    int modalErrors = 0;
    // Capture mode
    int captureStep = 0;
    qint64 captureResumeAtMs = 0;  // a "wait_ms" step holds the next step until then
    QString captureModalFile;      // picture name for a modal opened by the running step
    QString captureModalAnswer;    // message-box button text to press for that step
    QJsonArray capturedFiles;
};

#endif // E2EEXPORTDRIVER_H
