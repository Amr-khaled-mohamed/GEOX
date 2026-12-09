#include "ui/dialogs/FormatSymbolDialog.h"
#include "symbology/Cim.h"
#include <QHBoxLayout>
#include <QTimer>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QDir>
#include <QFileInfo>
#include <QFileDialog>
#include <QComboBox>

#include "ui/Theme.h"

#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
struct Preset {
    const char *name;
    const char *category;
    QColor fill;
    QColor outline;
    double width;
    int alpha;
    double size;
};

// Named after ArcGIS Pro's ArcGIS 2D style where a solid equivalent exists.
QList<Preset> presets(FormatSymbolDialog::Kind k)
{
    using K = FormatSymbolDialog::Kind;
    switch (k) {
    case K::Polygon:
        return {
            {QT_TR_NOOP("Black Outline (1 pt)"), "ArcGIS 2D", QColor(0, 0, 0), QColor(0, 0, 0), 1, 0, 0},
            {QT_TR_NOOP("Black Outline (2 pt)"), "ArcGIS 2D", QColor(0, 0, 0), QColor(0, 0, 0), 2, 0, 0},
            {QT_TR_NOOP("Red Outline (2 pt)"), "ArcGIS 2D", QColor(230, 0, 0), QColor(230, 0, 0), 2, 0, 0},
            {QT_TR_NOOP("Extent Gray"), "ArcGIS 2D", QColor(204, 204, 204), QColor(110, 110, 110), 0.7, 255, 0},
            {QT_TR_NOOP("Extent Transparent Gray"), "ArcGIS 2D", QColor(204, 204, 204), QColor(110, 110, 110), 1, 110, 0},
            {QT_TR_NOOP("Water (area)"), "ArcGIS 2D", QColor(190, 232, 255), QColor(64, 101, 235), 0.4, 255, 0},
            {QT_TR_NOOP("Lake"), "ArcGIS 2D", QColor(151, 219, 242), QColor(0, 112, 255), 0.4, 255, 0},
            {QT_TR_NOOP("Park"), "ArcGIS 2D", QColor(211, 255, 190), QColor(112, 168, 0), 0.4, 255, 0},
            {QT_TR_NOOP("Forest"), "ArcGIS 2D", QColor(152, 230, 0), QColor(56, 168, 0), 0.4, 255, 0},
            {QT_TR_NOOP("Building Footprint"), "ArcGIS 2D", QColor(225, 225, 225), QColor(130, 130, 130), 0.4, 255, 0},
            {QT_TR_NOOP("Parcel"), "ArcGIS 2D", QColor(255, 255, 190), QColor(168, 112, 0), 0.7, 255, 0},
            {QT_TR_NOOP("Sand"), "ArcGIS 2D", QColor(255, 235, 175), QColor(205, 170, 102), 0.4, 255, 0},
            {QT_TR_NOOP("Wetland"), "ArcGIS 2D", QColor(205, 245, 225), QColor(115, 178, 115), 0.4, 255, 0},
            {QT_TR_NOOP("Urban Area"), "ArcGIS 2D", QColor(255, 211, 127), QColor(168, 112, 0), 0.4, 255, 0},
            {QT_TR_NOOP("Pavement"), "ArcGIS 2D", QColor(178, 178, 178), QColor(104, 104, 104), 0.4, 255, 0},
            {QT_TR_NOOP("Verge / Landscaping"), "Roads", QColor(170, 255, 170), QColor(76, 140, 76), 0.4, 255, 0},
            {QT_TR_NOOP("Carriageway"), "Roads", QColor(200, 200, 200), QColor(80, 80, 80), 0.5, 255, 0},
            {QT_TR_NOOP("Footpath"), "Roads", QColor(255, 228, 196), QColor(168, 112, 0), 0.4, 255, 0},
            {QT_TR_NOOP("Highlight Yellow"), "ArcGIS 2D", QColor(255, 255, 0), QColor(255, 170, 0), 1.5, 140, 0},
        };
    case K::Line:
        return {
            {QT_TR_NOOP("Black (1 pt)"), "ArcGIS 2D", QColor(0, 0, 0), {}, 1, 255, 0},
            {QT_TR_NOOP("Black (2 pt)"), "ArcGIS 2D", QColor(0, 0, 0), {}, 2, 255, 0},
            {QT_TR_NOOP("Gray (1 pt)"), "ArcGIS 2D", QColor(130, 130, 130), {}, 1, 255, 0},
            {QT_TR_NOOP("Red (2 pt)"), "ArcGIS 2D", QColor(230, 0, 0), {}, 2, 255, 0},
            {QT_TR_NOOP("Highway"), "ArcGIS 2D", QColor(230, 152, 0), {}, 3, 255, 0},
            {QT_TR_NOOP("Major Road"), "ArcGIS 2D", QColor(255, 170, 0), {}, 2, 255, 0},
            {QT_TR_NOOP("Minor Road"), "ArcGIS 2D", QColor(156, 156, 156), {}, 1, 255, 0},
            {QT_TR_NOOP("Local Road"), "ArcGIS 2D", QColor(178, 178, 178), {}, 0.7, 255, 0},
            {QT_TR_NOOP("Railroad"), "ArcGIS 2D", QColor(78, 78, 78), {}, 1.5, 255, 0},
            {QT_TR_NOOP("River"), "ArcGIS 2D", QColor(0, 112, 255), {}, 1.5, 255, 0},
            {QT_TR_NOOP("Stream"), "ArcGIS 2D", QColor(115, 178, 255), {}, 0.7, 255, 0},
            {QT_TR_NOOP("Boundary"), "ArcGIS 2D", QColor(168, 0, 132), {}, 1.5, 255, 0},
            {QT_TR_NOOP("Contour"), "ArcGIS 2D", QColor(168, 112, 0), {}, 0.5, 255, 0},
            {QT_TR_NOOP("Kerb"), "Roads", QColor(90, 90, 90), {}, 0.8, 255, 0},
            {QT_TR_NOOP("Road Marking"), "Roads", QColor(255, 255, 255), {}, 1, 255, 0},
            {QT_TR_NOOP("Utility (water)"), "Utilities", QColor(0, 92, 230), {}, 1.2, 255, 0},
            {QT_TR_NOOP("Utility (electric)"), "Utilities", QColor(255, 0, 0), {}, 1.2, 255, 0},
            {QT_TR_NOOP("Utility (telecom)"), "Utilities", QColor(255, 127, 0), {}, 1.2, 255, 0},
        };
    default:
        return {
            {QT_TR_NOOP("Circle 1"), "ArcGIS 2D", QColor(0, 0, 0), QColor(0, 0, 0), 0.5, 255, 4},
            {QT_TR_NOOP("Circle 2"), "ArcGIS 2D", QColor(230, 0, 0), QColor(110, 110, 110), 0.5, 255, 8},
            {QT_TR_NOOP("Circle 3"), "ArcGIS 2D", QColor(0, 112, 255), QColor(255, 255, 255), 1, 255, 8},
            {QT_TR_NOOP("Circle 4"), "ArcGIS 2D", QColor(56, 168, 0), QColor(255, 255, 255), 1, 255, 8},
            {QT_TR_NOOP("Circle 5"), "ArcGIS 2D", QColor(255, 170, 0), QColor(0, 0, 0), 0.5, 255, 10},
            {QT_TR_NOOP("Small Dot"), "ArcGIS 2D", QColor(78, 78, 78), QColor(78, 78, 78), 0, 255, 3},
            {QT_TR_NOOP("Large Purple"), "ArcGIS 2D", QColor(132, 0, 168), QColor(255, 255, 255), 1, 255, 14},
            {QT_TR_NOOP("Manhole"), "Utilities", QColor(255, 255, 255), QColor(0, 0, 0), 1, 255, 8},
            {QT_TR_NOOP("Street Light"), "Utilities", QColor(255, 255, 0), QColor(0, 0, 0), 0.7, 255, 7},
            {QT_TR_NOOP("Tree"), "Landscape", QColor(56, 168, 0), QColor(38, 115, 0), 0.7, 255, 9},
        };
    }
}

