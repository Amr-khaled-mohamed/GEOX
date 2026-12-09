#include "ui/Theme.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include <QPixmap>
#include <QSvgRenderer>

namespace cartova {

namespace {

Theme::Mode g_mode = Theme::Mode::Light;

// GEOX light: navy header, white surfaces, ice secondary surfaces, dark-green accent.
const ThemeTokens kLight{
    /*chromeBg*/ QColor("#FFFFFF"), /*ribbonBg*/ QColor("#FFFFFF"), /*paneBg*/ QColor("#FFFFFF"), /*paneHeader*/ QColor("#EEF2F6"),
    /*border*/ QColor("#E3E8EF"),   /*text*/ QColor("#0D1B2A"),     /*textMuted*/ QColor("#5B6B80"), /*icon*/ QColor("#042E50"),
    /*accent*/ QColor("#2A7D0C"),   /*accentSoft*/ QColor("#EAF5DC"), /*editDirty*/ QColor("#B54708"), /*error*/ QColor("#C0262D"),
    /*warning*/ QColor("#B54708"),  /*mapBg*/ QColor("#F6F8FB"),    /*mapGrid*/ QColor("#E3E8EF"),  /*mapGridLabel*/ QColor("#5B6B80"),
    /*chromeText*/ QColor("#042E50"), /*primary*/ QColor("#2A7D0C"), /*onPrimary*/ QColor("#FFFFFF"), /*focus*/ QColor("#7BC40E"),
    /*success*/ QColor("#2A7D0C"),  /*info*/ QColor("#0B4373"),     /*navy*/ QColor("#042E50"),     /*bg*/ QColor("#F6F8FB"),
};

// GEOX dark: ArcGIS Pro's dark greys (header #1E1E1E, ribbon #2F2F2F, panes #2B2B2B / #333333),
// with the GEOX light-green accent.
const ThemeTokens kDark{
    /*chromeBg*/ QColor("#1E1E1E"), /*ribbonBg*/ QColor("#2F2F2F"), /*paneBg*/ QColor("#2B2B2B"), /*paneHeader*/ QColor("#333333"),
    /*border*/ QColor("#3F3F3F"),   /*text*/ QColor("#F0F0F0"),     /*textMuted*/ QColor("#A8A8A8"), /*icon*/ QColor("#DADADA"),
    /*accent*/ QColor("#7BC40E"),   /*accentSoft*/ QColor("#33421F"), /*editDirty*/ QColor("#F5A524"), /*error*/ QColor("#FF7A7A"),
    /*warning*/ QColor("#F5A524"),  /*mapBg*/ QColor("#1A1A1A"),    /*mapGrid*/ QColor("#333333"),  /*mapGridLabel*/ QColor("#A8A8A8"),
    /*chromeText*/ QColor("#FFFFFF"), /*primary*/ QColor("#7BC40E"), /*onPrimary*/ QColor("#1E1E1E"), /*focus*/ QColor("#7BC40E"),
    /*success*/ QColor("#7BC40E"),  /*info*/ QColor("#8FB8DE"),     /*navy*/ QColor("#3A3A3A"),     /*bg*/ QColor("#1E1E1E"),
};

QHash<QString, QIcon> &iconCache()
{
    static QHash<QString, QIcon> cache;
    return cache;
}

QPixmap renderSvg(const QByteArray &svg, int size, qreal dpr)
{
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QSvgRenderer renderer(svg);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    renderer.render(&p, QRectF(0, 0, size, size));
    return pm;
}

QString g_family;

void loadFonts()
{
    if (!g_family.isEmpty())
        return;
    for (const char *f : {"Regular", "Medium", "SemiBold", "Bold", "ExtraBoldItalic", "BlackItalic"}) {
        const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/Montserrat-%1.ttf").arg(QLatin1String(f)));
        if (id >= 0 && g_family.isEmpty())
            g_family = QFontDatabase::applicationFontFamilies(id).value(0);
    }
    if (g_family.isEmpty())
        g_family = QStringLiteral("Segoe UI");
}

} // namespace

Theme::Mode Theme::mode() { return g_mode; }

const ThemeTokens &Theme::tokens() { return g_mode == Mode::Light ? kLight : kDark; }

QString Theme::fontFamily()
{
    loadFonts();
    return g_family;
}

void Theme::setMode(Mode mode)
{
    g_mode = mode;
    iconCache().clear();
    loadFonts();
    QFont f(g_family);
    f.setPointSizeF(9.0);
    f.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    f.setHintingPreference(QFont::PreferFullHinting);
    QApplication::setFont(f);

    // Base palette for widgets the stylesheet does not cover (dialogs, spin boxes, check boxes).
    const ThemeTokens &t = tokens();
    QPalette pal;
    pal.setColor(QPalette::Window, t.paneBg);
    pal.setColor(QPalette::WindowText, t.text);
    pal.setColor(QPalette::Base, t.paneBg);
    pal.setColor(QPalette::AlternateBase, t.paneHeader);
    pal.setColor(QPalette::Text, t.text);
    pal.setColor(QPalette::Button, t.paneHeader);
    pal.setColor(QPalette::ButtonText, t.text);
    pal.setColor(QPalette::ToolTipBase, t.navy);
    pal.setColor(QPalette::ToolTipText, QColor(Qt::white));
    pal.setColor(QPalette::PlaceholderText, t.textMuted);
    pal.setColor(QPalette::Highlight, t.primary);
    pal.setColor(QPalette::HighlightedText, t.onPrimary);
    pal.setColor(QPalette::Link, t.accent);
    pal.setColor(QPalette::Accent, t.primary);
    pal.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, t.textMuted);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, t.textMuted);
    QApplication::setPalette(pal);
    qApp->setStyleSheet(styleSheet());
}

