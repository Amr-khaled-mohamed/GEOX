#include "ui/panes/CatalogPane.h"
#include "data/GdalEnv.h"
#include <gdal_priv.h>

#include "data/DatasetInspector.h"
#include "gdb/GdbManager.h"
#include "db/Credentials.h"
#include "db/Enterprise.h"
#include "ui/dialogs/DatabaseDialogs.h"
#include "ui/Theme.h"
#include "ui/dialogs/BackupDialogs.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QTableWidget>
#include <QMenu>
#include <optional>
#include <QMessageBox>
#include <QHash>
#include <QTimer>
#include <QInputDialog>
#include <QSet>

#include <algorithm>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

namespace cartova {

namespace {
enum Tab { ProjectTab = 0, ConnectionsTab = 1, FavoritesTab = 2 };
constexpr int kPathRole = Qt::UserRole + 1;   // file / folder / dataset path
constexpr int kKindRole = Qt::UserRole + 2;   // "folder", "dataset", "gdb", "layer", "placeholder"
constexpr int kLoadedRole = Qt::UserRole + 3; // children populated
constexpr int kConnRole = Qt::UserRole + 4;
constexpr int kItemRole = Qt::UserRole + 5;    // feature class / table / feature dataset name inside a .gdb   // database connection name ("dbconn", "dbschema", "dblayer")

// File extensions shown as GIS datasets in folders (sidecar files like .dbf/.shx are hidden).
const QStringList kDatasetExt{"shp", "gpkg", "geojson", "json", "kml", "kmz", "gml", "csv", "dxf", "dwg", "tab",
                              "mif", "tif", "tiff", "img", "jp2", "vrt", "asc", "dem", "ecw", "sid", "png",
                              "jpg", "jpeg", "nc", "hdf", "sqlite", "fgb", "parquet", "gpx", "osm", "pbf"};

QString iconFor(const QString &path, bool isDir)
{
    if (path.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        return QStringLiteral("database");
    if (isDir)
        return QStringLiteral("folder");
    static const QStringList raster{"tif", "tiff", "img", "jp2", "vrt", "asc", "dem", "ecw", "sid", "png", "jpg", "jpeg", "nc", "hdf"};
    return raster.contains(QFileInfo(path).suffix().toLower()) ? QStringLiteral("image") : QStringLiteral("layers");
}
} // namespace

// Accepts every row but lets the drag carry file URLs (drop onto the map adds the data).
class CatalogModel : public QStandardItemModel {
public:
    using QStandardItemModel::QStandardItemModel;
    // Files and .gdb folders travel as URLs (Explorer understands them too); geodatabase classes,
    // feature datasets and database layers travel as Cartova catalog items (see catalogdrag).
    QMimeData *mimeData(const QModelIndexList &indexes) const override
    {
        auto *mime = new QMimeData;
        QList<QUrl> urls;
        QJsonArray items;
        for (const QModelIndex &i : indexes) {
            const QString kind = i.data(kKindRole).toString();
            const QString path = i.data(kPathRole).toString();
            if (kind == QLatin1String("dataset") || kind == QLatin1String("gdb")) {
                urls << QUrl::fromLocalFile(path);
            } else if (kind == QLatin1String("gdbclass") || kind == QLatin1String("gdbtable")) {
                items.append(QJsonObject{{"kind", kind}, {"path", path}, {"name", i.data(kItemRole).toString()}});
            } else if (kind == QLatin1String("gdbfds")) { // a feature dataset: every class in it
                for (int r = 0; r < rowCount(i); ++r) {
                    const QModelIndex c = index(r, 0, i);
                    if (c.data(kKindRole).toString() == QLatin1String("gdbclass"))
                        items.append(QJsonObject{{"kind", "gdbclass"}, {"path", path}, {"name", c.data(kItemRole).toString()}});
                }
            } else if (kind == QLatin1String("dblayer")) {
                items.append(QJsonObject{{"kind", kind}, {"path", path}, {"conn", i.data(kConnRole).toString()}});
            } else if (kind == QLatin1String("dbschema")) {
                for (int r = 0; r < rowCount(i); ++r) {
                    const QModelIndex c = index(r, 0, i);
                    if (c.data(kKindRole).toString() == QLatin1String("dblayer"))
                        items.append(QJsonObject{{"kind", "dblayer"}, {"path", c.data(kPathRole).toString()},
                                                 {"conn", c.data(kConnRole).toString()}});
                }
            }
        }
        if (!urls.isEmpty())
            mime->setUrls(urls);
        if (!items.isEmpty())
            mime->setData(QStringLiteral("application/x-cartova-catalog"), QJsonDocument(items).toJson(QJsonDocument::Compact));
        return mime;
    }
    QStringList mimeTypes() const override
    {
        return {QStringLiteral("text/uri-list"), QStringLiteral("application/x-cartova-catalog")};
    }
    // Catalog → Catalog: dropping data on a File Geodatabase or one of its feature datasets copies it in.
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
    bool canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) const override
    {
        const QString kind = parent.data(kKindRole).toString();
        if (kind != QLatin1String("gdb") && kind != QLatin1String("gdbfds"))
            return false;
        if (data->hasFormat(QStringLiteral("application/x-cartova-catalog")))
            return true;
        for (const QUrl &u : data->urls())
            if (u.isLocalFile() && !u.toLocalFile().endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                return true;
        return false;
    }
    bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) override
    {
        if (!canDropMimeData(data, action, row, column, parent) || !onDrop)
            return false;
        onDrop(data, parent);
        return false; // the tree is refreshed by the copy itself; no rows are inserted here
    }
    std::function<void(const QMimeData *, const QModelIndex &)> onDrop;
};

CatalogPane::CatalogPane(QWidget *parent) : QWidget(parent)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 4, 8, 6);
    v->setSpacing(6);

    m_tabs = new QTabBar(this);
    m_tabs->setObjectName("PaneTabs");
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->addTab(tr("Project"));
    m_tabs->addTab(tr("Connections"));
    m_tabs->addTab(tr("Favorites"));
    v->addWidget(m_tabs);

    m_search = new QLineEdit(this);
    m_search->setClearButtonEnabled(true);
    v->addWidget(m_search);

    m_model = new CatalogModel(this);
    static_cast<CatalogModel *>(m_model)->onDrop = [this](const QMimeData *mime, const QModelIndex &target) {
        // Collect (source, layer) pairs now: the mime data dies with the drop.
        QList<QPair<QString, QString>> sources;
        for (const QJsonValue &v :
             QJsonDocument::fromJson(mime->data(QStringLiteral("application/x-cartova-catalog"))).array()) {
            const QJsonObject o = v.toObject();
            const QString kind = o.value("kind").toString();
            if (kind == QLatin1String("gdbclass") || kind == QLatin1String("gdbtable"))
                sources.append({o.value("path").toString(), o.value("name").toString()});
            else if (kind == QLatin1String("dblayer"))
                sources.append({o.value("path").toString(), QString()});
        }
        for (const QUrl &u : mime->urls())
            if (u.isLocalFile() && !u.toLocalFile().endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                sources.append({u.toLocalFile(), QString()});
        QPersistentModelIndex t(target);
        QTimer::singleShot(0, this, [this, sources, t] { copyIntoGeodatabase(sources, t); });
    };
    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setRecursiveFilteringEnabled(true);

    m_tree = new QTreeView(this);
    m_tree->setModel(m_proxy);
    m_tree->setHeaderHidden(true);
    m_tree->setMinimumHeight(140); // the project tree stays readable when the pane is short
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setDragEnabled(true);
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::CopyAction);
    m_tree->setDropIndicatorShown(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    v->addWidget(m_tree, 1);

    auto *addFolder = new QPushButton(Theme::icon("folder-plus"), tr("Add Folder Connection..."), this);
    v->addWidget(addFolder);
    auto *addDb = new QPushButton(Theme::icon("database"), tr("New Database Connection..."), this);
    v->addWidget(addDb);

    m_hint = new QLabel(this);
    m_hint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum); // never clipped
    m_hint->setObjectName("PaneHint");
    m_hint->setWordWrap(true);
    v->addWidget(m_hint);

    m_favorites = QSettings().value("catalog/favorites").toStringList();

    connect(m_tabs, &QTabBar::currentChanged, this, &CatalogPane::showTab);
    connect(m_search, &QLineEdit::textChanged, m_proxy, &QSortFilterProxyModel::setFilterFixedString);
    connect(addFolder, &QPushButton::clicked, this, &CatalogPane::addFolderConnection);
    connect(addDb, &QPushButton::clicked, this, &CatalogPane::newDatabaseConnection);
    connect(m_tree, &QTreeView::expanded, this, [this](const QModelIndex &idx) {
        populate(m_model->itemFromIndex(m_proxy->mapToSource(idx)));
    });
    connect(m_tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &idx) {
        const QString kind = idx.data(kKindRole).toString();
        if (kind == QLatin1String("dblayer"))
            Q_EMIT addDatabaseLayersRequested(idx.data(kConnRole).toString(), {idx.data(kPathRole).toString()});
        else if (kind == QLatin1String("gdbclass") || kind == QLatin1String("gdbtable"))
            Q_EMIT addLayersRequested(idx.data(kPathRole).toString(), {idx.data(kItemRole).toString()});
        else if (kind == QLatin1String("dataset") || kind == QLatin1String("gdb") || kind == QLatin1String("layer"))
            Q_EMIT addToMapRequested({idx.data(kPathRole).toString()});
        else if (kind == QLatin1String("projmap"))
            Q_EMIT openMapRequested(idx.data(kPathRole).toString());
    });
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &CatalogPane::showContextMenu);

    showTab(ProjectTab);
}

