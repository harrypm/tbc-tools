/******************************************************************************
 * uistyle.h
 * Shared Qt UI style helpers for ld-decode GUI tools
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Simon Inns
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef TBC_UISTYLE_H
#define TBC_UISTYLE_H

#include <QApplication>
#include <QColor>
#include <QGuiApplication>
#include <QMargins>
#include <QPalette>
#include <QRect>
#include <QScreen>
#include <QStyleFactory>
#include <QStyle>
#include <QStyleHints>
#include <QtGlobal>
#include <QTimer>
#include <QWidget>
#include <QWindow>

namespace tbc::ui {
inline qreal paletteContrastDistance(const QColor &first, const QColor &second)
{
    return qAbs(first.lightnessF() - second.lightnessF());
}

inline QColor preferredInputTextColor(bool darkBase)
{
    return darkBase ? QColor(0xF5, 0xF7, 0xFA) : QColor(0x16, 0x18, 0x1C);
}

inline QColor preferredPlaceholderColor(bool darkBase)
{
    return darkBase ? QColor(0xD0, 0xD4, 0xD9) : QColor(0x5F, 0x63, 0x68);
}

inline QColor preferredHighlightedTextColor(bool darkHighlight)
{
    return darkHighlight ? QColor(0xF5, 0xF7, 0xFA) : QColor(0x20, 0x21, 0x24);
}
inline void normalizeUnsupportedStyleOverrideToFusion()
{
    const QByteArray styleOverride = qgetenv("QT_STYLE_OVERRIDE").trimmed();
    if (styleOverride.isEmpty()) {
        return;
    }

    const QString requestedStyle = QString::fromLocal8Bit(styleOverride);
    const QStringList availableStyles = QStyleFactory::keys();
    const bool styleSupported = availableStyles.contains(requestedStyle, Qt::CaseInsensitive);
    if (!styleSupported && availableStyles.contains(QStringLiteral("Fusion"), Qt::CaseInsensitive)) {
        qputenv("QT_STYLE_OVERRIDE", QByteArrayLiteral("Fusion"));
    }
}

// The active widget style's factory name. An application style sheet wraps
// the style in Qt's internal style-sheet proxy, whose objectName() is empty,
// so the name is recorded whenever a style is set through setApplicationStyle.
inline QString applicationStyleName()
{
    return qApp ? qApp->property("tbcStyleName").toString() : QString();
}

// Set the application style by factory name (case-insensitive) and record
// it. Returns false, leaving the style alone, when this platform doesn't
// provide that style.
inline bool setApplicationStyle(const QString &styleName)
{
    QString factoryKey;
    for (const QString &key : QStyleFactory::keys()) {
        if (key.compare(styleName, Qt::CaseInsensitive) == 0) factoryKey = key;
    }
    if (factoryKey.isEmpty()) return false;
    if (applicationStyleName() != factoryKey) {
        QStyle *style = QStyleFactory::create(factoryKey);
        if (!style) return false;
        QApplication::setStyle(style);
    }
    qApp->setProperty("tbcStyleName", factoryKey);
    return true;
}

inline void applyFusionStyleIfAvailable(QApplication &application)
{
    Q_UNUSED(application)
    setApplicationStyle(QStringLiteral("Fusion"));
}

// Stock dark Fusion palette (neutral grey/black, legacy blue Highlight).
// Mirrors the complete palette previously in ld-lds-converter/main.cpp so all
// GUI tools share one authoritative dark theme. Keeps Base/Highlight values
// unchanged to preserve the established theme per the project AGENTS.md.
inline QPalette stockDarkPalette()
{
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(53, 53, 53));
    palette.setColor(QPalette::WindowText, QColor(255, 255, 255));
    palette.setColor(QPalette::Base, QColor(25, 25, 25));
    palette.setColor(QPalette::AlternateBase, QColor(64, 64, 64));
    palette.setColor(QPalette::ToolTipBase, QColor(53, 53, 53));
    palette.setColor(QPalette::ToolTipText, QColor(255, 255, 255));
    palette.setColor(QPalette::Text, QColor(255, 255, 255));
    palette.setColor(QPalette::Button, QColor(53, 53, 53));
    palette.setColor(QPalette::ButtonText, QColor(255, 255, 255));
    palette.setColor(QPalette::BrightText, QColor(0xFF, 0x55, 0x55));
    palette.setColor(QPalette::Highlight, QColor(42, 130, 218));
    palette.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(160, 160, 160));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(160, 160, 160));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(160, 160, 160));
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(80, 80, 80));
    palette.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor(255, 255, 255));
    return palette;
}

// Stock light Fusion palette — manual opt-in via --light-theme. Same role
// coverage as the dark palette so the contrast guard and plot tokens resolve
// consistently regardless of which stock theme is active.
inline QPalette stockLightPalette()
{
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(239, 239, 239));
    palette.setColor(QPalette::WindowText, QColor(0, 0, 0));
    palette.setColor(QPalette::Base, QColor(255, 255, 255));
    palette.setColor(QPalette::AlternateBase, QColor(245, 245, 245));
    palette.setColor(QPalette::ToolTipBase, QColor(255, 255, 255));
    palette.setColor(QPalette::ToolTipText, QColor(0, 0, 0));
    palette.setColor(QPalette::Text, QColor(0, 0, 0));
    palette.setColor(QPalette::Button, QColor(239, 239, 239));
    palette.setColor(QPalette::ButtonText, QColor(0, 0, 0));
    palette.setColor(QPalette::BrightText, QColor(0xFF, 0x55, 0x55));
    palette.setColor(QPalette::Highlight, QColor(42, 130, 218));
    palette.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(120, 120, 120));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(120, 120, 120));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(120, 120, 120));
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(200, 200, 200));
    palette.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor(0, 0, 0));
    return palette;
}

// Resolve the OS-level colour scheme: true -> the stock dark palette, false ->
// the stock light palette. Unknown (or a Qt build without colour-scheme
// reporting, < 6.5) resolves to dark - the established stock default.
inline bool systemPrefersDarkTheme()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light;
#else
    return true;
#endif
}

// Must be called before QApplication construction. Disables Qt's tracking of
// desktop palette/font changes (defense-in-depth against the macOS appearance
// switchover; the authoritative re-assert lives in ThemedApplication::event()).
// The stock palettes remain authoritative either way; follow-system mode only
// READS the OS colour scheme via styleHints() to choose between them.
//
// On Linux it also has file dialogs come from the desktop itself. Left alone,
// Qt shows the GTK file chooser of the GTK it was built with (the bundled
// one), which is not the desktop's: on Linux Mint it lacks Mint's own picker,
// its theme and its bookmarks. The "xdgdesktopportal" platform theme asks the
// desktop's portal service for the dialog instead, and is otherwise the theme
// Qt would have picked (where there is no portal, so is the dialog). A
// desktop default that Qt 6 has no theme for ("gtk2", set by Mint for Qt 5)
// counts as no choice; any other QT_QPA_PLATFORMTHEME the user set is kept.
inline void prepareStockThemeEnvironment()
{
    QGuiApplication::setDesktopSettingsAware(false);
    normalizeUnsupportedStyleOverrideToFusion();
#if defined(Q_OS_LINUX)
    const QByteArray platformTheme = qgetenv("QT_QPA_PLATFORMTHEME").trimmed().toLower();
    if (platformTheme.isEmpty() || platformTheme == "gtk2" || platformTheme == "gtk3") {
        qputenv("QT_QPA_PLATFORMTHEME", QByteArrayLiteral("xdgdesktopportal"));
    }
#endif
}

inline void enforceInputWidgetContrast(QApplication &application)
{
    QPalette palette = application.palette();
    const QColor inputBackground = palette.color(QPalette::Base);
    const bool darkBase = inputBackground.lightnessF() < 0.5;

    QColor inputText = palette.color(QPalette::Text);
    if (paletteContrastDistance(inputBackground, inputText) < 0.45) {
        inputText = preferredInputTextColor(darkBase);
    }

    QColor inputPlaceholder = palette.color(QPalette::PlaceholderText);
    if (paletteContrastDistance(inputBackground, inputPlaceholder) < 0.2) {
        inputPlaceholder = preferredPlaceholderColor(darkBase);
    }

    const QColor inputHighlight = palette.color(QPalette::Highlight);
    const bool darkHighlight = inputHighlight.lightnessF() < 0.5;
    QColor inputHighlightedText = palette.color(QPalette::HighlightedText);
    if (paletteContrastDistance(inputHighlight, inputHighlightedText) < 0.45) {
        inputHighlightedText = preferredHighlightedTextColor(darkHighlight);
    }

    palette.setColor(QPalette::Text, inputText);
    palette.setColor(QPalette::PlaceholderText, inputPlaceholder);
    palette.setColor(QPalette::HighlightedText, inputHighlightedText);
    palette.setColor(QPalette::Disabled, QPalette::Text, darkBase ? QColor(0xAA, 0xAF, 0xB5) : QColor(0x6B, 0x72, 0x80));
    palette.setColor(QPalette::Disabled, QPalette::PlaceholderText, darkBase ? QColor(0x8D, 0x93, 0x99) : QColor(0x9A, 0xA0, 0xA6));
    application.setPalette(palette);

    const QString guardMarker = QStringLiteral("TBC_INPUT_CONTRAST_GUARD");
    if (application.styleSheet().contains(guardMarker)) {
        return;
    }

    QString styleSheet = application.styleSheet();
    if (!styleSheet.isEmpty()) {
        styleSheet.append(QLatin1Char('\n'));
    }

    styleSheet.append(QStringLiteral(
        "/* %1 */"
        "QLineEdit,"
        "QTextEdit,"
        "QPlainTextEdit {"
        "  color: palette(text);"
        "  selection-color: palette(highlighted-text);"
        "  selection-background-color: palette(highlight);"
        "}").arg(guardMarker));

    application.setStyleSheet(styleSheet);
}

