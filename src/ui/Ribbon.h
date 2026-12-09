#pragma once

#include <QList>
#include <QWidget>

class QAction;
class QBoxLayout;
class QHBoxLayout;
class QStackedWidget;
class QTabBar;

namespace cartova {

class RibbonGroup : public QWidget {
    Q_OBJECT
public:
    explicit RibbonGroup(const QString &title, QWidget *parent = nullptr);

    // Large button: 32px icon, text under icon.
    void addLarge(QAction *action);
    // Column of up to three small buttons: 16px icon, text beside icon.
    void addSmallColumn(const QList<QAction *> &actions);
    // Pro-style gallery: a framed row of favourite tools and an expand button that opens every
    // tool grouped by category (Favorites, Alignment, Reshape, Divide, Construct...).
    void addGallery(const QList<QAction *> &favorites, const QList<QPair<QString, QList<QAction *>>> &categories);

private:
    QHBoxLayout *m_content;
};

class RibbonPage : public QWidget {
    Q_OBJECT
public:
    explicit RibbonPage(QWidget *parent = nullptr);
    RibbonGroup *addGroup(const QString &title);

private:
    QHBoxLayout *m_layout;
};

// Office/Pro-style ribbon: a tab strip over a stack of pages made of titled groups.
// Buttons are bound to registry QActions, so enabled/checked state is always live.
class Ribbon : public QWidget {
    Q_OBJECT
public:
    explicit Ribbon(QWidget *parent = nullptr);

    RibbonPage *addTab(const QString &title);
    // Contextual tabs (Pro's "Feature Layer", "Data"...) are hidden until their context is active
    // and drawn on a tinted background so they stand out.
    RibbonPage *addContextualTab(const QString &title);
    void setContextualTabsVisible(bool visible);
    void setCurrentTab(int index);
    int currentTab() const;

    bool isCollapsed() const;
    void setCollapsed(bool collapsed);

private:
    class TabBar;
    TabBar *m_tabs;
    QStackedWidget *m_pages;
    QList<int> m_contextual;
    int m_lastNormalTab = 1;
};

} // namespace cartova
