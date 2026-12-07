/******************************************************************************
 * testthemedapplication.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 *
 * Headless regression test for tbc::ui::ThemedApplication (uistyle.h), the
 * QApplication every GUI tool runs on.
 *
 * Asserting a stock theme changes the application palette, and each change
 * raises ApplicationPaletteChange. The application once answered its own
 * changes with another deferred re-assert, so the palette was re-applied to
 * every widget on every event-loop pass: a full core at idle in every GUI
 * tool. These checks pin the two properties that matter: an applied theme
 * goes quiet, and a palette set by anything else is still re-asserted.
 *
 * Uses explicit verify() checks instead of assert(): the test target builds
 * Release (-DNDEBUG), where assert() is compiled out.
 ******************************************************************************/

#include <iostream>

#include <QColor>
#include <QEvent>
#include <QEventLoop>
#include <QLineEdit>
#include <QPalette>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "tbc/uistyle.h"

using std::cerr;

static bool g_failed = false;

static void verify(bool condition, const QString &what)
{
    if (!condition) {
        cerr << "FAIL: " << what.toStdString() << "\n";
        g_failed = true;
    }
}

// Counts the palette-change notifications the application object receives
class CountingApplication : public tbc::ui::ThemedApplication
{
public:
    using tbc::ui::ThemedApplication::ThemedApplication;
    int paletteChanges = 0;

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ApplicationPaletteChange) {
            ++paletteChanges;
        }
        return tbc::ui::ThemedApplication::event(event);
    }
};

static void runEventLoopFor(int milliseconds)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

// An applied theme must stop generating palette changes once its deferred
// second pass has run, and must hold the stock window colour.
static void verifySettled(CountingApplication &app, const QColor &window, bool dark, const QString &mode)
{
    runEventLoopFor(250);
    app.paletteChanges = 0;
    runEventLoopFor(250);
    verify(app.paletteChanges == 0,
           QStringLiteral("%1: %2 palette changes while idle").arg(mode).arg(app.paletteChanges));
    verify(app.palette().color(QPalette::Window) == window,
           QStringLiteral("%1: stock window colour not in place").arg(mode));
    verify(app.property("isDarkTheme").toBool() == dark,
           QStringLiteral("%1: isDarkTheme property wrong").arg(mode));
}

// A palette some other party sets (the macOS appearance switchover does this)
// must be replaced by the stock theme again, and that must settle too.
static void verifyReasserted(CountingApplication &app, const QColor &window, bool dark, const QString &mode)
{
    QPalette foreign = app.palette();
    foreign.setColor(QPalette::Window, QColor(200, 30, 30));
    foreign.setColor(QPalette::Base, QColor(30, 200, 30));
    QApplication::setPalette(foreign);
    verifySettled(app, window, dark, mode + QStringLiteral(" after a foreign palette"));
    verify(app.palette().color(QPalette::Base) != QColor(30, 200, 30),
           QStringLiteral("%1: foreign base colour survived the re-assert").arg(mode));
}

int main(int argc, char *argv[])
{
    tbc::ui::prepareStockThemeEnvironment();
    CountingApplication app(argc, argv);

    // Real widgets, so palette propagation has work to do: a visible window
    // with an input (the contrast guard's style sheet targets it) and a
    // never-shown top-level like tbc-analyse's unopened dialogs.
    QWidget window;
    QVBoxLayout layout(&window);
    QLineEdit input;
    layout.addWidget(&input);
    window.show();
    QWidget unshownDialog;

    const QColor darkWindow = tbc::ui::stockDarkPalette().color(QPalette::Window);
    const QColor lightWindow = tbc::ui::stockLightPalette().color(QPalette::Window);

    app.applyStockDarkTheme();
    verifySettled(app, darkWindow, true, QStringLiteral("pinned dark"));
    verifyReasserted(app, darkWindow, true, QStringLiteral("pinned dark"));

    app.applyStockLightTheme();
    verifySettled(app, lightWindow, false, QStringLiteral("pinned light"));
    verifyReasserted(app, lightWindow, false, QStringLiteral("pinned light"));

    // Follow mode resolves the scheme the platform reports (pinned light just
    // above on Qt >= 6.8; unknown resolves to dark)
    app.applyStockThemeFollowingSystem();
    const bool followDark = tbc::ui::systemPrefersDarkTheme();
    const QColor followWindow = followDark ? darkWindow : lightWindow;
    verifySettled(app, followWindow, followDark, QStringLiteral("follow system"));
    verifyReasserted(app, followWindow, followDark, QStringLiteral("follow system"));

    // The menu handlers apply a preset twice, 24 ms apart, for a one-click
    // settle; overlapping applies must not leave the loop running either.
    app.applyStockDarkTheme();
    QTimer::singleShot(24, &app, [&app]() { app.applyStockDarkTheme(); });
    verifySettled(app, darkWindow, true, QStringLiteral("double apply"));

    if (g_failed) {
        return 1;
    }
    cerr << "testthemedapplication: all checks passed\n";
    return 0;
}
