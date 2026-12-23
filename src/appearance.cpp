// src/appearance.cpp
#include "appearance.h"
#include "appstate.h"

#include <QApplication>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

namespace appearance {

namespace {

// Captured before anything is overridden, so going back to System during a
// session restores what the desktop actually gave us. Initialised on first
// use, which is after QApplication exists and the platform palette is real.
struct Original {
    QPalette palette;
    QString styleName;
    bool captured = false;
};

Original &original() {
    static Original o;
    return o;
}

void captureOriginal(QApplication *app) {
    Original &o = original();
    if (o.captured) return;
    o.palette = app->palette();
    o.styleName = app->style() ? app->style()->name() : QString();
    o.captured = true;
}

}  // namespace

QString toString(Mode m) {
    switch (m) {
        case Mode::Light: return QStringLiteral("light");
        case Mode::Dark: return QStringLiteral("dark");
        case Mode::System: break;
    }
    return QStringLiteral("system");
}

Mode fromString(const QString &s) {
    const QString v = s.toLower();
    if (v == QLatin1String("light")) return Mode::Light;
    if (v == QLatin1String("dark")) return Mode::Dark;
    return Mode::System;
}

Mode saved() {
    QSettings s = appState();
    return fromString(s.value("appearance").toString());
}

void save(Mode m) {
    QSettings s = appState();
    s.setValue("appearance", toString(m));
}

bool systemIsDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // Unknown falls through to the lightness test: it is what a platform with
    // no notion of a scheme reports, and its palette still says which it uses.
    if (const QStyleHints *h = QGuiApplication::styleHints()) {
        const Qt::ColorScheme s = h->colorScheme();
        if (s == Qt::ColorScheme::Dark) return true;
        if (s == Qt::ColorScheme::Light) return false;
    }
#endif
    // Every desktop that themes Qt at all sets the window colour; if nothing
    // does, the default palette is light and so is the answer.
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

bool apply(QApplication *app, Mode m) {
    captureOriginal(app);
    if (m == Mode::System) {
        if (!original().styleName.isEmpty())
            if (QStyle *s = QStyleFactory::create(original().styleName)) app->setStyle(s);
        app->setPalette(original().palette);
        // After the platform palette is back: below Qt 6.5 the test reads it.
        return systemIsDark();
    }
    if (QStyle *fusion = QStyleFactory::create("Fusion")) app->setStyle(fusion);
    const bool dark = m == Mode::Dark;
    app->setPalette(dark ? darkPalette() : lightPalette());
    return dark;
}

QPalette darkPalette() {
    // Tuned against acedqt::Palette::tomorrowNight(), the dark editor: the
    // window is a shade above the editor background, which separates the tab
    // strip from the document without a border.
    const QColor window(0x2b, 0x2d, 0x30);
    const QColor base(0x1d, 0x1f, 0x21);
    const QColor text(0xc5, 0xc8, 0xc6);
    const QColor disabled(0x70, 0x73, 0x75);
    const QColor highlight(0x37, 0x4b, 0x5e);

    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::ToolTipBase, window);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, window);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor(0xff, 0x55, 0x55));
    p.setColor(QPalette::Link, QColor(0x81, 0xa2, 0xbe));
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::PlaceholderText, disabled);
    // Explicit: the style's own dimming assumes a light palette and comes out
    // brighter than the enabled text on a dark one.
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
    p.setColor(QPalette::Disabled, QPalette::Text, disabled);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x3a, 0x3d, 0x41));
    p.setColor(QPalette::Disabled, QPalette::HighlightedText, disabled);
    // Fusion etches disabled menu text with a 1 px shadow in Light, which is
    // white unless set: on a dark menu every greyed entry (Cut with nothing
    // selected) looked smeared. The window colour makes the etch vanish.
    p.setColor(QPalette::Disabled, QPalette::Light, window);
    return p;
}

QPalette lightPalette() {
    const QColor window(0xef, 0xef, 0xef);
    const QColor base(0xff, 0xff, 0xff);
    const QColor text(0x20, 0x20, 0x20);
    const QColor disabled(0x9a, 0x9a, 0x9a);

    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::ToolTipBase, base);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, window);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, QColor(0xc5, 0x06, 0x0b));
    p.setColor(QPalette::Link, QColor(0x00, 0x00, 0xa2));
    p.setColor(QPalette::Highlight, QColor(0x30, 0x8c, 0xc6));
    p.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
    p.setColor(QPalette::PlaceholderText, disabled);
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabled);
    p.setColor(QPalette::Disabled, QPalette::Text, disabled);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabled);
    return p;
}

}  // namespace appearance
