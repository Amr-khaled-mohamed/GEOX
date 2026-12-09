#include "ui/EmptyState.h"

#include "ui/Motion.h"
#include "ui/Theme.h"

#include <QFile>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QSvgRenderer>
#include <QTimer>
#include <QVBoxLayout>

namespace cartova {

QPixmap EmptyState::illustration(const QString &name, int width, qreal dpr)
{
    QFile f(QStringLiteral(":/illustrations/%1").arg(name));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QByteArray svg = f.readAll();
    if (Theme::mode() == Theme::Mode::Dark && !name.contains(QLatin1String("hero")) && !name.contains(QLatin1String("splash"))) {
        svg.replace("stroke=\"#042E50\"", "stroke=\"#E6E6E6\"");
        svg.replace("fill=\"#042E50\"", "fill=\"#E6E6E6\"");
        svg.replace("fill=\"#EEF2F6\"", "fill=\"#3A3A3A\"");
        svg.replace("fill=\"#FFFFFF\" stroke", "fill=\"#4A4A4A\" stroke");
        svg.replace("stroke=\"#0B4373\"", "stroke=\"#A8A8A8\"");
    }
    QSvgRenderer r(svg);
    const QSizeF def = r.defaultSize();
    const QSize s(width, def.width() > 0 ? qRound(width * def.height() / def.width()) : width);
    QPixmap pm(s * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    r.render(&p, QRectF(QPointF(0, 0), QSizeF(s)));
    return pm;
}

EmptyState::EmptyState(const QString &illus, const QString &title, const QString &text, QWidget *parent)
    : QWidget(parent), m_illustration(illus)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(16, 16, 16, 16);
    m_layout->setSpacing(8);
    m_layout->addStretch(1);
    m_image = new QLabel(this);
    m_image->setAlignment(Qt::AlignCenter);
    m_layout->addWidget(m_image);
    m_title = new QLabel(title, this);
    m_title->setObjectName(QStringLiteral("EmptyTitle"));
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setWordWrap(true);
    m_layout->addWidget(m_title);
    m_text = new QLabel(text, this);
    m_text->setObjectName(QStringLiteral("EmptyText"));
    m_text->setAlignment(Qt::AlignCenter);
    m_text->setWordWrap(true);
    m_layout->addWidget(m_text);
    m_buttons = new QWidget(this);
    auto *bh = new QHBoxLayout(m_buttons);
    bh->setContentsMargins(0, 6, 0, 0);
    bh->addStretch(1);
    bh->addStretch(1);
    m_buttons->setVisible(false);
    m_layout->addWidget(m_buttons);
    m_layout->addStretch(1);
    refreshTheme();
}

QPushButton *EmptyState::addAction(const QString &text, bool primary)
{
    auto *b = new QPushButton(text, m_buttons);
    if (primary)
        b->setObjectName(QStringLiteral("Primary"));
    b->setCursor(Qt::PointingHandCursor);
    auto *bh = static_cast<QHBoxLayout *>(m_buttons->layout());
    bh->insertWidget(bh->count() - 1, b);
    m_buttons->setVisible(true);
    return b;
}

void EmptyState::setTexts(const QString &title, const QString &text)
{
    m_title->setText(title);
    m_text->setText(text);
}

void EmptyState::setIllustration(const QString &illus)
{
    m_illustration = illus;
    refreshTheme();
}

void EmptyState::setIllustrationWidth(int w)
{
    m_width = w;
    refreshTheme();
}

void EmptyState::refreshTheme() { m_image->setPixmap(illustration(m_illustration, m_width)); }

// ---------------------------------------------------------------------------

Splash::Splash() : QWidget(nullptr, Qt::SplashScreen | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(640, 360);
    if (QScreen *s = QGuiApplication::primaryScreen())
        move(s->availableGeometry().center() - rect().center());
    // A light-green sweep along the swoosh while GEOX loads.
    auto *t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        m_sweep += 0.02;
        if (m_sweep > 1.3)
            m_sweep = -0.3;
        update();
    });
    if (Motion::enabled())
        t->start(16);
}

void Splash::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(rect(), 16, 16);
    p.setClipPath(clip);
    QSvgRenderer(QStringLiteral(":/illustrations/illus-splash.svg")).render(&p, rect());
    // Logo (brand kit file, untouched) and tagline.
    const QPixmap logo = Theme::brand(QStringLiteral("GEOX-wordmark-for-dark-bg.svg"), QSize(250, 0));
    p.drawPixmap(QPoint(48, 104), logo);
    QFont f(Theme::fontFamily());
    f.setPixelSize(15);
    f.setWeight(QFont::Medium);
    p.setFont(f);
    p.setPen(QColor("#A9B8C9"));
    p.drawText(QRect(52, 96 + logo.height() / 2 + 64, 400, 24), Qt::AlignLeft, QStringLiteral("Explore. Map. Decide."));
    f.setPixelSize(11);
    p.setFont(f);
    p.drawText(QRect(52, 318, 400, 20), Qt::AlignLeft, QStringLiteral("Version %1 · Amr Khaled").arg(QStringLiteral(CARTOVA_VERSION)));
    if (!m_message.isEmpty())
        p.drawText(QRect(width() - 352, 318, 300, 20), Qt::AlignRight, m_message);
    // Loading sweep: a short light-green segment travelling along the bottom edge.
    const qreal x = width() * m_sweep;
    QLinearGradient g(x - 90, 0, x + 90, 0);
    g.setColorAt(0, QColor(123, 196, 14, 0));
    g.setColorAt(0.5, QColor(123, 196, 14, 230));
    g.setColorAt(1, QColor(123, 196, 14, 0));
    p.fillRect(QRectF(0, height() - 4, width(), 4), g);
}

void Splash::setMessage(const QString &text)
{
    m_message = text;
    repaint();
}

void Splash::finish(QWidget *next)
{
    if (!Motion::enabled()) {
        close();
        return;
    }
    auto *a = new QPropertyAnimation(this, "windowOpacity", this);
    a->setDuration(Motion::kSlow);
    a->setStartValue(1.0);
    a->setEndValue(0.0);
    connect(a, &QPropertyAnimation::finished, this, &QWidget::close);
    a->start(QAbstractAnimation::DeleteWhenStopped);
    Q_UNUSED(next);
}

} // namespace cartova