void CatalogPane::setProjectName(const QString &) { showTab(m_tabs->currentIndex()); }

void CatalogPane::setProjectContext(const QString &homeFolder, const QString &defaultGdb)
{
    m_homeFolder = homeFolder;
    m_defaultGdb = defaultGdb;
    showTab(m_tabs->currentIndex());
}
void CatalogPane::refreshIcons() { showTab(m_tabs->currentIndex()); }

void CatalogPane::setProjectConnections(const QStringList &folders, const QStringList &databases)
{
    m_folders = folders;
    m_projectDbs = databases;
    showTab(m_tabs->currentIndex());
}

void CatalogPane::setProjectMaps(const QStringList &names, const QString &active)
{
    m_maps = names;
    m_activeMap = active;
    if (m_tabs->currentIndex() == ProjectTab)
        showTab(ProjectTab);
}

void CatalogPane::addDatabaseToProject(const QString &name)
{
    if (!name.isEmpty() && !m_projectDbs.contains(name))
        setInProject(name, false, true);
}

void CatalogPane::addNewDatabasesToProject(const QStringList &before)
{
    for (const PgConnectionInfo &c : dbconnections::load())
        if (!before.contains(c.name))
            addDatabaseToProject(c.name);
}

// Pro: right-click Databases / Folders in the Project tab.
void CatalogPane::showProjectNodeMenu(bool databases, const QPoint &pos)
{
    QMenu menu(this);
    const QString home = m_homeFolder.isEmpty() ? QDir::homePath() : m_homeFolder;
    if (databases) {
        menu.addAction(Theme::icon("database"), tr("Add Database"), this, [this, home] {
            // A File Geodatabase is a folder: pick any file inside it (or the .gdb folder's files).
            const QString f = QFileDialog::getOpenFileName(
                this, tr("Add Database"), home,
                tr("Databases (*.gpkg *.sqlite *.geodatabase gdb timestamps *.gdbtable);;GeoPackage (*.gpkg);;Mobile geodatabase (*.geodatabase);;"
                   "File geodatabase: any file in the .gdb folder (gdb timestamps *.gdbtable)"));
            if (f.isEmpty())
                return;
            QString path = f;
            if (QFileInfo(f).absolutePath().endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                path = QFileInfo(f).absolutePath();
            setInProject(QDir::cleanPath(path), false, true);
        });
        menu.addAction(Theme::icon("square-plus"), tr("New File Geodatabase"), this, [this, home] {
            const QString f = QFileDialog::getSaveFileName(this, tr("New File Geodatabase"), QDir(home).filePath(tr("New File Geodatabase.gdb")),
                                                           tr("File geodatabase (*.gdb)"));
            if (f.isEmpty())
                return;
            QString path = f.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) ? f : f + QStringLiteral(".gdb");
            if (const QString e = gdb::createFileGdb(path); !e.isEmpty()) {
                QMessageBox::warning(this, tr("New File Geodatabase"), e);
                return;
            }
            setInProject(QDir::cleanPath(path), false, true);
        });
        QAction *mobile = menu.addAction(Theme::icon("square-plus"), tr("New Mobile Geodatabase"));
        mobile->setEnabled(false);
        mobile->setToolTip(tr("Creating Esri mobile geodatabases is not supported; use a File Geodatabase or a GeoPackage."));
        menu.addAction(Theme::icon("database"), tr("New Database Connection"), this, &CatalogPane::newDatabaseConnection);
        QAction *oledb = menu.addAction(Theme::icon("database"), tr("New OLE DB Connection"));
        oledb->setEnabled(false);
        menu.addAction(Theme::icon("square-plus"), tr("New GeoPackage"), this, [this, home] {
            QString f = QFileDialog::getSaveFileName(this, tr("New GeoPackage"), QDir(home).filePath(tr("New GeoPackage.gpkg")), tr("GeoPackage (*.gpkg)"));
            if (f.isEmpty())
                return;
            if (!f.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive))
                f += QStringLiteral(".gpkg");
            GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
            GDALDataset *ds = drv ? drv->Create(f.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr) : nullptr;
            if (!ds) {
                QMessageBox::warning(this, tr("New GeoPackage"), tr("Cannot create %1: %2").arg(f, gdal::lastErrorMessage()));
                return;
            }
            GDALClose(ds);
            setInProject(QDir::cleanPath(f), false, true);
        });
        menu.addSeparator();
        QAction *paste = menu.addAction(Theme::icon("clipboard"), tr("Paste"));
        paste->setShortcut(QKeySequence::Paste);
        paste->setEnabled(false);
    } else {
        menu.addAction(Theme::icon("folder-plus"), tr("Add Folder Connection"), this, &CatalogPane::addFolderConnection)
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    }
    menu.addSeparator();
    menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, [this] { showTab(m_tabs->currentIndex()); })->setShortcut(QKeySequence::Refresh);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

