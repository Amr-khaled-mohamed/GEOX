#include "ui/Ribbon.h"
#include "ui/Motion.h"

#include <QAction>
#include <QFrame>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QScrollArea>
#include <QPainter>

#include "ui/Theme.h"
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kLargeIcon = 32;
constexpr int kSmallIcon = 16;
constexpr int kContentHeight = 74;
} // namespace

RibbonGroup::RibbonGroup(const QString &title, QWidget *parent) : QWidget(parent)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(4, 3, 4, 2);
    outer->setSpacing(0);

    auto *contentHost = new QWidget(this);
    contentHost->setFixedHeight(kContentHeight);
    m_content = new QHBoxLayout(contentHost);
    m_content->setContentsMargins(0, 0, 0, 0);
    m_content->setSpacing(1);
    outer->addWidget(contentHost);

    auto *label = new QLabel(title, this);
    label->setObjectName("RibbonGroupTitle");
    label->setAlignment(Qt::AlignHCenter | Qt::AlignBottom);
    outer->addWidget(label);
}

void RibbonGroup::addLarge(QAction *action)
{
    auto *b = new QToolButton(this);
    b->setDefaultAction(action);
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setIconSize(QSize(kLargeIcon, kLargeIcon));
    b->setAutoRaise(true);
    b->setMinimumWidth(52);
    b->setFixedHeight(kContentHeight);
    if (action->menu()) // gallery / drop-down commands (Basemap, ...); "split": click runs, arrow opens (Select)
        b->setPopupMode(action->property("split").toBool() ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
    if (action->property("split").toBool())
        b->setMinimumWidth(66); // room for the label beside the drop-down arrow
    b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_content->addWidget(b, 0, Qt::AlignTop);
}

void RibbonGroup::addSmallColumn(const QList<QAction *> &actions)
{
    auto *col = new QWidget(this);
    auto *v = new QVBoxLayout(col);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(1);
    for (QAction *a : actions) {
        auto *b = new QToolButton(col);
        b->setDefaultAction(a);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setIconSize(QSize(kSmallIcon, kSmallIcon));
        b->setAutoRaise(true);
        b->setFixedHeight(23);
        if (a->menu())
            b->setPopupMode(QToolButton::InstantPopup);
        b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        v->addWidget(b);
    }
    v->addStretch();
    m_content->addWidget(col, 0, Qt::AlignTop);
}

void RibbonGroup::addGallery(const QList<QAction *> &favorites,
                             const QList<QPair<QString, QList<QAction *>>> &categories)
{
    auto *frame = new QFrame(this);
    frame->setObjectName("RibbonGallery");
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setFixedHeight(kContentHeight);
    auto *h = new QHBoxLayout(frame);
    h->setContentsMargins(2, 2, 2, 2);
    h->setSpacing(0);
    for (QAction *a : favorites) {
        auto *b = new QToolButton(frame);
        b->setDefaultAction(a);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(QSize(kLargeIcon, kLargeIcon));
        b->setAutoRaise(true);
        b->setMinimumWidth(58);
        b->setFixedHeight(kContentHeight - 6);
        h->addWidget(b);
    }
    // Expand button: popup with every tool by category (like Pro's gallery drop-down).
    auto *more = new QToolButton(frame);
    more->setArrowType(Qt::DownArrow);
    more->setAutoRaise(true);
    more->setFixedWidth(16);
    more->setFixedHeight(kContentHeight - 6);
    more->setToolTip(tr("All tools"));
    h->addWidget(more);
    connect(more, &QToolButton::clicked, frame, [this, frame, favorites, categories]() {
        auto *popup = new QFrame(frame, Qt::Popup);
        popup->setAttribute(Qt::WA_DeleteOnClose);
        popup->setObjectName("RibbonGalleryPopup");
        popup->setAttribute(Qt::WA_StyledBackground);
        auto *outer = new QVBoxLayout(popup);
        outer->setContentsMargins(0, 0, 0, 0);
        auto *scroll = new QScrollArea(popup);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget(scroll);
        auto *v = new QVBoxLayout(content);
        v->setContentsMargins(10, 6, 10, 10);
        auto section = [&](const QString &title, const QList<QAction *> &actions) {
            auto *label = new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), content);
            v->addWidget(label);
            auto *grid = new QGridLayout;
            grid->setSpacing(2);
            int i = 0;
            for (QAction *a : actions) {
                auto *b = new QToolButton(content);
                b->setDefaultAction(a);
                b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
                b->setIconSize(QSize(28, 28));
                b->setAutoRaise(true);
                b->setFixedSize(92, 64);
                QObject::connect(b, &QToolButton::clicked, popup, &QWidget::close);
                grid->addWidget(b, i / 6, i % 6);
                ++i;
            }
            v->addLayout(grid);
            auto *line = new QFrame(content);
            line->setFrameShape(QFrame::HLine);
            line->setObjectName("RibbonSeparator");
            v->addWidget(line);
        };
        section(QObject::tr("Favorites"), favorites);
        for (const auto &cat : categories)
            section(cat.first, cat.second);
        v->addStretch();
        scroll->setWidget(content);
        outer->addWidget(scroll);
        popup->resize(600, 560);
        popup->move(frame->mapToGlobal(QPoint(0, frame->height())));
        popup->show();
    });
    m_content->addWidget(frame, 0, Qt::AlignTop);
}

