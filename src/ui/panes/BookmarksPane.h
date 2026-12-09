#pragma once

#include "core/Bookmarks.h"

#include <QDialog>
#include <QWidget>
#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QToolButton;
class QLineEdit;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace cartova {

class EmptyState;

// The current map view, as a bookmark captures it.
struct MapView3 {
    QString mapName, projectName, crs;
    QRectF extent;
    double scale = 0, rotation = 0;
};

// Bookmarks pane (Pro: Map ▸ Bookmarks ▸ Manage Bookmarks): bookmarks of the project grouped by map,
// search, click to go there, New / Update / Rename / Delete / Properties, Import / Export
// (.geobookmarks files that other GEOX users can import).
class BookmarksPane : public QWidget {
    Q_OBJECT
public:
    BookmarksPane(BookmarkStore *store, std::function<MapView3()> currentView,
                  std::function<void(const Bookmark &)> navigate, QWidget *parent = nullptr);

    void refresh();
    void createBookmark();                      // New Bookmark (current view)
    void importBookmarks(const QString &file = {}); // file chooser when empty
    void exportBookmarks(const QStringList &ids = {});
    void refreshTheme();

Q_SIGNALS:
    void message(const QString &text, bool ok);

private:
    QStringList selectedIds() const;
    void showMenu(const QPoint &pos);
    void rename(const QString &id);
    void update(const QString &id);
    void remove(const QStringList &ids);
    void properties(const QString &id);

    BookmarkStore *m_store;
    std::function<MapView3()> m_view;
    std::function<void(const Bookmark &)> m_navigate;
    QLineEdit *m_search;
    QTreeWidget *m_tree;
    QStackedWidget *m_body;
    EmptyState *m_empty;
    QLabel *m_count;
    QList<QPair<QToolButton *, QString>> m_buttons;
};

// Export Bookmarks: choose the bookmarks (count shown), the file name and place.
class ExportBookmarksDialog : public QDialog {
    Q_OBJECT
public:
    ExportBookmarksDialog(const QVector<Bookmark> &all, const QStringList &preselected, const QString &suggestedFile,
                          QWidget *parent = nullptr);
    QVector<Bookmark> chosen() const;
    QString file() const;

private:
    void updateCount();
    QVector<Bookmark> m_all;
    QTreeWidget *m_list;
    QLineEdit *m_file;
    QLabel *m_countLabel;
    QPushButton *m_ok;
};

// Import Bookmarks: preview of the file, choose bookmarks, destination map and what to do with
// names that already exist (keep existing / import renamed / replace / skip).
class ImportBookmarksDialog : public QDialog {
    Q_OBJECT
public:
    ImportBookmarksDialog(const bookmarkio::ReadResult &file, const BookmarkStore &store, const QStringList &maps,
                          const QString &fileName, QWidget *parent = nullptr);
    QVector<bookmarkio::ImportItem> chosen() const;
    QString destinationMap() const;

private:
    void refreshConflicts();
    bookmarkio::ReadResult m_file;
    const BookmarkStore &m_store;
    QTreeWidget *m_list;
    QComboBox *m_map;
    QLabel *m_countLabel;
};

} // namespace cartova