QIcon Theme::icon(const QString &name)
{
    return icon(name, tokens().icon);
}

QIcon Theme::icon(const QString &name, const QColor &color)
{
    if (QFileInfo(name).isAbsolute()) // a plugin's own icon file (svg / png)
        return QFileInfo::exists(name) ? QIcon(name) : Theme::icon(QStringLiteral("c-tools"));
    if (name.startsWith(QLatin1String("c-"))) // unified GEOX command icons (multi-colour)
        return constructIcon(name);
    const QString key = name + QLatin1Char('|') + color.name();
    auto &cache = iconCache();
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return it.value();

    QFile f(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!f.open(QIODevice::ReadOnly)) {
        qWarning("GEOX: missing icon '%s'", qPrintable(name));
        return {};
    }
    QByteArray svg = f.readAll();
    svg.replace("currentColor", color.name().toLatin1());
    // GEOX icons: 24-grid, round caps; 1.75 keeps 16-20 px desktop icons crisp.
    svg.replace("stroke-width=\"2\"", "stroke-width=\"1.5\"");

    // Disabled state gets its own lighter tint so unavailable commands read as such.
    QByteArray disabledSvg = svg;
    QColor disabledColor = tokens().textMuted;
    disabledColor = Theme::mode() == Mode::Light ? disabledColor.lighter(160) : disabledColor.darker(150);
    disabledSvg.replace(color.name().toLatin1(), disabledColor.name().toLatin1());

    QIcon icon;
    for (int size : {16, 20, 24, 32}) {
        for (qreal dpr : {1.0, 2.0}) {
            icon.addPixmap(renderSvg(svg, size, dpr), QIcon::Normal);
            icon.addPixmap(renderSvg(disabledSvg, size, dpr), QIcon::Disabled);
        }
    }
    cache.insert(key, icon);
    return icon;
}

QIcon Theme::constructIcon(const QString &name)
{
    const bool dark = g_mode == Mode::Dark;
    const QString key = QStringLiteral("construct|") + name + (dark ? QStringLiteral("|d") : QStringLiteral("|l"));
    auto &cache = iconCache();
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return it.value();
    QFile f(QStringLiteral(":/construct/%1.svg").arg(name));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QByteArray src = f.readAll();
    {
        // Thinner lines (about 20% less) so small details stay visible at 16-26 px.
        static const QRegularExpression sw(QStringLiteral("stroke-width=\"([0-9.]+)\""));
        QString t = QString::fromUtf8(src);
        QString out;
        qsizetype last = 0;
        for (auto it = sw.globalMatch(t); it.hasNext();) {
            const auto m = it.next();
            out += t.mid(last, m.capturedStart() - last);
            const double w = m.captured(1).toDouble();
            out += QStringLiteral("stroke-width=\"%1\"").arg(w >= 1.2 ? w * 0.8 : w, 0, 'f', 2);
            last = m.capturedEnd();
        }
        out += t.mid(last);
        src = out.toUtf8();
    }
    auto themed = [&](bool disabled) {
        QByteArray s = src;
        s.replace("{LINE}", disabled ? (dark ? "#5A5A5A" : "#B8C3D0") : (dark ? "#E6E6E6" : "#042E50"));
        s.replace("{FILL}", dark ? "#33421F" : "#EAF5DC");
        s.replace("{V}", disabled ? (dark ? "#3E5A2A" : "#C9DDB3") : (dark ? "#7BC40E" : "#54A207"));
        s.replace("{E}", disabled ? (dark ? "#5A3A3E" : "#E5B9BB") : (dark ? "#FF6B6B" : "#C0262D"));
        s.replace("{M}", disabled ? (dark ? "#4A4A4A" : "#CBD4DF") : (dark ? "#A8A8A8" : "#5B6B80"));
        return s;
    };
    QIcon icon;
    for (int size : {16, 20, 24, 28, 32})
        for (qreal dpr : {1.0, 2.0}) {
            icon.addPixmap(renderSvg(themed(false), size, dpr), QIcon::Normal);
            icon.addPixmap(renderSvg(themed(true), size, dpr), QIcon::Disabled);
        }
    cache.insert(key, icon);
    return icon;
}