RibbonPage::RibbonPage(QWidget *parent) : QWidget(parent)
{
    setObjectName("RibbonPage");
    setAttribute(Qt::WA_StyledBackground);
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(4, 0, 4, 0);
    m_layout->setSpacing(0);
    m_layout->addStretch();
}

RibbonGroup *RibbonPage::addGroup(const QString &title)
{
    // Insert before the trailing stretch; separate groups with a thin rule.
    const int insertAt = m_layout->count() - 1;
    int pos = insertAt;
    if (insertAt > 0) {
        auto *sep = new QFrame(this);
        sep->setObjectName("RibbonSeparator");
        sep->setFixedWidth(1);
        sep->setAttribute(Qt::WA_StyledBackground);
        m_layout->insertWidget(pos++, sep);
        m_layout->setAlignment(sep, Qt::AlignVCenter);
        sep->setFixedHeight(82);
    }
    auto *group = new RibbonGroup(title, this);
    m_layout->insertWidget(pos, group);
    return group;
}

// Tab bar that paints a tinted box behind contextual tabs (like Pro's Feature Layer group).
class Ribbon::TabBar : public QTabBar {
public:
    using QTabBar::QTabBar;
    QList<int> contextual;

protected:
    void paintEvent(QPaintEvent *e) override
    {
        QPainter p(this);
        QRect box;
        for (int i : std::as_const(contextual))
            if (isTabVisible(i))
                box = box.isNull() ? tabRect(i) : box.united(tabRect(i));
        if (!box.isNull()) {
            p.setPen(Theme::tokens().border);
            p.setBrush(Theme::tokens().accentSoft);
            p.drawRoundedRect(box.adjusted(-2, 1, 2, 0), 3, 3);
        }
        p.end();
        QTabBar::paintEvent(e);
    }
};

Ribbon::Ribbon(QWidget *parent) : QWidget(parent)
{
    setObjectName("Ribbon");
    setAttribute(Qt::WA_StyledBackground);

    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    m_tabs = new TabBar(this);
    m_tabs->setObjectName("RibbonTabBar");
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    v->addWidget(m_tabs);

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName("RibbonPages");
    m_pages->setAttribute(Qt::WA_StyledBackground);
    m_pages->setFixedHeight(kContentHeight + 24);
    v->addWidget(m_pages);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int i) { Motion::switchPage(m_pages, i); });
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int i) {
        if (!m_contextual.contains(i))
            m_lastNormalTab = i;
    });
    // Clicking a tab while collapsed expands the ribbon again.
    connect(m_tabs, &QTabBar::tabBarClicked, this, [this](int) {
        if (isCollapsed())
            setCollapsed(false);
    });
}

RibbonPage *Ribbon::addTab(const QString &title)
{
    auto *page = new RibbonPage(m_pages);
    m_pages->addWidget(page);
    m_tabs->addTab(title);
    return page;
}

RibbonPage *Ribbon::addContextualTab(const QString &title)
{
    RibbonPage *page = addTab(title);
    const int index = m_tabs->count() - 1;
    m_contextual.append(index);
    m_tabs->contextual = m_contextual;
    m_tabs->setTabVisible(index, false);
    return page;
}

void Ribbon::setContextualTabsVisible(bool visible)
{
    const bool onContextual = m_contextual.contains(m_tabs->currentIndex());
    for (int i : std::as_const(m_contextual))
        m_tabs->setTabVisible(i, visible);
    if (!visible && onContextual)
        m_tabs->setCurrentIndex(m_lastNormalTab);
    m_tabs->update();
}

void Ribbon::setCurrentTab(int index) { m_tabs->setCurrentIndex(index); }
int Ribbon::currentTab() const { return m_tabs->currentIndex(); }

bool Ribbon::isCollapsed() const { return m_pages->isHidden(); }
void Ribbon::setCollapsed(bool collapsed) { m_pages->setVisible(!collapsed); }

} // namespace cartova