// ThemedApplication pins the stock Fusion palette (dark via
// applyStockDarkTheme(), light via applyStockLightTheme()) and re-asserts it
// whenever the platform signals an application palette change — e.g. the macOS
// scheduled Dark Mode switchover. Without this, Qt re-reads the system palette
// on the switchover and overwrites the manually-applied dark palette, breaking
// plot/input-widget theming mid-run.
//
// applyStockThemeFollowingSystem() instead tracks the OS-level light/dark
// colour scheme: it resolves styleHints()->colorScheme() to pick one of the
// two established stock palettes and re-resolves whenever the platform
// reports a scheme or palette change, so the app follows the OS live.
//
// The re-assert is deferred with QTimer::singleShot(0, ...) so it runs *after*
// QApplication's default ApplicationPaletteChange propagation to top-level
// windows/widgets; re-applying the palette synchronously inside event() can
// recurse (setPalette -> ApplicationPaletteChange -> setPalette ...) and crash.
//
// Asserting the theme is itself two palette changes (stock palette, then the
// contrast guard), so each one raises ApplicationPaletteChange. event() must
// never answer those with another re-assert, or the app re-themes every
// widget on every event-loop pass for as long as it runs (a full core at
// idle, plus a frame re-render per pass in tbc-analyse). Two things prevent
// it: m_asserting is held only across the synchronous setPalette() calls
// (never across the event loop, where a second deferred pass could clear it
// early), and the palette each assert ends on is recorded so event() only
// reacts to a palette some other party left behind.
// On Qt >= 6.8, setColorScheme() asks the platform to override the system color
// scheme and ignore its changes (honored on macOS); it is only used for the
// explicit pin (dark/light), never in follow-system mode where the platform
// scheme must stay authoritative.
class ThemedApplication : public QApplication
{
public:
    explicit ThemedApplication(int &argc, char **argv)
        : QApplication(argc, argv)
    {
    }

