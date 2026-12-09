#include "ui/DockTitleBar.h"

#include "ui/Theme.h"

#include <QDockWidget>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QToolButton>

namespace cartova {

namespace {
QIcon uiIcon(const QString &name)
{
    return QIcon(QStringLiteral(":/ui/%1-%2.svg").arg(name, Theme::mode() == Theme::Mode::Dark ? QStringLiteral("dark") : QStringLiteral("light")));
}
} // namespace

DockTitleBar::DockTitleBar(QDockWidget *dock) : QWidget(dock), m_dock(dock)
{
    setObjectName(QStringLiteral("DockTitle"));
    setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(12, 6, 6, 6);
    h->setSpacing(2);
    m_title = new QLabel(dock->windowTitle(), this);
    m_title->setObjectName(QStringLiteral("DockTitleText"));
    m_title->setTextInteractionFlags(Qt::NoTextInteraction);
    h->addWidget(m_title, 1);
    auto makeButton = [this](const QString &tip) {
        auto *b = new QToolButton(this);
        b->setObjectName(QStringLiteral("DockTitleButton"));
        b->setAutoRaise(true);
        b->setIconSize(QSize(12, 12));
        b->setFixedSize(22, 22);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    m_float = makeButton(tr("Float / dock"));
    m_close = makeButton(tr("Close"));
    h->addWidget(m_float);
    h->addWidget(m_close);
    connect(m_float, &QToolButton::clicked, this, [this] { m_dock->setFloating(!m_dock->isFloating()); });
    connect(m_close, &QToolButton::clicked, m_dock, &QDockWidget::close);
    connect(dock, &QDockWidget::windowTitleChanged, m_title, &QLabel::setText);
    const auto features = [this] {
        m_float->setVisible(m_dock->features() & QDockWidget::DockWidgetFloatable);
        m_close->setVisible(m_dock->features() & QDockWidget::DockWidgetClosable);
    };
    connect(dock, &QDockWidget::featuresChanged, this, features);
    features();
    refreshTheme();
}

void DockTitleBar::refreshTheme()
{
    m_float->setIcon(uiIcon(QStringLiteral("float")));
    m_close->setIcon(uiIcon(QStringLiteral("close")));
}

void DockTitleBar::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (m_dock->features() & QDockWidget::DockWidgetFloatable)
        m_dock->setFloating(!m_dock->isFloating());
    e->accept();
}

void DockTitleBar::install(QWidget *mainWindow)
{
    for (QDockWidget *d : mainWindow->findChildren<QDockWidget *>()) {
        if (auto *bar = qobject_cast<DockTitleBar *>(d->titleBarWidget())) {
            bar->refreshTheme();
            continue;
        }
        if (!d->titleBarWidget())
            d->setTitleBarWidget(new DockTitleBar(d));
    }
}

} // namespace cartova
