#include "ui/BasemapGallery.h"

#include "data/Basemaps.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>

namespace cartova {

namespace {
constexpr int kThumbW = 150, kThumbH = 100;

struct Entry {
    QString id, name, category, tip;
};

QList<Entry> entries()
{
    QList<Entry> out;
    for (const BasemapDef &d : basemaps::catalogue()) {
        if (d.category == QLatin1String("Reference"))
            continue; // overlays used inside composites
        QString name = d.name;
        name.remove(QRegularExpression(QStringLiteral("\\s*\\(.*\\)$"))); // "Imagery (Google)" -> "Imagery"
        const QString provider = d.name.section(QLatin1Char('('), 1).chopped(d.name.contains('(') ? 1 : 0);
        out.append({d.id, provider.isEmpty() ? name : QStringLiteral("%1\n%2").arg(name, provider), d.category, d.licenseNote});
        if (d.id == QLatin1String("esri.imagery"))
            out.append({QStringLiteral("esri.hybrid"), QStringLiteral("Imagery Hybrid\nEsri"), d.category,
                        QObject::tr("Esri World Imagery with roads, boundaries and place names on top.")});
    }
    static const QStringList order{"Imagery", "Streets", "Topographic", "Canvas"};
    std::stable_sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) {
        return order.indexOf(a.category) < order.indexOf(b.category);
    });
    return out;
}

// A thumbnail with rounded corners and a soft shadow, like Pro's gallery.
QIcon framed(const QImage &img, bool current)
{
    const ThemeTokens &t = Theme::tokens();
    const qreal dpr = 2.0;
    QPixmap pm(QSize(kThumbW + 8, kThumbH + 8) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(3, 2, kThumbW, kThumbH);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 40));
    p.drawRoundedRect(r.translated(1.5, 2.5), 4, 4);
    QPainterPath clip;
    clip.addRoundedRect(r, 4, 4);
    p.setClipPath(clip);
    if (img.isNull()) {
        p.fillRect(r, t.paneHeader);
        p.setClipping(false);
        p.setPen(t.textMuted);
        p.drawText(r, Qt::AlignCenter, QObject::tr("Loading…"));
    } else {
        p.drawImage(r, img);
        p.setClipping(false);
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(current ? t.accent : t.border, current ? 2.5 : 1));
    p.drawRoundedRect(r, 4, 4);
    return QIcon(pm);
}
} // namespace

BasemapGallery::BasemapGallery(std::function<QString()> currentId, QWidget *parent) : QWidget(parent), m_current(std::move(currentId))
{
    setMinimumSize(560, 460);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(10, 8, 10, 10);
    auto *head = new QHBoxLayout;
    auto *title = new QLabel(tr("Basemap"), this);
    title->setObjectName("PaneSection");
    head->addWidget(title);
    head->addStretch(1);
    m_filter = new QComboBox(this);
    m_filter->addItem(tr("All"), QString());
    for (const QString &c : {QStringLiteral("Imagery"), QStringLiteral("Streets"), QStringLiteral("Topographic"), QStringLiteral("Canvas")})
        m_filter->addItem(tr(c.toUtf8().constData()), c);
    head->addWidget(m_filter);
    v->addLayout(head);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_host = new QWidget(scroll);
    m_sections = new QVBoxLayout(m_host);
    m_sections->setContentsMargins(0, 0, 8, 0);
    scroll->setWidget(m_host);
    v->addWidget(scroll, 1);

    auto *foot = new QHBoxLayout;
    auto *custom = new QPushButton(Theme::icon("square-plus"), tr("Custom XYZ Tiles..."), this);
    auto *none = new QPushButton(Theme::icon("circle-x"), tr("No Basemap"), this);
    foot->addWidget(custom);
    foot->addStretch(1);
    foot->addWidget(none);
    v->addLayout(foot);
    connect(custom, &QPushButton::clicked, this, &BasemapGallery::customRequested);
    connect(none, &QPushButton::clicked, this, [this] { Q_EMIT basemapChosen(QString()); });
    connect(m_filter, &QComboBox::currentIndexChanged, this, &BasemapGallery::rebuild);
    rebuild();
}

void BasemapGallery::rebuild()
{
    while (QLayoutItem *it = m_sections->takeAt(0)) {
        if (QWidget *w = it->widget())
            w->deleteLater();
        delete it;
    }
    m_tiles.clear();
    const QString filter = m_filter->currentData().toString();
    const QString current = m_current ? m_current() : QString();
    QString lastCategory;
    QGridLayout *grid = nullptr;
    int n = 0;
    for (const Entry &e : entries()) {
        if (!filter.isEmpty() && e.category != filter)
            continue;
        if (e.category != lastCategory) {
            auto *h = new QLabel(QStringLiteral("%1").arg(tr(e.category.toUtf8().constData())), m_host);
            h->setObjectName("PaneSection");
            m_sections->addWidget(h);
            auto *gw = new QWidget(m_host);
            grid = new QGridLayout(gw);
            grid->setContentsMargins(0, 2, 0, 10);
            grid->setHorizontalSpacing(8);
            grid->setVerticalSpacing(8);
            grid->setColumnStretch(3, 1);
            m_sections->addWidget(gw);
            lastCategory = e.category;
            n = 0;
        }
        auto *b = new QToolButton(m_host);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(QSize(kThumbW + 8, kThumbH + 8));
        b->setText(e.name);
        b->setToolTip(e.tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setIcon(framed(m_thumbs.value(e.id), e.id == current));
        b->setFixedWidth(kThumbW + 24);
        const QString id = e.id;
        connect(b, &QToolButton::clicked, this, [this, id] { Q_EMIT basemapChosen(id); });
        grid->addWidget(b, n / 3, n % 3, Qt::AlignTop | Qt::AlignLeft);
        m_tiles.insert(e.id, b);
        ++n;
    }
    m_sections->addStretch(1);
}

void BasemapGallery::refresh()
{
    const QString current = m_current ? m_current() : QString();
    for (auto it = m_tiles.cbegin(); it != m_tiles.cend(); ++it)
        it.value()->setIcon(framed(m_thumbs.value(it.key()), it.key() == current));
}

void BasemapGallery::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    refresh();
    loadThumbnails();
}

void BasemapGallery::loadThumbnails()
{
    if (m_loading)
        return;
    QStringList missing;
    for (const Entry &e : entries())
        if (m_thumbs.value(e.id).isNull())
            missing << e.id;
    if (missing.isEmpty())
        return;
    m_loading = true;
    // One service after the other on a worker thread; each picture appears as soon as it is ready.
    auto *w = new QFutureWatcher<QPair<QString, QImage>>(this);
    connect(w, &QFutureWatcher<QPair<QString, QImage>>::resultReadyAt, this, [this, w](int i) {
        const auto r = w->resultAt(i);
        if (r.second.isNull())
            return;
        m_thumbs.insert(r.first, r.second);
        if (QToolButton *b = m_tiles.value(r.first))
            b->setIcon(framed(r.second, r.first == (m_current ? m_current() : QString())));
    });
    connect(w, &QFutureWatcher<QPair<QString, QImage>>::finished, this, [this, w] {
        m_loading = false;
        w->deleteLater();
    });
    w->setFuture(QtConcurrent::mapped(missing, [](const QString &id) {
        return qMakePair(id, basemaps::thumbnail(id, QSize(kThumbW * 2, kThumbH * 2)));
    }));
}

} // namespace cartova