    void applyStockDarkTheme()
    {
        m_followSystem = false;
        applyStockTheme(true, true);
    }
    void applyStockLightTheme()
    {
        m_followSystem = false;
        applyStockTheme(false, true);
    }
    // Pick one of the two established stock palettes based on the OS colour
    // scheme, and keep following OS-level changes. Unknown resolves to dark.
    void applyStockThemeFollowingSystem()
    {
        m_followSystem = true;
        applyStockTheme(systemPrefersDarkTheme(), false);
        connectColorSchemeChangeSignal();
    }
    bool isFollowingSystemTheme() const { return m_followSystem; }

protected:
    bool event(QEvent *event) override
    {
        if (event && event->type() == QEvent::ApplicationPaletteChange) {
            const bool result = QApplication::event(event);
            if (!m_asserting && palette() != m_assertedPalette) {
                queueReassert();
            }
            return result;
        }
        return QApplication::event(event);
    }

private:
    void applyStockTheme(bool dark, bool pin)
    {
        // Set the isDarkTheme property BEFORE the style and palette change:
        // both synchronously propagate change events to every widget, and
        // custom-painted widgets (PlotWidget::changeEvent -> updateTheme() ->
        // isDarkTheme()) read this property during that propagation. If it's
        // still the previous value, they repaint with the stale theme and the
        // switch appears to need a second click.
        setProperty("isDarkTheme", dark);
        applyFusionStyleIfAvailable(*this);
        assertStockPalette(dark, pin);

        // Deferred second pass: a direct (non-system) setPalette() can leave
        // some custom-painted widgets (QGraphicsView/scene-based plots, scopes
        // that cache the theme) partially resolved until a second event. The
        // macOS-switchover path already re-asserts the palette via a deferred
        // timer and that completes in one pass; mirror that here so a menu
        // click switches fully without needing a second click. Harmless at
        // startup (same palette, no widgets yet).
        QTimer::singleShot(0, this, [this]() {
            assertStockPalette(m_reassertDark, false);
        });
    }

