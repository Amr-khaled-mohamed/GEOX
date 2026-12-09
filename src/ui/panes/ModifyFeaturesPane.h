#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <QWidget>

class QAction;
class QLabel;
class QStackedWidget;
class QVBoxLayout;
class QLineEdit;
class QTabBar;
class QTreeWidget;

namespace cartova {

// Modify Features pane, laid out like ArcGIS Pro's:
//   [Search.......................] [≡]
//   All Tools | My Tools
//   ▾ Alignment   Move, Rotate, Scale, ...
//   ▾ Reshape     Edit Vertices, Reshape, ...
//   ▾ Divide / Construct / ...
// Each row is the real editing command (same action as the ribbon); tools not available yet are
// shown greyed out, as Pro greys tools that do not apply. "My Tools" keeps the user's picks.
class ModifyFeaturesPane : public QWidget {
    Q_OBJECT
public:
    using Category = QPair<QString, QList<QAction *>>;
    explicit ModifyFeaturesPane(const QList<Category> &categories, QWidget *parent = nullptr);
    void setCategories(const QList<Category> &categories); // commands are registered after the panes
    // Pro: a tool with options (Clip, ...) opens as a page in the pane: [<-]  [icon] Title.
    void showToolPage(const QString &title, const QIcon &icon, QWidget *page);
    void showToolList();
    QWidget *currentToolPage() const;

Q_SIGNALS:
    void toolPageClosed(QWidget *page);

private:
    void rebuild();
    void applyFilter();
    void showMenu(const QPoint &pos);

    QList<Category> m_categories;
    QLineEdit *m_search;
    QTabBar *m_tabs;
    QTreeWidget *m_tree;
    QStackedWidget *m_stack = nullptr;
    QWidget *m_listPage = nullptr, *m_toolPage = nullptr;
    QLabel *m_toolTitle = nullptr, *m_toolIcon = nullptr;
    QVBoxLayout *m_toolBody = nullptr;
    QWidget *m_current = nullptr;
};

} // namespace cartova