QStringList CatalogPane::allFolders() const { return QSettings().value("catalog/folders").toStringList(); }
void CatalogPane::saveAllFolders(const QStringList &l) const { QSettings().setValue("catalog/folders", l); }

void CatalogPane::setInProject(const QString &key, bool folder, bool add)
{
    QStringList &list = folder ? m_folders : m_projectDbs;
    if (add && !list.contains(key))
        list << key;
    if (!add)
        list.removeAll(key);
    if (folder)
        Q_EMIT foldersChanged(m_folders);
    else
        Q_EMIT databaseConnectionsChanged(m_projectDbs);
    showTab(m_tabs->currentIndex());
}

QStandardItem *CatalogPane::makeEntry(const QString &path) const
{
    const QFileInfo fi(path);
    const bool gdb = fi.isDir() && path.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive);
    auto *item = new QStandardItem(Theme::icon(iconFor(path, fi.isDir())), fi.fileName().isEmpty() ? path : fi.fileName());
    item->setData(path, kPathRole);
    item->setToolTip(QDir::toNativeSeparators(path));
    item->setDragEnabled(!fi.isDir() || gdb);
    if (fi.isDir()) {
        item->setData(gdb ? QStringLiteral("gdb") : QStringLiteral("folder"), kKindRole);
        auto *placeholder = new QStandardItem(tr("Loading..."));
        placeholder->setData(QStringLiteral("placeholder"), kKindRole);
        item->appendRow(placeholder); // makes the node expandable; filled on expand
    } else {
        item->setData(QStringLiteral("dataset"), kKindRole);
    }
    return item;
}

QStandardItem *CatalogPane::makeDbConnection(const QString &name) const
{
    auto *item = new QStandardItem(Theme::icon("database"), name);
    item->setData(QStringLiteral("dbconn"), kKindRole);
    item->setData(name, kConnRole);
    item->setData(name, kPathRole);
    item->setDragEnabled(false);
    for (const PgConnectionInfo &c : dbconnections::load())
        if (c.name == name)
            item->setToolTip(tr("PostgreSQL / PostGIS: %1@%2:%3/%4").arg(c.user, c.host).arg(c.port).arg(c.database));
    auto *placeholder = new QStandardItem(tr("Connecting..."));
    placeholder->setData(QStringLiteral("placeholder"), kKindRole);
    item->appendRow(placeholder); // expandable; connects on expand
    return item;
}

