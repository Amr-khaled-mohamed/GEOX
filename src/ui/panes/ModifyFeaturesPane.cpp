#include "ui/panes/ModifyFeaturesPane.h"

#include "ui/Theme.h"

#include <QAction>
#include <QLabel>
#include <QStackedWidget>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QSettings>
#include <QTabBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kActionRole = Qt::UserRole + 1;
QStringList myTools() { return QSettings().value("modify/mytools").toStringList(); }
} // namespace

ModifyFeaturesPane::ModifyFeaturesPane(const QList<Category> &categories, QWidget *parent)
    : QWidget(parent), m_categories(categories)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget(this);
    outer->addWidget(m_stack);
    m_listPage = new QWidget(m_stack);
    m_stack->addWidget(m_listPage);
    // Tool page: back arrow + tool title, then the tool's own options.
    m_toolPage = new QWidget(m_stack);
    {
        auto *tv = new QVBoxLayout(m_toolPage);
        tv->setContentsMargins(6, 6, 6, 6);
        auto *head = new QHBoxLayout;
        auto *back = new QToolButton(m_toolPage);
        back->setIcon(Theme::icon("arrow-left"));
        back->setAutoRaise(true);
        back->setToolTip(tr("Back to the tools"));
        connect(back, &QToolButton::clicked, this, &ModifyFeaturesPane::showToolList);
        m_toolIcon = new QLabel(m_toolPage);
        m_toolTitle = new QLabel(m_toolPage);
        QFont tf = m_toolTitle->font();
        tf.setPointSizeF(tf.pointSizeF() + 1.5);
        m_toolTitle->setFont(tf);
        head->addWidget(back);
        head->addStretch(1);
        head->addWidget(m_toolIcon);
        head->addWidget(m_toolTitle);
        head->addStretch(1);
        head->addSpacing(back->sizeHint().width());
        tv->addLayout(head);
        m_toolBody = new QVBoxLayout;
        tv->addLayout(m_toolBody, 1);
    }
    m_stack->addWidget(m_toolPage);
    auto *v = new QVBoxLayout(m_listPage);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto *top = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::icon("search"), QLineEdit::TrailingPosition);
    auto *menuBtn = new QToolButton(this);
    menuBtn->setIcon(Theme::icon("list"));
    menuBtn->setAutoRaise(true);
    menuBtn->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(menuBtn);
    menu->addAction(tr("Expand All"), this, [this] { m_tree->expandAll(); });
    menu->addAction(tr("Collapse All"), this, [this] { m_tree->collapseAll(); });
    menu->addSeparator();
    menu->addAction(tr("Clear My Tools"), this, [this] {
        QSettings().remove("modify/mytools");
        applyFilter();
    });
    menuBtn->setMenu(menu);
    top->addWidget(m_search, 1);
    top->addWidget(menuBtn);
    v->addLayout(top);

    m_tabs = new QTabBar(this);
    m_tabs->addTab(tr("All Tools"));
    m_tabs->addTab(tr("My Tools"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    v->addWidget(m_tabs);

    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setIndentation(14);
    m_tree->setIconSize(QSize(20, 20));
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    v->addWidget(m_tree, 1);

    connect(m_search, &QLineEdit::textChanged, this, &ModifyFeaturesPane::applyFilter);
    connect(m_tabs, &QTabBar::currentChanged, this, &ModifyFeaturesPane::applyFilter);
    connect(m_tree, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem *it) {
        if (auto *a = static_cast<QAction *>(it->data(0, kActionRole).value<void *>()); a && a->isEnabled())
            a->trigger(); // the same command as the ribbon (editing starts automatically, as in Pro)
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &ModifyFeaturesPane::showMenu);
    rebuild();
}

void ModifyFeaturesPane::setCategories(const QList<Category> &categories)
{
    m_categories = categories;
    rebuild();
}

void ModifyFeaturesPane::showToolPage(const QString &title, const QIcon &icon, QWidget *page)
{
    if (m_current && m_current != page) {
        QWidget *old = m_current;
        m_toolBody->removeWidget(old);
        old->hide();
        Q_EMIT toolPageClosed(old);
    }
    m_current = page;
    m_toolTitle->setText(title);
    m_toolIcon->setPixmap(icon.isNull() ? QPixmap() : icon.pixmap(18, 18));
    if (page->parentWidget() != m_toolPage)
        page->setParent(m_toolPage);
    if (m_toolBody->indexOf(page) < 0)
        m_toolBody->addWidget(page, 1);
    page->show();
    m_stack->setCurrentWidget(m_toolPage);
}

void ModifyFeaturesPane::showToolList()
{
    if (m_current) {
        QWidget *old = m_current;
        m_current = nullptr;
        m_toolBody->removeWidget(old);
        old->hide();
        Q_EMIT toolPageClosed(old);
    }
    m_stack->setCurrentWidget(m_listPage);
}

QWidget *ModifyFeaturesPane::currentToolPage() const { return m_stack->currentWidget() == m_toolPage ? m_current : nullptr; }

void ModifyFeaturesPane::rebuild()
{
    m_tree->clear();
    QFont bold = m_tree->font();
    bold.setBold(true);
    for (const Category &c : std::as_const(m_categories)) {
        auto *cat = new QTreeWidgetItem(m_tree, {c.first});
        cat->setFont(0, bold);
        cat->setFlags(Qt::ItemIsEnabled);
        for (QAction *a : c.second) {
            if (!a)
                continue;
            auto *it = new QTreeWidgetItem(cat, {a->text().remove(QLatin1Char('&'))});
            it->setIcon(0, a->icon());
            it->setToolTip(0, a->toolTip());
            it->setData(0, kActionRole, QVariant::fromValue<void *>(a));
            it->setData(0, Qt::UserRole + 2, a->objectName().isEmpty() ? a->text() : a->objectName());
            auto sync = [it, a] {
                it->setDisabled(!a->isEnabled());
                it->setToolTip(0, a->toolTip());
                QFont f = it->font(0);
                f.setUnderline(a->isCheckable() && a->isChecked()); // the active tool
                it->setFont(0, f);
            };
            sync();
            connect(a, &QAction::changed, m_tree, sync);
        }
        cat->setExpanded(true);
    }
    applyFilter();
}

void ModifyFeaturesPane::applyFilter()
{
    const QString text = m_search->text().trimmed();
    const bool mine = m_tabs->currentIndex() == 1;
    const QStringList picks = myTools();
    for (int c = 0; c < m_tree->topLevelItemCount(); ++c) {
        QTreeWidgetItem *cat = m_tree->topLevelItem(c);
        int shown = 0;
        for (int k = 0; k < cat->childCount(); ++k) {
            QTreeWidgetItem *it = cat->child(k);
            bool on = text.isEmpty() || it->text(0).contains(text, Qt::CaseInsensitive) ||
                      it->toolTip(0).contains(text, Qt::CaseInsensitive);
            if (mine && !picks.contains(it->data(0, Qt::UserRole + 2).toString()))
                on = false;
            it->setHidden(!on);
            shown += on ? 1 : 0;
        }
        cat->setHidden(shown == 0);
        if (!text.isEmpty() && shown)
            cat->setExpanded(true);
    }
}

void ModifyFeaturesPane::showMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    if (!it || !it->data(0, kActionRole).isValid())
        return;
    const QString id = it->data(0, Qt::UserRole + 2).toString();
    QStringList picks = myTools();
    QMenu menu(this);
    if (picks.contains(id))
        menu.addAction(Theme::icon("bookmark"), tr("Remove From My Tools"), this, [this, id] {
            QStringList p = myTools();
            p.removeAll(id);
            QSettings().setValue("modify/mytools", p);
            applyFilter();
        });
    else
        menu.addAction(Theme::icon("bookmark"), tr("Add To My Tools"), this, [this, id] {
            QStringList p = myTools();
            p << id;
            QSettings().setValue("modify/mytools", p);
            applyFilter();
        });
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace cartova