    // Apply the stock palette and the contrast guard, record the palette that
    // leaves in place, then force every custom-painted widget (scopes/analysis
    // plots that read the theme in paintEvent) to repaint so the switch is
    // complete in a single pass. setPalette() already propagates a
    // PaletteChange (which QWidget forwards to changeEvent -> update), but
    // this guarantees no widget is left showing the old theme.
    void assertStockPalette(bool dark, bool pin)
    {
        m_reassertDark = dark;
        // Property first - custom-painted widgets read it during the palette
        // propagation below (same ordering rule as applyStockTheme).
        setProperty("isDarkTheme", dark);
        m_asserting = true;
        QApplication::setPalette(dark ? stockDarkPalette() : stockLightPalette());
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (pin) {
            styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        }
#else
        Q_UNUSED(pin)
#endif
        enforceInputWidgetContrast(*this);
        m_asserting = false;
        m_assertedPalette = palette();

        const auto topLevels = QApplication::topLevelWidgets();
        for (QWidget *top : topLevels) {
            top->update();
            const auto children = top->findChildren<QWidget *>();
            for (QWidget *child : children) {
                child->update();
            }
        }
    }

    // Re-assert on the next event-loop pass, after the triggering change has
    // finished propagating. Follow mode re-resolves the OS scheme then (the OS
    // may have switched); a pinned theme re-applies its own palette.
    void queueReassert()
    {
        if (m_reassertQueued) {
            return;
        }
        m_reassertQueued = true;
        QTimer::singleShot(0, this, [this]() {
            m_reassertQueued = false;
            assertStockPalette(m_followSystem ? systemPrefersDarkTheme() : m_reassertDark, false);
        });
    }

    // Live OS scheme tracking (Qt >= 6.8): re-resolve and re-apply whenever
    // the platform reports a colour-scheme change while in follow mode.
    void connectColorSchemeChangeSignal()
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (m_schemeSignalConnected) {
            return;
        }
        m_schemeSignalConnected = true;
        QObject::connect(styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (m_followSystem && !m_asserting) {
                queueReassert();
            }
        });
#else
        // Older Qt has no colorSchemeChanged; follow mode still resolves at
        // startup and re-resolves on ApplicationPaletteChange (macOS emits it
        // on the appearance switchover).
