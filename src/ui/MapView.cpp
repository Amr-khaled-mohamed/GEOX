#include "ui/MapView.h"

#include "map/MapCanvas.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace cartova {

MapView::MapView(QWidget *parent) : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    m_canvas = new MapCanvas(this);
    v->addWidget(m_canvas, 1);

    auto *bar = new QWidget(this);
    bar->setObjectName("MapBottomBar");
    bar->setAttribute(Qt::WA_StyledBackground);
    bar->setFixedHeight(26);
    bar->setLayoutDirection(Qt::LeftToRight);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(6, 1, 6, 1);
    h->setSpacing(6);

    m_scale = new QComboBox(bar);
    m_scale->setEditable(true);
    m_scale->setInsertPolicy(QComboBox::NoInsert);
    m_scale->setMinimumWidth(120);
    m_scale->setToolTip(tr("Map scale — pick or type a scale (e.g. 1:5000)"));
    for (int d : {500, 1000, 2500, 5000, 10000, 25000, 50000, 100000, 250000, 500000, 1000000, 5000000, 10000000})
        m_scale->addItem(QStringLiteral("1:%1").arg(QLocale(QLocale::English).toString(d)), d);
    connect(m_scale, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        m_canvas->setScaleDenominator(m_scale->itemData(i).toDouble());
    });
    connect(m_scale->lineEdit(), &QLineEdit::editingFinished, this, &MapView::applyScaleText);
    h->addWidget(m_scale);

    h->addStretch(1);

    m_coords = new QLabel(bar);
    m_coords->setMinimumWidth(230);
    m_coords->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_coords->setTextInteractionFlags(Qt::TextSelectableByMouse);
    h->addWidget(m_coords);

    m_coordFormatButton = new QToolButton(bar);
    m_coordFormatButton->setPopupMode(QToolButton::InstantPopup);
    m_coordFormatButton->setToolTip(tr("Coordinate display format"));
    m_coordFormatButton->setAutoRaise(true);
    auto *menu = new QMenu(m_coordFormatButton);
    auto *mu = menu->addAction(tr("Map Units (X, Y)"));
    auto *dd = menu->addAction(tr("Decimal Degrees"));
    auto *dms = menu->addAction(tr("Degrees Minutes Seconds"));
    connect(mu, &QAction::triggered, this, [this]() { m_format = CoordFormat::MapUnits; });
    connect(dd, &QAction::triggered, this, [this]() { m_format = CoordFormat::DecimalDegrees; });
    connect(dms, &QAction::triggered, this, [this]() { m_format = CoordFormat::DegreesMinutesSeconds; });
    m_coordFormatButton->setMenu(menu);
    h->addWidget(m_coordFormatButton);

    h->addStretch(1);

    m_selected = new QLabel(bar);
    h->addWidget(m_selected);
    setSelectedCount(0);

    m_refresh = new QToolButton(bar);
    m_refresh->setAutoRaise(true);
    m_refresh->setToolTip(tr("Refresh (F5): redraw the map and re-read database layers, to see other users' saved edits"));
    connect(m_refresh, &QToolButton::clicked, this, &MapView::refreshRequested);
    h->addWidget(m_refresh);

    v->addWidget(bar);

    connect(m_canvas, &MapCanvas::scaleChanged, this, &MapView::updateScaleText);
    connect(m_canvas, &MapCanvas::cursorMoved, this, &MapView::showCoordinates);
    connect(m_canvas, &MapCanvas::cursorLeft, m_coords, &QLabel::clear);

    refreshIcons();
}

MapView::~MapView() = default;

void MapView::refreshIcons()
{
    m_coordFormatButton->setIcon(Theme::icon("chevron-down"));
    m_refresh->setIcon(Theme::icon("refresh-cw"));
}

void MapView::setSelectedCount(int count)
{
    m_selected->setText(tr("Selected Features: %1").arg(count));
}

void MapView::updateScaleText(double denominator)
{
    if (m_scale->lineEdit()->hasFocus())
        return;
    m_scale->setEditText(QStringLiteral("1:%1").arg(QLocale(QLocale::English).toString(std::llround(denominator))));
}

void MapView::applyScaleText()
{
    QString text = m_scale->currentText().trimmed();
    if (const int colon = text.indexOf(QLatin1Char(':')); colon >= 0)
        text = text.mid(colon + 1);
    text.remove(QLatin1Char(',')).remove(QLatin1Char(' '));
    bool ok = false;
    const double d = text.toDouble(&ok);
    if (ok && d > 0)
        m_canvas->setScaleDenominator(d);
    else
        updateScaleText(m_canvas->scaleDenominator());
}

QString MapView::formatCoordinate(double value, bool isLon) const
{
    const QString hemi = isLon ? (value >= 0 ? "E" : "W") : (value >= 0 ? "N" : "S");
    const double a = std::abs(value);
    if (m_format == CoordFormat::DecimalDegrees)
        return QStringLiteral("%1°%2").arg(a, 0, 'f', 7).arg(hemi);
    int deg = static_cast<int>(a);
    const double minutesFull = (a - deg) * 60.0;
    int min = static_cast<int>(minutesFull);
    double sec = (minutesFull - min) * 60.0;
    if (sec >= 59.995) { sec = 0; ++min; }
    if (min >= 60) { min = 0; ++deg; }
    return QStringLiteral("%1°%2'%3\"%4").arg(deg).arg(min, 2, 10, QLatin1Char('0'))
        .arg(sec, 5, 'f', 2, QLatin1Char('0')).arg(hemi);
}

void MapView::setCrs(const QString &crsId)
{
    m_toLonLat = std::make_unique<crs::Transformer>(crsId, QStringLiteral("EPSG:4326"));
    // Like Pro: projected maps show map units by default, geographic maps show degrees.
    m_format = crs::isGeographic(crsId) ? CoordFormat::DecimalDegrees : CoordFormat::MapUnits;
    m_unitSuffix = crs::isGeographic(crsId) ? QString() : QStringLiteral(" m");
    if (!crs::isGeographic(crsId) && std::abs(crs::metersPerUnit(crsId) - 1.0) > 1e-9)
        m_unitSuffix = QStringLiteral(" u");
}

void MapView::showCoordinates(const QPointF &p)
{
    if (m_format == CoordFormat::MapUnits) {
        const QLocale en(QLocale::English);
        m_coords->setText(QStringLiteral("%1%3  %2%3")
                              .arg(en.toString(p.x(), 'f', 3), en.toString(p.y(), 'f', 3), m_unitSuffix));
        return;
    }
    bool ok = true;
    const QPointF ll = m_toLonLat ? m_toLonLat->forward(p, &ok) : p;
    // Outside the valid geographic domain there is nothing meaningful to show.
    if (!ok || ll.x() < -180 || ll.x() > 180 || ll.y() < -90 || ll.y() > 90) {
        m_coords->clear();
        return;
    }
    m_coords->setText(formatCoordinate(ll.x(), true) + QStringLiteral("  ") + formatCoordinate(ll.y(), false));
}

} // namespace cartova