QString kindKey(FormatSymbolDialog::Kind k)
{
    return k == FormatSymbolDialog::Kind::Point ? QStringLiteral("point") : k == FormatSymbolDialog::Kind::Line ? QStringLiteral("line") : QStringLiteral("polygon");
}

void swatch(QToolButton *b, const QColor &c)
{
    QPixmap pm(36, 16);
    pm.fill(c.isValid() ? c : Qt::transparent);
    b->setIcon(QIcon(pm));
    b->setIconSize(pm.size());
}
} // namespace

QIcon FormatSymbolDialog::patch(Kind kind, const SymbolStyle &s, int w, int h)
{
    if (!s.cim.isEmpty()) // an ArcGIS Pro symbol: its own picture
        return QIcon(QPixmap::fromImage(cim::preview(s.cim, QSize(w, h))));
    QPixmap pm(QSize(w, h) * 2);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const double lw = std::max(0.0, s.width) * 1.3;
    switch (kind) {
    case Kind::Point: {
        const double r = std::min(double(h) / 2 - 1, std::max(2.0, s.size * 0.9));
        p.setPen(lw > 0 ? QPen(s.outline, lw) : QPen(Qt::NoPen));
        p.setBrush(s.fill);
        p.drawEllipse(QPointF(w / 2.0, h / 2.0), r, r);
        break;
    }
    case Kind::Line: {
        QPen pen(s.fill, std::max(0.8, lw), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        QPainterPath path(QPointF(3, h - 6));
        path.cubicTo(QPointF(w * 0.4, 2), QPointF(w * 0.6, h - 2), QPointF(w - 3, 6));
        p.drawPath(path);
        break;
    }
    case Kind::Polygon: {
        QColor f = s.fill;
        f.setAlpha(s.fillAlpha);
        p.setPen(lw > 0 ? QPen(s.outline, lw) : QPen(Qt::NoPen));
        p.setBrush(s.fillAlpha > 0 ? QBrush(f) : QBrush(Qt::NoBrush));
        p.drawRect(QRectF(3, 3, w - 6, h - 6));
        break;
    }
    }
    return QIcon(pm);
}

FormatSymbolDialog::FormatSymbolDialog(Kind kind, const SymbolStyle &initial, const QString &title, QWidget *parent)
    : QDialog(parent), m_kind(kind), m_style(initial)
{
    setWindowTitle(tr("Format Symbol — %1").arg(title));
    resize(560, 640);
    auto *v = new QVBoxLayout(this);
    m_preview = new QLabel(this);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumHeight(70);
    v->addWidget(m_preview);
    m_tabs = new QTabWidget(this);
    v->addWidget(m_tabs, 1);

    // Gallery
    auto *gal = new QWidget(m_tabs);
    auto *gv = new QVBoxLayout(gal);
    m_search = new QLineEdit(gal);
    m_search->setPlaceholderText(tr("Search styles"));
    m_search->setClearButtonEnabled(true);
    gv->addWidget(m_search);
    m_gallery = new QListWidget(gal);
    m_gallery->setViewMode(QListView::IconMode);
    m_gallery->setIconSize(QSize(44, 30));
    m_gallery->setGridSize(QSize(104, 70));
    m_gallery->setResizeMode(QListView::Adjust);
    m_gallery->setMovement(QListView::Static);
    m_gallery->setWordWrap(true);
    gv->addWidget(m_gallery, 1);
    m_tabs->addTab(gal, tr("Gallery"));

    // ArcGIS Pro styles: the symbols of the Pro installed on this computer and of added .stylx files.
    {
        auto *pro = new QWidget(m_tabs);
        auto *pv = new QVBoxLayout(pro);
        auto *row = new QHBoxLayout;
        m_styleCombo = new QComboBox(pro);
        m_catCombo = new QComboBox(pro);
        m_catCombo->setMinimumWidth(150);
        row->addWidget(m_styleCombo, 1);
        row->addWidget(m_catCombo, 1);
        pv->addLayout(row);
        m_proSearch = new QLineEdit(pro);
        m_proSearch->setPlaceholderText(tr("Search symbols (name or category)"));
        m_proSearch->setClearButtonEnabled(true);
        pv->addWidget(m_proSearch);
        m_proList = new QListWidget(pro);
        m_proList->setViewMode(QListView::IconMode);
        m_proList->setIconSize(QSize(72, 52));
        m_proList->setGridSize(QSize(112, 96));
        m_proList->setResizeMode(QListView::Adjust);
        m_proList->setMovement(QListView::Static);
        m_proList->setWordWrap(true);
        pv->addWidget(m_proList, 1);
        m_proStatus = new QLabel(pro);
        m_proStatus->setObjectName("PaneHint");
        m_proStatus->setWordWrap(true);
        pv->addWidget(m_proStatus);
        m_tabs->insertTab(0, pro, tr("ArcGIS Pro Styles"));
        const QString sys = styles::proSystemStyle();
        if (!sys.isEmpty())
            m_styleCombo->addItem(tr("ArcGIS Pro (installed)"), sys);
        for (const QString &u : styles::userStyles())
            if (QFileInfo::exists(u))
                m_styleCombo->addItem(QFileInfo(u).completeBaseName(), u);
        m_styleCombo->addItem(tr("Add Style (.stylx)..."), QStringLiteral("<add>"));
        m_previewTimer = new QTimer(this);
        m_previewTimer->setInterval(0);
        connect(m_previewTimer, &QTimer::timeout, this, [this] {
            // Pictures are drawn a few at a time, so the dialog stays responsive.
            for (int n = 0; n < 24 && m_previewNext < m_proList->count(); ++n, ++m_previewNext) {
                QListWidgetItem *it = m_proList->item(m_previewNext);
                const int idx = it->data(Qt::UserRole).toInt();
                if (idx >= 0 && idx < m_proItems.size())
                    it->setIcon(QIcon(QPixmap::fromImage(
                        cim::preview(QJsonDocument::fromJson(m_proItems[idx].json).object(), QSize(72, 52)))));
            }
            if (m_previewNext >= m_proList->count())
                m_previewTimer->stop();
        });
        connect(m_styleCombo, &QComboBox::activated, this, &FormatSymbolDialog::loadProStyle);
        connect(m_catCombo, &QComboBox::currentIndexChanged, this, &FormatSymbolDialog::filterPro);
        connect(m_proSearch, &QLineEdit::textChanged, this, &FormatSymbolDialog::filterPro);
        connect(m_proList, &QListWidget::currentRowChanged, this, &FormatSymbolDialog::choosePro);
        connect(m_proList, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
        if (m_styleCombo->count() > 1)
            QTimer::singleShot(0, this, [this] { loadProStyle(0); });
        else
            m_proStatus->setText(tr("ArcGIS Pro is not installed on this computer. Add a .stylx style to use its symbols."));
        m_tabs->setCurrentIndex(m_styleCombo->count() > 1 ? 0 : 1);
    }

    // Properties
    auto *props = new QWidget(m_tabs);
    auto *pf = new QFormLayout(props);
    m_fillBtn = new QToolButton(props);
    m_outlineBtn = new QToolButton(props);
    m_width = new QDoubleSpinBox(props);
    m_width->setRange(0, 30);
    m_width->setSingleStep(0.25);
    m_width->setSuffix(tr(" pt"));
    m_size = new QDoubleSpinBox(props);
    m_size->setRange(1, 60);
    m_size->setSuffix(tr(" pt"));
    m_alpha = new QSlider(Qt::Horizontal, props);
    m_alpha->setRange(0, 255);
    pf->addRow(kind == Kind::Line ? tr("Color") : tr("Fill color"), m_fillBtn);
    if (kind != Kind::Line)
        pf->addRow(tr("Outline color"), m_outlineBtn);
    else
        m_outlineBtn->hide();
    pf->addRow(kind == Kind::Line ? tr("Line width") : tr("Outline width"), m_width);
    if (kind == Kind::Point)
        pf->addRow(tr("Size"), m_size);
    else
        m_size->hide();
    if (kind == Kind::Polygon)
        pf->addRow(tr("Fill opacity (0 = hollow)"), m_alpha);
    else
        m_alpha->hide();
    auto *fav = new QPushButton(Theme::icon("bookmark"), tr("Save to Favorites..."), props);
    pf->addRow(fav);
    m_cimNote = new QLabel(props);
    m_cimNote->setObjectName("PaneHint");
    m_cimNote->setWordWrap(true);
    pf->addRow(m_cimNote);
    m_tabs->addTab(props, tr("Properties"));

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &t) {
        for (int i = 0; i < m_gallery->count(); ++i)
            m_gallery->item(i)->setHidden(!m_gallery->item(i)->text().contains(t, Qt::CaseInsensitive) &&
                                          !m_gallery->item(i)->toolTip().contains(t, Qt::CaseInsensitive));
    });
    connect(m_gallery, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        const QJsonObject o = it->data(Qt::UserRole).toJsonObject();
        m_style.cim = {};
        m_style.fill = QColor(o.value("fill").toString());
        m_style.outline = QColor(o.value("outline").toString());
        m_style.width = o.value("width").toDouble();
        m_style.fillAlpha = o.value("alpha").toInt(255);
        if (o.value("size").toDouble() > 0)
            m_style.size = o.value("size").toDouble();
        loadProperties();
        updatePreview();
    });
    connect(m_gallery, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
    connect(m_fillBtn, &QToolButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(m_style.fill, this, tr("Color"), QColorDialog::ShowAlphaChannel);
        if (c.isValid()) {
            m_style.fill = c;
            m_style.cim = {};
            loadProperties();
            updatePreview();
        }
    });
    connect(m_outlineBtn, &QToolButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(m_style.outline, this, tr("Outline color"));
        if (c.isValid()) {
            m_style.outline = c;
            m_style.cim = {};
            loadProperties();
            updatePreview();
        }
    });
    auto changed = [this] {
        if (m_loading)
            return;
        m_style.width = m_width->value();
        m_style.size = m_size->value();
        m_style.fillAlpha = m_alpha->value();
        m_style.cim = {}; // edited: a simple GEOX symbol with these settings
        loadProperties();
        updatePreview();
    };
    connect(m_width, &QDoubleSpinBox::valueChanged, this, changed);
    connect(m_size, &QDoubleSpinBox::valueChanged, this, changed);
    connect(m_alpha, &QSlider::valueChanged, this, changed);
    connect(fav, &QPushButton::clicked, this, &FormatSymbolDialog::saveFavorite);

    fillGallery();
    loadProperties();
    updatePreview();
}