#endif
    }

    bool m_reassertDark = true;
    bool m_asserting = false;
    bool m_reassertQueued = false;
    bool m_followSystem = false;
    bool m_schemeSignalConnected = false;
    QPalette m_assertedPalette;
};

// Access the running ThemedApplication (nullptr if the QCoreApplication is not
// a ThemedApplication, e.g. in non-GUI tools). Uses dynamic_cast because
// ThemedApplication has no Q_OBJECT, so qobject_cast is unavailable.
inline ThemedApplication *themedApplicationInstance()
{
    return dynamic_cast<ThemedApplication *>(QCoreApplication::instance());
}

// Apply the stock dark/light preset to the running GUI app. Goes through
// ThemedApplication so the switchover re-assert state (m_reassertDark) tracks
// the user's choice. No-op if the app is not a ThemedApplication.
inline void applyStockDarkThemeToApp()
{
    if (auto *app = themedApplicationInstance()) {
        app->applyStockDarkTheme();
    }
}

inline void applyStockLightThemeToApp()
{
    if (auto *app = themedApplicationInstance()) {
        app->applyStockLightTheme();
    }
}

// Apply the stock preset matching the OS colour scheme (dark when the OS
// reports dark or unknown) and keep following OS-level changes. No-op if the
// app is not a ThemedApplication.
inline void applyStockThemeFollowingSystemToApp()
{
    if (auto *app = themedApplicationInstance()) {
        app->applyStockThemeFollowingSystem();
    }
}

// Center a top-level sub-window over its parent's window (typically the main
// analyse window). Call this from a show-path override (e.g. setVisible or a
// show-event filter) so the placement is applied before the window manager
// maps the window.
//
// The parent may be any widget of that window (a tab page, a button): it is
// the window it is in that the sub-window is centred over, as a widget's own
// geometry is relative to its parent and says nothing of where it is on the
// desktop.
//
// QWidget::move() positions the window *frame* on most platforms, while
// QWidget::width()/height() report the client area. Centering the client area
// without accounting for the frame margins leaves the window shifted right and
// down by the left/top frame margins, so we subtract them. The result is
// clamped to the available geometry of the screen the parent's window is on.
// Not the sub-window's own screen: until it has been shown that is the
// primary one, and after that the one it was last shown on, so with two
// monitors it pulled the sub-window off the monitor the main window is on.
//
// |over| is for a sub-window that has no parent (one that is to stay a
// window of its own on the desktop): the widget whose window it opens over.
inline void centerDialogOverParent(QWidget *dialog, QWidget *over = nullptr)
{
    if (!dialog) {
        return;
    }

    QScreen *screen = nullptr;
    QRect referenceRect;
    if (QWidget *parent = over ? over : dialog->parentWidget()) {
        const QWidget *parentWindow = parent->window();
        referenceRect = parentWindow->geometry();
        screen = QGuiApplication::screenAt(referenceRect.center());
        if (!screen) {
            screen = parentWindow->screen();
        }
    } else if ((screen = dialog->screen())) {
        referenceRect = screen->availableGeometry();
    } else {
        return;
    }

    // Force the native handle so the window-frame margins are known.
    if (!dialog->windowHandle()) {
        dialog->winId();
    }

    int leftMargin = 0;
    int topMargin = 0;
    if (QWindow *handle = dialog->windowHandle()) {
        const QMargins margins = handle->frameMargins();
        leftMargin = margins.left();
        topMargin = margins.top();
    }

    const int width = dialog->width();
    const int height = dialog->height();
    int x = referenceRect.x() + (referenceRect.width() - width) / 2 - leftMargin;
    int y = referenceRect.y() + (referenceRect.height() - height) / 2 - topMargin;

    if (screen) {
        const QRect avail = screen->availableGeometry();
        const int maxX = avail.left() + qMax(0, avail.width() - width);
        const int maxY = avail.top() + qMax(0, avail.height() - height);
        x = qBound(avail.left(), x, maxX);
        y = qBound(avail.top(), y, maxY);
    }

    dialog->move(x, y);
}
} // namespace tbc::ui

#endif // TBC_UISTYLE_H