// Pro: an enterprise geodatabase shows feature datasets and feature classes. Here a PostgreSQL
// schema plays the feature dataset and each spatial table a feature class.
void CatalogPane::populateDatabase(QStandardItem *item)
{
    item->setData(true, kLoadedRole);
    item->removeRows(0, item->rowCount());
    const QString name = item->data(kConnRole).toString();
    PgConnectionInfo info;
    for (const PgConnectionInfo &c : dbconnections::load())
        if (c.name == name)
            info = c;
    QString err;
    auto db = dbconnections::connect(info, &err);
    if (!db) {
        item->appendRow(new QStandardItem(Theme::icon("circle-x"), tr("Cannot connect: %1").arg(err)));
        return;
    }
    if (enterprise::geodatabaseKind(*db) == QLatin1String("esri")) {
        // Esri enterprise geodatabase: feature datasets ▸ feature classes, named as in Pro.
        QMap<QString, QStandardItem *> datasets;
        const QList<enterprise::EsriItem> items = enterprise::esriFeatureClasses(*db);
        for (const enterprise::EsriItem &e : items) {
            QStandardItem *parent = item;
            if (!e.dataset.isEmpty()) {
                QStandardItem *&ds = datasets[e.dataset];
                if (!ds) {
                    ds = new QStandardItem(Theme::icon("folder"), e.dataset);
                    ds->setData(QStringLiteral("dbschema"), kKindRole);
                    ds->setData(name, kConnRole);
                    ds->setToolTip(tr("Feature dataset %1").arg(e.dataset));
                    item->appendRow(ds);
                }
                parent = ds;
            }
            auto *fc = new QStandardItem(Theme::icon("layers"), e.name);
            fc->setData(name, kConnRole);
            if (e.postgisGeometry) {
                fc->setData(QStringLiteral("dblayer"), kKindRole);
                fc->setData(dbconnections::gdalSource(info, e.schema, e.table), kPathRole);
                fc->setToolTip(tr("%1.%2 · view only (Esri geodatabase)").arg(e.schema, e.table));
            } else {
                fc->setData(QStringLiteral("dbinfo"), kKindRole);
                fc->setForeground(QBrush(QColor(140, 140, 140)));
                fc->setToolTip(tr("%1.%2 uses Esri ST_Geometry storage, which GEOX cannot draw yet. "
                                  "Geodatabases created with PostGIS geometry storage are supported.").arg(e.schema, e.table));
            }
            // Datasets first (Pro order): rows already sorted by dataset, root items at the end.
            if (parent == item)
                item->appendRow(fc);
            else
                parent->appendRow(fc);
        }
        if (items.isEmpty())
            item->appendRow(new QStandardItem(tr("(no feature classes visible to %1)").arg(info.user)));
        return;
    }
    QSet<QString> editable;
    for (const QVariantList &r : db->query(QStringLiteral(
             "SELECT n.nspname || '.' || t.relname FROM pg_trigger g JOIN pg_class t ON t.oid = g.tgrelid "
             "JOIN pg_namespace n ON n.oid = t.relnamespace WHERE g.tgname = 'cartova_track'")))
        editable << r.value(0).toString();
    QMap<QString, QStandardItem *> schemas;
    const QList<PgTableInfo> tables = db->spatialTables();
    for (const PgTableInfo &t : tables) {
        QStandardItem *&ds = schemas[t.schema];
        if (!ds) {
            ds = new QStandardItem(Theme::icon("folder"), t.schema);
            ds->setData(QStringLiteral("dbschema"), kKindRole);
            ds->setData(name, kConnRole);
            ds->setToolTip(tr("Dataset (schema) %1").arg(t.schema));
            item->appendRow(ds);
        }
        const QString full = t.schema + QLatin1Char('.') + t.table;
        auto *lyr = new QStandardItem(Theme::icon("layers"), t.table);
        lyr->setData(QStringLiteral("dblayer"), kKindRole);
        lyr->setData(name, kConnRole);
        lyr->setData(dbconnections::gdalSource(info, t.schema, t.table), kPathRole);
        lyr->setToolTip(tr("%1 · %2 · SRID %3 · %4")
                            .arg(full, t.geometryType)
                            .arg(t.srid)
                            .arg(editable.contains(full) ? tr("multi-user editing enabled")
                                                         : tr("read-only until an administrator enables editing")));
        ds->appendRow(lyr);
    }
    if (tables.isEmpty())
        item->appendRow(new QStandardItem(db->postgisVersion().isEmpty() ? tr("(PostGIS is not enabled in this database)")
                                                                         : tr("(no layers yet)")));
}