void FormatSymbolDialog::fillGallery()
{
    m_gallery->clear();
    auto add = [this](const QString &name, const QString &category, const SymbolStyle &s) {
        auto *it = new QListWidgetItem(patch(m_kind, s, 44, 30), name, m_gallery);
        it->setToolTip(QStringLiteral("%1 · %2").arg(name, category));
        it->setData(Qt::UserRole, QJsonObject{{"fill", s.fill.name(QColor::HexArgb)},
                                              {"outline", s.outline.isValid() ? s.outline.name() : QString()},
                                              {"width", s.width},
                                              {"alpha", s.fillAlpha},
                                              {"size", s.size}});
    };
    // The user's favorites first.
    const QJsonArray favs = QJsonDocument::fromJson(QSettings().value("symbols/favorites/" + kindKey(m_kind)).toByteArray()).array();
    for (const QJsonValue &f : favs) {
        const QJsonObject o = f.toObject();
        SymbolStyle s;
        s.fill = QColor(o.value("fill").toString());
        s.outline = QColor(o.value("outline").toString());
        s.width = o.value("width").toDouble();
        s.fillAlpha = o.value("alpha").toInt(255);
        s.size = o.value("size").toDouble(7);
        add(o.value("name").toString(), tr("Favorites"), s);
    }
    for (const Preset &p : presets(m_kind)) {
        SymbolStyle s;
        s.fill = p.fill;
        s.outline = p.outline;
        s.width = p.width;
        s.fillAlpha = p.alpha;
        s.size = p.size > 0 ? p.size : m_style.size;
        add(tr(p.name), QString::fromLatin1(p.category), s);
    }
}