QPixmap Theme::brand(const QString &file, const QSize &size, qreal dpr)
{
    QString path = file.startsWith(QLatin1Char(':')) ? file : QStringLiteral(":/brand/%1").arg(file);
    QSvgRenderer r(path);
    if (!r.isValid())
        return {};
    QSize s = size;
    const QSizeF def = r.defaultSize();
    if (s.height() <= 0 && def.width() > 0)
        s.setHeight(qRound(s.width() * def.height() / def.width()));
    if (s.width() <= 0 && def.height() > 0)
        s.setWidth(qRound(s.height() * def.width() / def.height()));
    QPixmap pm(s * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    r.setAspectRatioMode(Qt::KeepAspectRatio);
    r.render(&p, QRectF(QPointF(0, 0), QSizeF(s)));
    return pm;
}

QString Theme::styleSheet()
{
    const ThemeTokens &t = tokens();
    auto c = [](const QColor &col) { return col.name(); };
    const bool dark = g_mode == Mode::Dark;

    QString qss = QStringLiteral(R"(
QWidget { color: %text; font-family: "%font", "Segoe UI", sans-serif; font-size: 9pt; }
QMainWindow { background: %bg; }
QMainWindow::separator { background: %bg; width: 5px; height: 5px; }
QMainWindow::separator:hover { background: %focus; }
QToolTip { background: %navy; color: #FFFFFF; border: none; border-radius: 6px; padding: 6px 8px; }

/* --- Header: navy top bar + ribbon tabs (brand navigation) --- */
#TopBar { background: %chrome; }
#TopBar QLabel { color: %chromeText; }
#TopBar QLabel#ProjectTitle { color: %chromeText; font-weight: 600; font-size: 9pt; }
#TopBar QLabel#BrandMark { padding: 0 4px 0 6px; }
#Ribbon { background: %chrome; }
#RibbonTabBar { background: %chrome; }
#RibbonTabBar::tab { background: transparent; border: none; border-bottom: 3px solid transparent; padding: 6px 14px 5px 14px;
                     color: %tabText; font-size: 9pt; font-weight: 600; }
#RibbonTabBar::tab:hover { color: %chromeText; border-bottom-color: rgba(123,196,14,0.45); }
#RibbonTabBar::tab:selected { color: %chromeText; border-bottom: 3px solid %tabLine; }
#RibbonPages { background: %ribbon; border-top: 1px solid %border; border-bottom: 1px solid %border; }
#RibbonPage { background: %ribbon; }
#RibbonGroupTitle { color: %muted; font-size: 7.5pt; font-weight: 600; letter-spacing: 0.4px; }
#RibbonSeparator { background: %border; }
#RibbonGallery { background: %pane; border: 1px solid %border; border-radius: 6px; }
#RibbonGalleryPopup { background: %pane; border: 1px solid %border; border-radius: 8px; }
#Ribbon QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 2px; color: %text; }
#Ribbon QToolButton:hover { background: %accentSoft; border-color: %accentSoft; }
#Ribbon QToolButton:pressed { background: %pressed; }
#Ribbon QToolButton:checked { background: %accentSoft; border-color: %accent; }
#Ribbon QToolButton:disabled { color: %muted; }
#TopBar QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 3px; color: %chromeText; }
#TopBar QToolButton:hover { background: %topHover; }
#TopBar QToolButton:pressed { background: %topPressed; }

/* --- Inputs --- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateEdit, QDateTimeEdit, QPlainTextEdit, QTextEdit {
    background: %pane; border: 1px solid %inputBorder; border-radius: 6px; padding: 3px 8px; min-height: 20px;
    selection-background-color: %primary; selection-color: %onPrimary; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover { border-color: %muted; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus, QPlainTextEdit:focus, QTextEdit:focus { border: 2px solid %focus; padding: 2px 7px; }
QLineEdit:disabled, QComboBox:disabled { background: %paneHeader; color: %muted; }
QComboBox::drop-down { border: none; width: 24px; subcontrol-origin: padding; subcontrol-position: center right; }
QComboBox::down-arrow { image: url(:/ui/chevron-down-%m.svg); width: 12px; height: 12px; }
QComboBox::down-arrow:on { image: url(:/ui/chevron-up-%m.svg); }
QSpinBox, QDoubleSpinBox { padding-right: 20px; }
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 18px; border: none; background: transparent; margin: 2px 2px 0 0; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 18px; border: none; background: transparent; margin: 0 2px 2px 0; }
QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background: %accentSoft; border-radius: 3px; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/ui/chevron-up-%m.svg); width: 10px; height: 10px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/ui/chevron-down-%m.svg); width: 10px; height: 10px; }

/* --- Check boxes and radio buttons (also in trees, lists and tables) --- */
QCheckBox::indicator, QTreeView::indicator, QListView::indicator, QTableView::indicator, QGroupBox::indicator { width: 16px; height: 16px; }
QCheckBox::indicator:unchecked, QTreeView::indicator:unchecked, QListView::indicator:unchecked, QTableView::indicator:unchecked, QGroupBox::indicator:unchecked { image: url(:/ui/cb-off-%m.svg); }
QCheckBox::indicator:unchecked:hover, QTreeView::indicator:unchecked:hover, QListView::indicator:unchecked:hover { image: url(:/ui/cb-off-hover-%m.svg); }
QCheckBox::indicator:checked, QTreeView::indicator:checked, QListView::indicator:checked, QTableView::indicator:checked, QGroupBox::indicator:checked { image: url(:/ui/cb-on-%m.svg); }
QCheckBox::indicator:indeterminate, QTreeView::indicator:indeterminate, QListView::indicator:indeterminate { image: url(:/ui/cb-mixed-%m.svg); }
QCheckBox::indicator:unchecked:disabled { image: url(:/ui/cb-off-dis-%m.svg); }
QCheckBox::indicator:checked:disabled { image: url(:/ui/cb-on-dis-%m.svg); }
QRadioButton::indicator { width: 16px; height: 16px; }
QRadioButton::indicator:unchecked { image: url(:/ui/rb-off-%m.svg); }
QRadioButton::indicator:unchecked:hover { image: url(:/ui/rb-off-hover-%m.svg); }
QRadioButton::indicator:checked { image: url(:/ui/rb-on-%m.svg); }
QRadioButton::indicator:disabled { image: url(:/ui/rb-dis-%m.svg); }
QComboBox QAbstractItemView { background: %pane; border: 1px solid %border; border-radius: 6px; padding: 4px;
                              selection-background-color: %accentSoft; selection-color: %text; outline: 0; }
#TopBar QLineEdit#CommandSearch { background: %searchBg; color: %text; border: 1px solid %searchBorder;
                                  border-radius: 15px; padding: 3px 12px; min-width: 260px; max-width: 360px; }
#TopBar QLineEdit#CommandSearch:focus { background: %pane; border: 2px solid %focus; padding: 2px 11px; }

/* --- Buttons: primary = dark green (light) / light green + navy (dark); secondary = outline --- */
QPushButton { background: %pane; color: %text; border: 1px solid %inputBorder; border-radius: 6px; padding: 5px 16px; font-weight: 600; min-height: 18px; }
QPushButton:hover { border-color: %navyOrAccent; background: %hoverSurface; }
QPushButton:pressed { background: %pressed; }
QPushButton:focus { border: 2px solid %focus; padding: 4px 15px; }
QPushButton:disabled { color: %muted; background: %paneHeader; border-color: %border; }
QPushButton:default { background: %primary; color: %onPrimary; border: 1px solid %primary; }
QPushButton:default:hover { background: %primaryHover; border-color: %primaryHover; }
QPushButton:default:pressed { background: %primaryPressed; }
QPushButton:default:disabled { background: %paneHeader; color: %muted; border-color: %border; }
QPushButton#Primary { background: %primary; color: %onPrimary; border: 1px solid %primary; }
QPushButton#Primary:hover { background: %primaryHover; }
QToolButton { border-radius: 6px; }
QToolButton:hover { background: %accentSoft; }

/* --- Panes (dock widgets) --- */
QDockWidget { titlebar-close-icon: url(:/ui/close-%m.svg); titlebar-normal-icon: url(:/ui/float-%m.svg); }
QDockWidget::close-button, QDockWidget::float-button { border: none; background: transparent; padding: 1px; icon-size: 16px; }
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: %accentSoft; border-radius: 4px; }
QDockWidget::title { background: %pane; padding: 7px 10px; border-bottom: 1px solid %border; text-align: left; font-weight: 700; color: %navyText; }
QDockWidget > QWidget { background: %pane; }
#DockTitle { background: %pane; border-bottom: 1px solid %border; }
#DockTitle QLabel#DockTitleText { color: %navyText; font-weight: 700; font-size: 9pt; }
#DockTitle QToolButton#DockTitleButton { border: none; border-radius: 5px; background: transparent; }
#DockTitle QToolButton#DockTitleButton:hover { background: %accentSoft; }
#PaneBody { background: %pane; }
#PaneSection { color: %navyText; font-size: 10.5pt; font-weight: 700; padding: 6px 2px 2px 2px; }
#PaneHint { color: %muted; padding: 8px 4px; }
#EmptyTitle { color: %navyText; font-size: 11pt; font-weight: 700; }
#EmptyText { color: %muted; }

QTreeView, QListView, QTableView { background: %pane; border: none; outline: 0; alternate-background-color: %altRow; }
QTreeView::item, QListView::item { padding: 3px 2px; border-radius: 4px; }
QTreeView::item:hover, QListView::item:hover { background: %hoverSurface; }
QTreeView::item:selected, QListView::item:selected { background: %accentSoft; color: %text; }
QTableView { gridline-color: %border; selection-background-color: %accentSoft; selection-color: %text; }

QTabWidget::pane { border: 1px solid %border; border-radius: 6px; top: -1px; background: %pane; }
QTabBar::tab { background: transparent; border: none; border-bottom: 2px solid transparent; padding: 5px 12px; margin-right: 2px; color: %muted; font-weight: 600; }
QTabBar::tab:hover { color: %text; }
QTabBar::tab:selected { color: %accent; border-bottom: 2px solid %accent; }
#PaneTabs::tab { background: transparent; border: none; padding: 4px 8px; color: %muted; }
#PaneTabs::tab:selected { color: %accent; border-bottom: 2px solid %accent; }

QCheckBox, QRadioButton { spacing: 6px; }
QGroupBox { border: 1px solid %border; border-radius: 8px; margin-top: 10px; padding-top: 6px; font-weight: 700; color: %navyText; }
QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }
QProgressBar { background: %paneHeader; border: none; border-radius: 4px; height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: %progress; border-radius: 4px; }
QSlider::groove:horizontal { height: 4px; background: %border; border-radius: 2px; }
QSlider::sub-page:horizontal { background: %accent; border-radius: 2px; }
QSlider::handle:horizontal { background: %pane; border: 2px solid %accent; width: 12px; height: 12px; margin: -6px 0; border-radius: 8px; }

