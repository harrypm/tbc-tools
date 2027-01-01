/******************************************************************************
 * testsubwindowplacement.cpp
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 *
 * Headless regression test for tbc::ui::centerDialogOverParent (uistyle.h),
 * which places every sub-window of the GUI tools.
 *
 * With two monitors, sub-windows opened on the monitor the main window was
 * not on. The checks here run on two offscreen screens laid out as on the
 * desk the fault was seen on (the primary one below, the other above it and
 * further right) and pin what matters: a sub-window opens in the middle of
 * its parent's window and on that window's monitor, whichever widget of the
 * window it is parented to (or told to open over, having no parent), and it
 * follows the window to the other monitor.
 *
 * Uses explicit verify() checks instead of assert(): the test target builds
 * Release (-DNDEBUG), where assert() is compiled out.
 ******************************************************************************/

#include <iostream>

#include <QApplication>
#include <QByteArray>
#include <QDialog>
#include <QFile>
#include <QGuiApplication>
#include <QMargins>
#include <QPushButton>
#include <QScreen>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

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

static QString describe(const QRect &rect)
{
    return QStringLiteral("%1x%2 at %3,%4").arg(rect.width()).arg(rect.height()).arg(rect.x()).arg(rect.y());
}

// Show |dialog| the way the tools do (placed as it is shown) and check that
// it is in the middle of |window| and on the screen |window| is on
static void showAndCheck(QWidget *dialog, QWidget *window, const QString &what)
{
    // (one without a parent is told which window to open over)
    tbc::ui::centerDialogOverParent(dialog, dialog->parentWidget() ? nullptr : window);
    dialog->show();
    QCoreApplication::processEvents();

    const QRect placed = dialog->geometry();
    const QPoint offset = placed.center() - window->geometry().center();
    // (to within the window frame: its size is only known for certain once
    // the window is on the screen, as on a real desktop)
    const QMargins frame = dialog->windowHandle()->frameMargins();
    const int slack = 1 + qMax(qMax(frame.left(), frame.right()), qMax(frame.top(), frame.bottom()));
    verify(qAbs(offset.x()) <= slack && qAbs(offset.y()) <= slack,
           QStringLiteral("%1: %2 is not in the middle of the window, %3")
               .arg(what, describe(placed), describe(window->geometry())));
    QScreen *expected = QGuiApplication::screenAt(window->geometry().center());
    verify(expected && expected->geometry().contains(placed),
           QStringLiteral("%1: %2 is not on the window's screen, %3")
               .arg(what, describe(placed), expected ? describe(expected->geometry()) : QStringLiteral("none")));

    dialog->hide();
    QCoreApplication::processEvents();
}

int main(int argc, char *argv[])
{
    // Two screens: the primary below, the other above it and further right
    QTemporaryDir directory;
    const QString configPath = directory.filePath(QStringLiteral("screens.json"));
    {
        QFile config(configPath);
        if (!directory.isValid() || !config.open(QIODevice::WriteOnly)) {
            cerr << "FAIL: cannot write the screen layout\n";
            return 1;
        }
        config.write(R"({"screens": [
            {"name": "lower", "x": 0, "y": 1080, "width": 1920, "height": 1080},
            {"name": "upper", "x": 769, "y": 0, "width": 1920, "height": 1080}]})");
    }
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen:configfile=") + configPath.toLocal8Bit());

    QApplication app(argc, argv);
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (screens.size() != 2) {
        cerr << "FAIL: the offscreen platform gave " << screens.size() << " screens, not 2\n";
        return 1;
    }
    const QRect lower(0, 1080, 1920, 1080);
    const QRect upper(769, 0, 1920, 1080);

    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    layout->setContentsMargins(40, 300, 40, 40);
    auto *inner = new QPushButton(QStringLiteral("inner"), &window);
    layout->addWidget(inner);

    // (a second dialog for each parent is shown once only, on the other
    // screen: a window that was never shown has no screen of its own yet)
    QDialog ofWindow(&window);
    QDialog ofInner(inner);
    QDialog freshOfWindow(&window);
    QDialog freshOfInner(inner);
    QDialog ofItsOwn;
    QDialog freshOfItsOwn;
    for (QDialog *dialog : {&ofWindow, &ofInner, &freshOfWindow, &freshOfInner, &ofItsOwn, &freshOfItsOwn}) {
        dialog->resize(400, 300);
    }

    window.setGeometry(lower.adjusted(300, 200, -300, -200));
    window.show();
    QCoreApplication::processEvents();
    showAndCheck(&ofWindow, &window, QStringLiteral("window on the lower screen, dialog of the window"));
    showAndCheck(&ofInner, &window, QStringLiteral("window on the lower screen, dialog of a widget in it"));
    showAndCheck(&ofItsOwn, &window, QStringLiteral("window on the lower screen, dialog without a parent"));

    window.setGeometry(upper.adjusted(300, 200, -300, -200));
    QCoreApplication::processEvents();
    showAndCheck(&ofWindow, &window, QStringLiteral("window moved to the upper screen, dialog shown before"));
    showAndCheck(&ofInner, &window, QStringLiteral("window moved to the upper screen, dialog of a widget, shown before"));
    showAndCheck(&freshOfWindow, &window, QStringLiteral("window on the upper screen, dialog never shown"));
    showAndCheck(&freshOfInner, &window, QStringLiteral("window on the upper screen, dialog of a widget, never shown"));
    showAndCheck(&ofItsOwn, &window, QStringLiteral("window moved to the upper screen, dialog without a parent, shown before"));
    showAndCheck(&freshOfItsOwn, &window, QStringLiteral("window on the upper screen, dialog without a parent, never shown"));

    // A sub-window larger than its parent's window stays on the screen
    window.setGeometry(QRect(upper.left() + 10, upper.top() + 40, 300, 200));
    QCoreApplication::processEvents();
    tbc::ui::centerDialogOverParent(&ofWindow);
    ofWindow.show();
    QCoreApplication::processEvents();
    verify(upper.contains(ofWindow.geometry()),
           QStringLiteral("small window at the screen's corner: %1 is not kept on its screen, %2")
               .arg(describe(ofWindow.geometry()), describe(upper)));

    if (g_failed) return 1;
    std::cout << "testsubwindowplacement: all checks passed\n";
    return 0;
}