void FormatSymbolDialog::loadProperties()
{
    m_loading = true;
    swatch(m_fillBtn, m_style.fill);
    swatch(m_outlineBtn, m_style.outline);
    m_width->setValue(m_style.width);
    m_size->setValue(m_style.size);
    m_alpha->setValue(m_style.fillAlpha);
    if (m_cimNote)
        m_cimNote->setText(m_style.cim.isEmpty()
                               ? QString()
                               : tr("ArcGIS Pro symbol \"%1\". It is drawn exactly as in Pro. Changing a colour or size here "
                                    "replaces it with a simple GEOX symbol.").arg(m_style.cimName));
    m_loading = false;
}

void FormatSymbolDialog::loadProStyle(int index)
{
    QString path = m_styleCombo->itemData(index).toString();
    if (path == QLatin1String("<add>")) {
        const QString f = QFileDialog::getOpenFileName(this, tr("Add Style"), QString(), tr("ArcGIS Pro style (*.stylx)"));
        if (f.isEmpty()) {
            m_styleCombo->setCurrentIndex(0);
            return;
        }
        styles::addUserStyle(f);
        m_styleCombo->insertItem(m_styleCombo->count() - 1, QFileInfo(f).completeBaseName(), QDir::cleanPath(f));
        m_styleCombo->setCurrentIndex(m_styleCombo->count() - 2);
        path = QDir::cleanPath(f);
    }
    m_proStatus->setText(tr("Reading %1…").arg(m_styleCombo->currentText()));
    m_proList->clear();
    m_proItems.clear();
    const cim::Kind want = m_kind == Kind::Point ? cim::Kind::Point : m_kind == Kind::Line ? cim::Kind::Line : cim::Kind::Polygon;
    auto *w = new QFutureWatcher<QPair<QVector<styles::StyleItem>, QString>>(this);
    connect(w, &QFutureWatcher<QPair<QVector<styles::StyleItem>, QString>>::finished, this, [this, w, want] {
        const auto [all, err] = w->result();
        w->deleteLater();
        for (const styles::StyleItem &it : all)
            if (it.kind == want)
                m_proItems.append(it);
        QStringList cats;
        for (const styles::StyleItem &it : std::as_const(m_proItems))
            if (!cats.contains(it.category))
                cats << it.category;
        cats.sort(Qt::CaseInsensitive);
        m_catCombo->blockSignals(true);
        m_catCombo->clear();
        m_catCombo->addItem(tr("All categories"), QString());
        for (const QString &c : cats)
            m_catCombo->addItem(c, c);
        m_catCombo->blockSignals(false);
        m_proStatus->setText(err.isEmpty() ? QString() : err);
        filterPro();
    });
    w->setFuture(QtConcurrent::run([path] {
        QString err;
        styles::loadProFonts();
        auto items = styles::readStyle(path, &err);
        return qMakePair(items, err);
    }));
}