/* --- Map chrome --- */
#MapBottomBar { background: %pane; border-top: 1px solid %border; }
#MapBottomBar QLabel { color: %text; }
#MapBottomBar QToolButton { border: 1px solid transparent; border-radius: 6px; background: transparent; }
#MapBottomBar QToolButton:hover { background: %accentSoft; }
#ConstructionToolbar { background: %pane; border: 1px solid %border; border-radius: 12px; }
#ConstructionToolbar QToolButton { background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 4px; }
#ConstructionToolbar QToolButton:hover { background: %hoverSurface; border-color: %border; }
#ConstructionToolbar QToolButton:pressed { background: %pressed; }
#ConstructionToolbar QToolButton:checked { background: %accentSoft; border: 1px solid %accent; }
#ConstructionToolbar QToolButton::menu-button { border: none; width: 12px; }
#ConstructionToolbar QToolButton::menu-arrow { image: url(:/ui/chevron-down-%m.svg); width: 9px; height: 9px; }
#ConstructionToolbar QFrame#BarSep { background: %border; }
#ConstructionToolbar QLabel#ToolChip { color: %navyText; font-weight: 700; padding: 0 10px 0 4px; }
QToolButton#CreateTool { background: %pane; border: 1px solid %border; border-radius: 8px; }
QToolButton#CreateTool:hover { background: %hoverSurface; }
QToolButton#CreateTool:checked { background: %accentSoft; border: 1px solid %accent; }
QLabel#ToolDetails { background: %paneHeader; border-radius: 8px; padding: 8px 10px; color: %text; }

