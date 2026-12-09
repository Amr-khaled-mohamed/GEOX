#pragma once

#include "data/DatasetInspector.h"
#include "map/MapLayer.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QMainWindow>
#include <QPointer>
#include <QToolButton>
#include <atomic>
#include <functional>
#include <memory>

class QDockWidget;
class QDragEnterEvent;
class QDropEvent;
class QJsonArray;
class QLabel;
class QTimer;
class QToolButton;
class QUndoStack;

class QMimeData;

namespace cartova {

namespace review {
struct Finding;
}

class BackupScheduler;
class CatalogPane;
class CommandRegistry;
class CommandSearch;
class AttributeTablePane;
class AttributesPane;
class CreateFeaturesPane;
class EditSession;
class EditListener;
class Sketch;
class SnapEngine;
class Tracer;
class VectorLayer;
class VertexEditor;
class ContentsPane;
class GeoprocessingPane;
class GeoreferencePane;
class IdentifyPane;
class MapDocument;
class SymbologyPane;
class MapView;
class Project;
class Ribbon;
class RibbonPage;
class RibbonGroup;
struct PluginInfo;
struct PluginCommand;
class PluginHostImpl;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    int totalSelectedForTest() const; // --select-shape check
    void setLayerSelectableForTest(const QString &layerName, bool on);
    ~MainWindow() override; // out of line: owns incomplete types (Tracer)

    // Add datasets (all their layers when promptForLayers is false; used by --add on the command line).
    void addPaths(const QStringList &paths, bool promptForLayers = true, const QStringList &onlyLayers = {});
    int pendingLoads() const { return m_pendingLoads; }
    void setBasemapById(const QString &id) { setBasemap(id); }
    // Screenshots: a polygon sketch in progress around the map centre (shows the construction toolbar).
    void demoSketch();
    QString currentBasemapId() const;
    void addDefaultBasemap();
    bool applyProSymbol(const QString &layerName, const QString &symbolName); // screenshots / tests
    void restoreLayerStyle(const std::shared_ptr<VectorLayer> &vl, const QJsonObject &style);
    // Tests the drawing tools through the real UI (template click, mouse clicks on the map,
    // double-click to finish, Save). Returns a report; `ok` tells whether everything worked.
    QString runDrawTest(bool *ok);
    // "Opening project" screen until the layers and first basemap tiles are loaded.
    void beginLoadingGate(const QString &title);
    void demoBookmarks(); // screenshots: a few bookmarks in two maps, one imported
    QWidget *demoBookmarkDialog(const QString &kind); // screenshots: "export" or "import" dialog (shown)
    bool triggerCommand(const QString &id); // screenshots / automation
    void selectFirstFeatures(const QString &layer, int count); // screenshots
    void changeMapCrsById(const QString &id) { changeMapCrs(id); }
    bool labelLayerByName(const QString &layerName, const QString &field);
    void openAttributeTableByName(const QString &layerName); // --table (documentation captures)
    void groupLayersByName(const QString &group, const QStringList &layers); // --group
    void setRibbonTab(int index);
    void openProjectFile(const QString &path); // double-clicked .cartova file
    // Pro start page / backstage. At startup returns false when the user chose Exit.
    bool showStartPage(bool startup, int page = 0);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;

private:
    void registerCommands();
    void buildTopBar();
    void buildRibbon();
    void buildPanes();
    void buildStatusBar();
    void buildConstructionToolbar();
    void restoreLayout();

    // command handlers
    void newProject();
    void openProject();
    bool saveProject();
    bool saveProjectAs();
    bool maybeSave();
    void goToXY();
    void setTheme(bool dark);
    void setRightToLeft(bool rtl);
    void resetPanes();
    void showAbout();
    void showShortcuts();

    void updateTitle();
    void applyProjectToMap();
    void createProjectAt(const QString &projectFile, const QString &folder, const QString &name, bool catalog);

    // Coordinate systems
    void applyMapCrs(const QString &crsId, const QRectF &extent);
    void chooseMapCrs();
    void changeMapCrs(const QString &newCrs);
    void zoomToFullExtent();
    void showDock(QDockWidget *dock);
    void onLayerCommand(const QString &command, int index);
    void openAttributeTable(int index);
    void populateModifyPane();
    void importSymbology(int index);
    bool addDroppedData(const QMimeData *mime);
    void selectOnMap(const QRectF &rect, Qt::KeyboardModifiers mods);
    void selectOnMapShape(const QVector<QPointF> &shape, bool area, Qt::KeyboardModifiers mods);
    // Pro's feature menu in selection lists: Flash, Zoom To, Pan To, Only Select This, Unselect.
    void showFeatureMenu(const QPoint &globalPos, const std::shared_ptr<VectorLayer> &layer, qint64 fid);
    void flashFeature(const std::shared_ptr<VectorLayer> &layer, int index);
    // Pro's selection chip: a click on overlapping features offers a list to pick one.
    void showSelectionChip(const QVector<QPair<std::shared_ptr<VectorLayer>, int>> &hits);
    QPointer<QToolButton> m_selectionChip;
    void clearAllSelections();
    void zoomToSelection();
    void showMapContextMenu(const QPoint &globalPos, const QPointF &mapPoint);
    void exportMapImage();
    void captureMapToClipboard();
    void updateContextualTabs();
    void setBasemap(const QString &id, bool adoptCrs = true);
    void addCustomTiles();
    void createFeatureClass();
    void labelingProperties(const std::shared_ptr<VectorLayer> &layer);
    QString datasetMetadata(const QString &source) const;
    void reloadLayers(const QJsonArray &refs, bool restoringProject);
    void reloadDataLayers(const QJsonArray &refs, bool restoringProject);

