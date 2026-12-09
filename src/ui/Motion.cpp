#include "ui/Motion.h"

#include "ui/Theme.h"

#include <QEasingCurve>
#include <QEvent>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QParallelAnimationGroup>
#include <QPointer>
#include <QPropertyAnimation>
#include <QSequentialAnimationGroup>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>

#include <windows.h>

namespace cartova {

namespace {
int g_enabled = -1; // -1 = read the setting
}

bool Motion::enabled()
{
    if (g_enabled < 0) {
        BOOL winAnim = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &winAnim, 0);
        g_enabled = QSettings().value(QStringLiteral("ui/motion"), winAnim ? true : false).toBool() ? 1 : 0;
    }
    return g_enabled == 1;
}

void Motion::setEnabled(bool on)
{
    g_enabled = on ? 1 : 0;
    QSettings().setValue(QStringLiteral("ui/motion"), on);
}

void Motion::suspend() { g_enabled = 0; }

void Motion::fadeIn(QWidget *w, int ms)
{
    if (!w || !enabled())
        return;
    auto *fx = new QGraphicsOpacityEffect(w);
    fx->setOpacity(0.0);
    w->setGraphicsEffect(fx);
    auto *a = new QPropertyAnimation(fx, "opacity", w);
    a->setDuration(ms);
    a->setStartValue(0.0);
    a->setEndValue(1.0);
    a->setEasingCurve(QEasingCurve::OutCubic);
    QPointer<QWidget> guard(w);
    QObject::connect(a, &QPropertyAnimation::finished, w, [guard] {
        if (guard)
            guard->setGraphicsEffect(nullptr); // effects off when idle: crisp text, no repaint cost
    });
    a->start(QAbstractAnimation::DeleteWhenStopped);
}

void Motion::slideIn(QWidget *w, QPoint offset, int ms)
{
    if (!w || !enabled())
        return;
    const QPoint end = w->pos();
    w->move(end + offset);
    auto *move = new QPropertyAnimation(w, "pos", w);
    move->setDuration(ms);
    move->setStartValue(end + offset);
    move->setEndValue(end);
    move->setEasingCurve(QEasingCurve::OutCubic);
    move->start(QAbstractAnimation::DeleteWhenStopped);
    fadeIn(w, ms);
}

void Motion::switchPage(QStackedWidget *stack, int index)
{
    if (!stack || index == stack->currentIndex())
        return;
    stack->setCurrentIndex(index);
    if (!enabled())
        return;
    QWidget *page = stack->currentWidget();
    // Slide the page content (not the page itself, which the stack lays out).
    fadeIn(page, kNormal);
}

void Motion::fadeInWindow(QWidget *window, int ms)
{
    if (!window || !enabled())
        return;
    window->setWindowOpacity(0.0);
    auto *a = new QPropertyAnimation(window, "windowOpacity", window);
    a->setDuration(ms);
    a->setStartValue(0.0);
    a->setEndValue(1.0);
    a->setEasingCurve(QEasingCurve::OutCubic);
    a->start(QAbstractAnimation::DeleteWhenStopped);
}

// ---------------------------------------------------------------------------

Toast::Toast(QWidget *host, const QString &text, Kind kind) : QWidget(host), m_host(host)
{
    setObjectName(QStringLiteral("Toast"));
    setAttribute(Qt::WA_StyledBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_DeleteOnClose);
    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(12, 9, 16, 9);
    h->setSpacing(10);
    auto *icon = new QLabel(this);
    icon->setObjectName(QStringLiteral("ToastIcon"));
    const QColor accent = kind == Kind::Success ? QColor("#7BC40E")
                          : kind == Kind::Warning ? QColor("#F5A524")
                          : kind == Kind::Error   ? QColor("#FF7A7A")
                                                  : QColor("#A9C8E8");
    const char *name = kind == Kind::Success ? "check" : kind == Kind::Error ? "circle-x" : kind == Kind::Warning ? "info" : "info";
    icon->setPixmap(Theme::icon(QString::fromLatin1(name), accent).pixmap(18, 18));
    h->addWidget(icon);
    auto *label = new QLabel(text, this);
    label->setWordWrap(true);
    label->setMaximumWidth(460);
    h->addWidget(label);
    // A thin accent bar on the leading edge.
    auto *bar = new QWidget(this);
    bar->setFixedWidth(3);
    bar->setStyleSheet(QStringLiteral("background: %1; border-radius: 1px;").arg(accent.name()));
    bar->setGeometry(0, 8, 3, 0);
    adjustSize();
    bar->setFixedHeight(height() - 16);
    bar->move(0, 8);
    host->installEventFilter(this);
}

void Toast::place()
{
    // Bottom-left of the host, above its bottom bar.
    move(16, m_host->height() - height() - 48);
}

bool Toast::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_host && e->type() == QEvent::Resize)
        place();
    return QWidget::eventFilter(o, e);
}

void Toast::show(QWidget *host, const QString &text, Kind kind, int ms)
{
    if (!host || text.isEmpty())
        return;
    // One toast at a time: replace the previous one.
    for (Toast *old : host->findChildren<Toast *>(QString(), Qt::FindDirectChildrenOnly))
        old->close();
    auto *t = new Toast(host, text, kind);
    t->place();
    t->QWidget::show();
    t->raise();
    Motion::slideIn(t, QPoint(-18, 12), Motion::kSlow);
    QPointer<Toast> guard(t);
    QTimer::singleShot(ms, t, [guard] {
        if (!guard)
            return;
        if (!Motion::enabled()) {
            guard->close();
            return;
        }
        auto *fx = new QGraphicsOpacityEffect(guard);
        guard->setGraphicsEffect(fx);
        auto *a = new QPropertyAnimation(fx, "opacity", guard);
        a->setDuration(Motion::kNormal);
        a->setStartValue(1.0);
        a->setEndValue(0.0);
        QObject::connect(a, &QPropertyAnimation::finished, guard, [guard] {
            if (guard)
                guard->close();
        });
        a->start(QAbstractAnimation::DeleteWhenStopped);
    });
}

} // namespace cartova