QStatusBar { background: %pane; border-top: 1px solid %border; color: %muted; }
QStatusBar QLabel { color: %muted; padding: 0 8px; }
QStatusBar QLabel#EditStateDirty { color: %editDirty; font-weight: 700; }

QMenu { background: %pane; border: 1px solid %border; border-radius: 8px; padding: 6px; }
QMenu::item { padding: 5px 24px 5px 24px; border-radius: 5px; }
QMenu::item:selected { background: %accentSoft; color: %text; }
QMenu::item:disabled { color: %muted; }
QMenu::separator { height: 1px; background: %border; margin: 4px 8px; }

QHeaderView::section { background: %paneHeader; border: none; border-right: 1px solid %border; border-bottom: 1px solid %border; padding: 5px 6px; font-weight: 600; color: %navyText; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: %scroll; border-radius: 3px; min-height: 28px; }
QScrollBar::handle:horizontal { background: %scroll; border-radius: 3px; min-width: 28px; }
QScrollBar::handle:hover { background: %muted; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QDialog { background: %pane; }
QMessageBox QLabel { color: %text; }

#Toast { background: %navy; border-radius: 10px; }
#Toast QLabel { color: #FFFFFF; }
#Toast QLabel#ToastIcon { padding-right: 2px; }
)");

    const QColor primaryHover = dark ? QColor("#8FD62A") : QColor("#236A0A");
    const QColor primaryPressed = dark ? QColor("#6AAA0C") : QColor("#1C5708");
    qss.replace("%m.svg", dark ? QStringLiteral("dark.svg") : QStringLiteral("light.svg"));
    qss.replace("%tabText", dark ? QStringLiteral("#C9D6E3") : QStringLiteral("#5B6B80"))
        .replace("%tabLine", dark ? QStringLiteral("#7BC40E") : QStringLiteral("#54A207"))
        .replace("%topHover", dark ? QStringLiteral("rgba(255,255,255,0.12)") : QStringLiteral("#EAF5DC"))
        .replace("%topPressed", dark ? QStringLiteral("rgba(255,255,255,0.20)") : QStringLiteral("#DCEFC4"))
        .replace("%searchBg", dark ? QStringLiteral("rgba(255,255,255,0.10)") : QStringLiteral("#EEF2F6"))
        .replace("%searchBorder", dark ? QStringLiteral("rgba(255,255,255,0.18)") : QStringLiteral("#E3E8EF"))
        .replace("%font", fontFamily())
        .replace("%accentSoft", c(t.accentSoft))
        .replace("%paneHeader", c(t.paneHeader))
        .replace("%chromeText", c(t.chromeText))
        .replace("%chrome", c(t.chromeBg))
        .replace("%ribbon", c(t.ribbonBg))
        .replace("%pane", c(t.paneBg))
        .replace("%inputBorder", dark ? QStringLiteral("#4A4A4A") : QStringLiteral("#CBD4DF"))
        .replace("%border", c(t.border))
        .replace("%text", c(t.text))
        .replace("%muted", c(t.textMuted))
        .replace("%accent", c(t.accent))
        .replace("%editDirty", c(t.editDirty))
        .replace("%primaryHover", c(primaryHover))
        .replace("%primaryPressed", c(primaryPressed))
        .replace("%primary", c(t.primary))
        .replace("%onPrimary", c(t.onPrimary))
        .replace("%focus", c(t.focus))
        .replace("%navyOrAccent", dark ? c(t.accent) : c(t.navy))
        .replace("%navyText", dark ? QStringLiteral("#FFFFFF") : c(t.navy))
        .replace("%navy", c(t.navy))
        .replace("%bg", c(t.bg))
        .replace("%hoverSurface", dark ? QStringLiteral("#3A3A3A") : QStringLiteral("#F3F6F9"))
        .replace("%pressed", dark ? QStringLiteral("#444444") : QStringLiteral("#E2E9F0"))
        .replace("%altRow", dark ? QStringLiteral("#2F2F2F") : QStringLiteral("#F8FAFC"))
        .replace("%scroll", dark ? QStringLiteral("#4A4A4A") : QStringLiteral("#C7D1DC"))
        .replace("%progress", dark ? QStringLiteral("#7BC40E") : QStringLiteral("#54A207"));
    return qss;
}

} // namespace cartova