    // Enterprise (multi-user): live refresh of PostGIS layers edited by other users
    void startEnterpriseListener(const QString &connectionName);
    void registerSavedDatabasePasswords();
    void snappingSettings();
    std::shared_ptr<VectorLayer> ensureEditable(const std::shared_ptr<VectorLayer> &layer);
    // QC ▸ Fix: applies a fix chosen in Reviewer Results as an undoable edit (0.19.0).
    void fixReviewerError(const review::Finding &finding, const QString &action);
    bool ensureSelectionEditable();
    void onEnterpriseEdit(const QString &schema, const QString &table, const QString &user, const QString &op);
    void refreshEnterpriseLayers(const QString &schemaTable);
    void importToDatabase(const QString &connectionName); // empty: ask

    // Data
    using LayerCallback = std::function<void(MapLayerPtr layer, const QString &error)>;
    void addData();
    void addGeodatabase();
    void loadItem(const DatasetItem &item, const LayerCallback &done);
    void onLayerAdded(const MapLayerPtr &layer, bool wasEmpty);
    void applyDefaultSubtypeSymbology(const MapLayerPtr &layer);
    QJsonArray layerRefs() const;
    void showLoadStatus();

    CommandRegistry *m_commands;
    Project *m_project;
    QUndoStack *m_undo;
    MapDocument *m_doc;
    std::shared_ptr<std::atomic_bool> m_cancelLoads;
    int m_pendingLoads = 0;
    bool m_restoring = false;