// Geodatabase management menus (CR2 P2). Returns false to fall through to the generic menu.
bool CatalogPane::showGeodatabaseMenu(const QModelIndex &idx, const QPoint &pos)
{
    const QString kind = idx.data(kKindRole).toString();
    const QString path = idx.data(kPathRole).toString();
    const QString name = idx.data(kItemRole).toString();
    QMenu menu(this);
    auto refresh = [this, idx] {
        QModelIndex g = idx;
        while (g.isValid() && g.data(kKindRole).toString() != QLatin1String("gdb") &&
               g.data(kKindRole).toString() != QLatin1String("folder"))
            g = g.parent();
        if (QStandardItem *it = m_model->itemFromIndex(m_proxy->mapToSource(g))) {
            it->setData(false, kLoadedRole);
            populate(it);
            m_tree->expand(g);
        }
    };
    if (kind == QLatin1String("folder")) {
        menu.addAction(Theme::icon("database"), tr("New File Geodatabase..."), this, [this, path, refresh] {
            bool ok = false;
            QString n = QInputDialog::getText(this, tr("New File Geodatabase"), tr("Name:"), QLineEdit::Normal,
                                              QStringLiteral("NewGeodatabase"), &ok).trimmed();
            if (!ok || n.isEmpty())
                return;
            if (!n.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
                n += QStringLiteral(".gdb");
            if (const QString e = gdb::createFileGdb(QDir(path).filePath(n)); !e.isEmpty())
                QMessageBox::warning(this, tr("New File Geodatabase"), e);
            refresh();
        });
        menu.addAction(Theme::icon("history"), tr("Restore Geodatabase..."), this, [this, path, refresh] {
            BackupDialog d(BackupDialog::Mode::GdbRestore, path, this);
            d.exec();
            refresh();
        });
        menu.addSeparator();
        menu.addAction(Theme::icon("copy"), tr("Copy Path"), this,
                       [path] { QApplication::clipboard()->setText(QDir::toNativeSeparators(path)); });
        menu.addAction(Theme::icon("folder-open"), tr("Show In File Explorer"), this,
                       [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
        if (m_favorites.contains(path))
            menu.addAction(Theme::icon("bookmark"), tr("Remove From Favorites"), this, [this, path] {
                m_favorites.removeAll(path);
                QSettings().setValue("catalog/favorites", m_favorites);
                showTab(m_tabs->currentIndex());
            });
        else
            menu.addAction(Theme::icon("bookmark"), tr("Add To Favorites"), this, [this, path] {
                m_favorites << path;
                QSettings().setValue("catalog/favorites", m_favorites);
            });
        if (m_folders.contains(path))
            menu.addAction(Theme::icon("circle-x"), tr("Remove From Project"), this, [this, path] { setInProject(path, true, false); });
        else if (allFolders().contains(path))
            menu.addAction(Theme::icon("square-plus"), tr("Add To Project"), this, [this, path] { setInProject(path, true, true); });
        if (m_tabs->currentIndex() == ConnectionsTab && allFolders().contains(path))
            menu.addAction(Theme::icon("trash-2"), tr("Delete Folder Connection (all projects)"), this, [this, path] {
                QStringList all = allFolders();
                all.removeAll(path);
                saveAllFolders(all);
                setInProject(path, true, false);
            });
        menu.addSeparator();
        menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, refresh);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return true;
    }
    if (kind == QLatin1String("gdb") || kind == QLatin1String("gdbfds")) {
        const QString fd = kind == QLatin1String("gdbfds") ? name : QString();
        menu.addAction(Theme::icon("layers"), tr("New Feature Class..."), this,
                       [this, path, fd, refresh] { Q_EMIT newFeatureClassRequested(path, fd); QTimer::singleShot(0, this, refresh); });
        if (kind == QLatin1String("gdb")) {
            menu.addAction(Theme::icon("folder"), tr("New Feature Dataset..."), this,
                           [this, path, refresh] { Q_EMIT newFeatureClassRequested(path, QStringLiteral("?")); QTimer::singleShot(0, this, refresh); });
            menu.addAction(Theme::icon("table"), tr("New Table..."), this, [this, path, refresh] {
                bool ok = false;
                const QString n = QInputDialog::getText(this, tr("New Table"), tr("Table name:"), QLineEdit::Normal, {}, &ok).trimmed();
                if (!ok || n.isEmpty())
                    return;
                if (const QString e = gdb::createTable(path, n, {}); !e.isEmpty())
                    QMessageBox::warning(this, tr("New Table"), e);
                refresh();
            });
            menu.addSeparator();
            menu.addAction(Theme::icon("list-checks"), tr("Domains..."), this, [this, path] { Q_EMIT domainsRequested(path); });
            menu.addAction(Theme::icon("save-all"), tr("Backup Geodatabase..."), this, [this, path] {
                BackupDialog d(BackupDialog::Mode::GdbBackup, path, this);
                d.exec();
            });
            menu.addAction(Theme::icon("history"), tr("Restore From Backup..."), this, [this, path] {
                BackupDialog d(BackupDialog::Mode::GdbRestore, QFileInfo(path).absolutePath(), this);
                d.exec();
            });
            menu.addAction(Theme::icon("history"), tr("Schedule Backup..."), this,
                           [this, path] { Q_EMIT scheduleBackupRequested(0, path); });
            menu.addAction(Theme::icon("save"), tr("Backup Now"), this, [this, path] {
                QString e;
                QApplication::setOverrideCursor(Qt::WaitCursor);
                const QString b = gdb::backupBeforeChange(path, &e);
                QApplication::restoreOverrideCursor();
                if (b.isEmpty())
                    QMessageBox::warning(this, tr("Backup"), e);
                else
                    QMessageBox::information(this, tr("Backup"), tr("Verified backup created:\n%1").arg(QDir::toNativeSeparators(b)));
            });
        }
        if (kind == QLatin1String("gdb") && m_projectDbs.contains(path)) {
            menu.addSeparator();
            menu.addAction(Theme::icon("circle-x"), tr("Remove From Project"), this, [this, path] { setInProject(path, false, false); });
        }
        menu.addSeparator();
        menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, refresh);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return true;
    }
    if (kind == QLatin1String("gdbclass") || kind == QLatin1String("gdbtable")) {
        menu.addAction(Theme::icon("layers"), tr("Add To Map"), this, [this, path, name] { Q_EMIT addLayersRequested(path, {name}); });
        menu.addSeparator();
        menu.addAction(Theme::icon("table"), tr("Fields..."), this, [this, path, name] { Q_EMIT fieldsRequested(path, name); });
        if (kind == QLatin1String("gdbclass"))
            menu.addAction(Theme::icon("folder"), tr("Move To Feature Dataset..."), this, [this, path, name, refresh] {
                const QString root = tr("(geodatabase root)");
                QStringList targets;
                QString current;
                for (const gdb::ItemInfo &i : gdb::contents(path)) {
                    if (i.kind == QLatin1String("FeatureDataset"))
                        targets << i.name;
                    if (i.name.compare(name, Qt::CaseInsensitive) == 0)
                        current = i.dataset;
                }
                targets.removeAll(current);
                if (!current.isEmpty())
                    targets.prepend(root);
                if (targets.isEmpty()) {
                    QMessageBox::information(this, tr("Move To Feature Dataset"),
                                             tr("There is no other feature dataset to move %1 to.").arg(name));
                    return;
                }
                bool ok = false;
                const QString to = QInputDialog::getItem(this, tr("Move To Feature Dataset"),
                                                         tr("Move %1 to:\n(a verified backup of the geodatabase is made first; the "
                                                            "class is projected to the dataset's coordinate system)").arg(name),
                                                         targets, 0, false, &ok);
                if (!ok)
                    return;
                QStringList log;
                QApplication::setOverrideCursor(Qt::WaitCursor);
                const bool done = gdb::moveToFeatureDataset(path, name, to == root ? QString() : to, &log);
                QApplication::restoreOverrideCursor();
                if (done)
                    QMessageBox::information(this, tr("Move To Feature Dataset"), log.join(QLatin1Char('\n')));
                else
                    QMessageBox::warning(this, tr("Move To Feature Dataset"), log.join(QLatin1Char('\n')));
                refresh();
            });
        menu.addAction(Theme::icon("pencil"), tr("Rename..."), this, [this, path, name, refresh] {
            bool ok = false;
            const QString n = QInputDialog::getText(this, tr("Rename"), tr("New name:"), QLineEdit::Normal, name, &ok).trimmed();
            if (!ok || n.isEmpty() || n == name)
                return;
            if (const QString e = gdb::renameLayer(path, name, n); !e.isEmpty())
                QMessageBox::warning(this, tr("Rename"), e);
            refresh();
        });
        menu.addAction(Theme::icon("trash-2"), tr("Delete..."), this, [this, path, name, refresh] {
            if (QMessageBox::warning(this, tr("Delete"),
                                     tr("Delete %1 and all its records from the geodatabase?\n\nA verified backup of the "
                                        "geodatabase is made first.").arg(name),
                                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            QString e;
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const QString b = gdb::backupBeforeChange(path, &e);
            QApplication::restoreOverrideCursor();
            if (b.isEmpty()) {
                QMessageBox::warning(this, tr("Delete"), tr("Not deleted: the backup failed.\n%1").arg(e));
                return;
            }
            if (const QString de = gdb::deleteLayer(path, name); !de.isEmpty())
                QMessageBox::warning(this, tr("Delete"), de);
            else
                QMessageBox::information(this, tr("Delete"), tr("%1 deleted. Backup: %2").arg(name, QDir::toNativeSeparators(b)));
            refresh();
        });
        menu.addSeparator();
        menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, refresh);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return true;
    }
    return false;
}

// Catalog → Catalog copy (Pro: drag a class onto a geodatabase / feature dataset). Shows the
// options (output names) first; every copy is verified by record count.
void CatalogPane::copyIntoGeodatabase(const QList<QPair<QString, QString>> &sources, const QPersistentModelIndex &target)
{
    if (!target.isValid() || sources.isEmpty())
        return;
    const QString kind = target.data(kKindRole).toString();
    const QString gdbPath = target.data(kPathRole).toString();
    const QString fds = kind == QLatin1String("gdbfds") ? target.data(kItemRole).toString() : QString();
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Copy To Geodatabase"));
    auto *v = new QVBoxLayout(&dlg);
    v->addWidget(new QLabel(tr("Copy into %1%2").arg(QDir::toNativeSeparators(gdbPath), fds.isEmpty() ? QString() : QStringLiteral(" ▸ ") + fds), &dlg));
    auto *table = new QTableWidget(sources.size(), 2, &dlg);
    table->setHorizontalHeaderLabels({tr("Input"), tr("Output name")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    QSet<QString> taken;
    for (int r = 0; r < sources.size(); ++r) {
        const auto &[src, layer] = sources[r];
        QString shown = layer;
        if (shown.isEmpty()) {
            if (src.startsWith(QLatin1String("PG:"))) {
                const int t = src.indexOf(QLatin1String("tables="));
                shown = t >= 0 ? src.mid(t + 7).section(QLatin1Char(' '), 0, 0).section(QLatin1Char('.'), -1) : QStringLiteral("layer");
            } else {
                shown = QFileInfo(src).completeBaseName();
            }
        }
        QString name = gdb::uniqueName(gdbPath, shown);
        for (int k = 1; taken.contains(name.toLower()); ++k)
            name = gdb::uniqueName(gdbPath, shown + QStringLiteral("_%1").arg(k));
        taken.insert(name.toLower());
        auto *in = new QTableWidgetItem(shown);
        in->setFlags(Qt::ItemIsEnabled);
        in->setToolTip(src.startsWith(QLatin1String("PG:")) ? shown : QDir::toNativeSeparators(src));
        table->setItem(r, 0, in);
        table->setItem(r, 1, new QTableWidgetItem(name));
    }
    table->resizeColumnToContents(0);
    v->addWidget(table, 1);
    auto *note = new QLabel(tr("Field domains are copied with their fields. Subtypes and attribute rules of File "
                               "Geodatabase classes are not copied. Nothing existing is overwritten."), &dlg);
    note->setWordWrap(true);
    note->setObjectName("PaneHint");
    v->addWidget(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Copy"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    dlg.resize(560, 320);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QStringList log;
    int ok = 0;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (int r = 0; r < sources.size(); ++r)
        ok += gdb::copyLayer(sources[r].first, sources[r].second, gdbPath, fds, table->item(r, 1)->text().trimmed(), &log) ? 1 : 0;
    QApplication::restoreOverrideCursor();
    QMessageBox box(ok == sources.size() ? QMessageBox::Information : QMessageBox::Warning, tr("Copy To Geodatabase"),
                    tr("%1 of %2 copied and verified.").arg(ok).arg(sources.size()), QMessageBox::Ok, this);
    box.setDetailedText(log.join(QLatin1Char('\n')));
    box.exec();
    // Refresh the geodatabase node.
    QModelIndex g = target;
    while (g.isValid() && g.data(kKindRole).toString() != QLatin1String("gdb"))
        g = g.parent();
    if (QStandardItem *it = m_model->itemFromIndex(g)) {
        it->setData(false, kLoadedRole);
        populate(it);
        m_tree->expand(m_proxy->mapFromSource(g));
    }
}

void CatalogPane::newDatabaseConnection()
{
    QStringList before;
    for (const PgConnectionInfo &c : dbconnections::load())
        before << c.name;
    DatabaseConnectionDialog d(this);
    if (d.exec() != QDialog::Accepted)
        return;
    // The connection belongs to this project, also when one with the same name already existed
    // on this computer (it was replaced): before 0.16.2 it was saved but not shown.
    for (const PgConnectionInfo &c : dbconnections::load())
        if (!before.contains(c.name))
            setInProject(c.name, false, true);
    if (!d.info().name.isEmpty())
        setInProject(d.info().name, false, true);
    if (m_tabs->currentIndex() == FavoritesTab)
        m_tabs->setCurrentIndex(ProjectTab);
    showTab(m_tabs->currentIndex());
}

void CatalogPane::showDatabaseMenu(const QModelIndex &idx, const QPoint &pos)
{
    const QString kind = idx.data(kKindRole).toString();
    const QString conn = idx.data(kConnRole).toString();
    QMenu menu(this);
    if (kind == QLatin1String("dblayer") || kind == QLatin1String("dbschema")) {
        QStringList sources;
        for (const QModelIndex &s : m_tree->selectionModel()->selectedRows())
            if (s.data(kKindRole).toString() == QLatin1String("dblayer"))
                sources << s.data(kPathRole).toString();
        if (kind == QLatin1String("dbschema")) // a dataset: all of its layers
            for (int r = 0; r < m_proxy->rowCount(idx); ++r)
                sources << m_proxy->index(r, 0, idx).data(kPathRole).toString();
        if (sources.isEmpty())
            sources << idx.data(kPathRole).toString();
        sources.removeDuplicates();
        menu.addAction(Theme::icon("layers"), tr("Add To Map"), this,
                       [this, conn, sources] { Q_EMIT addDatabaseLayersRequested(conn, sources); });
    }
    menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, [this, idx] {
        QModelIndex top = idx;
        while (top.isValid() && top.data(kKindRole).toString() != QLatin1String("dbconn"))
            top = top.parent();
        if (QStandardItem *it = m_model->itemFromIndex(m_proxy->mapToSource(top))) {
            populateDatabase(it);
            m_tree->expand(top);
        }
    });
    if (kind == QLatin1String("dbconn")) {
        menu.addAction(Theme::icon("file-input"), tr("Import Data..."), this, [this, conn] { Q_EMIT importRequested(conn); });
        auto infoOf = [conn]() -> std::optional<PgConnectionInfo> {
            for (const PgConnectionInfo &i : dbconnections::load())
                if (i.name == conn)
                    return i;
            return std::nullopt;
        };
        menu.addSeparator();
        menu.addAction(Theme::icon("save-all"), tr("Backup Database..."), this, [this, infoOf] {
            if (const auto i = infoOf()) {
                BackupDialog d(BackupDialog::Mode::DbBackup, *i, this);
                d.exec();
            }
        });
        menu.addAction(Theme::icon("history"), tr("Restore Database..."), this, [this, infoOf] {
            if (const auto i = infoOf()) {
                BackupDialog d(BackupDialog::Mode::DbRestore, *i, this);
                d.exec();
            }
        });
        menu.addAction(Theme::icon("history"), tr("Schedule Backup..."), this, [this, infoOf] {
            if (const auto i = infoOf())
                Q_EMIT scheduleBackupRequested(2, i->name);
        });
        menu.addSeparator();
        menu.addAction(Theme::icon("database"), tr("New Database Connection..."), this, &CatalogPane::newDatabaseConnection);
        if (m_projectDbs.contains(conn))
            menu.addAction(Theme::icon("circle-x"), tr("Remove From Project"), this, [this, conn] { setInProject(conn, false, false); });
        else
            menu.addAction(Theme::icon("square-plus"), tr("Add To Project"), this, [this, conn] { setInProject(conn, false, true); });
        if (m_tabs->currentIndex() == ConnectionsTab)
        menu.addAction(Theme::icon("trash-2"), tr("Delete Connection (all projects)"), this, [this, conn] {
            QList<PgConnectionInfo> list = dbconnections::load();
            list.erase(std::remove_if(list.begin(), list.end(), [&](const PgConnectionInfo &x) { return x.name == conn; }),
                       list.end());
            dbconnections::save(list);
            credentials::remove(conn);
            m_projectDbs.removeAll(conn);
            Q_EMIT databaseConnectionsChanged(m_projectDbs);
            showTab(m_tabs->currentIndex());
        });
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void CatalogPane::populate(QStandardItem *item)
{
    if (!item || item->data(kLoadedRole).toBool())
        return;
    if (item->data(kKindRole).toString() == QLatin1String("dbconn")) {
        populateDatabase(item);
        return;
    }
    const QString path = item->data(kPathRole).toString();
    const QString kind = item->data(kKindRole).toString();
    // Only folders and geodatabases are browsed; group nodes (Maps, Folders...) have no path.
    if (path.isEmpty() || (kind != QLatin1String("folder") && kind != QLatin1String("gdb")))
        return;
    item->setData(true, kLoadedRole);
    item->removeRows(0, item->rowCount());

    if (kind == QLatin1String("gdb")) {
        // File Geodatabase, as in Pro: feature datasets with their classes, then root classes and tables.
        QString err;
        const QVector<gdb::ItemInfo> items = gdb::contents(path, &err);
        QHash<QString, QStandardItem *> fds;
        for (const gdb::ItemInfo &d : items)
            if (d.kind == QLatin1String("FeatureDataset")) {
                auto *fd = new QStandardItem(Theme::icon("folder"), d.name);
                fd->setData(QStringLiteral("gdbfds"), kKindRole);
                fd->setData(path, kPathRole);
                fd->setData(d.name, kItemRole);
                fd->setToolTip(tr("Feature dataset %1").arg(d.name));
                item->appendRow(fd);
                fds.insert(d.name.toLower(), fd);
            }
        for (const gdb::ItemInfo &d : items) {
            if (d.kind == QLatin1String("FeatureDataset"))
                continue;
            const bool table = d.kind == QLatin1String("Table");
            auto *child = new QStandardItem(Theme::icon(table ? "table" : "layers"), d.name);
            child->setData(table ? QStringLiteral("gdbtable") : QStringLiteral("gdbclass"), kKindRole);
            child->setData(path, kPathRole);
            child->setData(d.name, kItemRole);
            child->setToolTip(table ? tr("Table · %1 records").arg(d.count)
                                    : tr("%1 · %2 features · %3").arg(d.geometry).arg(d.count).arg(d.crs));
            QStandardItem *parent = fds.value(d.dataset.toLower(), item);
            parent->appendRow(child);
        }
        if (items.isEmpty())
            item->appendRow(new QStandardItem(err.isEmpty() ? tr("(empty)") : err));
        return;
    }
    QDir dir(path);
    const QFileInfoList entries =
        dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &fi : entries) {
        if (fi.isDir() || kDatasetExt.contains(fi.suffix().toLower()))
            item->appendRow(makeEntry(fi.absoluteFilePath()));
    }
}

void CatalogPane::showTab(int index)
{
    m_model->clear();
    m_search->clear();
    switch (index) {
    case ProjectTab: {
        auto *maps = new QStandardItem(Theme::icon("map"), tr("Maps"));
        maps->setData(QStringLiteral("projmaps"), kKindRole);
        for (const QString &n : std::as_const(m_maps)) {
            auto *m = new QStandardItem(Theme::icon("map"), n);
            m->setData(QStringLiteral("projmap"), kKindRole);
            m->setData(n, kPathRole);
            m->setDragEnabled(false);
            if (n == m_activeMap) {
                QFont f = m->font();
                f.setBold(true);
                m->setFont(f);
                m->setToolTip(tr("%1 (open)").arg(n));
            } else {
                m->setToolTip(tr("Double-click to open %1").arg(n));
            }
            maps->appendRow(m);
        }
        m_model->appendRow(maps);
        auto *folders = new QStandardItem(Theme::icon("folder"), tr("Folders"));
        folders->setData(QStringLiteral("projfolders"), kKindRole);
        if (!m_homeFolder.isEmpty() && QFileInfo::exists(m_homeFolder)) {
            QStandardItem *home = makeEntry(m_homeFolder);
            home->setToolTip(tr("Project home folder: %1").arg(QDir::toNativeSeparators(m_homeFolder)));
            folders->appendRow(home);
        }
        for (const QString &f : std::as_const(m_folders))
            if (f.compare(m_homeFolder, Qt::CaseInsensitive) != 0)
                folders->appendRow(makeEntry(f));
        m_model->appendRow(folders);
        auto *dbs = new QStandardItem(Theme::icon("database"), tr("Databases"));
        dbs->setData(QStringLiteral("projdatabases"), kKindRole);
        if (!m_defaultGdb.isEmpty() && QFileInfo::exists(m_defaultGdb)) {
            QStandardItem *g = makeEntry(m_defaultGdb);
            g->setText(g->text() + tr(" (default)"));
            g->setToolTip(tr("Default geodatabase of the project: %1").arg(QDir::toNativeSeparators(m_defaultGdb)));
            dbs->appendRow(g);
        }
        for (const PgConnectionInfo &c : dbconnections::load())
            if (m_projectDbs.contains(c.name))
                dbs->appendRow(makeDbConnection(c.name));
        // File databases added to the project (Add Database / New File Geodatabase / New GeoPackage).
        for (const QString &d : std::as_const(m_projectDbs))
            if ((d.contains(QLatin1Char('/')) || d.contains(QLatin1Char('\\'))) && QFileInfo::exists(d) &&
                d.compare(m_defaultGdb, Qt::CaseInsensitive) != 0)
                dbs->appendRow(makeEntry(d));
        m_model->appendRow(dbs);
        m_search->setPlaceholderText(tr("Search Project"));
        m_hint->setText(tr("Double-click or drag a dataset onto the map to add it. Expand a database to see its "
                           "datasets (schemas) and layers."));
        m_tree->expandToDepth(0);
        break;
    }
    case ConnectionsTab: {
        // Every connection saved on this computer (Pro: Catalog ▸ Connections / Favorites);
        // right-click ▸ Add To Project puts one in the current project.
        const QStringList folders = allFolders();
        for (const PgConnectionInfo &c : dbconnections::load())
            m_model->appendRow(makeDbConnection(c.name));
        for (const QString &f : folders)
            m_model->appendRow(makeEntry(f));
        m_search->setPlaceholderText(tr("Search Connections"));
        m_hint->setText(folders.isEmpty() && dbconnections::load().isEmpty()
                            ? tr("No connections yet. Click Add Folder Connection or New Database Connection.")
                            : tr("All connections saved on this computer. Right-click ▸ Add To Project to use one in this project."));
        break;
    }
    case FavoritesTab:
        for (const QString &f : std::as_const(m_favorites))
            m_model->appendRow(makeEntry(f));
        m_search->setPlaceholderText(tr("Search Favorites"));
        m_hint->setText(m_favorites.isEmpty() ? tr("Right-click a folder or dataset ▸ Add To Favorites.") : QString());
        break;
    }
}

void CatalogPane::addFolderConnection()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Add Folder Connection"),
                                                          QSettings().value("data/lastDir").toString());
    if (dir.isEmpty())
        return;
    QStringList all = allFolders();
    if (!all.contains(dir))
        saveAllFolders(all << dir);
    setInProject(dir, true, true);
    showTab(m_tabs->currentIndex() == FavoritesTab ? ProjectTab : m_tabs->currentIndex());
}

void CatalogPane::showContextMenu(const QPoint &pos)
{
    const QModelIndex idx = m_tree->indexAt(pos);
    if (!idx.isValid())
        return;
    const QString path = idx.data(kPathRole).toString();
    const QString kind = idx.data(kKindRole).toString();
    if (kind == QLatin1String("projdatabases") || kind == QLatin1String("projfolders")) {
        showProjectNodeMenu(kind == QLatin1String("projdatabases"), pos);
        return;
    }
    if (kind.startsWith(QLatin1String("db"))) {
        showDatabaseMenu(idx, pos);
        return;
    }
    if (kind == QLatin1String("gdb") || kind.startsWith(QLatin1String("gdb")) || kind == QLatin1String("folder")) {
        if (showGeodatabaseMenu(idx, pos))
            return;
    }
    if (kind == QLatin1String("projmaps") || kind == QLatin1String("projmap")) {
        QMenu menu(this);
        if (kind == QLatin1String("projmap"))
            menu.addAction(Theme::icon("map"), tr("Open"), this, [this, path] { Q_EMIT openMapRequested(path); });
        menu.addAction(Theme::icon("square-plus"), tr("New Map"), this, &CatalogPane::newMapRequested);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    if (path.isEmpty())
        return;
    QMenu menu(this);
    if (kind == QLatin1String("folder")) {
        // Pro: right-click a folder > New > Database Connection.
        menu.addAction(Theme::icon("database"), tr("New Database Connection..."), this, &CatalogPane::newDatabaseConnection);
        menu.addSeparator();
    }
    if (kind == QLatin1String("dataset") || kind == QLatin1String("gdb") || kind == QLatin1String("layer")) {
        QStringList paths;
        for (const QModelIndex &s : m_tree->selectionModel()->selectedRows())
            if (!s.data(kPathRole).toString().isEmpty())
                paths << s.data(kPathRole).toString();
        if (paths.isEmpty())
            paths << path;
        paths.removeDuplicates();
        menu.addAction(Theme::icon("layers"), tr("Add To Map"), this, [this, paths] { Q_EMIT addToMapRequested(paths); });
    }
    menu.addAction(Theme::icon("copy"), tr("Copy Path"), this,
                   [path] { QApplication::clipboard()->setText(QDir::toNativeSeparators(path)); });
    menu.addAction(Theme::icon("folder-open"), tr("Show In File Explorer"), this, [path] {
        const QFileInfo fi(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(fi.isDir() ? path : fi.absolutePath()));
    });
    if (kind == QLatin1String("folder") || kind == QLatin1String("gdb")) {
        menu.addAction(Theme::icon("refresh-cw"), tr("Refresh"), this, [this, idx] {
            QStandardItem *it = m_model->itemFromIndex(m_proxy->mapToSource(idx));
            it->setData(false, kLoadedRole);
            populate(it);
        });
    }
    menu.addSeparator();
    if (m_favorites.contains(path)) {
        menu.addAction(Theme::icon("bookmark"), tr("Remove From Favorites"), this, [this, path] {
            m_favorites.removeAll(path);
            QSettings().setValue("catalog/favorites", m_favorites);
            showTab(m_tabs->currentIndex());
        });
    } else {
        menu.addAction(Theme::icon("bookmark"), tr("Add To Favorites"), this, [this, path] {
            m_favorites << path;
            QSettings().setValue("catalog/favorites", m_favorites);
        });
    }
    if (m_folders.contains(path))
        menu.addAction(Theme::icon("circle-x"), tr("Remove From Project"), this, [this, path] { setInProject(path, true, false); });
    else if (allFolders().contains(path))
        menu.addAction(Theme::icon("square-plus"), tr("Add To Project"), this, [this, path] { setInProject(path, true, true); });
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

} // namespace cartova