void FormatSymbolDialog::filterPro()
{
    m_previewTimer->stop();
    m_proList->clear();
    const QString cat = m_catCombo->currentData().toString();
    const QString text = m_proSearch->text().trimmed();
    int shown = 0;
    for (int i = 0; i < m_proItems.size(); ++i) {
        const styles::StyleItem &s = m_proItems[i];
        if (!cat.isEmpty() && s.category != cat)
            continue;
        if (!text.isEmpty() && !s.name.contains(text, Qt::CaseInsensitive) && !s.category.contains(text, Qt::CaseInsensitive))
            continue;
        static const QIcon blank = [] {
            QPixmap pm(72, 52);
            pm.fill(Qt::transparent);
            return QIcon(pm);
        }();
        auto *it = new QListWidgetItem(blank, s.name, m_proList);
        it->setToolTip(QStringLiteral("%1\n%2 · %3").arg(s.name, s.category, s.style));
        it->setData(Qt::UserRole, i);
        ++shown;
    }
    m_proStatus->setText(tr("%L1 of %L2 symbols").arg(shown).arg(m_proItems.size()));
    m_previewNext = 0;
    m_previewTimer->start();
}

void FormatSymbolDialog::choosePro(int row)
{
    QListWidgetItem *it = m_proList->item(row);
    if (!it)
        return;
    const int idx = it->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_proItems.size())
        return;
    const QJsonObject sym = QJsonDocument::fromJson(m_proItems[idx].json).object();
    m_style.cim = sym;
    m_style.cimName = m_proItems[idx].name;
    m_style.fill = cim::primaryColor(sym);
    m_style.outline = m_style.fill.darker(140);
    const double nom = cim::nominalSize(sym);
    if (nom > 0) {
        if (m_kind == Kind::Point)
            m_style.size = nom;
        else
            m_style.width = nom;
    }
    loadProperties();
    updatePreview();
}

void FormatSymbolDialog::updatePreview()
{
    m_preview->setPixmap(patch(m_kind, m_style, 120, 60).pixmap(QSize(120, 60)));
}

void FormatSymbolDialog::saveFavorite()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save to Favorites"), tr("Name:"), QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    const QString key = "symbols/favorites/" + kindKey(m_kind);
    QJsonArray favs = QJsonDocument::fromJson(QSettings().value(key).toByteArray()).array();
    favs.prepend(QJsonObject{{"name", name},
                             {"fill", m_style.fill.name(QColor::HexArgb)},
                             {"outline", m_style.outline.isValid() ? m_style.outline.name() : QString()},
                             {"width", m_style.width},
                             {"alpha", m_style.fillAlpha},
                             {"size", m_style.size}});
    QSettings().setValue(key, QJsonDocument(favs).toJson(QJsonDocument::Compact));
    fillGallery();
}

} // namespace cartova