    Ribbon *m_ribbon = nullptr;
    CommandSearch *m_search = nullptr;
    QLabel *m_projectTitle = nullptr;
    QLabel *m_brandMark = nullptr;
    QWidget *m_topSep = nullptr;
    QList<QToolButton *> m_quickAccess;
    class BookmarkStore *m_bookmarks = nullptr;
    class BookmarksPane *m_bookmarksPane = nullptr;
    QDockWidget *m_bookmarksDock = nullptr;
    bool m_loadingBookmarks = false, m_quietSave = false;
    void persistBookmarks();
public:
    void navigateToBookmark(const struct Bookmark &b);
    BookmarkStore *bookmarkStore() const { return m_bookmarks; }
    BookmarksPane *bookmarksPane() const { return m_bookmarksPane; }
private:
    QList<QPair<QToolButton *, QString>> m_constructButtons;
    QLabel *m_toolChip = nullptr;
    void buildVertexToolbar();
    void buildTransformToolbar();
    class EmptyState *m_mapEmpty = nullptr;
    void updateMapEmptyState();
    bool eventFilter(QObject *o, QEvent *e) override;
    MapView *m_mapView = nullptr;
    ContentsPane *m_contents = nullptr;
    CatalogPane *m_catalog = nullptr;
    QDockWidget *m_contentsDock = nullptr;
    QDockWidget *m_catalogDock = nullptr;
    QLabel *m_editState = nullptr;
    QLabel *m_crsLabel = nullptr;
    SymbologyPane *m_symbology = nullptr;
    QDockWidget *m_symbologyDock = nullptr;
    GeoprocessingPane *m_gp = nullptr;
    QDockWidget *m_gpDock = nullptr;
    QJsonObject m_layerClipboard;
    AttributeTablePane *m_tables = nullptr;
    QDockWidget *m_tablesDock = nullptr;
    AttributesPane *m_attributes = nullptr;
    QDockWidget *m_attributesDock = nullptr;
    IdentifyPane *m_identify = nullptr;
    QDockWidget *m_identifyDock = nullptr;
    QString m_azureMapsKey; // session only, never written to disk
    Sketch *m_sketch = nullptr;
    EditSession *m_edit = nullptr;
    CreateFeaturesPane *m_create = nullptr;
    QDockWidget *m_createDock = nullptr;
    QDockWidget *m_modifyDock = nullptr;
    QDockWidget *m_reviewerDock = nullptr;
    QDockWidget *m_historyDock = nullptr;
    // Data dropped on Contents: loaded layers go just above this layer (or to the bottom).
    std::weak_ptr<MapLayer> m_dropAnchor;
    bool m_dropToBottom = false;
    bool m_dropActive = false;
    class ReviewerPane *m_reviewer = nullptr;
    class ModifyFeaturesPane *m_modify = nullptr;
    class ClipToolPane *m_clipPane = nullptr;
    class NotebookPane *m_notebook = nullptr;
    QDockWidget *m_notebookDock = nullptr;
    class QTabBar *m_mapTabs = nullptr;
    bool m_fillingMapTabs = false;
    void refreshMapTabs();
    void showNotebook();
    bool ensureDatabasePassword(const QString &source);
public:
    QString runSplitTest(bool *ok);
    QString runClipTest(bool *ok, bool apply);
private:
    bool storeActiveMap();
    void switchToMap(const QString &name);
    void newMap();
    void openClipTool();
    void runClipTool();
    std::weak_ptr<VectorLayer> m_sketchLayer;
    enum class SketchPurpose { Create, Split, Reshape, MeasureDistance, MeasureArea, ReplaceGeometry, Continue, Clip, Mirror, Geodetic };
    enum class PickPurpose { None, ExtendTrim, PlaceTemplate };
    PickPurpose m_pickPurpose = PickPurpose::None;
    SketchPurpose m_sketchPurpose = SketchPurpose::Create;
    VertexEditor *m_vertexEditor = nullptr;
    SnapEngine *m_snap = nullptr;
    std::unique_ptr<Tracer> m_tracer;
    GeoreferencePane *m_georef = nullptr;
    QDockWidget *m_georefDock = nullptr;
    int m_featureLayerTab = -1;
    int m_dataTab = -1;
    QByteArray m_defaultState;
    EditListener *m_listener = nullptr;
    QLabel *m_dbState = nullptr;
    QStringList m_pendingRefresh; // "schema.table" waiting for the debounce timer
    QStringList m_heldRefresh;    // changed by others while we have unsaved edits
    // Esri enterprise layers (no live listener there): re-read from the database after Save,
    // on Refresh (F5), and when a cheap read-only poll sees that another user saved.
    void reloadFromDatabase(const std::shared_ptr<VectorLayer> &vl, bool wait, bool rebase = true);
    void refreshFromDatabase(bool userAsked);
    void pollDatabaseChanges();
    void syncAfterEnableEditing(const std::shared_ptr<VectorLayer> &vl);
    void refreshClassesAndLabels(const std::shared_ptr<VectorLayer> &vl);
    QTimer *m_syncTimer = nullptr;
    QHash<const VectorLayer *, QString> m_syncTokens; // last change token per database layer
    QSet<const VectorLayer *> m_reloading;
    bool m_polling = false;
    bool m_wasDirty = false;
    // Map ▸ Templates (shapes saved with the project, drawn with one click).
    void addSelectionAsTemplate();
    void manageTemplates();
    void importTemplates();
    void exportTemplates();
    void startPlacingTemplate(const QString &id);
    void stopPlacingTemplate();
    void placeTemplateAt(const QPointF &mapPoint);
    QString m_placeId;
    std::weak_ptr<VectorLayer> m_placeLayer;
    double m_placeAngle = 0;
    QPointF m_placeAt;
    bool m_placeHasPos = false;
    QList<QObject *> m_placeKeys;
    BackupScheduler *m_backups = nullptr;
    void openScheduledBackups(int kind = -1, const QString &source = {});
    // Auto Backup (0.19.2): every N minutes while GEOX is open, a verified copy of each File Geodatabase that
    // has layers on the map (everything in it: datasets, domains, subtypes...), keeping the last K copies in a
    // GEOX_AutoBackups folder next to it. The old copy is removed only after the new one is verified.
    QTimer *m_autoBackupTimer = nullptr;
    bool m_autoBackupRunning = false;
    void applyAutoBackupSettings();
    void autoBackupSettingsDialog();
    QStringList geodatabasesInUse() const;
    // Plugins (0.20.0): the Plugins tab, the Plugin Manager, add-in commands and C++ plugins.
    friend class PluginHostImpl;
    RibbonPage *m_pluginsPage = nullptr;
    QStringList m_loadedPlugins;
    QList<QObject *> m_nativePlugins; // QPluginLoader instances
    void loadEnabledPlugins();
    bool loadPlugin(const PluginInfo &plugin);
    void runPluginCommand(const PluginInfo &plugin, const PluginCommand &cmd);
    void openPluginManager();
public:
    void runAutoBackupNow(); // also used by tests
public:
    // Tests: templates and backups without the UI.
    QString addSelectionAsTemplateForTest(const QString &name);
    QString placeTemplateForTest(const QString &name, const QPointF &at, double degrees);
    int featureCountForTest(const QString &layer) const;
    void zoomFullForTest() { zoomToFullExtent(); }
    QString templateInfoForTest(const QString &name) const;
    // Tests: waits for running reloads (event loop), true when none is left.
    bool waitForDatabaseSync(int ms);
private:
};

} // namespace cartova
