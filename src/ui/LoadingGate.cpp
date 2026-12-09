#include "ui/LoadingGate.h"

#include "ui/Motion.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPainter>
#include <QProgressBar>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace cartova {

LoadingGate::LoadingGate(QWidget *window, const QString &title, std::function<Progress()> progress)
    : QWidget(window), m_progress(std::move(progress))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setGeometry(window->rect());
    auto *outer = new QVBoxLayout(this);
    outer->addStretch(1);
    auto *card = new QWidget(this);
    card->setObjectName("LoadingCard");
    card->setFixedWidth(420);
    card->setAttribute(Qt::WA_StyledBackground);
    const ThemeTokens &t = Theme::tokens();
    card->setStyleSheet(QStringLiteral("#LoadingCard { background: %1; border: 1px solid %2; border-radius: 12px; }")
                            .arg(t.paneBg.name(), t.border.name()));
    auto *v = new QVBoxLayout(card);
    v->setContentsMargins(24, 20, 24, 20);
    m_title = new QLabel(title, card);
    m_title->setObjectName("PaneSection");
    m_title->setWordWrap(true);
    m_status = new QLabel(tr("Preparing…"), card);
    m_status->setObjectName("PaneHint");
    m_status->setWordWrap(true);
    m_bar = new QProgressBar(card);
    m_bar->setTextVisible(false);
    m_bar->setFixedHeight(6);
    m_bar->setRange(0, 0);
    m_continue = new QPushButton(tr("Continue without waiting"), card);
    m_continue->setVisible(false);
    connect(m_continue, &QPushButton::clicked, this, &LoadingGate::finish);
    v->addWidget(m_title);
    v->addSpacing(6);
    v->addWidget(m_bar);
    v->addWidget(m_status);
    v->addWidget(m_continue, 0, Qt::AlignRight);
    outer->addWidget(card, 0, Qt::AlignHCenter);
    outer->addStretch(1);

    window->installEventFilter(this);
    qApp->installEventFilter(this);
    m_timer = new QTimer(this);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &LoadingGate::poll);
    m_timer->start();
    raise();
    show();
}

LoadingGate::~LoadingGate() { qApp->removeEventFilter(this); }

void LoadingGate::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    QColor c = Theme::tokens().bg;
    c.setAlpha(215);
    p.fillRect(rect(), c);
}

bool LoadingGate::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == parent() && ev->type() == QEvent::Resize)
        setGeometry(parentWidget()->rect());
    if (m_finishing)
        return false;
    switch (ev->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::ShortcutOverride: {
        auto *w = qobject_cast<QWidget *>(obj);
        if (w && w->window() == parentWidget() && w != m_continue && !isAncestorOf(w))
            return true; // the window is not usable until the project is ready
        break;
    }
    default:
        break;
    }
    return false;
}

void LoadingGate::poll()
{
    ++m_ticks;
    const Progress pr = m_progress ? m_progress() : Progress();
    m_maxLayers = std::max(m_maxLayers, pr.pendingLayers);
    m_maxTiles = std::max(m_maxTiles, pr.pendingTiles);
    if (m_maxLayers > 0) {
        m_bar->setRange(0, m_maxLayers);
        m_bar->setValue(m_maxLayers - pr.pendingLayers);
    }
    QStringList parts;
    if (pr.pendingLayers > 0)
        parts << tr("Loading layers: %1 of %2 done").arg(m_maxLayers - pr.pendingLayers).arg(m_maxLayers);
    if (pr.pendingTiles > 0)
        parts << tr("Loading the basemap…");
    m_status->setText(parts.isEmpty() ? tr("Ready.") : parts.join(QStringLiteral(" · ")));
    // Ready when nothing has been loading for a moment (layers can queue more layers).
    const bool busy = pr.pendingLayers > 0 || (pr.pendingTiles > 0 && m_ticks < 40); // basemap: at most ~6 s
    m_quietTicks = busy ? 0 : m_quietTicks + 1;
    if (m_quietTicks >= 3 && m_ticks >= 3)
        finish();
    else if (m_ticks == 200) // 30 s: let the user decide
        m_continue->setVisible(true);
}

void LoadingGate::finish()
{
    if (m_finishing)
        return;
    m_finishing = true;
    m_timer->stop();
    qApp->removeEventFilter(this);
    if (!Motion::enabled()) {
        close();
        return;
    }
    auto *fx = new QGraphicsOpacityEffect(this);
    setGraphicsEffect(fx);
    auto *a = new QPropertyAnimation(fx, "opacity", this);
    a->setDuration(Motion::kNormal);
    a->setStartValue(1.0);
    a->setEndValue(0.0);
    connect(a, &QPropertyAnimation::finished, this, &QWidget::close);
    a->start(QAbstractAnimation::DeleteWhenStopped);
}

} // namespace cartova
