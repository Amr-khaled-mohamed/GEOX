#pragma once

#include <QStringList>
#include <QPersistentModelIndex>
#include <QWidget>

class QLabel;
class QLineEdit;
class QModelIndex;
class QSortFilterProxyModel;
class QStandardItem;
class QStandardItemModel;
class QTabBar;
class QTreeView;

namespace cartova {

// Catalog pane (Pro): Project / Connections / Favorites.
// Folder connections browse GIS data on disk: File Geodatabases (expandable to their feature
// classes and rasters), Shapefiles, GeoPackages, rasters, CAD, KML, CSV... Items can be added to
// the map by double-click, drag & drop onto the map, or the context menu.
class CatalogPane : public QWidget {
    Q_OBJECT
public:
    explicit CatalogPane(QWidget *parent = nullptr);

    void setProjectName(const QString &name);
    // The project's home folder and default geodatabase (Pro: Folders / Databases of the project).
    void setProjectContext(const QString &homeFolder, const QString &defaultGdb);
    void refreshIcons();
    // The project's own folder and database connections (Project tab). The Connections tab shows
    // every connection saved on this computer, with "Add To Project".
    QStringList folderConnections() const { return m_folders; }
    QStringList databaseConnections() const { return m_projectDbs; }
    void setProjectConnections(const QStringList &folders, const QStringList &databases);
    void addDatabaseToProject(const QString &name);
    void setProjectMaps(const QStringList &names, const QString &active);
    void addNewDatabasesToProject(const QStringList &before); // connections created since `before`
    void addFolderConnection();

Q_SIGNALS:
    void addToMapRequested(const QStringList &paths);
    // PostGIS layers of a saved database connection (GDAL "PG:" sources, no password inside).
    void addDatabaseLayersRequested(const QString &connectionName, const QStringList &sources);
    void importRequested(const QString &connectionName);
    // File Geodatabase items (CR2 P2)
    void addLayersRequested(const QString &source, const QStringList &layers);
    void newFeatureClassRequested(const QString &gdbPath, const QString &featureDataset); // "?" = ask for a new dataset
    void fieldsRequested(const QString &gdbPath, const QString &layer);
    void domainsRequested(const QString &gdbPath);
    // Project > Backups with a new job for this geodatabase (kind: BackupScheduler::Kind).
    void scheduleBackupRequested(int kind, const QString &source);
    void openMapRequested(const QString &name);
    void newMapRequested();
    void foldersChanged(const QStringList &folders);              // project folder connections
    void databaseConnectionsChanged(const QStringList &names);     // project database connections

private:
    void showTab(int index);
    void populate(QStandardItem *item);
    void showContextMenu(const QPoint &pos);
    QStandardItem *makeEntry(const QString &path) const;
    QStandardItem *makeDbConnection(const QString &name) const;
    void populateDatabase(QStandardItem *item);
    void newDatabaseConnection();
    void showDatabaseMenu(const QModelIndex &idx, const QPoint &pos);
    bool showGeodatabaseMenu(const QModelIndex &idx, const QPoint &pos);

    QTabBar *m_tabs;
    QLineEdit *m_search;
    QTreeView *m_tree;
    void copyIntoGeodatabase(const QList<QPair<QString, QString>> &sources, const QPersistentModelIndex &target);
    QStandardItemModel *m_model;
    QSortFilterProxyModel *m_proxy;
    QLabel *m_hint;
    QStringList m_folders;    // this project's folder connections
    QStringList m_projectDbs; // this project's database connections (names)
    QStringList m_maps{QStringLiteral("Map")};
    QString m_activeMap = QStringLiteral("Map");
    QStringList allFolders() const;
    void saveAllFolders(const QStringList &l) const;
    void setInProject(const QString &path, bool folder, bool add);
    void showProjectNodeMenu(bool databases, const QPoint &pos);
    QString m_homeFolder, m_defaultGdb;
    QStringList m_favorites;
};

} // namespace cartova
