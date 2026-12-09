#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

namespace cartova {

// GEOX design tokens (brand kit E:\0.BUSLA\GEOX, docs/UI_GUIDE.md). No colours are hard-coded in
// widgets: everything reads from the active token set, so Light and Dark stay in sync.
//   Brand: navy #042E50, deep navy #052540, mid navy #0B4373, green #54A207,
//          light green #7BC40E, dark green #2A7D0C, ice #EEF2F6, slate #5B6B80, ink #0D1B2A.
// Contrast rules: white text never on green #54A207 (3.2:1); primary buttons are dark green +
// white on light (5.2:1) and light green + navy on dark (6.45:1).
struct ThemeTokens {
    QColor chromeBg;     // top bar + ribbon tabs (navy header)
    QColor ribbonBg;     // ribbon body
    QColor paneBg;       // surface
    QColor paneHeader;   // surface-2 (ice)
    QColor border;
    QColor text;
    QColor textMuted;
    QColor icon;
    QColor accent;       // links, selected tabs, focus (dark green on light, light green on dark)
    QColor accentSoft;   // hover / selection background
    QColor editDirty;
    QColor error;
    QColor warning;
    QColor mapBg;
    QColor mapGrid;
    QColor mapGridLabel;
    // GEOX additions
    QColor chromeText;   // text / icons on the navy header
    QColor primary;      // primary button background
    QColor onPrimary;    // primary button text
    QColor focus;        // focus ring
    QColor success;
    QColor info;
    QColor navy;         // brand navy (secondary buttons, headings)
    QColor bg;           // app background behind panes
};

class Theme {
public:
    enum class Mode { Light, Dark };

    static Mode mode();
    static void setMode(Mode mode);   // applies fonts, palette and the stylesheet to qApp
    static const ThemeTokens &tokens();

    // Monochrome SVG icon from :/icons, tinted with the theme's icon colour.
    static QIcon icon(const QString &name);
    static QIcon icon(const QString &name, const QColor &color);
    // Multi-colour drawing-tool icon from :/construct (lines, fill, green / red vertices per theme).
    static QIcon constructIcon(const QString &name);
    // GEOX logo / illustrations from :/brand and :/illustrations (full colour SVG).
    static QPixmap brand(const QString &file, const QSize &size, qreal dpr = 2.0);

    // Brand selection colours on the map: light-green fill + dark-green outline.
    static QColor selectionStroke() { return QColor(QStringLiteral("#2A7D0C")); }
    static QColor selectionFill() { return QColor(123, 196, 14, 60); }

    static QString fontFamily();      // Montserrat (bundled), Segoe UI fallback
    static QString styleSheet();
};

} // namespace cartova
