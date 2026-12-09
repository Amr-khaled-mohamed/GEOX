#include "ui/MainWindow.h"

#include "db/Credentials.h"
#include "db/EditListener.h"
#include "core/ShapeTemplates.h"
#include "db/BackupScheduler.h"
#include "db/Enterprise.h"
#include "plugins/PluginApi.h"
#include "plugins/PluginManager.h"
#include "ui/dialogs/PluginDialogs.h"
#include "ui/dialogs/ScheduledBackupsDialog.h"
#include <QInputDialog>
#include <QPainterPath>
#include <QShortcut>
#include <QUuid>
#include <QTimer>
#include <QListWidget>
#include <QFrame>
#include <QEvent>
#include <utility>

#include "core/CommandRegistry.h"
#include "core/Crs.h"
#include "core/Project.h"
#include "data/AttributeSource.h"
#include "data/Basemaps.h"
#include "data/GdalEnv.h"
#include "data/RasterLayer.h"
#include "data/Subtypes.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "map/MapCanvas.h"
#include "ui/CommandSearch.h"
#include "ui/MapView.h"
#include "ui/Ribbon.h"
#include "ui/Theme.h"
#include "ui/Motion.h"
#include "ui/EmptyState.h"
#include "ui/DockTitleBar.h"
#include "core/Bookmarks.h"
#include "symbology/StyleLibrary.h"
#include "ui/LoadingGate.h"
#include "core/CrashHandler.h"
#include "map/TileLayer.h"
#include <QWidgetAction>
#include "ui/BasemapGallery.h"
#include "gp/Environments.h"
#include "ui/dialogs/EnvironmentsDialog.h"
#include "ui/panes/BookmarksPane.h"
#include <QVariantAnimation>
#include <QButtonGroup>
#include <QGraphicsDropShadowEffect>
#include <QKeyEvent>
#include "ui/dialogs/CrsPickerDialog.h"
#include "ui/dialogs/DatabaseDialogs.h"
#include "ui/dialogs/GdbDialogs.h"
#include "ui/dialogs/LayerPickerDialog.h"
#include "ui/dialogs/ShortcutsDialog.h"
#include "ui/dialogs/StartPage.h"
#include "core/ProjectFiles.h"
#include "gdb/GdbManager.h"
#include "ui/panes/CatalogPane.h"
#include "ui/dialogs/DataDesignDialog.h"
#include "ui/dialogs/SelectByAttributesDialog.h"
#include "ui/dialogs/SelectByLocationDialog.h"
#include "ui/panes/AttributeTablePane.h"
#include "ui/panes/ModifyFeaturesPane.h"
#include "ui/panes/ClipToolPane.h"
#include "ui/panes/NotebookPane.h"
#include "ui/dialogs/PasteSpecialDialog.h"
#include "ui/panes/ReviewerPane.h"
#include "symbology/CimImport.h"
#include "ui/panes/AttributesPane.h"
#include "edit/EditSession.h"
#include "edit/Sketch.h"
#include "edit/Snapping.h"
#include "edit/Tracer.h"
#include "gp/GpTools.h"
#include "edit/VertexEditor.h"
#include "ui/panes/ContentsPane.h"
#include "ui/panes/CreateFeaturesPane.h"
#include "ui/panes/GeoreferencePane.h"
#include "ui/panes/IdentifyPane.h"
#include "ui/panes/GeoprocessingPane.h"
#include "ui/panes/SymbologyPane.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QJsonDocument>
#include <QActionGroup>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolButton>
#include <QUndoStack>
#include <QUndoView>
#include <QCheckBox>
#include <QClipboard>
#include <QLineEdit>
#include <QTabBar>
#include <QPageSize>
#include <QPainter>
#include <QCursor>
#include <QPdfWriter>
#include <QTextStream>
#include <QColorDialog>
#include <QPushButton>
#include <QComboBox>
#include <QDir>
#include <QStyle>
#include <QInputDialog>
#include <QSpinBox>
#include <QFileInfo>
#include <QImageWriter>
#include <QMenu>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QMimeData>
#include <QPointer>
#include <QProgressDialog>
#include <QPlainTextEdit>
#include <QPluginLoader>
#include <QThread>
#include <QElapsedTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <cpl_string.h>
#include <gdal.h>
#include <ogr_geometry.h>
#include <QVBoxLayout>

namespace cartova {

namespace {
const QString kProjectFilter = QObject::tr("GEOX Project (*.geox);;Cartova Project (*.cartova)");

QSettings settings() { return QSettings(); }
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_commands(new CommandRegistry(this)),
      m_project(new Project(this)),
      m_undo(new QUndoStack(this)),
      m_doc(new MapDocument(this)),
      m_cancelLoads(std::make_shared<std::atomic_bool>(false))
{
    setAcceptDrops(true);
    registerSavedDatabasePasswords();
    setDockNestingEnabled(true);
    setDockOptions(AnimatedDocks | AllowTabbedDocks | AllowNestedDocks);
    resize(1400, 860);

    buildPanes(); // map view + docks first: commands reference them
    registerCommands();
    populateModifyPane();
    buildTopBar();
    buildRibbon();
    // Simpler ribbon: commands that are not available yet are hidden instead of shown disabled.
    for (QToolButton *b : m_ribbon->findChildren<QToolButton *>())
        if (QAction *act = b->defaultAction(); act && !act->objectName().isEmpty() && !m_commands->isImplemented(act->objectName()))
            b->hide();
    buildStatusBar();
    DockTitleBar::install(this); // GEOX pane title bars (full-height titles, float / close)
    buildConstructionToolbar();
    loadEnabledPlugins();

    connect(m_project, &Project::changed, this, &MainWindow::updateTitle);
    connect(m_project, &Project::loaded, this, &MainWindow::applyProjectToMap);
    connect(m_project, &Project::loaded, this, &MainWindow::refreshMapTabs);
    connect(m_catalog, &CatalogPane::openMapRequested, this, &MainWindow::switchToMap);
    connect(m_catalog, &CatalogPane::newMapRequested, this, &MainWindow::newMap);
    refreshMapTabs(); // the project's maps (one tab per map, like Pro's views)
    // Each project has its own folder / database connections (Pro). Projects saved before 0.16.1
    // have no list: they keep every connection saved on this computer.
    connect(m_project, &Project::loaded, this, [this] {
        if (m_project->hasConnectionList()) {
            m_catalog->setProjectConnections(m_project->folderConnections(), m_project->databaseConnections());
        } else {
            QStringList dbs;
            for (const PgConnectionInfo &c : dbconnections::load())
                dbs << c.name;
            m_catalog->setProjectConnections(QSettings().value("catalog/folders").toStringList(), dbs);
        }
    });
    connect(m_undo, &QUndoStack::indexChanged, m_commands, &CommandRegistry::refreshStates);
    connect(m_undo, &QUndoStack::indexChanged, this, [this] {
        if (m_attributesDock->isVisible())
            QTimer::singleShot(0, m_attributes, &AttributesPane::refresh); // show undone / redone attribute edits
    });
    connect(m_mapView->canvas(), &MapCanvas::historyChanged, m_commands, &CommandRegistry::refreshStates);
    connect(m_contentsDock, &QDockWidget::visibilityChanged, m_commands, &CommandRegistry::refreshStates);
    connect(m_catalogDock, &QDockWidget::visibilityChanged, m_commands, &CommandRegistry::refreshStates);
    auto markDirty = [this] {
        if (!m_restoring)
            m_project->markDirty();
    };
    connect(m_doc, &MapDocument::layersChanged, this, markDirty);
    connect(m_doc, &MapDocument::appearanceChanged, this, markDirty);

    restoreLayout();
    updateTitle();
    m_commands->refreshStates();
}

// ---------------------------------------------------------------------------
// Commands (spec 2.1.1). Handlers that are not implemented yet are registered
// without `run`, so they show disabled with the phase they are planned for.
// ---------------------------------------------------------------------------
void MainWindow::registerCommands()
{
    auto *c = m_commands;
    MapCanvas *canvas = m_mapView->canvas();
    // Pro: editing is on by default — picking an edit tool just works on the selected features.
    c->setBeforeRun([this](const QString &id) {
        static const QStringList passive{"edit.save_edits", "edit.discard_edits", "edit.snapping", "edit.trace",
                                         "edit.create", "edit.undo", "edit.redo", "edit.attributes", "edit.modify",
                                         "edit.copy_features", "edit.paste_features", "edit.paste_special",
                                         "edit.map_topology"};
        if (id.startsWith(QLatin1String("edit.")) && !passive.contains(id))
            ensureSelectionEditable();
    });
    auto planned = [c](const QString &id, const QString &text, const QString &icon, const QString &tip,
                       const QString &phase, const QKeySequence &key = {}) {
        c->add({id, text, icon, tip, key, nullptr, nullptr, nullptr, phase});
    };

    // Project
    c->add({"project.new", tr("New"), "c-new", tr("Create a new project"), QKeySequence::New,
            [this] { newProject(); }});
    c->add({"project.open", tr("Open"), "c-open", tr("Open a GEOX project"), QKeySequence::Open,
            [this] { openProject(); }});
    c->add({"project.save", tr("Save"), "c-save", tr("Save the project"), QKeySequence::Save,
            [this] { saveProject(); }});
    c->add({"project.save_as", tr("Save As"), "save-all", tr("Save the project under a new name"),
            QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] { saveProjectAs(); }});
    c->add({"project.add_folder", tr("Add Folder"), "folder-plus", tr("Add a folder connection to the Catalog"), {},
            [this] { showDock(m_catalogDock); m_catalog->addFolderConnection(); }});
    c->add({"project.add_database", tr("Add Database"), "database",
            tr("Connect to PostgreSQL/PostGIS (GEOX Enterprise) and add its layers for multi-user editing"), {},
            [this] {
                QStringList before;
                for (const PgConnectionInfo &c : dbconnections::load())
                    before << c.name;
                DatabaseBrowserDialog d(this);
                const bool ok = d.exec() == QDialog::Accepted;
                m_catalog->addNewDatabasesToProject(before); // a connection made here belongs to the project
                if (ok)
                    m_catalog->addDatabaseToProject(d.connectionName());
                m_catalog->refreshIcons(); // shows connections created in the dialog
                if (ok && !d.selectedSources().isEmpty()) {
                    startEnterpriseListener(d.connectionName());
                    addPaths(d.selectedSources());
                }
            }});
    c->add({"project.create_enterprise", tr("Create Enterprise"), "server",
            tr("Create a GEOX Enterprise database: PostGIS, roles, edit tracking, audit, live updates"), {},
            [this] {
                QStringList before;
                for (const PgConnectionInfo &c : dbconnections::load())
                    before << c.name;
                EnterpriseSetupDialog(this).exec();
                m_catalog->addNewDatabasesToProject(before);
                m_catalog->refreshIcons();
                showDock(m_catalogDock);
            }});
    c->add({"project.import", tr("Import"), "file-input",
            tr("Import a File Geodatabase / Shapefile / GeoPackage into the Enterprise database for multi-user editing"), {},
            [this] { importToDatabase({}); }});
    planned("project.export", tr("Export"), "file-output", tr("Export data and delivery packages"), tr("Phase 19"));
    planned("project.settings", tr("Project Settings"), "settings", tr("CRS, tolerances, defaults"), tr("Phase 4"));

    // Undo / redo (edit operations will push onto this stack from Phase 7)
    // While drawing, Ctrl+Z / Ctrl+Y undo and redo the sketch's vertices (Pro); otherwise the edits.
    c->add({"edit.undo", tr("Undo"), "c-undo", tr("Undo the last operation (while drawing: the last vertex)"), QKeySequence::Undo,
            [this] {
                if (m_sketch->isActive() && !m_sketch->vertices().isEmpty()) {
                    m_sketch->removeLastVertex();
                    m_mapView->canvas()->update();
                    return;
                }
                m_undo->undo();
            },
            [this] { return m_undo->canUndo() || (m_sketch->isActive() && !m_sketch->vertices().isEmpty()); }});
    c->add({"edit.redo", tr("Redo"), "c-redo", tr("Redo the last undone operation (while drawing: the last vertex)"), QKeySequence(Qt::CTRL | Qt::Key_Y),
            [this] {
                if (m_sketch->canRedoVertex()) {
                    m_sketch->redoVertex();
                    m_mapView->canvas()->update();
                    return;
                }
                m_undo->redo();
            },
            [this] { return m_undo->canRedo() || m_sketch->canRedoVertex(); }});

    // Map navigation
    c->add({"map.explore", tr("Explore"), "c-explore", tr("Pan by dragging, zoom with the mouse wheel"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C),
            [canvas] { canvas->setTool(MapCanvas::Tool::Explore); canvas->setFocus(); }, nullptr,
            [canvas] { return canvas->tool() == MapCanvas::Tool::Explore; }});
    c->add({"map.zoom_in", tr("Zoom In"), "c-zoom-in", tr("Zoom in on the map centre"), {},
            [canvas] { canvas->zoomBy(2.0); }});
    c->add({"map.zoom_out", tr("Zoom Out"), "c-zoom-out", tr("Zoom out from the map centre"), {},
            [canvas] { canvas->zoomBy(0.5); }});
    c->add({"map.full_extent", tr("Full Extent"), "c-full-extent", tr("Zoom to the full extent of all layers"), QKeySequence(Qt::Key_Insert),
            [this] { zoomToFullExtent(); }});
    c->add({"map.coordinate_system", tr("Coordinate System"), "c-coordinate-system",
            tr("Choose the map's coordinate system (search by name or WKID); layers are reprojected on the fly"), {},
            [this] { chooseMapCrs(); }});
    c->add({"map.prev_extent", tr("Previous"), "c-previous", tr("Go back to the previous extent"), {},
            [canvas] { canvas->previousExtent(); }, [canvas] { return canvas->canGoPrevious(); }});
    c->add({"map.next_extent", tr("Next"), "c-next", tr("Go forward to the next extent"), {},
            [canvas] { canvas->nextExtent(); }, [canvas] { return canvas->canGoNext(); }});
    c->add({"map.goto_xy", tr("Go To XY"), "c-goto-xy", tr("Centre the map on a longitude/latitude"), {},
            [this] { goToXY(); }});
    c->add({"map.refresh", tr("Refresh"), "c-refresh", tr("Redraw the map and re-read database layers (other users' saved edits)"),
            QKeySequence(Qt::Key_F5), [this] { refreshFromDatabase(true); }});
    {
        // Bookmarks (Pro: Map ▸ Bookmarks): the map's bookmarks, then New / Manage / Import.
        QAction *bm = c->add({"map.bookmarks", tr("Bookmarks"), "c-bookmark", tr("Go to a saved place, or manage bookmarks"), {}, [] {}});
        auto *menu = new QMenu(this);
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            menu->clear();
            const QVector<Bookmark> list = m_bookmarks->forMap(QStringLiteral("Map"));
            for (const Bookmark &b : list) {
                const QString id = b.id;
                menu->addAction(Theme::constructIcon(b.source == QLatin1String("imported") ? QStringLiteral("c-bookmark-imported")
                                                                                         : QStringLiteral("c-bookmark")),
                                b.name, this, [this, id] {
                                    if (const Bookmark *x = m_bookmarks->find(id))
                                        navigateToBookmark(*x);
                                });
            }
            if (list.isEmpty())
                menu->addAction(tr("No bookmarks yet"))->setEnabled(false);
            menu->addSeparator();
            menu->addAction(m_commands->action("insert.bookmark"));
            menu->addAction(m_commands->action("map.manage_bookmarks"));
            menu->addAction(Theme::constructIcon(QStringLiteral("c-import")), tr("Import Bookmarks..."), this, [this] {
                showDock(m_bookmarksDock);
                m_bookmarksPane->importBookmarks();
            });
        });
        bm->setMenu(menu);
    }
    {
        // Map > Templates: shapes saved with the project, drawn again with one click.
        QAction *tp = c->add({"map.templates", tr("Templates"), "c-template",
                              tr("Shapes saved with the project: choose one and click on the map to draw it in the layer "
                                 "chosen for drawing (instead of copy / paste). Add the selection, import, export."),
                              {}, [] {}});
        auto *menu = new QMenu(this);
        connect(menu, &QMenu::aboutToShow, this, [this, menu] {
            menu->clear();
            const QVector<ShapeTemplate> list = shapetemplates::fromJson(m_project->shapeTemplates());
            for (const ShapeTemplate &t : list) {
                const QString id = t.id;
                QAction *a = menu->addAction(t.icon(32), t.name, this, [this, id] { startPlacingTemplate(id); });
                a->setToolTip(tr("%1, %n feature(s), from %2", nullptr, int(t.items.size())).arg(t.kindName(), t.sourceLayer));
            }
            if (list.isEmpty())
                menu->addAction(tr("No templates yet: select a shape, then Add Selection as Template"))->setEnabled(false);
            menu->addSeparator();
            menu->addAction(Theme::constructIcon(QStringLiteral("c-create")), tr("Add Selection as Template..."), this,
                            [this] { addSelectionAsTemplate(); });
            menu->addAction(Theme::constructIcon(QStringLiteral("c-properties")), tr("Manage Templates..."), this,
                            [this] { manageTemplates(); });
            menu->addAction(Theme::constructIcon(QStringLiteral("c-import")), tr("Import Templates..."), this,
                            [this] { importTemplates(); });
            menu->addAction(Theme::constructIcon(QStringLiteral("c-export")), tr("Export Templates..."), this,
                            [this] { exportTemplates(); });
        });
        tp->setMenu(menu);
    }
    c->add({"plugins.manager", tr("Plugin Manager"), "c-tools",
            tr("Install, enable and remove plugins and add-ins (from a ZIP), and choose the Python program they use"), {},
            [this] { openPluginManager(); }});
    c->add({"project.auto_backup", tr("Auto Backup"), "c-backup",
            tr("Every 30 minutes (or what you choose), a verified copy of each File Geodatabase on the map, with all its "
               "datasets, domains and subtypes; only the newest copy is kept"),
            {}, [this] { autoBackupSettingsDialog(); }});
    c->add({"project.backups", tr("Backups"), "c-backup",
            tr("Scheduled backups of geodatabases: File GDB, GeoPackage, SDE / PostgreSQL databases (every N minutes / "
               "hours, daily or weekly; keep the last N)"),
            {}, [this] { openScheduledBackups(); }});
    c->add({"map.manage_bookmarks", tr("Manage Bookmarks"), "c-properties", tr("Bookmarks pane: go to, rename, update, delete, import, export"),
            {}, [this] { showDock(m_bookmarksDock); }});
    c->add({"map.add_data", tr("Add Data"), "c-add-data",
            tr("Add Shapefile, File Geodatabase, GeoPackage, KML, CAD, GeoTIFF and any other GDAL-supported data"),
            {}, [this] { addData(); }});
    c->add({"map.add_gdb", tr("Add Geodatabase"), "c-add-gdb", tr("Add layers from an Esri File Geodatabase (.gdb folder)"),
            {}, [this] { addGeodatabase(); }});
    {
        // Basemap gallery: one online basemap at a time, always at the bottom (like Pro).
        QAction *bm = c->add({"map.basemap", tr("Basemap"), "c-basemap",
                              tr("Choose an online basemap: imagery, streets, topographic, canvas..."), {}, [] {}});
        // Pro-style gallery: a picture of each basemap with its name, grouped, with a filter.
        auto *menu = new QMenu(this);
        auto *gallery = new BasemapGallery([this] { return currentBasemapId(); }, menu);
        auto *wa = new QWidgetAction(menu);
        wa->setDefaultWidget(gallery);
        menu->addAction(wa);
        connect(gallery, &BasemapGallery::basemapChosen, this, [this, menu](const QString &id) {
            menu->close();
            setBasemap(id);
        });
        connect(gallery, &BasemapGallery::customRequested, this, [this, menu] {
            menu->close();
            addCustomTiles();
        });
        bm->setMenu(menu);
    }
    {
        QAction *sel = c->add({"map.select", tr("Select"), "c-select",
                               tr("Select features with the current shape (rectangle, polygon, lasso, circle, line, trace). "
                                  "Shift adds, Ctrl removes."), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S),
                               [canvas] { canvas->setTool(MapCanvas::Tool::Select); canvas->setFocus(); }, nullptr,
                               [canvas] { return canvas->tool() == MapCanvas::Tool::Select; }});
        // Pro's Select drop-down: the shape used by the Select tool.
        auto *menu = new QMenu(this);
        auto *shapes = new QActionGroup(menu);
        struct Shape { MapCanvas::SelectShape shape; QString name, tip; };
        const QList<Shape> list{
            {MapCanvas::SelectShape::Rectangle, tr("Rectangle"), tr("Drag a box, or click a feature")},
            {MapCanvas::SelectShape::Polygon, tr("Polygon"), tr("Click the corners, double-click (or Enter) to finish")},
            {MapCanvas::SelectShape::Lasso, tr("Lasso"), tr("Hold the button and draw a free shape")},
            {MapCanvas::SelectShape::Circle, tr("Circle"), tr("Drag from the centre outwards")},
            {MapCanvas::SelectShape::Line, tr("Line"), tr("Click points, double-click (or Enter) to finish: selects what the line crosses")},
            {MapCanvas::SelectShape::Trace, tr("Trace"), tr("Click an edge, follow the features, click again to finish")},
        };
        for (const Shape &sh : list) {
            QAction *a = menu->addAction(Theme::constructIcon(QStringLiteral("c-select")), sh.name);
            a->setToolTip(sh.tip);
            a->setStatusTip(sh.tip);
            a->setCheckable(true);
            a->setChecked(sh.shape == MapCanvas::SelectShape::Rectangle);
            shapes->addAction(a);
            const MapCanvas::SelectShape shape = sh.shape;
            const QString name = sh.name, tip = sh.tip;
            connect(a, &QAction::triggered, this, [this, canvas, shape, name, tip] {
                canvas->setSelectShape(shape);
                canvas->setTool(MapCanvas::Tool::Select);
                canvas->setFocus();
                statusBar()->showMessage(tr("Select (%1): %2. Shift adds, Ctrl removes, Esc cancels.").arg(name, tip), 8000);
            });
        }
        menu->addSeparator();
        menu->addAction(tr("Select All"), this, [this] {
            for (const MapLayerPtr &l : m_doc->layers())
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->drawn() && vl->selectable)
                    vl->selectAll();
            m_doc->notifySelectionChanged(nullptr);
            statusBar()->showMessage(tr("%L1 feature(s) selected").arg(m_doc->totalSelected()), 4000);
        });
        menu->addAction(tr("Switch Selection"), this, [this] {
            for (const MapLayerPtr &l : m_doc->layers())
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->drawn() && vl->selectable)
                    vl->switchSelection();
            m_doc->notifySelectionChanged(nullptr);
            statusBar()->showMessage(tr("%L1 feature(s) selected").arg(m_doc->totalSelected()), 4000);
        });
        sel->setMenu(menu);
        sel->setProperty("split", true);
    }
    c->add({"map.select_attr", tr("Select By Attributes"), "c-select-by-attributes", tr("Select with an attribute query"), {},
            [this] {
                SelectByAttributesDialog dlg(m_doc, m_contents->selectedLayerIndex(), this);
                dlg.exec();
            },
            [this] { return m_doc->count() > 0; }});
    c->add({"map.select_loc", tr("Select By Location"), "c-select-by-location", tr("Select features by their spatial relationship to another layer"), {},
            [this] {
                SelectByLocationDialog dlg(m_doc, m_contents->selectedLayerIndex(), this);
                dlg.exec();
            },
            [this] { return m_doc->count() > 0; }});
    c->add({"map.clear_sel", tr("Clear"), "c-clear-selection", tr("Clear the selection in all layers"), {},
            [this] { clearAllSelections(); }, [this] { return m_doc->totalSelected() > 0; }});
    c->add({"map.zoom_sel", tr("Zoom To Selection"), "c-zoom-to-selection", tr("Zoom to the selected features"), {},
            [this] { zoomToSelection(); }, [this] { return m_doc->totalSelected() > 0; }});
    c->add({"map.identify", tr("Identify"), "c-identify", tr("Show attributes of features under the pointer"), {},
            [this, canvas] {
                canvas->setTool(MapCanvas::Tool::Identify);
                showDock(m_identifyDock);
                canvas->setFocus();
            },
            nullptr, [canvas] { return canvas->tool() == MapCanvas::Tool::Identify; }});
    {
        // Measure (Pro: Map ▸ Inquiry ▸ Measure): geodesic distance / area on the ellipsoid.
        auto startMeasure = [this](bool area) {
            m_sketchPurpose = area ? SketchPurpose::MeasureArea : SketchPurpose::MeasureDistance;
            m_sketch->start(area ? Sketch::Tool::Polygon : Sketch::Tool::Line);
            m_mapView->canvas()->setTool(MapCanvas::Tool::Sketch);
            m_mapView->canvas()->setFocus();
            statusBar()->showMessage(tr("Measure: click points, double-click or F2 to finish, Esc to clear"));
        };
        QAction *ms = c->add({"map.measure", tr("Measure"), "c-measure", tr("Measure geodesic distance or area"), {},
                              [startMeasure] { startMeasure(false); }});
        auto *menu = new QMenu(this);
        menu->addAction(Theme::icon("ruler"), tr("Measure Distance"), this, [startMeasure] { startMeasure(false); });
        menu->addAction(Theme::icon("square-stack"), tr("Measure Area"), this, [startMeasure] { startMeasure(true); });
        ms->setMenu(menu);
    }

    // Insert
    c->add({"insert.new_notebook", tr("New Notebook"), "notebook",
            tr("Write and run Python scripts (ArcGIS Pro's Python with arcpy when installed); saved as .ipynb"), {},
            [this] {
                m_notebook->newNotebook();
                showNotebook();
            }});
    c->add({"analysis.python", tr("Python"), "notebook", tr("Open the Python notebook"), {},
            [this] { showNotebook(); }});
    c->add({"insert.new_map", tr("New Map"), "map", tr("Add a new map to the project (each map keeps its own layers, extent and bookmarks)"), {},
            [this] { newMap(); }});
    c->add({"insert.bookmark", tr("New Bookmark..."), "c-bookmark-add", tr("Save the current map view as a bookmark"),
            QKeySequence(Qt::CTRL | Qt::Key_B), [this] { m_bookmarksPane->createBookmark(); }});
    planned("insert.table", tr("Add Table"), "table", tr("Add a stand-alone table"), tr("Phase 6"));

    // Analysis
    c->add({"analysis.tools", tr("Tools"), "c-tools", tr("Open the Geoprocessing pane (Define Projection, Project, ...)"),
            {}, [this] { showDock(m_gpDock); }});
    c->add({"analysis.environments", tr("Environments"), "c-properties",
            tr("Environment settings honoured by every geoprocessing tool: output coordinate system, processing extent, "
               "XY resolution and tolerance, Z / M, field properties (domains), GlobalIDs"),
            {}, [this] {
                EnvironmentsDialog dlg(gp::Environment::global(), tr("Environments"), this);
                if (dlg.exec() == QDialog::Accepted) {
                    gp::Environment::setGlobal(dlg.environment());
                    const QStringList d = dlg.environment().describe();
                    statusBar()->showMessage(d.isEmpty() ? tr("Environments: defaults.") : tr("Environments: %1").arg(d.join(QStringLiteral(" · "))), 8000);
                }
            }});
    c->add({"layer.import_symbology", tr("Import Symbology"), "file-input",
            tr("Apply symbology from an ArcGIS Pro layer file (.lyrx) or project (.aprx)"), {},
            [this] { importSymbology(m_contents->selectedLayerIndex()); }});
    c->add({"view.symbology", tr("Symbology"), "pen-tool", tr("Open the Symbology pane for the selected layer"), {},
            [this] {
                if (MapLayerPtr l = m_doc->at(m_contents->selectedLayerIndex()))
                    m_symbology->setLayer(l);
                showDock(m_symbologyDock);
            }});
    c->add({"gp.define_projection", tr("Define Projection"), "c-define-projection", tr("Record the coordinate system of a dataset"),
            {}, [this] { m_gp->openTool(GeoprocessingPane::Tool::DefineProjection, m_contents->selectedLayerIndex()); showDock(m_gpDock); }});
    c->add({"gp.project", tr("Project"), "c-project", tr("Write a copy of a layer in another coordinate system"),
            {}, [this] { m_gp->openTool(GeoprocessingPane::Tool::Project, m_contents->selectedLayerIndex()); showDock(m_gpDock); }});
    c->add({"gp.project_raster", tr("Project Raster"), "c-project-raster", tr("Write a copy of a raster in another coordinate system"),
            {}, [this] { m_gp->openTool(GeoprocessingPane::Tool::ProjectRaster, m_contents->selectedLayerIndex()); showDock(m_gpDock); }});
    c->add({"analysis.buffer", tr("Buffer"), "c-buffer", tr("Buffer features"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Buffer_analysis")); showDock(m_gpDock); }});
    c->add({"analysis.clip", tr("Clip"), "c-clip", tr("Clip features"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Clip_analysis")); showDock(m_gpDock); }});
    c->add({"analysis.intersect", tr("Intersect"), "c-intersect", tr("Intersect layers"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Intersect_analysis")); showDock(m_gpDock); }});
    c->add({"analysis.dissolve", tr("Dissolve"), "c-dissolve", tr("Dissolve features"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Dissolve_management")); showDock(m_gpDock); }});
    c->add({"analysis.validate_geom", tr("Check Geometry"), "c-check-geometry",
            tr("Find invalid geometries (self-intersections, duplicate vertices, null/empty...) and select them"), {},
            [this] { m_gp->openTool(GeoprocessingPane::Tool::CheckGeometry, m_contents->selectedLayerIndex()); showDock(m_gpDock); }});
    c->add({"edit.repair", tr("Repair Geometry"), "c-repair",
            tr("Fix duplicate vertices and invalid geometries of the selected (or all) features of editable layers"), {},
            [this] {
                // Nothing selected = every feature of every editable layer: ask first (0.19.0).
                bool anySelected = false;
                for (const MapLayerPtr &l : m_doc->layers())
                    if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable() && vl->selectedCount())
                        anySelected = true;
                if (!anySelected &&
                    QMessageBox::question(this, tr("Repair Geometry"),
                                          tr("Nothing is selected: every feature of every editable layer will be checked and "
                                             "repaired where needed.\n\nThis is one undoable edit; nothing is written before Save. Continue?"),
                                          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                    return;
                int n = 0;
                if (const QString err = m_edit->repairGeometry(&n); !err.isEmpty())
                    QMessageBox::information(this, tr("Repair Geometry"), err);
            }});
    c->add({"analysis.union", tr("Union"), "c-union", tr("Combine two polygon layers"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Union_analysis")); showDock(m_gpDock); }});
    c->add({"analysis.erase", tr("Erase"), "c-erase", tr("Remove the parts covered by other features"), {},
            [this] { m_gp->openToolByName(QStringLiteral("Erase_analysis")); showDock(m_gpDock); }});
    // Topology (0.19.0): GEOX's own rules, named like ArcGIS Pro's; errors go to Reviewer Results.
    auto topologyOnly = [](const review::Rule &r) { return review::isTopologyRule(r.type); };
    c->add({"analysis.validate_topo", tr("Validate Topology"), "network",
            tr("Run the project's topology rules (polygon, line and point rules, like ArcGIS Pro) and list the errors"), {},
            [this, topologyOnly] {
                showDock(m_reviewerDock);
                m_reviewer->runRulesFiltered(topologyOnly, {}, tr("Validate Topology"));
            }});
    c->add({"qc.validate_extent", tr("Validate Current Extent"), "crosshair",
            tr("Run the topology rules on the features in the current map extent only"), {},
            [this, topologyOnly] {
                showDock(m_reviewerDock);
                m_reviewer->runRulesFiltered(topologyOnly, m_mapView->canvas()->extent(), tr("Validate Current Extent"));
            }});
    c->add({"qc.topology_rules", tr("Topology Rules"), "shield-check",
            tr("Add or change the topology rules (Must Not Overlap, Must Not Have Gaps, Must Not Intersect, Must Be Covered By...)"), {},
            [this] { m_reviewer->manageRules(); }});
    c->add({"qc.fix", tr("Fix Error"), "c-repair",
            tr("Fixes for the selected error: Subtract, Create Feature, Repair, Explode, Split, Delete"), {},
            [this] {
                showDock(m_reviewerDock);
                m_reviewer->showFixMenu(QCursor::pos());
            }});
    c->add({"qc.run_all", tr("Run All Rules"), "c-run", tr("Run every enabled rule: topology, geometry, attributes and data quality"), {},
            [this] { showDock(m_reviewerDock); m_reviewer->runRules(); }});

    // View
    c->add({"view.contents", tr("Contents"), "panel-left", tr("Show or hide the Contents pane"), {},
            [this] { m_contentsDock->setVisible(!m_contentsDock->isVisible()); }, nullptr,
            [this] { return m_contentsDock->isVisible(); }});
    c->add({"view.catalog", tr("Catalog Pane"), "folder-tree", tr("Show or hide the Catalog pane"), {},
            [this] { m_catalogDock->setVisible(!m_catalogDock->isVisible()); }, nullptr,
            [this] { return m_catalogDock->isVisible(); }});
    c->add({"view.reset_panes", tr("Reset Panes"), "layout-dashboard", tr("Restore the default pane layout"), {},
            [this] { resetPanes(); }});
    c->add({"view.attribute_table", tr("Attribute Table"), "c-attribute-table", tr("Open the attribute table of the selected layer"),
            QKeySequence(Qt::CTRL | Qt::Key_T), [this] { openAttributeTable(m_contents->selectedLayerIndex()); },
            [this] { return m_doc->count() > 0; }});
    c->add({"view.editing", tr("Editing Pane"), "pencil", tr("Create Features and Modify Features panes"), {},
            [this] { showDock(m_createDock); showDock(m_modifyDock); }});
    c->add({"view.qc", tr("Reviewer Results"), "shield-check", tr("Data Reviewer results pane"), {},
            [this] { showDock(m_reviewerDock); }});
    c->add({"view.history", tr("History"), "history", tr("Edit History: every edit of this session; click a step to go back to it"), {},
            [this] { showDock(m_historyDock); }});
    c->add({"view.theme_light", tr("Light"), "sun", tr("Light theme"), {}, [this] { setTheme(false); }, nullptr,
            [] { return Theme::mode() == Theme::Mode::Light; }});
    c->add({"view.theme_dark", tr("Dark"), "moon", tr("Dark theme"), {}, [this] { setTheme(true); }, nullptr,
            [] { return Theme::mode() == Theme::Mode::Dark; }});
    c->add({"view.reduce_motion", tr("Reduce Motion"), "circle-dashed",
            tr("Turn off interface animations (panes, pages, notifications)"), {},
            [] { Motion::setEnabled(!Motion::enabled()); }, nullptr, [] { return !Motion::enabled(); }});
    c->add({"view.collapse_ribbon", tr("Collapse Ribbon"), "chevrons-up", tr("Show only the ribbon tabs"),
            QKeySequence(Qt::CTRL | Qt::Key_F1), [this] { m_ribbon->setCollapsed(!m_ribbon->isCollapsed()); }});
    c->add({"app.command_search", tr("Command Search"), "search", tr("Find and run any command"),
            QKeySequence(Qt::ALT | Qt::Key_Q), [this] { m_search->setFocus(); m_search->selectAll(); }});

    // Edit
    c->add({"edit.create", tr("Create"), "c-create", tr("Create Features pane: templates and construction tools"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C),
            [this] { showDock(m_createDock); }});
    c->add({"edit.modify", tr("Modify"), "c-modify", tr("Modify Features: the editing tools gallery (Edit tab)"),
            QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M), [this] { showDock(m_modifyDock); }});
    c->add({"edit.save_edits", tr("Save"), "c-save-edits", tr("Save all pending edits (one transaction per layer)"), {},
            [this] {
                if (const QString err = m_edit->save(); !err.isEmpty())
                    QMessageBox::critical(this, tr("Save Edits"), err);
            },
            [this] { return m_edit->hasEdits(); }});
    c->add({"edit.discard_edits", tr("Discard"), "c-discard-edits", tr("Discard all unsaved edits"), {},
            [this] {
                if (QMessageBox::question(this, tr("Discard Edits"), tr("Discard all unsaved edits?")) == QMessageBox::Yes)
                    m_edit->discard();
            },
            [this] { return m_edit->hasEdits(); }});
    {
        // Snapping toggle with a drop-down of snap agents (Pro: Edit ▸ Snapping).
        QAction *snapAction = c->add({"edit.snapping", tr("Snapping"), "c-snapping",
                                      tr("Snapping on/off (hold Space to suspend while drawing). Drop-down: snap agents."),
                                      {}, [this] { m_snap->setEnabled(!m_snap->isEnabled()); }, nullptr,
                                      [this] { return m_snap->isEnabled(); }});
        auto *menu = new QMenu(this);
        const QList<QPair<SnapEngine::Mode, QString>> agents{
            {SnapEngine::Point, tr("Point")},       {SnapEngine::Endpoint, tr("Endpoint")},
            {SnapEngine::Vertex, tr("Vertex")},     {SnapEngine::Edge, tr("Edge")},
            {SnapEngine::Midpoint, tr("Midpoint")}, {SnapEngine::Intersection, tr("Intersection")},
            {SnapEngine::Perpendicular, tr("Perpendicular")}, {SnapEngine::Parallel, tr("Parallel")}};
        for (const auto &ag : agents) {
            QAction *a = menu->addAction(ag.second);
            a->setCheckable(true);
            const SnapEngine::Mode mode = ag.first;
            connect(menu, &QMenu::aboutToShow, a, [this, a, mode] { a->setChecked(m_snap->hasMode(mode)); });
            connect(a, &QAction::toggled, this, [this, mode](bool on) {
                m_snap->setModes(on ? (m_snap->modes() | mode) : (m_snap->modes() & ~unsigned(mode)));
            });
        }
        menu->addSeparator();
        menu->addAction(tr("Snapping Settings..."), this, [this] { snappingSettings(); });
        snapAction->setMenu(menu);
    }
    c->add({"edit.map_topology", tr("Map Topology"), "c-topology",
            tr("Shared boundaries move together: editing a vertex or edge also moves the coincident vertices of "
               "other editable features (no gaps or overlaps)"),
            {}, [this] {
                m_vertexEditor->setTopologyEnabled(!m_vertexEditor->topologyEnabled());
                QSettings().setValue("edit/mapTopology", m_vertexEditor->topologyEnabled());
            },
            nullptr, [this] { return m_vertexEditor && m_vertexEditor->topologyEnabled(); }});
    c->add({"edit.trace", tr("Trace"), "c-trace",
            tr("While drawing: click an existing line or polygon edge, move along it, click again to take its vertices (Esc stops tracing)"),
            QKeySequence(Qt::Key_O), [this] {
                m_tracer->setEnabled(!m_tracer->isEnabled());
                statusBar()->showMessage(m_tracer->isEnabled() ? tr("Trace on: click an edge to start tracing")
                                                               : tr("Trace off"), 5000);
            },
            nullptr, [this] { return m_tracer->isEnabled(); }});
    c->add({"edit.move", tr("Move"), "c-move", tr("Drag the selected features of editable layers to move them"), {},
            [this] { m_mapView->canvas()->setTool(MapCanvas::Tool::MoveFeatures); m_mapView->canvas()->setFocus(); },
            nullptr, [this] { return m_mapView->canvas()->tool() == MapCanvas::Tool::MoveFeatures; }});
    auto hasEditableSelection = [this] {
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->selectedCount())
                return true; // made editable automatically when the command runs
        return false;
    };
    c->add({"edit.rotate", tr("Rotate"), "c-rotate",
            tr("Rotate: drag around the circle to turn the selected features (Shift: 15° steps)"), {},
            [this] {
                m_mapView->canvas()->setTool(MapCanvas::Tool::RotateFeatures);
                m_mapView->canvas()->setFocus();
                if (m_doc->totalSelected() == 0)
                    statusBar()->showMessage(tr("Rotate: select the features first, then drag around the circle."), 6000);
            },
            nullptr, [this] { return m_mapView->canvas()->tool() == MapCanvas::Tool::RotateFeatures; }});
    c->add({"edit.rotate_by", tr("Rotate By Angle"), "c-rotate", tr("Rotate the selected features by an angle you type"), {},
            [this] {
                bool ok = false;
                const double a = QInputDialog::getDouble(this, tr("Rotate"), tr("Angle (degrees, counter-clockwise):"),
                                                         90, -360, 360, 3, &ok);
                if (ok)
                    m_edit->rotateSelected(a);
            },
            hasEditableSelection});
    c->add({"edit.scale", tr("Scale"), "c-scale", tr("Scale the selected features about their centre"), {},
            [this] {
                bool ok = false;
                const double f = QInputDialog::getDouble(this, tr("Scale"), tr("Scale factor:"), 1.5, 0.001, 1000, 4, &ok);
                if (ok)
                    m_edit->scaleSelected(f);
            },
            hasEditableSelection});
    c->add({"edit.reshape", tr("Reshape"), "c-reshape",
            tr("Select one line/polygon, then draw a line that leaves and re-enters it to reshape it"), {},
            [this] {
                m_sketchPurpose = SketchPurpose::Reshape;
                m_sketch->start(Sketch::Tool::Line);
                m_mapView->canvas()->setTool(MapCanvas::Tool::Sketch);
                m_mapView->canvas()->setFocus();
                statusBar()->showMessage(tr("Reshape: draw the new boundary section, F2 to finish, Esc to cancel"));
            },
            hasEditableSelection});
    c->add({"edit.split", tr("Split"), "c-split",
            tr("Select lines or polygons, then draw a line across them to split them (only the selected features are cut)"),
            {},
            [this] {
                m_sketchPurpose = SketchPurpose::Split;
                m_sketch->start(Sketch::Tool::Line);
                m_mapView->canvas()->setTool(MapCanvas::Tool::Sketch);
                m_mapView->canvas()->setFocus();
                statusBar()->showMessage(tr("Split: draw the cutting line, F2 to finish, Esc to cancel"));
            }});
    c->add({"edit.merge", tr("Merge"), "c-merge", tr("Merge the selected features of one editable layer"), {},
            [this] {
                if (const QString err = m_edit->mergeSelected(); !err.isEmpty())
                    QMessageBox::information(this, tr("Merge"), err);
            },
            hasEditableSelection});
    c->add({"edit.vertices", tr("Edit Vertices"), "c-edit-vertices",
            tr("Click a feature of an editable layer: drag vertices, Ctrl+click to add, Delete/right-click to remove, F2 to finish"),
            {},
            [this] { m_mapView->canvas()->setTool(MapCanvas::Tool::Vertices); m_mapView->canvas()->setFocus(); },
            nullptr, [this] { return m_mapView->canvas()->tool() == MapCanvas::Tool::Vertices; }});
    c->add({"edit.delete", tr("Delete"), "c-delete", tr("Delete the selected features (undoable)"),
            QKeySequence(Qt::Key_Delete), [this] { m_edit->deleteSelected(); }, [this] { return m_doc->totalSelected() > 0; }});
    c->add({"edit.attributes", tr("Attributes"), "c-attributes", tr("Attributes pane: view and edit the attributes of the selected features"),
            QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this] {
                showDock(m_attributesDock);
                m_attributes->refresh();
            }});

    // Imagery
    c->add({"imagery.add_raster", tr("Add Raster"), "c-add-raster", tr("Add GeoTIFF / COG / IMG / JPEG2000 / VRT imagery"),
            {}, [this] { addData(); }});
    planned("imagery.swipe", tr("Swipe"), "columns-2", tr("Swipe between imagery and vectors"), tr("Phase 17"));
    planned("imagery.transparency", tr("Transparency"), "blend", tr("Layer transparency"), tr("Phase 5"));

    // Data
    auto design = [this](DataDesignDialog::Page page) {
        MapLayerPtr l = m_doc->at(m_contents->selectedLayerIndex());
        if (!l || l->kind() != MapLayer::Kind::Vector) {
            QMessageBox::information(this, tr("Data Design"), tr("Select a feature layer in Contents first."));
            return;
        }
        DataDesignDialog dlg(l->source, l->subLayer, l->name, page, this);
        dlg.exec();
    };
    c->add({"data.fields", tr("Fields"), "table", tr("Fields of the selected layer (name, alias, type, domain)"), {},
            [design] { design(DataDesignDialog::Page::Fields); }});
    c->add({"data.domains", tr("Domains"), "list-checks", tr("Coded value and range domains of the dataset"), {},
            [design] { design(DataDesignDialog::Page::Domains); }});
    c->add({"data.subtypes", tr("Subtypes"), "tags", tr("Subtypes of the selected layer"), {},
            [design] { design(DataDesignDialog::Page::Subtypes); }});
    planned("data.versions", tr("Version History"), "history", tr("Data versions of this project"), tr("Phase 15"));

    // QC
    c->add({"qc.road_network", tr("Check Road Network"), "network",
            tr("Dangles, undershoots, overshoots, duplicates and disconnected parts of a road centerline layer"), {},
            [this] { m_gp->openTool(GeoprocessingPane::Tool::CheckRoadNetwork, m_contents->selectedLayerIndex()); showDock(m_gpDock); }});
    // Data Reviewer (CR2 P6)
    c->add({"qc.run", tr("Run Rules"), "c-run", tr("Run the project's reviewer rules (geometry, attributes, domains, overlaps, gaps, dangles...)"),
            {}, [this] { showDock(m_reviewerDock); m_reviewer->runRules(); }});
    c->add({"qc.rules", tr("Rule Manager"), "list-checks", tr("Define the project's reviewer rules"), {},
            [this] { m_reviewer->manageRules(); }});
    c->add({"qc.results", tr("Reviewer Results"), "table", tr("Reviewer Results pane and Error Inspector"), {},
            [this] { showDock(m_reviewerDock); }});
    c->add({"qc.prev", tr("Previous Error"), "arrow-left", tr("Zoom to the previous reviewer result"), {},
            [this] { showDock(m_reviewerDock); m_reviewer->next(-1); }});
    c->add({"qc.next", tr("Next Error"), "arrow-right", tr("Zoom to the next reviewer result"), {},
            [this] { showDock(m_reviewerDock); m_reviewer->next(1); }});
    c->add({"qc.compare", tr("Compare Runs"), "columns-2", tr("New, fixed and remaining errors between two runs"), {},
            [this] { showDock(m_reviewerDock); m_reviewer->compareRuns(); }});
    c->add({"qc.reports", tr("Report"), "file-text", tr("Export a reviewer run to Excel, CSV or PDF"), {},
            [this] { m_reviewer->exportReport(); }});

    // Clipboard (layers; feature copy/paste arrives with editing)
    auto selectedLayer = [this] { return m_doc->at(m_contents->selectedLayerIndex()); };
    c->add({"layer.copy", tr("Copy"), "c-copy", tr("Copy the selected layer"), {},
            [this] { onLayerCommand(QStringLiteral("copy"), m_contents->selectedLayerIndex()); },
            [selectedLayer] { return static_cast<bool>(selectedLayer()); }});
    c->add({"layer.paste", tr("Paste"), "c-paste", tr("Paste the copied layer into the map"), {},
            [this] { onLayerCommand(QStringLiteral("paste"), -1); }, [this] { return !m_layerClipboard.isEmpty(); }});
    c->add({"layer.copy_path", tr("Copy Path"), "c-copy-path", tr("Copy the data source path of the selected layer"), {},
            [selectedLayer] {
                if (MapLayerPtr l = selectedLayer())
                    QApplication::clipboard()->setText(l->basemapId.isEmpty() ? l->source : l->name);
            },
            [selectedLayer] { return static_cast<bool>(selectedLayer()); }});
    c->add({"layer.zoom", tr("Zoom To Layer"), "c-zoom-layer", tr("Zoom to the selected layer"), {},
            [this, selectedLayer] {
                if (MapLayerPtr l = selectedLayer(); l && !l->extent.isNull())
                    m_mapView->canvas()->setExtent(l->extent);
            },
            [selectedLayer] { return static_cast<bool>(selectedLayer()); }});
    c->add({"view.identify", tr("Identify"), "info", tr("Show the Identify pane"), {}, [this] { showDock(m_identifyDock); }});
    c->add({"gp.export", tr("Export Features"), "c-export", tr("Copy a layer to a new dataset"), {},
            [this] { m_gp->openToolByName(QStringLiteral("ExportFeatures_conversion")); showDock(m_gpDock); }});
    planned("analysis.history", tr("History"), "c-history", tr("Geoprocessing history"), tr("Phase 13"));
    c->add({"analysis.spatial_join", tr("Spatial Join"), "c-spatial-join", tr("Join attributes of one layer to another by location"), {},
            [this] { m_gp->openToolByName(QStringLiteral("SpatialJoin_analysis")); showDock(m_gpDock); }});
    planned("insert.new_report", tr("New Report"), "file-text", tr("Create a report"), tr("Phase 19"));
    c->add({"imagery.georeference", tr("Georeference"), "crosshair",
            tr("Align a raster with control points (1st/2nd/3rd order, spline), RMS error, save"), {},
            [this] { showDock(m_georefDock); }});
    c->add({"imagery.build_overviews", tr("Build Pyramids"), "layers",
            tr("Build overviews (.ovr) for the selected raster so it draws fast when zoomed out"), {}, [this] {
                MapLayerPtr l = m_doc->at(m_contents->selectedLayerIndex());
                if (!l || l->kind() != MapLayer::Kind::Raster || !l->basemapId.isEmpty()) {
                    QMessageBox::information(this, tr("Build Pyramids"), tr("Select a raster layer in Contents first."));
                    return;
                }
                const QString src = l->source;
                statusBar()->showMessage(tr("Building pyramids for %1...").arg(l->name));
                auto *w = new QFutureWatcher<gp::Result>(this);
                connect(w, &QFutureWatcher<gp::Result>::finished, this, [this, w] {
                    const gp::Result r = w->result();
                    w->deleteLater();
                    statusBar()->showMessage(r.messages.join(" "), 10000);
                    m_mapView->canvas()->refresh();
                });
                auto cancel = m_cancelLoads;
                w->setFuture(QtConcurrent::run([src, cancel] { return gp::buildOverviews(src, *cancel, {}); }));
            }});
    planned("data.definition_query", tr("Definition Query"), "list-filter", tr("Show only features matching a query"),
            tr("Phase 5"));

    // Share ▸ Output
    c->add({"share.export_map", tr("Export Map"), "geox-export", tr("Save the current map view as PNG, JPEG or TIFF"),
            {}, [this] { exportMapImage(); }});
    c->add({"share.capture", tr("Capture To Clipboard"), "copy", tr("Copy the current map view as an image"), {},
            [this] { captureMapToClipboard(); }});
    planned("share.print", tr("Print Map"), "file-text", tr("Print the map"), tr("Phase 19"));
    planned("share.package_project", tr("Project"), "file-output", tr("Package the project with its data"), tr("Phase 19"));
    planned("share.package_layer", tr("Layer"), "layers", tr("Package a layer with its data"), tr("Phase 19"));

    // --- Pro "Tools" gallery (Edit tab). Behaviour of each tool: docs/ui/edit-tools.md -----------------
    auto needSel = [hasEditableSelection] { return hasEditableSelection(); };
    auto report = [this](const QString &err) {
        if (!err.isEmpty())
            QMessageBox::information(this, tr("Edit"), err);
    };
    auto startPurpose = [this](SketchPurpose purpose, Sketch::Tool tool, const QString &hint) {
        m_sketchPurpose = purpose;
        m_sketch->start(tool);
        m_mapView->canvas()->setTool(MapCanvas::Tool::Sketch);
        m_mapView->canvas()->setFocus();
        statusBar()->showMessage(hint);
    };
    auto pickLayer = [this](VectorLayer::GeometryKind kind, const QString &title) -> std::shared_ptr<VectorLayer> {
        QStringList names;
        QList<std::shared_ptr<VectorLayer>> layers;
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable() && vl->geometryKind() == kind) {
                names << vl->name;
                layers << vl;
            }
        if (layers.isEmpty()) {
            QMessageBox::information(this, title, tr("No editable layer of the right type. Create one with Edit ▸ Create ▸ New Feature Class."));
            return {};
        }
        bool ok = false;
        const QString n = QInputDialog::getItem(this, title, tr("Target layer:"), names, 0, false, &ok);
        return ok ? layers.value(names.indexOf(n)) : nullptr;
    };
    c->add({"edit.move_to", tr("Move To"), "crosshair", tr("Move the selection so its centre lands on a typed X,Y location"), {},
            [this, report] {
                const QPointF c0 = m_mapView->canvas()->extent().center();
                bool ok1 = false, ok2 = false;
                const double x = QInputDialog::getDouble(this, tr("Move To"), tr("X:"), c0.x(), -1e12, 1e12, 4, &ok1);
                if (!ok1)
                    return;
                const double y = QInputDialog::getDouble(this, tr("Move To"), tr("Y:"), c0.y(), -1e12, 1e12, 4, &ok2);
                if (ok2)
                    report(m_edit->moveSelectedTo({x, y}));
            }, needSel});
    c->add({"edit.transform", tr("Transform"), "scaling", tr("Shift, rotate and scale the selection together (similarity transformation)"), {},
            [this, report] {
                QDialog dlg(this);
                dlg.setWindowTitle(tr("Transform"));
                auto *f = new QFormLayout(&dlg);
                auto spin = [&](double v, double lo, double hi) { auto *s = new QDoubleSpinBox(&dlg); s->setRange(lo, hi); s->setDecimals(4); s->setValue(v); return s; };
                auto *dx = spin(0, -1e9, 1e9), *dy = spin(0, -1e9, 1e9), *rot = spin(0, -360, 360), *sc = spin(1, 0.0001, 10000);
                f->addRow(tr("Shift X"), dx); f->addRow(tr("Shift Y"), dy); f->addRow(tr("Rotation (°)"), rot); f->addRow(tr("Scale"), sc);
                auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
                f->addRow(bb);
                connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                if (dlg.exec() == QDialog::Accepted)
                    report(m_edit->transformSelected(dx->value(), dy->value(), rot->value(), sc->value()));
            }, needSel});
    c->add({"edit.replace_geometry", tr("Replace Geometry"), "pen-tool", tr("Draw a new shape for the selected feature (keeps its attributes and ID)"), {},
            [startPurpose] { startPurpose(SketchPurpose::ReplaceGeometry, Sketch::Tool::Line, tr("Replace Geometry: draw the new shape, F2 to finish")); }, needSel});
    c->add({"edit.continue", tr("Continue Feature"), "spline", tr("Extend the selected line from its nearest end with new vertices"), {},
            [startPurpose] { startPurpose(SketchPurpose::Continue, Sketch::Tool::Line, tr("Continue: click new vertices from the line end, F2 to finish")); }, needSel});
    c->add({"edit.extend_trim", tr("Extend or Trim"), "arrow-right", tr("Selected lines: click a target line to extend them to it, or trim them where they cross it"), {},
            [this] {
                m_pickPurpose = PickPurpose::ExtendTrim;
                m_mapView->canvas()->setTool(MapCanvas::Tool::PickPoint);
                statusBar()->showMessage(tr("Extend or Trim: click the target line"));
            }, needSel});
    c->add({"edit.generalize", tr("Generalize"), "waypoints", tr("Remove vertices within a tolerance (Douglas-Peucker, keeps topology)"), {},
            [this, report] {
                bool ok = false;
                const double t = QInputDialog::getDouble(this, tr("Generalize"), tr("Offset tolerance (map units):"), 1.0, 0, 1e9, 4, &ok);
                if (ok)
                    report(m_edit->generalizeSelected(t));
            }, needSel});
    c->add({"edit.line_intersection", tr("Line Intersection"), "network", tr("Split the selected lines where they cross each other"), {},
            [this, report] { report(m_edit->planarizeSelected()); }, needSel});
    c->add({"edit.divide", tr("Divide"), "split", tr("Divide each selected line into N equal parts"), {},
            [this, report] {
                bool ok = false;
                const int n = QInputDialog::getInt(this, tr("Divide"), tr("Number of parts:"), 2, 2, 1000, 1, &ok);
                if (ok)
                    report(m_edit->divideSelected(n));
            }, needSel});
    c->add({"edit.clip", tr("Clip"), "scissors",
            tr("Clip the features that touch the selected feature(s): Discard, Preserve, Contain or Split (like ArcGIS Pro)"), {},
            [this] { openClipTool(); }});
    c->add({"edit.explode", tr("Explode"), "layers", tr("Split multipart features into single-part features"), {},
            [this, report] { report(m_edit->explodeSelected()); }, needSel});
    c->add({"edit.planarize", tr("Planarize"), "network", tr("Node the selected lines at every intersection"), {},
            [this, report] { report(m_edit->planarizeSelected()); }, needSel});
    c->add({"edit.buffer", tr("Buffer"), "circle-dashed", tr("Create buffer polygons around the selection in a polygon layer"), {},
            [this, report, pickLayer] {
                auto target = pickLayer(VectorLayer::GeometryKind::Polygon, tr("Buffer"));
                if (!target)
                    return;
                bool ok = false;
                const double d = QInputDialog::getDouble(this, tr("Buffer"), tr("Distance (map units):"), 10, -1e9, 1e9, 3, &ok);
                if (ok)
                    report(m_edit->bufferSelected(d, target));
            }, needSel});
    c->add({"edit.copy_parallel", tr("Copy Parallel"), "copy", tr("Create parallel copies of the selected lines at a distance"), {},
            [this, report] {
                bool ok = false;
                const double d = QInputDialog::getDouble(this, tr("Copy Parallel"), tr("Distance (+ left, − right):"), 5, -1e9, 1e9, 3, &ok);
                if (!ok)
                    return;
                const bool both = QMessageBox::question(this, tr("Copy Parallel"), tr("Copy on both sides?")) == QMessageBox::Yes;
                report(m_edit->copyParallelSelected(d, both));
            }, needSel});
    c->add({"edit.offset", tr("Offset"), "move", tr("Move the selected lines sideways (or grow/shrink polygons) by a distance"), {},
            [this, report] {
                bool ok = false;
                const double d = QInputDialog::getDouble(this, tr("Offset"), tr("Distance (+ left/grow, − right/shrink):"), 5, -1e9, 1e9, 3, &ok);
                if (ok)
                    report(m_edit->offsetSelected(d));
            }, needSel});
    c->add({"edit.construct_polygons", tr("Construct Polygons"), "square-stack", tr("Build polygons from the areas enclosed by the selected lines"), {},
            [this, report, pickLayer] {
                if (auto target = pickLayer(VectorLayer::GeometryKind::Polygon, tr("Construct Polygons")))
                    report(m_edit->constructPolygonsFromSelected(target));
            }, needSel});
    c->add({"edit.array", tr("Array"), "layout-dashboard", tr("Copy the selection in a grid of rows and columns"), {},
            [this, report] {
                QDialog dlg(this);
                dlg.setWindowTitle(tr("Array"));
                auto *f = new QFormLayout(&dlg);
                auto *rows = new QSpinBox(&dlg); rows->setRange(1, 1000); rows->setValue(2);
                auto *cols = new QSpinBox(&dlg); cols->setRange(1, 1000); cols->setValue(3);
                auto *dx = new QDoubleSpinBox(&dlg); dx->setRange(-1e9, 1e9); dx->setValue(20);
                auto *dy = new QDoubleSpinBox(&dlg); dy->setRange(-1e9, 1e9); dy->setValue(20);
                f->addRow(tr("Rows"), rows); f->addRow(tr("Columns"), cols); f->addRow(tr("Column spacing (X)"), dx); f->addRow(tr("Row spacing (Y)"), dy);
                auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
                f->addRow(bb);
                connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                if (dlg.exec() == QDialog::Accepted)
                    report(m_edit->arraySelected(rows->value(), cols->value(), dx->value(), dy->value()));
            }, needSel});
    c->add({"edit.copy_features", tr("Copy Features"), "copy", tr("Copy the selected features (Ctrl+C on the map)"), {},
            [this] {
                const int n = m_edit->copySelected();
                statusBar()->showMessage(n ? tr("%n feature(s) copied. Ctrl+V pastes into the active template's layer, "
                                                "Ctrl+Shift+V asks for the layer.", nullptr, n)
                                           : tr("Select features to copy."), 6000);
            }});
    auto paste = [this](bool special) {
        if (!m_edit->hasCopiedFeatures()) {
            statusBar()->showMessage(tr("Nothing to paste: select features and press Ctrl+C first."), 5000);
            return;
        }
        // Target: the active Create Features template, else the first editable layer of the right type
        // (Paste Special always asks: layer and template).
        QVariantMap tmpl;
        bool keep = true;
        std::shared_ptr<VectorLayer> target = special ? nullptr : m_create->currentLayer();
        if (target && target->geometryKind() != m_edit->copiedKind())
            target.reset();
        if (target)
            tmpl = m_create->currentTemplateValues(); // fills fields the copy has no value for
        if (!target) {
            bool any = false;
            for (const MapLayerPtr &l : m_doc->layers())
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->geometryKind() == m_edit->copiedKind())
                    any = true;
            if (!any) {
                QMessageBox::information(this, tr("Paste"), tr("No layer in the map has the geometry type of the copied features."));
                return;
            }
            PasteSpecialDialog dlg(m_doc, m_edit->copiedKind(), m_edit->copiedCount(), this);
            if (dlg.exec() != QDialog::Accepted || !dlg.layer())
                return;
            target = dlg.layer();
            tmpl = dlg.templateValues();
            keep = dlg.keepAttributes();
        }
        target = ensureEditable(target); // Pro: editing starts automatically
        if (!target)
            return;
        if (const QString e = m_edit->pasteFeatures(target, tmpl, special, keep); !e.isEmpty())
            QMessageBox::warning(this, tr("Paste"), e);
        else
            statusBar()->showMessage(tr("Pasted into %1 (pending until Save; Ctrl+Z undoes).").arg(target->name), 6000);
    };
    c->add({"edit.paste_features", tr("Paste Features"), "clipboard", tr("Paste copied features into the active template's layer (Ctrl+V on the map)"), {},
            [paste] { paste(false); }});
    c->add({"edit.paste_special", tr("Paste Special"), "clipboard", tr("Paste copied features into a layer you choose (Ctrl+Shift+V on the map)"), {},
            [paste] { paste(true); }});
    c->add({"edit.mirror", tr("Mirror"), "columns-2", tr("Draw a mirror line (two points): mirrored copies of the selection are created"), {},
            [startPurpose] { startPurpose(SketchPurpose::Mirror, Sketch::Tool::Line, tr("Mirror: click two points for the mirror line, F2 to finish")); }, needSel});
    c->add({"edit.geodetic", tr("Construct Geodetic"), "globe", tr("Create a geodesic (great-circle) line between two clicked points"), {},
            [startPurpose] { startPurpose(SketchPurpose::Geodetic, Sketch::Tool::Line, tr("Construct Geodetic: click start and end, F2 to finish")); }});
    planned("edit.annotation", tr("Annotation"), "c-annotation", tr("Edit annotation features"), tr("not planned (annotation classes are out of scope)"));
    planned("edit.align_edge", tr("Align Edge"), "arrow-right", tr("Snap an edge of one feature to another"), tr("a later phase"));
    planned("edit.align_features", tr("Align Features"), "arrow-left", tr("Align features along a line"), tr("a later phase"));
    planned("edit.fillet", tr("Fillet"), "spline", tr("Round the corner between two lines with an arc"), tr("a later phase"));
    planned("edit.duplicate_vertical", tr("Duplicate Vertical"), "copy", tr("Copy features at another Z"), tr("not planned (3D is out of scope, spec 1.3)"));

    // Help
    c->add({"help.shortcuts", tr("Shortcuts"), "keyboard", tr("List all commands and shortcuts"),
            QKeySequence(Qt::Key_F12), [this] { showShortcuts(); }});
    c->add({"help.about", tr("About"), "info", tr("About GEOX"), {}, [this] { showAbout(); }});
    planned("help.diagnostics", tr("Export Logs"), "file-text", tr("Export diagnostics for support"), tr("Phase 20"));
}

void MainWindow::populateModifyPane()
{
        auto acts = [this](std::initializer_list<const char *> ids) {
            QList<QAction *> out;
            for (const char *id : ids)
                if (QAction *a = m_commands->action(QString::fromLatin1(id)))
                    out << a;
            return out;
        };
        m_modify->setCategories(
            {{tr("Alignment"), acts({"edit.move", "edit.rotate", "edit.scale", "edit.annotation", "edit.transform",
                                     "edit.align_edge", "edit.align_features", "edit.move_to"})},
             {tr("Reshape"), acts({"edit.vertices", "edit.reshape", "edit.replace_geometry", "edit.continue", "edit.extend_trim",
                                   "edit.fillet", "edit.generalize", "edit.line_intersection"})},
             {tr("Divide"), acts({"edit.split", "edit.divide", "edit.clip", "edit.explode", "edit.planarize"})},
             {tr("Construct"), acts({"edit.merge", "edit.buffer", "edit.copy_parallel", "edit.construct_polygons", "edit.offset",
                                     "edit.duplicate_vertical", "edit.array", "edit.mirror", "edit.geodetic"})},
             {tr("Clipboard"), acts({"edit.copy_features", "edit.paste_features", "edit.paste_special"})},
             {tr("Attributes"), acts({"edit.attributes"})},
             {tr("Delete"), acts({"edit.delete"})},
             {tr("Data Repair"), acts({"edit.repair", "analysis.validate_geom"})},
             {tr("Sketch Helpers"), acts({"edit.trace", "edit.snapping", "edit.map_topology"})}});
}

void MainWindow::buildTopBar()
{
    auto *top = new QWidget(this);
    top->setObjectName("TopBar");
    top->setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(top);
    h->setContentsMargins(6, 3, 8, 3);
    h->setSpacing(2);

    // GEOX mark (brand symbol + wordmark for dark backgrounds) on the navy header.
    m_brandMark = new QLabel(top);
    m_brandMark->setObjectName("BrandMark");
    m_brandMark->setPixmap(Theme::brand(Theme::mode() == Theme::Mode::Dark ? QStringLiteral("GEOX-wordmark-for-dark-bg.svg")
                                                                           : QStringLiteral("GEOX-wordmark-color.svg"),
                                        QSize(0, 18)));
    m_brandMark->setToolTip(QStringLiteral("GEOX %1 · Explore. Map. Decide.").arg(QStringLiteral(CARTOVA_VERSION)));
    h->addWidget(m_brandMark);
    h->addSpacing(10);
    auto *sep = new QFrame(top);
    sep->setFixedSize(1, 18);
    sep->setObjectName(QStringLiteral("TopSep"));
    sep->setStyleSheet(QStringLiteral("background: %1;").arg(Theme::tokens().border.name()));
    m_topSep = sep;
    h->addWidget(sep);
    h->addSpacing(6);

    // Quick Access Toolbar: white icons on navy (they follow their command's state and tooltip).
    for (const char *id : {"project.new", "project.open", "project.save", "edit.undo", "edit.redo"}) {
        auto *b = new QToolButton(top);
        QAction *act = m_commands->action(id);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setProperty("geoxIcon", m_commands->spec(id) ? m_commands->spec(id)->icon : QString());
        b->setIcon(Theme::icon(b->property("geoxIcon").toString(), Theme::tokens().chromeText));
        b->setToolTip(act->toolTip());
        b->setEnabled(act->isEnabled());
        connect(b, &QToolButton::clicked, act, &QAction::trigger);
        connect(act, &QAction::changed, b, [b, act] {
            b->setEnabled(act->isEnabled());
            b->setToolTip(act->toolTip());
        });
        m_quickAccess << b;
        h->addWidget(b);
    }
    h->addStretch(1);

    m_projectTitle = new QLabel(top);
    m_projectTitle->setObjectName("ProjectTitle");
    h->addWidget(m_projectTitle);
    h->addSpacing(14);

    m_search = new CommandSearch(m_commands, top);
    h->addWidget(m_search);
    h->addStretch(1);

    auto *wrapper = new QWidget(this);
    auto *v = new QVBoxLayout(wrapper);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    v->addWidget(top);
    m_ribbon = new Ribbon(wrapper);
    v->addWidget(m_ribbon);
    setMenuWidget(wrapper);
}

void MainWindow::buildRibbon()
{
    // Same tabs, groups and order as ArcGIS Pro, limited to what Cartova does (or will do soon).
    // Planned commands are shown disabled with their phase in the tooltip.
    auto a = [this](const char *id) { return m_commands->action(id); };

    auto *project = m_ribbon->addTab(tr("Project"));
    {
        auto *g = project->addGroup(tr("Project"));
        g->addLarge(a("project.new"));
        g->addLarge(a("project.open"));
        g->addSmallColumn({a("project.save"), a("project.save_as"), a("project.settings")});
        g = project->addGroup(tr("Data"));
        g->addLarge(a("project.backups"));
        g->addLarge(a("project.auto_backup"));
        g = project->addGroup(tr("Options"));
        g->addLarge(a("help.shortcuts"));
    }

    auto *map = m_ribbon->addTab(tr("Map"));
    {
        auto *g = map->addGroup(tr("Clipboard"));
        g->addLarge(a("layer.paste"));
        g->addSmallColumn({a("layer.copy"), a("layer.copy_path")});
        g = map->addGroup(tr("Navigate"));
        g->addLarge(a("map.explore"));
        g->addSmallColumn({a("map.full_extent"), a("map.prev_extent"), a("map.next_extent")});
        g->addSmallColumn({a("map.zoom_in"), a("map.zoom_out"), a("layer.zoom")});
        g->addLarge(a("map.bookmarks"));
        g->addLarge(a("map.goto_xy"));
        g = map->addGroup(tr("Layer"));
        g->addLarge(a("map.basemap"));
        g->addLarge(a("map.add_data"));
        g->addSmallColumn({a("map.add_gdb"), a("imagery.add_raster"), a("map.coordinate_system")});
        g = map->addGroup(tr("Selection"));
        g->addLarge(a("map.select"));
        g->addLarge(a("map.select_attr"));
        g->addLarge(a("map.select_loc"));
        g->addSmallColumn({a("view.attribute_table"), a("map.clear_sel"), a("map.zoom_sel")});
        g = map->addGroup(tr("Templates"));
        g->addLarge(a("map.templates"));
        g = map->addGroup(tr("Inquiry"));
        g->addLarge(a("map.measure"));
        g->addLarge(a("map.identify"));
    }

    auto *insert = m_ribbon->addTab(tr("Insert"));
    {
        auto *g = insert->addGroup(tr("Project"));
        g->addLarge(a("insert.new_map"));
        g->addLarge(a("insert.new_notebook"));
        g->addSmallColumn({a("insert.new_report"), a("insert.table")});
        g = insert->addGroup(tr("Connections"));
        g->addLarge(a("project.add_database"));
        g->addLarge(a("project.add_folder"));
        g->addLarge(a("project.create_enterprise"));
        g = insert->addGroup(tr("Data"));
        g->addLarge(a("project.import"));
        g = insert->addGroup(tr("Places"));
        g->addLarge(a("insert.bookmark"));
    }

    auto *analysis = m_ribbon->addTab(tr("Analysis"));
    {
        auto *g = analysis->addGroup(tr("Geoprocessing"));
        g->addLarge(a("analysis.history"));
        g->addLarge(a("analysis.tools"));
        g->addLarge(a("analysis.environments"));
        g->addLarge(a("analysis.python"));
        g = analysis->addGroup(tr("Tools"));
        g->addLarge(a("analysis.buffer"));
        g->addLarge(a("analysis.spatial_join"));
        g->addLarge(a("analysis.clip"));
        g->addSmallColumn({a("analysis.intersect"), a("analysis.union"), a("analysis.erase")});
        g->addSmallColumn({a("analysis.dissolve"), a("gp.export")});
        g->addSmallColumn({a("gp.define_projection"), a("gp.project"), a("gp.project_raster")});
        g = analysis->addGroup(tr("Validation"));
        g->addLarge(a("analysis.validate_geom"));
        g->addLarge(a("analysis.validate_topo"));
    }

    auto *view = m_ribbon->addTab(tr("View"));
    {
        auto *g = view->addGroup(tr("Windows"));
        g->addLarge(a("view.reset_panes"));
        g->addLarge(a("view.catalog"));
        g->addLarge(a("view.contents"));
        g->addLarge(a("analysis.tools"));
        g->addLarge(a("view.attribute_table"));
        g->addSmallColumn({a("view.symbology"), a("view.identify"), a("view.history")});
        g->addSmallColumn({a("view.editing"), a("view.qc")});
        g = view->addGroup(tr("Accessibility"));
        g->addSmallColumn({a("view.theme_light"), a("view.theme_dark"), a("view.reduce_motion")});
        g->addSmallColumn({a("view.collapse_ribbon"), a("app.command_search")});
    }

    auto *edit = m_ribbon->addTab(tr("Edit"));
    {
        auto *g = edit->addGroup(tr("Clipboard"));
        g->addLarge(a("layer.paste"));
        g->addSmallColumn({a("layer.copy"), a("layer.copy_path")});
        g = edit->addGroup(tr("Manage Edits"));
        g->addLarge(a("edit.save_edits"));
        g->addLarge(a("edit.discard_edits"));
        g->addSmallColumn({a("edit.undo"), a("edit.redo")});
        g = edit->addGroup(tr("Snapping"));
        g->addLarge(a("edit.snapping"));
        g->addLarge(a("edit.map_topology"));
        g = edit->addGroup(tr("Features"));
        g->addLarge(a("edit.create"));
        g->addLarge(a("edit.modify"));
        g->addLarge(a("edit.delete"));
        g = edit->addGroup(tr("Selection"));
        g->addLarge(a("map.select"));
        g->addSmallColumn({a("edit.attributes"), a("map.clear_sel"), a("map.zoom_sel")});
        g = edit->addGroup(tr("Tools"));
        // Same gallery as ArcGIS Pro's Modify Features: favourites + categories.
        g->addGallery({a("edit.move"), a("edit.annotation"), a("edit.vertices"), a("edit.reshape"), a("edit.merge"), a("edit.split")},
                      {{tr("Alignment"), {a("edit.move"), a("edit.rotate"), a("edit.scale"), a("edit.annotation"), a("edit.transform"),
                                          a("edit.align_edge"), a("edit.align_features"), a("edit.move_to")}},
                       {tr("Reshape"), {a("edit.vertices"), a("edit.reshape"), a("edit.replace_geometry"), a("edit.continue"),
                                        a("edit.extend_trim"), a("edit.fillet"), a("edit.generalize"), a("edit.line_intersection")}},
                       {tr("Divide"), {a("edit.split"), a("edit.divide"), a("edit.clip"), a("edit.explode"), a("edit.planarize")}},
                       {tr("Construct"), {a("edit.merge"), a("edit.buffer"), a("edit.copy_parallel"), a("edit.construct_polygons"),
                                          a("edit.offset"), a("edit.duplicate_vertical"), a("edit.array"), a("edit.mirror"),
                                          a("edit.geodetic")}},
                       {tr("Sketch Helpers"), {a("edit.trace"), a("edit.snapping")}}});
        g = edit->addGroup(tr("Corrections"));
        g->addLarge(a("edit.repair"));
        g->addLarge(a("analysis.validate_geom"));
    }

    auto *imagery = m_ribbon->addTab(tr("Imagery"));
    {
        auto *g = imagery->addGroup(tr("Alignment"));
        g->addLarge(a("imagery.georeference"));
        g = imagery->addGroup(tr("Layer"));
        g->addLarge(a("imagery.add_raster"));
        g->addLarge(a("map.basemap"));
        g = imagery->addGroup(tr("Tools"));
        g->addLarge(a("imagery.build_overviews"));
        g->addSmallColumn({a("imagery.swipe"), a("imagery.transparency"), a("gp.project_raster")});
    }

    auto *share = m_ribbon->addTab(tr("Share"));
    {
        auto *g = share->addGroup(tr("Package"));
        g->addLarge(a("share.package_project"));
        g->addLarge(a("share.package_layer"));
        g = share->addGroup(tr("Save As"));
        g->addLarge(a("project.save_as"));
        g = share->addGroup(tr("Output"));
        g->addLarge(a("share.print"));
        g->addLarge(a("share.export_map"));
        g->addLarge(a("share.capture"));
    }

    // QC tab (0.19.0): topology, data review rules, checks, the Error Inspector and reports in one place.
    auto *qc = m_ribbon->addTab(tr("QC"));
    {
        auto *g = qc->addGroup(tr("Topology"));
        g->addLarge(a("qc.topology_rules"));
        g->addLarge(a("analysis.validate_topo"));
        g->addSmallColumn({a("qc.validate_extent")});
        g = qc->addGroup(tr("Data Reviewer"));
        g->addLarge(a("qc.rules"));
        g->addLarge(a("qc.run_all"));
        g = qc->addGroup(tr("Checks"));
        g->addLarge(a("analysis.validate_geom"));
        g->addLarge(a("qc.road_network"));
        g->addSmallColumn({a("edit.repair"), a("map.select_attr"), a("map.select_loc")});
        g = qc->addGroup(tr("Error Inspector"));
        g->addLarge(a("qc.results"));
        g->addLarge(a("qc.fix"));
        g->addSmallColumn({a("qc.prev"), a("qc.next"), a("qc.compare")});
        g = qc->addGroup(tr("Reports"));
        g->addLarge(a("qc.reports"));
    }

    // Plugins tab (0.20.0): Plugin Manager, then one group per enabled plugin (added by loadEnabledPlugins).
    m_pluginsPage = m_ribbon->addTab(tr("Plugins"));
    m_pluginsPage->addGroup(tr("Manage"))->addLarge(a("plugins.manager"));

    auto *help = m_ribbon->addTab(tr("Help"));
    {
        auto *g = help->addGroup(tr("Help"));
        g->addLarge(a("help.shortcuts"));
        g->addLarge(a("help.about"));
        g->addLarge(a("help.diagnostics"));
    }

    // Contextual tabs: shown while a layer is selected in Contents (Pro: Feature Layer / Data).
    auto *featureLayer = m_ribbon->addContextualTab(tr("Feature Layer"));
    {
        auto *g = featureLayer->addGroup(tr("Appearance"));
        g->addLarge(a("view.symbology"));
        g->addLarge(a("layer.import_symbology"));
        g->addLarge(a("layer.zoom"));
        g = featureLayer->addGroup(tr("Selection"));
        g->addLarge(a("map.select_attr"));
        g->addSmallColumn({a("map.clear_sel"), a("map.zoom_sel")});
    }
    auto *dataTab = m_ribbon->addContextualTab(tr("Data"));
    {
        auto *g = dataTab->addGroup(tr("Table"));
        g->addLarge(a("view.attribute_table"));
        g->addLarge(a("data.definition_query"));
        g = dataTab->addGroup(tr("Design"));
        g->addLarge(a("data.fields"));
        g->addSmallColumn({a("data.domains"), a("data.subtypes")});
        g = dataTab->addGroup(tr("Export"));
        g->addLarge(a("gp.export"));
        g->addSmallColumn({a("gp.project"), a("gp.define_projection")});
        g = dataTab->addGroup(tr("Versions"));
        g->addLarge(a("data.versions"));
    }

    m_ribbon->setCurrentTab(1); // Map
}

void MainWindow::buildPanes()
{
    // Map views (Pro: one tab per open map). The maps of the project share this view: a tab
    // switches which map it shows; right-click a tab to rename or remove a map.
    auto *views = new QWidget(this);
    auto *vl = new QVBoxLayout(views);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);
    m_mapTabs = new QTabBar(views);
    m_mapTabs->setDocumentMode(true);
    m_mapTabs->setExpanding(false);
    m_mapTabs->setContextMenuPolicy(Qt::CustomContextMenu);
    vl->addWidget(m_mapTabs);
    m_mapView = new MapView(views);
    connect(m_mapView, &MapView::refreshRequested, this, [this] { refreshFromDatabase(true); });
    m_mapView->canvas()->setDocument(m_doc);
    vl->addWidget(m_mapView, 1);
    setCentralWidget(views);
    connect(m_mapTabs, &QTabBar::currentChanged, this, [this](int i) {
        if (!m_fillingMapTabs && i >= 0)
            switchToMap(m_mapTabs->tabText(i));
    });
    connect(m_mapTabs, &QTabBar::customContextMenuRequested, this, [this](const QPoint &pos) {
        const int i = m_mapTabs->tabAt(pos);
        QMenu menu(this);
        if (i >= 0) {
            const QString name = m_mapTabs->tabText(i);
            menu.addAction(Theme::icon("pencil"), tr("Rename..."), this, [this, name] {
                bool ok = false;
                const QString to = QInputDialog::getText(this, tr("Rename Map"), tr("Name:"), QLineEdit::Normal, name, &ok).trimmed();
                if (ok && !to.isEmpty() && to != name) {
                    if (!m_project->renameMap(name, to))
                        QMessageBox::warning(this, tr("Rename Map"), tr("A map named %1 already exists.").arg(to));
                    refreshMapTabs();
                    persistBookmarks();
                }
            });
            if (name != m_project->activeMap())
                menu.addAction(Theme::icon("trash-2"), tr("Remove From Project"), this, [this, name] {
                    if (QMessageBox::question(this, tr("Remove Map"), tr("Remove the map %1 from the project?\nIts data is not deleted.").arg(name)) ==
                        QMessageBox::Yes) {
                        m_project->removeMap(name);
                        refreshMapTabs();
                        persistBookmarks();
                    }
                });
            menu.addSeparator();
        }
        menu.addAction(Theme::icon("square-plus"), tr("New Map"), this, &MainWindow::newMap);
        menu.exec(m_mapTabs->mapToGlobal(pos));
    });
    // Empty map: an illustration and the one next step (Add Data), like the GEOX empty states.
    m_mapEmpty = new EmptyState(QStringLiteral("illus-empty-map.svg"), tr("The map is ready."),
                                tr("Add data to start: a geodatabase, shapefile, raster or database layer. "
                                   "You can also drag data from the Catalog onto the map."),
                                m_mapView->canvas());
    m_mapEmpty->setObjectName(QStringLiteral("MapEmptyState"));
    m_mapEmpty->setAttribute(Qt::WA_StyledBackground);
    m_mapEmpty->setStyleSheet(QStringLiteral("#MapEmptyState { background: transparent; }"));
    m_mapEmpty->setFixedWidth(380);
    m_mapEmpty->setIllustrationWidth(220);
    connect(m_mapEmpty->addAction(tr("Add Data"), true), &QPushButton::clicked, this, [this] { m_commands->trigger(QStringLiteral("map.add_data")); });
    connect(m_mapEmpty->addAction(tr("Add Basemap"), false), &QPushButton::clicked, this, [this] { setBasemapById(basemaps::defaultId()); });
    m_mapEmpty->hide();
    m_mapView->canvas()->installEventFilter(this);

    m_contents = new ContentsPane(m_doc, this);
    m_contentsDock = new QDockWidget(tr("Contents"), this);
    m_contentsDock->setObjectName("dock.contents");
    m_contentsDock->setWidget(m_contents);
    addDockWidget(Qt::LeftDockWidgetArea, m_contentsDock);

    m_catalog = new CatalogPane(this);
    m_catalogDock = new QDockWidget(tr("Catalog"), this);
    m_catalogDock->setObjectName("dock.catalog");
    m_catalogDock->setWidget(m_catalog);
    addDockWidget(Qt::RightDockWidgetArea, m_catalogDock);

    // Task panes stack as tabs with Catalog on the right, like Pro.
    m_symbology = new SymbologyPane(m_doc, this);
    m_symbologyDock = new QDockWidget(tr("Symbology"), this);
    m_symbologyDock->setObjectName("dock.symbology");
    m_symbologyDock->setWidget(m_symbology);
    addDockWidget(Qt::RightDockWidgetArea, m_symbologyDock);
    tabifyDockWidget(m_catalogDock, m_symbologyDock);
    m_symbologyDock->hide();

    // Bookmarks: store (saved in the project) + pane.
    m_bookmarks = new BookmarkStore(this);
    m_bookmarksPane = new BookmarksPane(
        m_bookmarks,
        [this] {
            MapView3 v;
            v.mapName = QStringLiteral("Map");
            v.projectName = m_project->name();
            v.crs = m_doc->crs();
            v.extent = m_mapView->canvas()->extent();
            v.scale = m_mapView->canvas()->scaleDenominator();
            return v;
        },
        [this](const Bookmark &b) { navigateToBookmark(b); }, this);
    m_bookmarksDock = new QDockWidget(tr("Bookmarks"), this);
    m_bookmarksDock->setObjectName("dock.bookmarks");
    m_bookmarksDock->setWidget(m_bookmarksPane);
    addDockWidget(Qt::RightDockWidgetArea, m_bookmarksDock);
    m_bookmarksDock->hide();
    connect(m_bookmarksPane, &BookmarksPane::message, this, [this](const QString &m, bool ok) {
        statusBar()->showMessage(m, 6000);
        Toast::show(m_mapView, m, ok ? Toast::Kind::Success : Toast::Kind::Error);
    });
    connect(m_bookmarks, &BookmarkStore::changed, this, &MainWindow::persistBookmarks);

    EnvironmentsDialog::setMapProvider([this] {
        return qMakePair(m_mapView->canvas()->extent(), m_doc->crs());
    });
    m_gp = new GeoprocessingPane(m_doc, this);
    m_gp->setDefaultGdbProvider([this] { return m_project->defaultGdb(); });
    m_gpDock = new QDockWidget(tr("Geoprocessing"), this);
    m_gpDock->setObjectName("dock.geoprocessing");
    m_gpDock->setWidget(m_gp);
    addDockWidget(Qt::RightDockWidgetArea, m_gpDock);
    tabifyDockWidget(m_catalogDock, m_gpDock);
    m_gpDock->hide();
    m_catalogDock->raise();

    resizeDocks({m_contentsDock, m_catalogDock}, {260, 340}, Qt::Horizontal);

    m_tables = new AttributeTablePane(m_doc, this);
    m_tablesDock = new QDockWidget(tr("Attribute Table"), this);
    m_tablesDock->setObjectName("dock.tables");
    m_tablesDock->setWidget(m_tables);
    addDockWidget(Qt::BottomDockWidgetArea, m_tablesDock);
    m_tablesDock->hide();

    // Reviewer results: one store per project, next to the project file.
    m_reviewer = new ReviewerPane(m_doc, [this] {
        if (m_project->hasFile()) {
            const QFileInfo fi(m_project->filePath());
            return fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".reviewer.gpkg"));
        }
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/GEOX");
        QDir().mkpath(dir);
        return dir + QStringLiteral("/Untitled.reviewer.gpkg");
    }, this);
    m_reviewerDock = new QDockWidget(tr("Reviewer Results"), this);
    m_reviewerDock->setObjectName("dock.reviewer");
    m_reviewerDock->setWidget(m_reviewer);
    addDockWidget(Qt::BottomDockWidgetArea, m_reviewerDock);
    tabifyDockWidget(m_tablesDock, m_reviewerDock);
    m_reviewerDock->hide();

    // Edit History (Pro's History pane): the undo stack; clicking a step undoes / redoes to it.
    auto *history = new QUndoView(m_undo, this);
    history->setEmptyLabel(tr("<start of session>"));
    m_historyDock = new QDockWidget(tr("History"), this);
    m_historyDock->setObjectName("dock.history");
    m_historyDock->setWidget(history);
    addDockWidget(Qt::RightDockWidgetArea, m_historyDock);
    m_historyDock->hide();
    connect(m_reviewer, &ReviewerPane::message, this, [this](const QString &t) { statusBar()->showMessage(t, 8000); });

    m_attributes = new AttributesPane(m_doc, this);
    m_attributesDock = new QDockWidget(tr("Attributes"), this);
    m_attributesDock->setObjectName("dock.attributes");
    m_attributesDock->setWidget(m_attributes);
    addDockWidget(Qt::RightDockWidgetArea, m_attributesDock);
    tabifyDockWidget(m_catalogDock, m_attributesDock);
    m_catalogDock->raise();
    connect(m_attributes, &AttributesPane::applyRequested, this,
            [this](const std::shared_ptr<VectorLayer> &picked, qint64 fid, const QVariantMap &values) {
                std::shared_ptr<VectorLayer> layer = ensureEditable(picked); // Pro: editing is always on
                if (!layer)
                    return;
                if (const QString err = m_edit->editAttributes(layer, fid, values); !err.isEmpty())
                    QMessageBox::warning(this, tr("Attributes"), err);
                m_attributes->refresh();
                m_doc->notifyAppearanceChanged(); // labels / symbology may depend on the values
            });
    connect(m_attributes, &AttributesPane::applyManyRequested, this,
            [this](const std::shared_ptr<VectorLayer> &picked, const QHash<qint64, QVariantMap> &edits) {
                std::shared_ptr<VectorLayer> layer = ensureEditable(picked);
                if (!layer)
                    return;
                if (const QString err = m_edit->editAttributesMany(layer, edits, tr("Edit %n features", nullptr, int(edits.size())));
                    !err.isEmpty())
                    QMessageBox::warning(this, tr("Attributes"), err);
                m_attributes->refresh();
                m_doc->notifyAppearanceChanged();
            });
    connect(m_attributes, &AttributesPane::flashRequested, this, [this](const std::shared_ptr<VectorLayer> &l, qint64 fid) {
        const int i = l->indexOfFid(fid);
        if (i < 0)
            return;
        QRectF r = l->featureExtent(i);
        const double pad = std::max({r.width(), r.height(), 1e-6}) * 0.5;
        m_mapView->canvas()->setExtent(r.adjusted(-pad, -pad, pad, pad));
        flashFeature(l, i);
    });
    connect(m_attributes, &AttributesPane::featureMenuRequested, this, &MainWindow::showFeatureMenu);
    m_identify = new IdentifyPane(m_doc, this);
    m_identifyDock = new QDockWidget(tr("Identify"), this);
    m_identifyDock->setObjectName("dock.identify");
    m_identifyDock->setWidget(m_identify);
    addDockWidget(Qt::RightDockWidgetArea, m_identifyDock);
    tabifyDockWidget(m_catalogDock, m_identifyDock);
    m_identifyDock->hide();
    m_catalogDock->raise();

    auto zoomPadded = [this](const QRectF &e) {
        QRectF r = e;
        const double pad = std::max({r.width(), r.height(), m_mapView->canvas()->extent().width() * 0.002}) * 0.1;
        r.adjust(-pad, -pad, pad, pad);
        m_mapView->canvas()->setExtent(r);
    };
    connect(m_tables, &AttributeTablePane::zoomTo, this, zoomPadded);
    connect(m_mapView->canvas(), &MapCanvas::copyFeaturesRequested, this,
            [this] { m_commands->trigger(QStringLiteral("edit.copy_features")); });
    connect(m_mapView->canvas(), &MapCanvas::pasteFeaturesRequested, this, [this](bool special) {
        m_commands->trigger(special ? QStringLiteral("edit.paste_special") : QStringLiteral("edit.paste_features"));
    });
    connect(m_mapView->canvas(), &MapCanvas::statusMessage, this, [this](const QString &t) { statusBar()->showMessage(t, 5000); });
    connect(m_reviewer, &ReviewerPane::zoomTo, this, [this](const QRectF &r) { m_mapView->canvas()->setExtent(r); });
    connect(m_reviewer, &ReviewerPane::fixRequested, this, &MainWindow::fixReviewerError);
    // Attribute table edits: pending + undoable, written with Save (CR2 §6). The first edit of a
    // file layer swaps it for its working copy (FIDs are preserved), so the table is reopened on it.
    connect(m_tables, &AttributeTablePane::editRequested, this,
            [this](const std::shared_ptr<VectorLayer> &picked, const QHash<qint64, QVariantMap> &edits, const QString &label) {
                std::shared_ptr<VectorLayer> layer = ensureEditable(picked);
                if (!layer)
                    return;
                if (layer != picked)
                    m_tables->openTable(layer);
                if (const QString err = m_edit->editAttributesMany(layer, edits, label); !err.isEmpty())
                    QMessageBox::warning(this, tr("Attribute Table"), err);
                m_attributes->refresh();
                m_doc->notifyAppearanceChanged();
            });
    connect(m_tables, &AttributeTablePane::deleteRequested, this, [this](const std::shared_ptr<VectorLayer> &layer) {
        if (!layer || layer->selectedCount() == 0)
            return;
        m_commands->trigger(QStringLiteral("edit.delete")); // same command as the map (undoable)
    });
    connect(m_tables, &AttributeTablePane::fieldsRequested, this, [this](const std::shared_ptr<VectorLayer> &layer) {
        if (!layer)
            return;
        const QString gdb = layer->catalogSource();
        if (!gdb.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive)) {
            QMessageBox::information(this, tr("Fields"),
                                     tr("Field management from GEOX is available for File Geodatabase classes. "
                                        "For %1, change the schema in its own tools (for Esri enterprise "
                                        "geodatabases: ArcGIS Pro).").arg(layer->name));
            return;
        }
        if (m_edit->hasEdits()) {
            QMessageBox::information(this, tr("Fields"), tr("Save or discard your edits before changing the schema."));
            return;
        }
        FieldsDialog d(gdb, layer->catalogLayer(), this);
        d.exec();
    });
    connect(m_identify, &IdentifyPane::zoomTo, this, zoomPadded);

    // --- Editing: sketch, edit session, Create Features pane
    m_sketch = new Sketch(this);
    m_edit = new EditSession(m_doc, m_undo, this);
    m_edit->setWorkspace(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/GEOX",
                         QStringLiteral("Untitled"));
    m_create = new CreateFeaturesPane(m_doc, this);
    m_createDock = new QDockWidget(tr("Create Features"), this);
    m_createDock->setObjectName("dock.create");
    m_createDock->setWidget(m_create);
    addDockWidget(Qt::RightDockWidgetArea, m_createDock);
    tabifyDockWidget(m_catalogDock, m_createDock);
    m_createDock->hide();
    // Modify Features pane (Pro): the same commands as the Edit tab's Tools gallery, by category.
    {
        m_modify = new ModifyFeaturesPane({}, this); // filled by populateModifyPane()
        m_modifyDock = new QDockWidget(tr("Modify Features"), this);
        m_modifyDock->setObjectName("dock.modify");
        m_modifyDock->setWidget(m_modify);
        addDockWidget(Qt::RightDockWidgetArea, m_modifyDock);
        tabifyDockWidget(m_createDock, m_modifyDock);
        m_modifyDock->hide();
        // Notebook (Python), docked under the map like Pro's Python window.
        m_notebook = new NotebookPane(this);
        m_notebookDock = new QDockWidget(tr("Notebook"), this);
        m_notebookDock->setObjectName("dock.notebook");
        m_notebook->setMinimumHeight(220);
        m_notebookDock->setWidget(m_notebook);
        addDockWidget(Qt::BottomDockWidgetArea, m_notebookDock);
        m_notebookDock->hide();
        connect(m_notebook, &NotebookPane::titleChanged, this, [this](const QString &t) { m_notebookDock->setWindowTitle(tr("Notebook — %1").arg(t)); });
        connect(m_notebook, &NotebookPane::addToMapRequested, this, [this](const QString &p) { addPaths({p}, false); });
        m_notebook->setContextProvider([this] {
            NotebookPane::Context k;
            for (const MapLayerPtr &l : m_doc->layers()) {
                QJsonObject o{{"name", l->name}, {"source", l->source}, {"layer", l->subLayer}, {"visible", l->visible}};
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l)) {
                    o.insert("source", vl->catalogSource());
                    o.insert("layer", vl->catalogLayer());
                    o.insert("features", vl->featureCount());
                }
                k.layers.append(o);
            }
            k.projectFolder = m_project->homeFolder();
            k.defaultGdb = m_project->defaultGdb();
            return k;
        });
        m_clipPane = new ClipToolPane(m_doc, m_edit, m_modify);
        connect(m_clipPane, &ClipToolPane::featureMenuRequested, this, &MainWindow::showFeatureMenu);
        m_clipPane->hide();
        connect(m_clipPane, &ClipToolPane::previewChanged, this, [this] {
            if (m_modify->currentToolPage() == m_clipPane)
                m_mapView->canvas()->update();
        });
        connect(m_clipPane, &ClipToolPane::clipRequested, this, &MainWindow::runClipTool);
        connect(m_modify, &ModifyFeaturesPane::toolPageClosed, this, [this](QWidget *page) {
            if (page == m_clipPane)
                m_mapView->canvas()->setOverlay({});
        });
    }
    m_catalogDock->raise();

    MapCanvas *canvas = m_mapView->canvas();
    canvas->setSketch(m_sketch);
    connect(m_create, &CreateFeaturesPane::startSketch, this,
            [this, canvas](const std::shared_ptr<VectorLayer> &picked, Sketch::Tool tool) {
                std::shared_ptr<VectorLayer> layer = ensureEditable(picked);
                if (!layer)
                    return;
                m_sketchLayer = layer;
                m_sketchPurpose = SketchPurpose::Create;
                m_sketch->start(tool);
                canvas->setTool(MapCanvas::Tool::Sketch);
                canvas->setFocus();
                statusBar()->showMessage(tr("Creating features in %1 — click to add vertices, F2 to finish, "
                                            "Esc to cancel").arg(layer->name));
            });
    auto measureText = [this](QVector<QPointF> v, bool finished) {
        const bool area = m_sketchPurpose == SketchPurpose::MeasureArea;
        if (area && !finished && v.size() >= 3 && v.first() != v.last())
            v.append(v.first());
        const double len = gp::geodesicLength(v, m_doc->crs());
        QString text = tr("Length: %L1 m").arg(len, 0, 'f', 2);
        if (area) {
            const double a = gp::geodesicArea(v, m_doc->crs());
            text = tr("Area: %L1 m² (%L2 ha) · Perimeter: %L3 m").arg(a, 0, 'f', 2).arg(a / 10000.0, 0, 'f', 4).arg(len, 0, 'f', 2);
        }
        return text;
    };
    connect(canvas, &MapCanvas::cursorMoved, this, [this, measureText](const QPointF &p) {
        const bool measuring = m_sketchPurpose == SketchPurpose::MeasureDistance || m_sketchPurpose == SketchPurpose::MeasureArea;
        if (!measuring || !m_sketch->isActive() || m_sketch->vertices().isEmpty() ||
            m_mapView->canvas()->tool() != MapCanvas::Tool::Sketch)
            return;
        QVector<QPointF> v = m_sketch->vertices();
        v.append(p);
        statusBar()->showMessage(measureText(v, false));
    });
    connect(m_sketch, &Sketch::finished, this, [this, measureText](const QVector<QPointF> &v, Sketch::Type) {
        if (m_sketchPurpose == SketchPurpose::MeasureDistance || m_sketchPurpose == SketchPurpose::MeasureArea) {
            statusBar()->showMessage(tr("Measured — %1").arg(measureText(v, true)));
            return;
        }
        if (m_sketchPurpose == SketchPurpose::ReplaceGeometry || m_sketchPurpose == SketchPurpose::Continue ||
            m_sketchPurpose == SketchPurpose::Clip || m_sketchPurpose == SketchPurpose::Mirror ||
            m_sketchPurpose == SketchPurpose::Geodetic) {
            QString err;
            switch (m_sketchPurpose) {
            case SketchPurpose::ReplaceGeometry: {
                // Overlapping layers (a parcel and its boundary line) often give two selected features:
                // ask which one gets the new shape instead of refusing.
                QStringList names;
                QList<QPair<std::shared_ptr<VectorLayer>, int>> picks;
                for (const MapLayerPtr &l : m_doc->layers())
                    if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable())
                        for (int i : vl->selectedIndexes()) {
                            names << tr("%1 — ObjectID %2").arg(vl->name).arg(vl->fid(i));
                            picks.append({vl, i});
                        }
                if (picks.size() > 1) {
                    bool ok = false;
                    const QString n = QInputDialog::getItem(this, tr("Replace Geometry"),
                                                            tr("%1 features are selected. Replace the shape of:").arg(picks.size()),
                                                            names, 0, false, &ok);
                    if (!ok)
                        return;
                    const auto pick = picks.value(names.indexOf(n));
                    for (const auto &p : std::as_const(picks))
                        p.first->clearSelection();
                    pick.first->select({pick.second}, VectorLayer::SelectionMode::New);
                    m_doc->notifySelectionChanged(nullptr);
                }
                err = m_edit->replaceGeometryOfSelected(v);
                if (!err.isEmpty()) {
                    QMessageBox::information(this, tr("Replace Geometry"), err);
                    err.clear();
                }
                break;
            }
            case SketchPurpose::Continue: err = m_edit->continueSelected(v); break;
            case SketchPurpose::Mirror: err = m_edit->mirrorSelected(v.first(), v.last()); break;
            case SketchPurpose::Clip: {
                const auto a = QMessageBox::question(this, tr("Clip"), tr("Discard the parts inside the polygon?\n(No = keep only the parts inside)"),
                                                     QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
                if (a != QMessageBox::Cancel)
                    err = m_edit->clipSelected(v, a == QMessageBox::Yes);
                break;
            }
            case SketchPurpose::Geodetic: {
                std::shared_ptr<VectorLayer> target;
                for (const MapLayerPtr &l : m_doc->layers())
                    if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable() &&
                        vl->geometryKind() == VectorLayer::GeometryKind::Line) {
                        target = vl;
                        break;
                    }
                err = m_edit->addGeodetic(target, v.first(), v.last());
                break;
            }
            default: break;
            }
            if (!err.isEmpty())
                statusBar()->showMessage(err, 8000);
            return;
        }
        if (m_sketchPurpose == SketchPurpose::Reshape) {
            if (const QString err = m_edit->reshapeSelected(v); !err.isEmpty())
                statusBar()->showMessage(err, 8000);
            return;
        }
        if (m_sketchPurpose == SketchPurpose::Split) {
            // Split cuts only the selected features (owner's rule): make their layers editable first
            // (database layers in place, files through a working copy). Nothing else is ever cut.
            if (m_doc->totalSelected() == 0) {
                QMessageBox::information(this, tr("Split"), tr("Select the features to split first, then draw the cutting line."));
                return;
            }
            ensureSelectionEditable();
            if (const QString err = m_edit->splitWith(v, 3.0 * m_mapView->canvas()->unitsPerPixel()); !err.isEmpty())
                QMessageBox::information(this, tr("Split"), err);
            return;
        }
        auto layer = m_sketchLayer.lock();
        if (!layer)
            return;
        VectorLayer::EditGeometry type = VectorLayer::EditGeometry::Line;
        switch (layer->geometryKind()) {
        case VectorLayer::GeometryKind::Point:
            type = v.size() > 1 ? VectorLayer::EditGeometry::Multipoint : VectorLayer::EditGeometry::Point;
            break;
        case VectorLayer::GeometryKind::Polygon:
            type = VectorLayer::EditGeometry::Polygon;
            break;
        default:
            break;
        }
        if (m_sketch->finishedParts().size() > 1 && type != VectorLayer::EditGeometry::Multipoint &&
            type != VectorLayer::EditGeometry::Point)
            m_edit->addMultipartFeature(layer, m_sketch->finishedParts(), type); // F4 parts: one multipart feature
        else
            m_edit->addFeature(layer, v, type);
        if (const QVariantMap tmpl = m_create->currentTemplateValues(); !tmpl.isEmpty())
            layer->setNewAttributes(layer->featureCount() - 1, tmpl); // e.g. the subtype of the template
    });
    connect(m_create, &CreateFeaturesPane::createFeatureClassRequested, this, &MainWindow::createFeatureClass);
    connect(m_create, &CreateFeaturesPane::editLayerRequested, this, [this] {
        const int i = m_contents->selectedLayerIndex();
        if (i < 0) {
            QMessageBox::information(this, tr("Edit"), tr("Select a feature layer in Contents first."));
            return;
        }
        if (const QString err = m_edit->enableEditing(i); !err.isEmpty())
            QMessageBox::warning(this, tr("Edit"), err);
        else
            syncAfterEnableEditing(std::dynamic_pointer_cast<VectorLayer>(m_doc->at(i)));
    });
    connect(m_edit, &EditSession::message, this, [this](const QString &m) {
        statusBar()->showMessage(m, 8000);
        if (m.startsWith(tr("Edits saved")))
            Toast::show(m_mapView, m, Toast::Kind::Success);
    });
    connect(m_edit, &EditSession::editsChanged, this, [this] {
        const bool dirty = m_edit->hasEdits();
        if (m_wasDirty && !dirty) // saved or discarded: show what the others saved meanwhile
            QTimer::singleShot(0, this, [this] {
                for (const MapLayerPtr &l : m_doc->layers())
                    if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && m_edit->isEsriEditing(vl.get()))
                        reloadFromDatabase(vl, false);
            });
        m_wasDirty = dirty;
        if (!dirty && !m_heldRefresh.isEmpty()) { // saved or discarded: catch up with other users' edits
            const QStringList held = std::exchange(m_heldRefresh, {});
            QTimer::singleShot(0, this, [this, held] {
                for (const QString &t : held)
                    refreshEnterpriseLayers(t);
            });
        }
        m_editState->setText(dirty ? tr("● Unsaved edits") : tr("No unsaved edits"));
        m_editState->setObjectName(dirty ? "EditStateDirty" : "");
        m_editState->style()->unpolish(m_editState);
        m_editState->style()->polish(m_editState);
        m_commands->refreshStates();
    });
    connect(canvas, &MapCanvas::moveRequested, m_edit, &EditSession::moveSelected);
    connect(canvas, &MapCanvas::rotateRequested, m_edit, &EditSession::rotateSelected);
    connect(canvas, &MapCanvas::pointPicked, this, [this](const QPointF &p) {
        if (m_pickPurpose == PickPurpose::PlaceTemplate) {
            placeTemplateAt(p);
            return;
        }
        if (m_pickPurpose != PickPurpose::ExtendTrim)
            return;
        m_pickPurpose = PickPurpose::None;
        m_mapView->canvas()->setTool(MapCanvas::Tool::Select);
        if (const QString err = m_edit->extendTrimSelectedTo(p); !err.isEmpty())
            statusBar()->showMessage(err, 8000);
    });

    m_backups = new BackupScheduler(this);
    connect(m_backups, &BackupScheduler::jobStarted, this, [this](const QString &name) {
        statusBar()->showMessage(tr("Backing up \"%1\"...").arg(name), 6000);
    });
    connect(m_backups, &BackupScheduler::jobFinished, this, [this](const QString &name, bool ok, const QString &msg) {
        const QString text = ok ? tr("Backup \"%1\" done and verified.").arg(name) : tr("Backup \"%1\" FAILED: %2").arg(name, msg);
        statusBar()->showMessage(text, 10000);
        Toast::show(m_mapView, text, ok ? Toast::Kind::Success : Toast::Kind::Error, ok ? 4000 : 9000);
    });
    m_backups->start();
    m_autoBackupTimer = new QTimer(this);
    connect(m_autoBackupTimer, &QTimer::timeout, this, &MainWindow::runAutoBackupNow);
    applyAutoBackupSettings();

    m_syncTimer = new QTimer(this);
    m_syncTimer->setInterval(20000); // read-only check for other users' saves in Esri layers
    connect(m_syncTimer, &QTimer::timeout, this, &MainWindow::pollDatabaseChanges);
    m_syncTimer->start();

    m_snap = new SnapEngine(m_doc, this);
    m_snap->loadSettings();
    canvas->setSnapEngine(m_snap);
    m_tracer = std::make_unique<Tracer>(m_doc);
    canvas->setTracer(m_tracer.get());

    m_georef = new GeoreferencePane(m_doc, canvas, this);
    m_georefDock = new QDockWidget(tr("Georeference"), this);
    m_georefDock->setObjectName("dock.georeference");
    m_georefDock->setWidget(m_georef);
    addDockWidget(Qt::RightDockWidgetArea, m_georefDock);
    tabifyDockWidget(m_catalogDock, m_georefDock);
    m_georefDock->hide();
    m_catalogDock->raise();

    m_vertexEditor = new VertexEditor(m_doc, this);
    canvas->setVertexEditor(m_vertexEditor);
    m_vertexEditor->setTopologyEnabled(QSettings().value("edit/mapTopology", true).toBool());
    connect(m_vertexEditor, &VertexEditor::geometryEdited, this,
            [this](const std::shared_ptr<VectorLayer> &layer, int index, const QVector<QVector<QPointF>> &parts,
                   const QVector<QPointF> &points, bool polygon) {
                m_edit->replaceGeometry(layer, index, parts, points, polygon, tr("Edit Vertices"));
            });
    connect(m_vertexEditor, &VertexEditor::batchStarted, this, [this](const QString &label) { m_undo->beginMacro(label); });
    connect(m_vertexEditor, &VertexEditor::batchFinished, this, [this] { m_undo->endMacro(); });
    connect(m_vertexEditor, &VertexEditor::message, this, [this](const QString &m) { statusBar()->showMessage(m, 10000); });
    connect(canvas, &MapCanvas::toolChanged, this, [this](MapCanvas::Tool t) {
        if (t != MapCanvas::Tool::Vertices)
            m_vertexEditor->finish(); // leaving the tool applies pending vertex edits
    });

    connect(canvas, &MapCanvas::selectRequested, this, &MainWindow::selectOnMap);
    connect(canvas, &MapCanvas::selectShapeRequested, this, &MainWindow::selectOnMapShape);
    connect(canvas, &MapCanvas::identifyRequested, this, [this](const QPointF &p, const QRectF &r) {
        showDock(m_identifyDock);
        m_identify->identify(p, r);
    });
    connect(canvas, &MapCanvas::contextMenuRequested, this, &MainWindow::showMapContextMenu);
    connect(canvas, &MapCanvas::toolChanged, m_commands, &CommandRegistry::refreshStates);
    connect(canvas, &MapCanvas::toolChanged, this, [this](MapCanvas::Tool t) {
        if (t != MapCanvas::Tool::PickPoint)
            stopPlacingTemplate();
    });
    connect(canvas, &MapCanvas::cursorMoved, this, [this](const QPointF &p) {
        if (m_placeId.isEmpty())
            return;
        m_placeAt = p;
        m_placeHasPos = true;
        m_mapView->canvas()->update();
    });
    connect(canvas, &MapCanvas::cursorLeft, this, [this] {
        if (!m_placeId.isEmpty()) {
            m_placeHasPos = false;
            m_mapView->canvas()->update();
        }
    });
    connect(m_doc, &MapDocument::selectionChanged, this, [this] {
        m_mapView->setSelectedCount(m_doc->totalSelected());
        m_commands->refreshStates();
    });
    connect(m_doc, &MapDocument::layersChanged, this, [this] { m_mapView->setSelectedCount(m_doc->totalSelected()); });
    connect(m_doc, &MapDocument::layersChanged, this, [this] { QTimer::singleShot(0, this, &MainWindow::updateMapEmptyState); });
    QTimer::singleShot(0, this, &MainWindow::updateMapEmptyState);

    // Catalog folder connections persist per user; datasets are added by double-click / drag / menu.
    // Folder / database connections belong to the project (Pro); the Connections tab lists all.
    connect(m_catalog, &CatalogPane::foldersChanged, this, [this](const QStringList &f) {
        m_project->setConnections(f, m_catalog->databaseConnections());
        persistBookmarks(); // writes the project file when it has one
    });
    connect(m_catalog, &CatalogPane::databaseConnectionsChanged, this, [this](const QStringList &d) {
        m_project->setConnections(m_catalog->folderConnections(), d);
        persistBookmarks();
    });
    connect(m_catalog, &CatalogPane::addToMapRequested, this, [this](const QStringList &paths) { addPaths(paths); });
    connect(m_catalog, &CatalogPane::newFeatureClassRequested, this, [this](const QString &gdbPath, const QString &fd) {
        NewFeatureClassDialog d(gdbPath, fd, m_doc->crs(), this);
        d.exec();
    });
    connect(m_catalog, &CatalogPane::fieldsRequested, this, [this](const QString &gdbPath, const QString &layer) {
        FieldsDialog d(gdbPath, layer, this);
        d.exec();
    });
    connect(m_catalog, &CatalogPane::scheduleBackupRequested, this,
            [this](int kind, const QString &source) { openScheduledBackups(kind, source); });
    connect(m_catalog, &CatalogPane::domainsRequested, this, [this](const QString &gdbPath) {
        DomainsDialog d(gdbPath, this);
        d.exec();
    });
    connect(m_catalog, &CatalogPane::addLayersRequested, this,
            [this](const QString &source, const QStringList &layers) { addPaths({source}, false, layers); });
    connect(m_catalog, &CatalogPane::importRequested, this, &MainWindow::importToDatabase);
    connect(m_catalog, &CatalogPane::addDatabaseLayersRequested, this,
            [this](const QString &connection, const QStringList &sources) {
                if (!m_listener || !m_listener->isListening() || m_listener->info().name != connection)
                    startEnterpriseListener(connection);
                addPaths(sources);
            });
    connect(m_contents, &ContentsPane::currentLayerChanged, this, &MainWindow::updateContextualTabs);
    connect(m_contents, &ContentsPane::layerCommand, this, &MainWindow::onLayerCommand);
    connect(m_contents, &ContentsPane::focusMapRequested, this, [this] { m_mapView->canvas()->setFocus(); });
    connect(m_contents, &ContentsPane::dataDropped, this, [this](const QMimeData *mime, int position) {
        // Pro: data dropped on Contents goes where it was dropped, not to the top.
        m_dropAnchor = position < m_doc->count() ? std::weak_ptr<MapLayer>(m_doc->at(position)) : std::weak_ptr<MapLayer>();
        m_dropToBottom = position >= m_doc->count() && m_doc->count() > 0;
        m_dropActive = position > 0;
        addDroppedData(mime);
    });
    connect(m_contents, &ContentsPane::mapPropertiesRequested, this, &MainWindow::chooseMapCrs);
    connect(m_gp, &GeoprocessingPane::toolFinished, this, [this](bool ok, const QString &label, double sec) {
        Toast::show(m_mapView, ok ? tr("%1 completed in %2 s.").arg(label).arg(sec, 0, 'f', 1) : tr("%1 failed. The Geoprocessing pane shows why.").arg(label),
                    ok ? Toast::Kind::Success : Toast::Kind::Error);
    });
    connect(m_gp, &GeoprocessingPane::addOutputToMap, this, [this](const QString &path, const QString &layer) {
        if (!layer.isEmpty()) {
            DatasetItem item;
            item.kind = DatasetItem::Kind::Vector;
            item.source = path;
            item.layerName = layer;
            loadItem(item, [this](MapLayerPtr l, const QString &err) {
                if (l)
                    m_doc->addLayer(l);
                else
                    QMessageBox::warning(this, tr("Geoprocessing"), err);
            });
        } else {
            addPaths({path});
        }
    });
    connect(m_gp, &GeoprocessingPane::featuresFlagged, this,
            [this](const QString &source, const QString &layerName, const QVector<qint64> &fids) {
                for (const MapLayerPtr &l : m_doc->layers()) {
                    auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
                    if (!vl || vl->source != source || (!layerName.isEmpty() && vl->subLayer != layerName))
                        continue;
                    QVector<int> idx;
                    for (qint64 f : fids)
                        if (const int i = vl->indexOfFid(f); i >= 0)
                            idx.append(i);
                    vl->select(idx, VectorLayer::SelectionMode::New);
                    m_doc->notifySelectionChanged(vl.get());
                }
            });
    connect(m_gp, &GeoprocessingPane::sourceRedefined, this, [this](const QString &) {
        // The projection of a source changed: re-open every layer so it is drawn in the right place.
        const QJsonArray refs = layerRefs();
        m_restoring = true;
        m_doc->clear();
        m_restoring = false;
        reloadLayers(refs, false);
    });

    connect(m_contents, &ContentsPane::zoomToExtentRequested, this, [this](const QRectF &e) {
        // Pad a little, and give point-sized extents a sensible window.
        QRectF r = e;
        const double pad = std::max({r.width(), r.height(), 0.002}) * 0.05;
        r.adjust(-pad, -pad, pad, pad);
        m_mapView->canvas()->setExtent(r);
    });
    connect(m_contents, &ContentsPane::addDataRequested, this, &MainWindow::addData);
}

void MainWindow::showDock(QDockWidget *dock)
{
    const bool wasHidden = !dock->isVisible();
    dock->show();
    dock->raise();
    if (wasHidden)
        Motion::fadeIn(dock->widget(), Motion::kNormal);
}

bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
    if (m_mapEmpty && o == m_mapView->canvas() && e->type() == QEvent::Resize && m_mapEmpty->isVisible())
        m_mapEmpty->move((m_mapView->canvas()->width() - m_mapEmpty->width()) / 2, (m_mapView->canvas()->height() - m_mapEmpty->height()) / 2);
    return QMainWindow::eventFilter(o, e);
}

// Bookmarks are part of the project: written into the project file as soon as they change (when the
// project has a file), so closing GEOX never loses them.
void MainWindow::persistBookmarks()
{
    if (m_loadingBookmarks)
        return;
    m_project->setBookmarks(m_bookmarks->toJson());
    if (m_project->hasFile()) {
        m_quietSave = true;
        saveProject();
        m_quietSave = false;
    }
}

// Go to a bookmark: its extent in the map's coordinate system (transformed when they differ), the
// saved scale when the systems match, with a short animated transition.
void MainWindow::navigateToBookmark(const Bookmark &b)
{
    QString err;
    QRectF target = bookmarkTargetExtent(b, m_doc->crs(), &err);
    if (target.isNull()) {
        Toast::show(m_mapView, err, Toast::Kind::Error);
        statusBar()->showMessage(err, 8000);
        return;
    }
    MapCanvas *canvas = m_mapView->canvas();
    const QRectF start = canvas->extent();
    auto finish = [this, canvas, b, target] {
        canvas->setExtent(target, true);
        if (b.scale > 0 && b.crs == m_doc->crs())
            canvas->setScaleDenominator(b.scale);
        statusBar()->showMessage(tr("Bookmark: %1").arg(b.name), 4000);
        // Imported places: tell the user when none of this map's layers cover them.
        QVector<QRectF> extents;
        for (const MapLayerPtr &l : m_doc->layers())
            if (l->basemapId.isEmpty() && l->drawn())
                extents << l->extent;
        const bool covered = extentCovered(extents, target);
        if (b.source == QLatin1String("imported") && !covered)
            Toast::show(m_mapView, tr("Showing \"%1\". None of this map's layers cover this place: the layers of the user who "
                                      "made the bookmark are not in this project.").arg(b.name),
                        Toast::Kind::Info, 6000);
    };
    if (!Motion::enabled() || !start.isValid()) {
        finish();
        return;
    }
    auto *anim = new QVariantAnimation(this);
    anim->setDuration(320);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::InOutCubic);
    connect(anim, &QVariantAnimation::valueChanged, this, [canvas, start, target](const QVariant &v) {
        const double t = v.toDouble();
        auto lerp = [t](double a, double z) { return a + (z - a) * t; };
        canvas->setExtent(QRectF(QPointF(lerp(start.left(), target.left()), lerp(start.top(), target.top())),
                                 QPointF(lerp(start.right(), target.right()), lerp(start.bottom(), target.bottom()))),
                          false);
    });
    connect(anim, &QVariantAnimation::finished, this, finish);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void MainWindow::updateMapEmptyState()
{
    if (!m_mapEmpty)
        return;
    const bool hasData = !m_doc->layers().isEmpty(); // data or a basemap
    const bool show = !hasData && pendingLoads() == 0;
    if (show == m_mapEmpty->isVisible())
        return;
    m_mapEmpty->setVisible(show);
    if (show) {
        m_mapEmpty->adjustSize();
        m_mapEmpty->move((m_mapView->canvas()->width() - m_mapEmpty->width()) / 2, (m_mapView->canvas()->height() - m_mapEmpty->height()) / 2);
        Motion::fadeIn(m_mapEmpty, Motion::kSlow);
    }
}

// Apply Symbology From Layer (Pro): a .lyrx, or the layers of an .aprx matched to the map's layers.
void MainWindow::importSymbology(int index)
{
    const QString file = QFileDialog::getOpenFileName(this, tr("Import Symbology"), QSettings().value("symbology/lastDir").toString(),
                                                      tr("ArcGIS Pro layer or project (*.lyrx *.aprx)"));
    if (file.isEmpty())
        return;
    QSettings().setValue("symbology/lastDir", QFileInfo(file).absolutePath());
    QString err;
    const QVector<cim::Renderer> rs = file.endsWith(QLatin1String(".aprx"), Qt::CaseInsensitive) ? cim::readAprx(file, &err)
                                                                                                 : cim::readLyrx(file, &err);
    if (rs.isEmpty()) {
        QMessageBox::warning(this, tr("Import Symbology"), err);
        return;
    }
    auto current = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(index));
    // Pairs (Pro layer, map layer): by name or by dataset (feature class / table name).
    QList<QPair<int, std::shared_ptr<VectorLayer>>> pairs;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl)
            continue;
        const QString name = vl->name.section(tr(" (edit)"), 0, 0);
        for (int k = 0; k < rs.size(); ++k)
            if (rs[k].layerName.compare(name, Qt::CaseInsensitive) == 0 ||
                (!rs[k].dataset.isEmpty() && rs[k].dataset.section(QLatin1Char('.'), -1).compare(vl->catalogLayer(), Qt::CaseInsensitive) == 0)) {
                pairs.append({k, vl});
                break;
            }
    }
    if (rs.size() == 1 && current) {
        pairs = {{0, current}}; // a layer file applies to the selected layer
    } else if (pairs.isEmpty()) {
        if (!current) {
            QMessageBox::information(this, tr("Import Symbology"), tr("No layer of the map matches a layer of %1. Select a layer first.")
                                                                      .arg(QFileInfo(file).fileName()));
            return;
        }
        QStringList names;
        for (const cim::Renderer &r : rs)
            names << QStringLiteral("%1  (%2%3)").arg(r.layerName, r.type, r.field.isEmpty() ? QString() : QStringLiteral(": ") + r.field);
        bool ok = false;
        const QString pick = QInputDialog::getItem(this, tr("Import Symbology"), tr("Apply which layer's symbology to %1?").arg(current->name),
                                                   names, 0, false, &ok);
        if (!ok)
            return;
        pairs = {{int(names.indexOf(pick)), current}};
    } else {
        QDialog dlg(this);
        dlg.setWindowTitle(tr("Import Symbology"));
        auto *v = new QVBoxLayout(&dlg);
        v->addWidget(new QLabel(tr("Matching layers in %1:").arg(QFileInfo(file).fileName()), &dlg));
        auto *list = new QListWidget(&dlg);
        for (const auto &[k, vl] : pairs) {
            auto *it = new QListWidgetItem(QStringLiteral("%1  →  %2   (%3)").arg(rs[k].layerName, vl->name, rs[k].type), list);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(Qt::Checked);
        }
        v->addWidget(list);
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        v->addWidget(bb);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted)
            return;
        for (int r = list->count() - 1; r >= 0; --r)
            if (list->item(r)->checkState() != Qt::Checked)
                pairs.removeAt(r);
    }
    QStringList report;
    for (const auto &[k, vl] : pairs) {
        bool ok = false;
        report << QStringLiteral("%1: %2").arg(vl->name, cim::apply(rs[k], *vl, &ok));
    }
    m_doc->notifyAppearanceChanged();
    QMessageBox::information(this, tr("Import Symbology"), report.join(QLatin1Char('\n')));
}

void MainWindow::onLayerCommand(const QString &command, int index)
{
    MapLayerPtr layer = m_doc->at(index);
    const bool vector = layer && layer->kind() == MapLayer::Kind::Vector;
    if (command == QLatin1String("import_symbology")) {
        importSymbology(index);
        return;
    }
    if (command == QLatin1String("toggle_editable") && vector) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
        if (vl->isEditable()) {
            if (m_edit->hasEdits()) {
                QMessageBox::information(this, tr("Editing"), tr("Save or discard your edits before turning editing off."));
            } else {
                vl->setEditable(false);
                m_create->setCurrentLayer({});
            }
        } else {
            ensureEditable(vl);
        }
        m_doc->notifyAppearanceChanged();
        return;
    }
    if (command == QLatin1String("symbology") && layer) {
        m_symbology->setLayer(layer);
        showDock(m_symbologyDock);
    } else if (command == QLatin1String("export") && layer) {
        m_gp->openTool(GeoprocessingPane::Tool::ExportFeatures, index);
        showDock(m_gpDock);
    } else if (command == QLatin1String("define_projection") && layer) {
        m_gp->openTool(GeoprocessingPane::Tool::DefineProjection, index);
        showDock(m_gpDock);
    } else if (command == QLatin1String("project") && layer) {
        m_gp->openTool(vector ? GeoprocessingPane::Tool::Project : GeoprocessingPane::Tool::ProjectRaster, index);
        showDock(m_gpDock);
    } else if (command == QLatin1String("metadata") && layer) {
        QMessageBox box(this);
        box.setWindowTitle(tr("Metadata — %1").arg(layer->name));
        box.setText(layer->details());
        box.setDetailedText(datasetMetadata(layer->source));
        box.exec();
    } else if ((command == QLatin1String("label") || command == QLatin1String("label_props")) && vector) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
        if (command == QLatin1String("label") && !vl->labelStyle().field.isEmpty()) {
            vl->setLabelsEnabled(!vl->labelStyle().enabled); // toggle with the existing field
            m_doc->notifyAppearanceChanged();
            return;
        }
        labelingProperties(vl);
    } else if (command == QLatin1String("export_table") && vector) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
        QString path = QFileDialog::getSaveFileName(this, tr("Export Table"), layer->name + ".xlsx",
                                                    tr("Excel (*.xlsx);;OpenDocument (*.ods);;CSV (*.csv)"));
        if (path.isEmpty())
            return;
        QVector<qint64> fids;
        for (int i : vl->selectedIndexes())
            fids << vl->fid(i);
        const gp::Result r = gp::exportTable(layer->source, layer->subLayer, path, fids);
        QMessageBox::information(this, tr("Export Table"), r.messages.join("\n"));
    } else if (command == QLatin1String("toggle_snappable") && layer) {
        layer->snappable = !layer->snappable;
    } else if (command == QLatin1String("table") && layer) {
        openAttributeTable(index);
    } else if ((command == QLatin1String("fields") || command == QLatin1String("domains") ||
                command == QLatin1String("subtypes")) && vector) {
        const auto page = command == QLatin1String("fields")    ? DataDesignDialog::Page::Fields
                          : command == QLatin1String("domains") ? DataDesignDialog::Page::Domains
                                                                : DataDesignDialog::Page::Subtypes;
        DataDesignDialog dlg(layer->source, layer->subLayer, layer->name, page, this);
        dlg.exec();
    } else if (vector && (command.endsWith(QLatin1String("selection")) || command == QLatin1String("select_all") ||
                          command == QLatin1String("toggle_selectable"))) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
        if (!vl)
            return;
        if (command == QLatin1String("select_all"))
            vl->selectAll();
        else if (command == QLatin1String("clear_selection"))
            vl->clearSelection();
        else if (command == QLatin1String("switch_selection"))
            vl->switchSelection();
        else if (command == QLatin1String("toggle_selectable")) {
            vl->selectable = !vl->selectable;
            if (!vl->selectable)
                vl->clearSelection(); // off means off: nothing stays selected in it
            statusBar()->showMessage(vl->selectable ? tr("%1 is selectable").arg(vl->name)
                                                    : tr("%1 is not selectable").arg(vl->name), 4000);
        }
        if (command == QLatin1String("zoom_selection")) {
            if (vl->selectedCount())
                m_mapView->canvas()->setExtent(vl->selectionExtent().adjusted(-1e-6, -1e-6, 1e-6, 1e-6));
            return;
        }
        m_doc->notifySelectionChanged(vl.get());
    } else if (command == QLatin1String("copy") && layer) {
        // Layer clipboard holds a layer reference (like Pro's copy of a layer, not of its data).
        const QJsonArray refs = layerRefs();
        m_layerClipboard = refs.at(index).toObject();
        statusBar()->showMessage(tr("Copied layer %1").arg(layer->name), 3000);
    } else if (command == QLatin1String("paste")) {
        if (m_layerClipboard.isEmpty()) {
            statusBar()->showMessage(tr("Nothing to paste"), 3000);
            return;
        }
        reloadLayers(QJsonArray{m_layerClipboard}, false);
    }
}

QString MainWindow::datasetMetadata(const QString &source) const
{
    QString out;
    const bool pg = source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive);
    static const char *const pgOnly[] = {"PostgreSQL", nullptr};
    GDALDatasetH ds = GDALOpenEx(gdal::openName(source).constData(),
                                 GDAL_OF_READONLY | GDAL_OF_VECTOR | (pg ? 0 : GDAL_OF_RASTER), pg ? pgOnly : nullptr,
                                 nullptr, nullptr);
    if (!ds)
        return tr("(metadata unavailable)");
    out += tr("Driver: %1\n").arg(QString::fromUtf8(GDALGetDriverLongName(GDALGetDatasetDriver(ds))));
    char **files = GDALGetFileList(ds);
    out += tr("Files:\n");
    for (char **f = files; f && *f; ++f)
        out += QStringLiteral("  %1\n").arg(QString::fromUtf8(*f));
    CSLDestroy(files);
    char **md = GDALGetMetadata(ds, nullptr);
    if (md && *md) {
        out += tr("Metadata:\n");
        for (char **m = md; *m; ++m)
            out += QStringLiteral("  %1\n").arg(QString::fromUtf8(*m));
    }
    GDALClose(ds);
    return out;
}

void MainWindow::setBasemap(const QString &id, bool adoptCrs)
{
    crash::note(QStringLiteral("Basemap %1").arg(id.isEmpty() ? QStringLiteral("(none)") : id));
    // Remove the current basemap layers (data layers are untouched).
    for (int i = m_doc->count() - 1; i >= 0; --i)
        if (!m_doc->at(i)->basemapId.isEmpty())
            m_doc->removeLayer(i);
    if (id.isEmpty())
        return;

    // Online tiles are Web Mercator; an empty map adopts it, as Pro does with a basemap.
    if (adoptCrs && m_doc->count() == 0 && m_doc->crs() != QLatin1String("EPSG:3857")) {
        crs::Transformer t(m_doc->crs(), QStringLiteral("EPSG:3857"));
        applyMapCrs(QStringLiteral("EPSG:3857"), t.forward(m_mapView->canvas()->extent()));
    }

    const QStringList parts = basemaps::composite(id);
    QStringList errors;
    // Insert top-most first at the bottom of the list, so the first part ends up lowest.
    for (auto it = parts.crbegin(); it != parts.crend(); ++it) {
        const BasemapDef *def = basemaps::find(*it);
        if (!def)
            continue;
        // Tiles load in the background (TileLayer): the map never waits for the network.
        auto layer = std::make_shared<TileLayer>(*def, m_doc->crs());
        layer->basemapId = id;
        m_doc->insertLayer(m_doc->count(), layer);
    }
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Basemap"), errors.join("\n"));
}

QString MainWindow::currentBasemapId() const
{
    for (int i = 0; i < m_doc->count(); ++i)
        if (!m_doc->at(i)->basemapId.isEmpty())
            return m_doc->at(i)->basemapId;
    return {};
}

void MainWindow::addCustomTiles()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Custom XYZ Tiles"));
    auto *form = new QFormLayout(&dlg);
    auto *name = new QLineEdit(tr("Custom tiles"), &dlg);
    auto *url = new QLineEdit(&dlg);
    url->setPlaceholderText(QStringLiteral("https://server/{z}/{x}/{y}.png"));
    auto *credit = new QLineEdit(&dlg);
    auto *maxZoom = new QSpinBox(&dlg);
    maxZoom->setRange(1, 23);
    maxZoom->setValue(19);
    form->addRow(tr("Name"), name);
    form->addRow(tr("URL template"), url);
    form->addRow(tr("Attribution"), credit);
    form->addRow(tr("Max zoom"), maxZoom);
    auto *note = new QLabel(tr("Use only tile services whose terms allow it (your own server, or a provider you "
                               "have a licence/key for)."),
                            &dlg);
    note->setWordWrap(true);
    form->addRow(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || !(url->text().contains(QLatin1String("{z}")) || url->text().contains(QLatin1String("{level}"))))
        return;

    BasemapDef d;
    d.id = QStringLiteral("custom.%1").arg(qHash(url->text()));
    d.name = name->text();
    d.urlTemplate = url->text().trimmed();
    d.attribution = credit->text();
    d.maxZoom = maxZoom->value();
    d.format = d.urlTemplate.contains(QLatin1String(".jpg")) ? QStringLiteral("jpg") : QStringLiteral("png");
    auto layer = std::make_shared<TileLayer>(d, m_doc->crs());
    m_doc->addLayer(layer);
}

void MainWindow::createFeatureClass()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Create Feature Class"));
    auto *form = new QFormLayout(&dlg);
    auto *name = new QLineEdit(QStringLiteral("NewFeatures"), &dlg);
    auto *type = new QComboBox(&dlg);
    type->addItem(Theme::icon("square-stack"), tr("Polygon"), int(VectorLayer::EditGeometry::Polygon));
    type->addItem(Theme::icon("spline"), tr("Line"), int(VectorLayer::EditGeometry::Line));
    type->addItem(Theme::icon("map-pin"), tr("Point"), int(VectorLayer::EditGeometry::Point));
    type->addItem(Theme::icon("map-pin"), tr("Multipoint"), int(VectorLayer::EditGeometry::Multipoint));
    form->addRow(tr("Name"), name);
    form->addRow(tr("Feature class type"), type);
    form->addRow(tr("Coordinate system"), new QLabel(crs::displayName(m_doc->crs()).left(80), &dlg));
    // Like Pro: new feature classes go into the project's default geodatabase.
    const QString gdbPath = m_project->defaultGdb();
    const bool toGdb = !gdbPath.isEmpty() && QFileInfo::exists(gdbPath);
    form->addRow(tr("Location"), new QLabel(QDir::toNativeSeparators(toGdb ? gdbPath : m_edit->workspacePath()), &dlg));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || name->text().trimmed().isEmpty())
        return;
    if (toGdb) {
        const auto gt = static_cast<VectorLayer::EditGeometry>(type->currentData().toInt());
        const QString typeName = gt == VectorLayer::EditGeometry::Polygon      ? QStringLiteral("Polygon")
                                 : gt == VectorLayer::EditGeometry::Line       ? QStringLiteral("Polyline")
                                 : gt == VectorLayer::EditGeometry::Multipoint ? QStringLiteral("Multipoint")
                                                                               : QStringLiteral("Point");
        gdb::FieldSpec nameField;
        nameField.name = QStringLiteral("Name");
        nameField.width = 255;
        const QString cls = name->text().trimmed();
        if (const QString err = gdb::createFeatureClass(gdbPath, cls, typeName, m_doc->crs(), {}, {nameField}); !err.isEmpty()) {
            QMessageBox::warning(this, tr("Create Feature Class"), err);
            return;
        }
        std::atomic_bool noCancel{false};
        VectorLayer::LoadResult r = VectorLayer::load(gdbPath, cls, m_doc->crs(), noCancel);
        if (!r.layer) {
            QMessageBox::warning(this, tr("Create Feature Class"), r.error);
            return;
        }
        m_doc->insertLayer(0, r.layer);
        if (const QString err = m_edit->enableEditing(0); !err.isEmpty())
            QMessageBox::warning(this, tr("Create Feature Class"), err);
        m_catalog->setProjectContext(m_project->homeFolder(), m_project->defaultGdb());
        showDock(m_createDock);
        return;
    }
    if (const QString err = m_edit->createFeatureClass(name->text().trimmed(),
                                                       static_cast<VectorLayer::EditGeometry>(type->currentData().toInt()));
        !err.isEmpty())
        QMessageBox::warning(this, tr("Create Feature Class"), err);
    else
        showDock(m_createDock);
}

bool MainWindow::labelLayerByName(const QString &layerName, const QString &fieldName)
{
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->name.compare(layerName, Qt::CaseInsensitive) != 0)
            continue;
        QString err;
        auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
        if (!src)
            return false;
        VectorLayer::LabelStyle st = vl->labelStyle();
        st.enabled = true;
        st.field = fieldName;
        QVector<qint64> fids(vl->featureCount());
        for (int i = 0; i < fids.size(); ++i)
            fids[i] = vl->fid(i);
        const QVector<QVariant> values = src->column(fieldName, fids);
        QVector<QString> texts(values.size());
        for (int i = 0; i < values.size(); ++i)
            texts[i] = values[i].isNull() ? QString() : values[i].toString();
        vl->setLabels(st, texts);
        m_doc->notifyAppearanceChanged();
        if (qEnvironmentVariableIsSet("CARTOVA_DEBUG_LABELS")) {
            QFile f(qEnvironmentVariable("CARTOVA_DEBUG_LABELS"));
            if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                int nonEmpty = 0;
                for (const QString &s : texts)
                    nonEmpty += s.isEmpty() ? 0 : 1;
                QTextStream(&f) << "layer=" << vl->name << " features=" << vl->featureCount()
                                << " values=" << values.size() << " nonEmpty=" << nonEmpty
                                << " first=" << (texts.isEmpty() ? QString() : texts.first()) << "\n";
            }
        }
        return true;
    }
    return false;
}

void MainWindow::labelingProperties(const std::shared_ptr<VectorLayer> &vl)
{
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src) {
        QMessageBox::warning(this, tr("Labeling"), err);
        return;
    }
    VectorLayer::LabelStyle st = vl->labelStyle();
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Labeling Properties — %1").arg(vl->name));
    auto *form = new QFormLayout(&dlg);
    auto *show = new QCheckBox(tr("Label features in this layer"), &dlg);
    show->setChecked(true);
    auto *field = new QComboBox(&dlg);
    QString guess;
    for (const FieldInfo &f : src->fields()) {
        field->addItem(f.displayName(), f.name);
        // Default to a name-like field, as Pro does.
        if (guess.isEmpty() && f.name.contains(QLatin1String("name"), Qt::CaseInsensitive))
            guess = f.name;
    }
    const int pick = field->findData(st.field.isEmpty() ? guess : st.field);
    if (pick >= 0)
        field->setCurrentIndex(pick);
    auto *size = new QDoubleSpinBox(&dlg);
    size->setRange(5, 48);
    size->setValue(st.size);
    size->setSuffix(tr(" pt"));
    auto *color = new QPushButton(&dlg);
    QColor chosen = st.color;
    auto paint = [color](const QColor &c) { color->setStyleSheet(QStringLiteral("background:%1; min-width:60px;").arg(c.name())); };
    paint(chosen);
    connect(color, &QPushButton::clicked, &dlg, [&chosen, paint, &dlg] {
        const QColor c = QColorDialog::getColor(chosen, &dlg);
        if (c.isValid()) {
            chosen = c;
            paint(c);
        }
    });
    auto *halo = new QCheckBox(tr("White halo"), &dlg);
    halo->setChecked(st.halo);
    auto *minScale = new QDoubleSpinBox(&dlg);
    minScale->setRange(0, 1e9);
    minScale->setDecimals(0);
    minScale->setPrefix(QStringLiteral("1:"));
    minScale->setSpecialValueText(tr("Always show"));
    minScale->setValue(st.minScale);
    form->addRow(show);
    form->addRow(tr("Field"), field);
    form->addRow(tr("Size"), size);
    form->addRow(tr("Color"), color);
    form->addRow(QString(), halo);
    form->addRow(tr("Out beyond (hide labels)"), minScale);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || field->currentIndex() < 0)
        return;

    st.enabled = show->isChecked();
    st.field = field->currentData().toString();
    st.size = size->value();
    st.color = chosen;
    st.halo = halo->isChecked();
    st.minScale = minScale->value();
    QVector<qint64> fids(vl->featureCount());
    for (int i = 0; i < fids.size(); ++i)
        fids[i] = vl->fid(i);
    const QVector<QVariant> values = src->column(st.field, fids);
    QString domain;
    for (const FieldInfo &f : src->fields())
        if (f.name == st.field)
            domain = f.domain;
    QVector<QString> texts(values.size());
    for (int i = 0; i < values.size(); ++i)
        if (!values[i].isNull() && values[i].isValid())
            texts[i] = domain.isEmpty() ? values[i].toString() : src->describe(domain, values[i]);
    vl->setLabels(st, texts);
    m_doc->notifyAppearanceChanged();
}

void MainWindow::exportMapImage()
{
    QSettings s = settings();
    QString path = QFileDialog::getSaveFileName(this, tr("Export Map"), s.value("data/lastDir").toString() + "/map.png",
                                                tr("PDF (*.pdf);;PNG (*.png);;JPEG (*.jpg);;TIFF (*.tif)"));
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".png");
    const QPixmap img = m_mapView->canvas()->grab();
    if (QFileInfo(path).suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
        // Simple map layout on A4 landscape: title, map, scale, coordinate system, north arrow, date.
        QPdfWriter pdf(path);
        pdf.setPageSize(QPageSize(QPageSize::A4));
        pdf.setPageOrientation(QPageLayout::Landscape);
        pdf.setResolution(200);
        pdf.setTitle(m_project->name());
        pdf.setCreator(QStringLiteral("GEOX %1").arg(QStringLiteral(CARTOVA_VERSION)));
        QPainter p(&pdf);
        const QRect page(0, 0, pdf.width(), pdf.height());
        const int margin = page.width() / 30;
        QFont titleFont(QStringLiteral("Segoe UI"), 16, QFont::DemiBold);
        p.setFont(titleFont);
        const QRect titleBox(margin, margin / 2, page.width() - 2 * margin, margin * 2);
        p.drawText(titleBox, Qt::AlignLeft | Qt::AlignVCenter, m_project->name());
        const QRect mapBox(margin, titleBox.bottom() + margin / 3, page.width() - 2 * margin,
                           page.height() - titleBox.bottom() - margin * 3);
        const QSize fitted = img.size().scaled(mapBox.size(), Qt::KeepAspectRatio);
        const QRect target(mapBox.left() + (mapBox.width() - fitted.width()) / 2, mapBox.top(), fitted.width(), fitted.height());
        p.drawPixmap(target, img);
        p.setPen(QPen(Qt::black, 3));
        p.drawRect(target);
        // North arrow (the map is always north-up).
        const QPoint na(target.right() - margin, target.top() + margin);
        QPolygon arrow{na + QPoint(0, -margin / 2), na + QPoint(margin / 4, margin / 3), na + QPoint(0, margin / 6),
                       na + QPoint(-margin / 4, margin / 3)};
        p.setBrush(Qt::black);
        p.drawPolygon(arrow);
        p.setFont(QFont(QStringLiteral("Segoe UI"), 9, QFont::Bold));
        p.drawText(QRect(na.x() - margin / 2, na.y() + margin / 3, margin, margin / 2), Qt::AlignCenter, QStringLiteral("N"));
        // Footer: scale, CRS, date
        p.setFont(QFont(QStringLiteral("Segoe UI"), 8));
        // Printed scale = ground width of the view / width of the map on paper (200 dpi page).
        const double groundMetres = m_mapView->canvas()->extent().width() * crs::metersPerUnit(m_doc->crs());
        const double paperMetres = fitted.width() / 200.0 * 0.0254;
        const QString footer = tr("Scale ≈ 1:%L1   ·   %2   ·   %3   ·   GEOX")
                                   .arg(std::llround(groundMetres / std::max(paperMetres, 1e-9)))
                                   .arg(crs::displayName(m_doc->crs()).left(70))
                                   .arg(QDate::currentDate().toString(Qt::ISODate));        p.drawText(QRect(margin, target.bottom() + margin / 4, page.width() - 2 * margin, margin), Qt::AlignLeft | Qt::AlignTop, footer);
        p.end();
        statusBar()->showMessage(tr("Map exported to %1").arg(path), 5000);
        return;
    }
    if (!img.save(path))
        QMessageBox::warning(this, tr("Export Map"), tr("Cannot write %1").arg(path));
    else
        statusBar()->showMessage(tr("Map exported to %1").arg(path), 5000);
}

void MainWindow::captureMapToClipboard()
{
    QApplication::clipboard()->setPixmap(m_mapView->canvas()->grab());
    statusBar()->showMessage(tr("Map copied to the clipboard"), 3000);
}

void MainWindow::updateContextualTabs()
{
    MapLayerPtr l = m_doc->at(m_contents->selectedLayerIndex());
    m_ribbon->setContextualTabsVisible(l && l->kind() == MapLayer::Kind::Vector);
    m_commands->refreshStates();
}

void MainWindow::groupLayersByName(const QString &group, const QStringList &layers)
{
    QList<int> idx;
    for (int i = 0; i < m_doc->count(); ++i)
        if (layers.contains(m_doc->at(i)->name, Qt::CaseInsensitive))
            idx << i;
    m_doc->groupLayers(idx, group);
}

void MainWindow::openAttributeTableByName(const QString &layerName)
{
    for (int i = 0; i < m_doc->layers().size(); ++i)
        if (m_doc->at(i)->name.compare(layerName, Qt::CaseInsensitive) == 0) {
            openAttributeTable(i);
            return;
        }
}

void MainWindow::openAttributeTable(int index)
{
    MapLayerPtr layer = m_doc->at(index >= 0 ? index : 0);
    if (!layer)
        return;
    if (const QString err = m_tables->openTable(layer); !err.isEmpty()) {
        QMessageBox::warning(this, tr("Attribute Table"), err);
        return;
    }
    showDock(m_tablesDock);
}

void MainWindow::selectOnMap(const QRectF &rect, Qt::KeyboardModifiers mods)
{
    if (m_selectionChip)
        m_selectionChip->deleteLater();
    QVector<QPair<std::shared_ptr<VectorLayer>, int>> clicked;
    // Pro: Shift adds to the selection, Ctrl removes from it, a plain click/box replaces it.
    VectorLayer::SelectionMode mode = VectorLayer::SelectionMode::New;
    if (mods & Qt::ShiftModifier)
        mode = VectorLayer::SelectionMode::Add;
    else if (mods & Qt::ControlModifier)
        mode = VectorLayer::SelectionMode::Remove;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl)
            continue;
        if (!vl->drawn() || !vl->selectable) {
            if (mode == VectorLayer::SelectionMode::New)
                vl->clearSelection();
            continue;
        }
        const QVector<int> hits = vl->featuresIntersecting(rect);
        vl->select(hits, mode);
        for (int i : hits)
            if (!vl->isDeleted(i))
                clicked.append({vl, i});
    }
    m_doc->notifySelectionChanged(nullptr);
    statusBar()->showMessage(tr("%L1 feature(s) selected").arg(m_doc->totalSelected()), 4000);
    // A click (not a box) on overlapping features: Pro's selection chip offers the list to pick one.
    const bool click = rect.width() <= 12 * m_mapView->canvas()->unitsPerPixel();
    if (click && mode == VectorLayer::SelectionMode::New && clicked.size() > 1)
        showSelectionChip(clicked);
}

void MainWindow::flashFeature(const std::shared_ptr<VectorLayer> &layer, int index)
{
    if (!layer || index < 0 || index >= layer->featureCount())
        return;
    m_mapView->canvas()->flash(layer->parts(index), layer->points(index), layer->isPolygon(index));
}

void MainWindow::showFeatureMenu(const QPoint &globalPos, const std::shared_ptr<VectorLayer> &layer, qint64 fid)
{
    const int i = layer ? layer->indexOfFid(fid) : -1;
    if (i < 0)
        return;
    MapCanvas *canvas = m_mapView->canvas();
    QMenu menu(this);
    menu.addAction(Theme::icon("sun"), tr("Flash"), this, [this, layer, i] { flashFeature(layer, i); });
    menu.addAction(Theme::constructIcon(QStringLiteral("c-zoom-to-selection")), tr("Zoom To"), this, [this, canvas, layer, i] {
        const QRectF r = layer->featureExtent(i);
        const double pad = std::max({r.width(), r.height(), canvas->extent().width() * 0.002}) * 0.25;
        canvas->setExtent(r.adjusted(-pad, -pad, pad, pad));
        flashFeature(layer, i);
    });
    menu.addAction(Theme::icon("move"), tr("Pan To"), this, [this, canvas, layer, i] {
        const QRectF e = canvas->extent();
        const QPointF c = layer->featureExtent(i).center();
        canvas->setExtent(e.translated(c - e.center()));
        flashFeature(layer, i);
    });
    menu.addSeparator();
    menu.addAction(Theme::constructIcon(QStringLiteral("c-select")), tr("Only Select This"), this, [this, layer, i] {
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l))
                vl->clearSelection();
        layer->select({i}, VectorLayer::SelectionMode::New);
        m_doc->notifySelectionChanged(nullptr);
    });
    menu.addAction(Theme::constructIcon(QStringLiteral("c-clear-selection")), tr("Unselect"), this, [this, layer, i] {
        layer->select({i}, VectorLayer::SelectionMode::Remove);
        m_doc->notifySelectionChanged(nullptr);
    });
    menu.exec(globalPos);
}

void MainWindow::showSelectionChip(const QVector<QPair<std::shared_ptr<VectorLayer>, int>> &hits)
{
    if (m_selectionChip)
        m_selectionChip->deleteLater();
    MapCanvas *canvas = m_mapView->canvas();
    auto *chip = new QToolButton(canvas);
    m_selectionChip = chip;
    chip->setObjectName(QStringLiteral("SelectionChip"));
    chip->setIcon(Theme::constructIcon(QStringLiteral("c-select")));
    chip->setToolTip(tr("%1 overlapping features: pick one").arg(hits.size()));
    chip->setPopupMode(QToolButton::InstantPopup);
    chip->setAutoRaise(false);
    chip->setStyleSheet(QStringLiteral("QToolButton#SelectionChip{background:palette(base);border:1px solid palette(mid);"
                                       "border-radius:3px;padding:1px 2px;}"));
    auto *menu = new QMenu(chip);
    QString lastLayer;
    for (const auto &[vl, i] : hits) {
        if (vl->name != lastLayer) {
            menu->addSection(vl->name);
            lastLayer = vl->name;
        }
        QPixmap sw(16, 16);
        sw.fill(Qt::transparent);
        {
            QPainter p(&sw);
            const VectorLayer::Symbol sym = vl->symbol();
            p.setPen(QPen(sym.outline.isValid() ? sym.outline : Qt::darkGray, 1.5));
            if (vl->isPolygon(i)) {
                p.setBrush(sym.fill);
                p.drawRect(QRectF(2, 2, 12, 12));
            } else if (!vl->points(i).isEmpty()) {
                p.setBrush(sym.fill);
                p.drawEllipse(QRectF(4, 4, 8, 8));
            } else {
                p.setPen(QPen(sym.fill.isValid() ? sym.fill : Qt::darkGray, 2.5));
                p.drawLine(QPointF(2, 13), QPointF(14, 3));
            }
        }
        QAction *a = menu->addAction(QIcon(sw), tr("ObjectID %1").arg(vl->objectId(i)));
        const std::shared_ptr<VectorLayer> layer = vl;
        const int index = i;
        connect(a, &QAction::hovered, this, [this, layer, index] { flashFeature(layer, index); }); // Pro highlights on hover
        connect(a, &QAction::triggered, this, [this, layer, index, chip] {
            for (const MapLayerPtr &l : m_doc->layers())
                if (auto v = std::dynamic_pointer_cast<VectorLayer>(l))
                    v->clearSelection();
            layer->select({index}, VectorLayer::SelectionMode::New);
            m_doc->notifySelectionChanged(nullptr);
            statusBar()->showMessage(tr("Selected %1 ObjectID %2").arg(layer->name).arg(layer->objectId(index)), 4000);
            chip->deleteLater();
        });
    }
    chip->setMenu(menu);
    const QPoint at = canvas->mapFromGlobal(QCursor::pos()) + QPoint(10, 10);
    chip->adjustSize();
    chip->move(std::clamp(at.x(), 0, std::max(0, canvas->width() - chip->width())),
               std::clamp(at.y(), 0, std::max(0, canvas->height() - chip->height())));
    chip->show();
    chip->raise();
    // Gone when the view changes, a new selection is made, or after a while (like Pro's chip).
    connect(canvas, &MapCanvas::extentChanged, chip, &QObject::deleteLater);
    QTimer::singleShot(10000, chip, [chip] {
        if (!chip->menu() || !chip->menu()->isVisible())
            chip->deleteLater();
    });
}

namespace {
// A feature of an in-memory layer as an OGR geometry (map units), for exact shape tests.
std::unique_ptr<OGRGeometry> selectionGeometry(const VectorLayer &vl, int i)
{
    const QVector<QPointF> pts = vl.points(i);
    if (!pts.isEmpty()) {
        auto mp = std::make_unique<OGRMultiPoint>();
        for (const QPointF &p : pts)
            mp->addGeometry(std::make_unique<OGRPoint>(p.x(), p.y()));
        return mp;
    }
    const auto parts = vl.parts(i);
    if (vl.isPolygon(i)) {
        std::vector<OGRGeometry *> polys;
        for (const QVector<QPointF> &part : parts) {
            if (part.size() < 3)
                continue;
            auto ring = new OGRLinearRing;
            for (const QPointF &p : part)
                ring->addPoint(p.x(), p.y());
            ring->closeRings();
            auto poly = new OGRPolygon;
            poly->addRingDirectly(ring);
            polys.push_back(poly);
        }
        if (polys.empty())
            return nullptr;
        int valid = 0;
        return std::unique_ptr<OGRGeometry>(
            OGRGeometryFactory::organizePolygons(polys.data(), int(polys.size()), &valid, nullptr));
    }
    auto ml = std::make_unique<OGRMultiLineString>();
    for (const QVector<QPointF> &part : parts) {
        auto ls = std::make_unique<OGRLineString>();
        for (const QPointF &p : part)
            ls->addPoint(p.x(), p.y());
        ml->addGeometry(std::move(ls));
    }
    return ml;
}
} // namespace

void MainWindow::selectOnMapShape(const QVector<QPointF> &shape, bool area, Qt::KeyboardModifiers mods)
{
    // Pro's Polygon / Lasso / Circle / Line / Trace selection: features that intersect the shape.
    VectorLayer::SelectionMode mode = VectorLayer::SelectionMode::New;
    if (mods & Qt::ShiftModifier)
        mode = VectorLayer::SelectionMode::Add;
    else if (mods & Qt::ControlModifier)
        mode = VectorLayer::SelectionMode::Remove;
    std::unique_ptr<OGRGeometry> sel;
    if (area) {
        auto ring = std::make_unique<OGRLinearRing>();
        for (const QPointF &p : shape)
            ring->addPoint(p.x(), p.y());
        ring->closeRings();
        auto poly = std::make_unique<OGRPolygon>();
        poly->addRing(std::move(ring));
        if (!poly->IsValid()) // a lasso that crosses itself
            sel.reset(poly->MakeValid());
        if (!sel)
            sel = std::move(poly);
    } else {
        auto ls = std::make_unique<OGRLineString>();
        for (const QPointF &p : shape)
            ls->addPoint(p.x(), p.y());
        sel = std::move(ls);
    }
    OGREnvelope env;
    sel->getEnvelope(&env);
    const QRectF box(QPointF(env.MinX, env.MinY), QPointF(env.MaxX, env.MaxY));
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl)
            continue;
        if (!vl->drawn() || !vl->selectable) {
            if (mode == VectorLayer::SelectionMode::New)
                vl->clearSelection();
            continue;
        }
        QVector<int> hits;
        for (int i : vl->featuresIntersecting(box))
            if (std::unique_ptr<OGRGeometry> g = selectionGeometry(*vl, i); g && g->Intersects(sel.get()))
                hits << i;
        vl->select(hits, mode);
    }
    m_doc->notifySelectionChanged(nullptr);
    statusBar()->showMessage(tr("%L1 feature(s) selected").arg(m_doc->totalSelected()), 4000);
}

int MainWindow::totalSelectedForTest() const { return int(m_doc->totalSelected()); }

void MainWindow::setLayerSelectableForTest(const QString &layerName, bool on)
{
    for (int i = 0; i < m_doc->count(); ++i)
        if (m_doc->at(i)->name.compare(layerName, Qt::CaseInsensitive) == 0 && m_doc->at(i)->selectable != on)
            onLayerCommand(QStringLiteral("toggle_selectable"), i); // the same path as the Contents check box
}

void MainWindow::clearAllSelections()
{
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l))
            vl->clearSelection();
    m_doc->notifySelectionChanged(nullptr);
}

void MainWindow::zoomToSelection()
{
    QRectF r;
    bool has = false;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->selectedCount())
            continue;
        const QRectF e = vl->selectionExtent();
        r = has ? QRectF(QPointF(std::min(r.left(), e.left()), std::min(r.top(), e.top())),
                         QPointF(std::max(r.right(), e.right()), std::max(r.bottom(), e.bottom())))
                : e;
        has = true;
    }
    if (!has)
        return;
    const double pad = std::max({r.width(), r.height(), m_mapView->canvas()->extent().width() * 0.002}) * 0.1;
    r.adjust(-pad, -pad, pad, pad);
    m_mapView->canvas()->setExtent(r);
}

void MainWindow::showMapContextMenu(const QPoint &globalPos, const QPointF &mapPoint)
{
    // Spec §16.1 — map canvas right-click.
    MapCanvas *canvas = m_mapView->canvas();
    QMenu menu(this);
    menu.addAction(m_commands->action("map.explore"));
    menu.addAction(m_commands->action("map.select"));
    menu.addAction(m_commands->action("map.identify"));
    menu.addSeparator();
    menu.addAction(Theme::icon("zoom-in"), tr("Zoom In Here"), this, [canvas, mapPoint] {
        canvas->zoomBy(2.0, canvas->toScreen(mapPoint));
    });
    menu.addAction(Theme::icon("zoom-out"), tr("Zoom Out Here"), this, [canvas, mapPoint] {
        canvas->zoomBy(0.5, canvas->toScreen(mapPoint));
    });
    menu.addAction(m_commands->action("map.full_extent"));
    menu.addAction(m_commands->action("map.prev_extent"));
    menu.addAction(m_commands->action("map.goto_xy"));
    menu.addSeparator();
    menu.addAction(m_commands->action("map.clear_sel"));
    menu.addAction(m_commands->action("map.zoom_sel"));
    menu.addSeparator();
    const QString xy = QStringLiteral("%1, %2").arg(mapPoint.x(), 0, 'f', canvas->isGeographic() ? 7 : 3)
                           .arg(mapPoint.y(), 0, 'f', canvas->isGeographic() ? 7 : 3);
    menu.addAction(Theme::icon("copy"), tr("Copy Coordinates (%1)").arg(xy), this,
                   [xy] { QApplication::clipboard()->setText(xy); });
    crs::Transformer toLonLat(m_doc->crs(), QStringLiteral("EPSG:4326"));
    bool ok = false;
    const QPointF ll = toLonLat.forward(mapPoint, &ok);
    if (ok) {
        const QString latlon = QStringLiteral("%1, %2").arg(ll.y(), 0, 'f', 7).arg(ll.x(), 0, 'f', 7);
        menu.addAction(Theme::icon("map-pin"), tr("Copy Map Location (lat, lon)"), this,
                       [latlon] { QApplication::clipboard()->setText(latlon); });
    }
    menu.exec(globalPos);
}

void MainWindow::buildStatusBar()
{
    auto *sb = statusBar();
    sb->setSizeGripEnabled(true);
    auto add = [sb](const QString &text, const QString &tip) {
        auto *l = new QLabel(text, sb);
        l->setToolTip(tip);
        sb->addPermanentWidget(l);
        return l;
    };
    m_crsLabel = add(crs::displayName(QStringLiteral("EPSG:4326")), tr("Map coordinate system"));
    m_editState = add(tr("No edit session"), tr("Edit session state"));
    m_dbState = add(tr("Database: not connected"), tr("PostgreSQL/PostGIS connection state"));
    add(QStringLiteral("GEOX %1").arg(QStringLiteral(CARTOVA_VERSION)), {});
}

// ---------------------------------------------------------------------------
// Layout persistence (spec 2.1: save/restore workspace layout, reset panes)
// ---------------------------------------------------------------------------
void MainWindow::restoreLayout()
{
    m_defaultState = saveState();
    QSettings s = settings();
    restoreGeometry(s.value("window/geometry").toByteArray());
    restoreState(s.value("window/state").toByteArray());
    qApp->setLayoutDirection(Qt::LeftToRight); // GEOX is English-only
}

void MainWindow::resetPanes()
{
    restoreState(m_defaultState);
    m_contentsDock->show();
    m_catalogDock->show();
    resizeDocks({m_contentsDock, m_catalogDock}, {260, 340}, Qt::Horizontal);
}

MainWindow::~MainWindow()
{
    // Children are deleted in creation order: the undo stack outlives the command registry and
    // its clear() would call into the deleted registry (crash on exit after editing). Silence them.
    if (m_undo)
        m_undo->blockSignals(true);
    if (m_edit)
        m_edit->blockSignals(true);
    if (m_doc)
        m_doc->blockSignals(true);
}

void MainWindow::setRibbonTab(int index) { m_ribbon->setCurrentTab(index); }

void MainWindow::openProjectFile(const QString &path)
{
    if (const QString err = m_project->load(path); !err.isEmpty())
        QMessageBox::critical(this, tr("Open Project"), err);
    else
        projects::addRecent(path);
}

bool MainWindow::showStartPage(bool startup, int page)
{
    StartPage sp(!startup, page == 1 ? StartPage::Page::Open : StartPage::Page::New, startup && !isVisible() ? nullptr : this);
    sp.exec();
    switch (sp.action()) {
    case StartPage::Action::None:
        return !startup; // closing the start page at startup closes Cartova (like Pro)
    case StartPage::Action::Exit:
        if (!startup)
            close();
        return false;
    case StartPage::Action::Save:
        saveProject();
        return true;
    case StartPage::Action::SaveAs:
        saveProjectAs();
        return true;
    default:
        break;
    }
    if (!startup && !maybeSave())
        return true;
    if (m_edit->hasEdits()) {
        const auto a = QMessageBox::warning(this, tr("Unsaved edits"), tr("Save your edits before leaving this project?"),
                                            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (a == QMessageBox::Cancel)
            return true;
        if (a == QMessageBox::Save) {
            if (const QString err = m_edit->save(); !err.isEmpty()) {
                QMessageBox::critical(this, tr("Save Edits"), err);
                return true;
            }
        } else {
            m_edit->discard();
        }
    }
    switch (sp.action()) {
    case StartPage::Action::NewMap:
    case StartPage::Action::NewCatalog:
        beginLoadingGate(tr("Creating project %1…").arg(sp.projectName()));
        createProjectAt(sp.projectPath(), sp.location(), sp.projectName(), sp.action() == StartPage::Action::NewCatalog);
        break;
    case StartPage::Action::NewBlank:
        beginLoadingGate(tr("Preparing a new map…"));
        m_project->reset();
        addDefaultBasemap();
        m_catalog->setProjectContext({}, {});
        statusBar()->showMessage(tr("New project. Save it to choose its folder; a geodatabase is created next to it."), 8000);
        break;
    case StartPage::Action::Open:
        beginLoadingGate(tr("Opening %1…").arg(QFileInfo(sp.projectPath()).completeBaseName()));
        if (const QString err = m_project->load(sp.projectPath()); !err.isEmpty()) {
            if (auto *g = findChild<LoadingGate *>())
                g->close();
            QMessageBox::critical(this, tr("Open Project"), err);
            projects::removeRecent(sp.projectPath());
            return startup ? showStartPage(true) : true;
        }
        projects::addRecent(sp.projectPath());
        break;
    default:
        break;
    }
    return true;
}

void MainWindow::createProjectAt(const QString &projectFile, const QString &folder, const QString &name, bool catalog)
{
    m_project->reset(); // empty map
    if (!catalog)
        addDefaultBasemap();
    m_project->setHome(folder, QDir(folder).filePath(name + QStringLiteral(".gdb")));
    m_project->setMapExtent(m_mapView->canvas()->extent());
    m_project->setMapCrs(m_doc->crs());
    if (const QString err = m_project->save(projectFile); !err.isEmpty()) {
        QMessageBox::critical(this, tr("Create Project"), err);
        return;
    }
    projects::addRecent(projectFile);
    m_edit->setWorkspace(folder, name);
    m_catalog->setProjectContext(m_project->homeFolder(), m_project->defaultGdb());
    if (catalog)
        showDock(m_catalogDock);
    statusBar()->showMessage(tr("Project %1 created in %2 with its geodatabase %1.gdb.").arg(name, QDir::toNativeSeparators(folder)),
                             10000);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (property("cartova.unattended").toBool()) {
        event->accept(); // automated capture: never block on prompts
        return;
    }
    if (m_edit->hasEdits()) {
        const auto a = QMessageBox::warning(this, tr("Unsaved edits"), tr("There are unsaved edits. Save them before closing?"),
                                            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (a == QMessageBox::Cancel) {
            event->ignore();
            return;
        }
        if (a == QMessageBox::Save) {
            if (const QString err = m_edit->save(); !err.isEmpty()) {
                QMessageBox::critical(this, tr("Save Edits"), err);
                event->ignore();
                return;
            }
        }
    }
    if (!maybeSave()) {
        event->ignore();
        return;
    }
    for (QObject *o : std::as_const(m_nativePlugins)) // C++ plugins: unload while the window still exists
        if (auto *loader = qobject_cast<QPluginLoader *>(o))
            if (auto *plugin = qobject_cast<geox::Plugin *>(loader->instance()))
                plugin->unload();
    m_cancelLoads->store(true); // stop background loads; their results are discarded
    QSettings s = settings();
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState());
    event->accept();
}

// ---------------------------------------------------------------------------
// Project
// ---------------------------------------------------------------------------
bool MainWindow::maybeSave()
{
    if (!m_project->isDirty())
        return true;
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved project"), tr("The project \"%1\" has unsaved changes.").arg(m_project->name()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return saveProject();
    return answer == QMessageBox::Discard;
}

void MainWindow::newProject() { showStartPage(false, 0); }

void MainWindow::beginLoadingGate(const QString &title)
{
    if (property("cartova.unattended").toBool())
        return;
    if (auto *old = findChild<LoadingGate *>())
        old->close();
    crash::note(QStringLiteral("Opening: %1").arg(title));
    new LoadingGate(this, title, [this] {
        return LoadingGate::Progress{m_pendingLoads, currentBasemapId().isEmpty() ? 0 : TileFetcher::instance()->pendingCount()};
    });
}

// Split through the real UI: the Split command, clicks on the map, double-click to finish. Three
// cases on the largest polygon of the first polygon layer: nothing selected and the line drawn from
// outside to outside; the feature selected; the line's ends exactly on the edges (snapped).
QString MainWindow::runSplitTest(bool *ok)
{
    QStringList out;
    *ok = true;
    MapCanvas *c = m_mapView->canvas();
    auto click = [c](QPointF p, bool dbl) {
        QMouseEvent move(QEvent::MouseMove, p, c->mapToGlobal(p), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(c, &move);
        QMouseEvent press(QEvent::MouseButtonPress, p, c->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(c, &press);
        QMouseEvent rel(QEvent::MouseButtonRelease, p, c->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(c, &rel);
        if (dbl) {
            QMouseEvent dc(QEvent::MouseButtonDblClick, p, c->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(c, &dc);
            QMouseEvent rel2(QEvent::MouseButtonRelease, p, c->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(c, &rel2);
        }
        QApplication::processEvents();
    };
    std::shared_ptr<VectorLayer> vl;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto v = std::dynamic_pointer_cast<VectorLayer>(l); v && !vl && v->geometryKind() == VectorLayer::GeometryKind::Polygon && v->featureCount() > 0)
            vl = v;
    if (!vl) {
        *ok = false;
        return QStringLiteral("FAIL no polygon layer");
    }
    const QString name = vl->name;
    auto layerNow = [this, name] {
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto v = std::dynamic_pointer_cast<VectorLayer>(l); v && v->name == name)
                return v;
        return std::shared_ptr<VectorLayer>();
    };
    auto boxOf = [](const VectorLayer &l, int i) {
        QRectF b;
        for (const auto &part : l.parts(i))
            for (const QPointF &p : part)
                b = b.isNull() ? QRectF(p, QSizeF(1e-9, 1e-9)) : b.united(QRectF(p, QSizeF(1e-9, 1e-9)));
        return b;
    };
    for (int round = 0; round < 3; ++round) {
        vl = layerNow();
        int best = -1;
        double area = 0;
        for (int i = 0; i < vl->featureCount(); ++i) {
            if (vl->isDeleted(i))
                continue;
            const QRectF b = boxOf(*vl, i);
            if (b.width() * b.height() > area) {
                area = b.width() * b.height();
                best = i;
            }
        }
        const QRectF box = boxOf(*vl, best);
        c->setExtent(box.adjusted(-box.width(), -box.height(), box.width(), box.height()), false);
        QApplication::processEvents();
        vl->clearSelection();
        vl->select({best}, VectorLayer::SelectionMode::New);
        m_doc->notifyAppearanceChanged();
        const int before = vl->liveFeatureCount();
        m_commands->trigger(QStringLiteral("edit.split"));
        QApplication::processEvents();
        // A line across the feature: through the middle of its longest edge, at right angles to it,
        // long enough to leave the feature on both sides (works for thin and multipart features).
        QLineF edge;
        for (const auto &part : vl->parts(best))
            for (int k = 0; k + 1 < part.size(); ++k)
                if (QLineF(part[k], part[k + 1]).length() > edge.length())
                    edge = QLineF(part[k], part[k + 1]);
        const QPointF mid = edge.center();
        QLineF normal = edge.normalVector();
        normal.setLength(std::hypot(box.width(), box.height()) * 0.6);
        const QPointF dir = normal.p2() - normal.p1();
        QPointF a = mid - dir, b = mid + dir;
        if (round == 2) {
            // Ends exactly on the boundary: the first and last crossing of the line with the edges.
            QVector<QPointF> hits;
            for (const auto &part : vl->parts(best))
                for (int k = 0; k + 1 < part.size(); ++k) {
                    QPointF x;
                    if (QLineF(a, b).intersects(QLineF(part[k], part[k + 1]), &x) == QLineF::BoundedIntersection)
                        hits << x;
                }
            std::sort(hits.begin(), hits.end(), [a](const QPointF &p, const QPointF &q) { return QLineF(a, p).length() < QLineF(a, q).length(); });
            if (hits.size() >= 2) {
                a = hits.first();
                b = hits.last();
            }
        }
        QVector<QPointF> sketchSeen;
        auto conn = connect(m_sketch, &Sketch::finished, this, [&sketchSeen](const QVector<QPointF> &v, Sketch::Type) { sketchSeen = v; });
        click(c->toScreen(a), false);
        click(c->toScreen(b), true);
        disconnect(conn);
        {
            QStringList pts;
            for (const QPointF &q : sketchSeen)
                pts << QStringLiteral("(%1,%2)").arg(q.x(), 0, 'f', 2).arg(q.y(), 0, 'f', 2);
            out << QStringLiteral("    sketch sent: %1").arg(pts.join(QLatin1Char(' ')));
        }
        QApplication::processEvents();
        vl = layerNow();
        const int after = vl ? vl->liveFeatureCount() : -1;
        const bool split = after > before;
        *ok = *ok && split;
        static const char *cases[] = {"feature selected, line from outside to outside", "feature selected", "ends snapped on the edges"};
        out << QStringLiteral("%1 Split %2: %3 -> %4 features (%5)")
                   .arg(split ? QStringLiteral("PASS") : QStringLiteral("FAIL"), name)
                   .arg(before)
                   .arg(after)
                   .arg(QString::fromLatin1(cases[round]));
        out << QStringLiteral("    status: %1").arg(statusBar()->currentMessage());
        if (vl) {
            int empty = 0;
            for (int i = 0; i < vl->featureCount(); ++i)
                empty += vl->parts(i).isEmpty() && vl->points(i).isEmpty() ? 1 : 0;
            out << QStringLiteral("    best index %1, selected %2").arg(best).arg(vl->selectedIndexes().isEmpty() ? -1 : vl->selectedIndexes().first());
            out << QStringLiteral("    editable %1, features without geometry %2, best box %3,%4 %5x%6, cut %7,%8 -> %9,%10, hits %11")
                       .arg(vl->isEditable()).arg(empty).arg(box.x()).arg(box.y()).arg(box.width()).arg(box.height())
                       .arg(a.x()).arg(a.y()).arg(b.x()).arg(b.y()).arg(vl->featuresIntersecting(QRectF(a, b).normalized().adjusted(-1e-6, -1e-6, 1e-6, 1e-6)).size());
        }
        if (m_sketch->isActive())
            m_sketch->cancel();
        if (!split && vl) { // the same line straight to the editing engine
            const int n0 = vl->liveFeatureCount();
            const QString e = m_edit->splitWith({a, b}, 0);
            out << QStringLiteral("    direct splitWith: %1 -> %2 %3").arg(n0).arg(vl->liveFeatureCount()).arg(e);
        }
    }
    return out.join(QLatin1Char('\n'));
}

// Clip through the real pane: open Clip, select the input on the map, open Target Features,
// select the target, click Clip (Discard). `apply` false stops before Clip (screenshots).
QString MainWindow::runClipTest(bool *ok, bool apply)
{
    QStringList out;
    *ok = false;
    std::shared_ptr<VectorLayer> vl;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto v = std::dynamic_pointer_cast<VectorLayer>(l); v && !vl && v->geometryKind() == VectorLayer::GeometryKind::Polygon)
            vl = v;
    if (!vl)
        return QStringLiteral("FAIL no polygon layer");
    auto pathOf = [](const VectorLayer &l, int i) {
        QPainterPath p;
        p.setFillRule(Qt::OddEvenFill);
        for (const auto &part : l.parts(i))
            p.addPolygon(QPolygonF(part));
        return p;
    };
    int a = -1, b = -1;
    for (int i = 0; i < vl->featureCount() && a < 0; ++i) {
        const QPainterPath pi = pathOf(*vl, i);
        for (int j : vl->featuresIntersecting(pi.boundingRect()))
            if (j != i && pi.intersects(pathOf(*vl, j)) && !pi.contains(pathOf(*vl, j)) && !pathOf(*vl, j).contains(pi)) {
                a = i;
                b = j;
                break;
            }
    }
    if (a < 0)
        return QStringLiteral("FAIL no two overlapping features in %1").arg(vl->name);
    const qint64 fa = vl->fid(a), fb = vl->fid(b);
    const QString name = vl->name;
    const QRectF box = pathOf(*vl, a).boundingRect().united(pathOf(*vl, b).boundingRect());
    m_mapView->canvas()->setExtent(box.adjusted(-box.width() * 0.3, -box.height() * 0.3, box.width() * 0.3, box.height() * 0.3), false);
    auto area = [&](qint64 fid) {
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto v = std::dynamic_pointer_cast<VectorLayer>(l); v && v->name == name) {
                const int i = v->indexOfFid(fid);
                if (i < 0 || v->isDeleted(i))
                    return 0.0;
                double s = 0;
                for (const auto &ring : v->parts(i))
                    for (int k = 0; k + 1 < ring.size(); ++k)
                        s += ring[k].x() * ring[k + 1].y() - ring[k + 1].x() * ring[k].y();
                return std::abs(s) / 2;
            }
        return -1.0;
    };
    const double before = area(fb);
    vl->clearSelection();
    m_doc->notifySelectionChanged(vl.get());
    m_commands->trigger(QStringLiteral("edit.clip"));
    QApplication::processEvents();
    vl->select({a}, VectorLayer::SelectionMode::New); // input
    m_doc->notifySelectionChanged(vl.get());
    QApplication::processEvents();
    if (auto *tabs = m_clipPane->findChild<QTabWidget *>())
        tabs->setCurrentIndex(1);
    QApplication::processEvents();
    vl->select({b}, VectorLayer::SelectionMode::New); // target
    m_doc->notifySelectionChanged(vl.get());
    QApplication::processEvents();
    out << QStringLiteral("inputs %1, targets %2 (%3: input ObjectID %4, target ObjectID %5)")
               .arg(m_clipPane->inputs().size()).arg(m_clipPane->targets().size()).arg(name).arg(fa).arg(fb);
    if (!apply) {
        *ok = m_clipPane->inputs().size() == 1 && m_clipPane->targets().size() == 1;
        return out.join(QLatin1Char('\n'));
    }
    if (auto *buf = m_clipPane->findChild<QDoubleSpinBox *>())
        buf->setValue(2.0); // 2 m: the two features only share an edge
    QApplication::processEvents();
    runClipTool();
    QApplication::processEvents();
    const double after = area(fb);
    *ok = m_clipPane->inputs().size() <= 1 && after >= 0 && after < before - 1e-6 && area(fa) > 0;
    out << QStringLiteral("%1 Clip Discard: target area %2 -> %3, input still %4 (%5)")
               .arg(*ok ? QStringLiteral("PASS") : QStringLiteral("FAIL"))
               .arg(before, 0, 'f', 2).arg(after, 0, 'f', 2).arg(area(fa), 0, 'f', 2)
               .arg(statusBar()->currentMessage());
    return out.join(QLatin1Char('\n'));
}

QString MainWindow::runDrawTest(bool *ok)
{
    QStringList out;
    *ok = true;
    MapCanvas *c = m_mapView->canvas();
    showDock(m_createDock);
    QApplication::processEvents();
    auto click = [c](QPointF p, bool dbl) {
        QMouseEvent press(QEvent::MouseButtonPress, p, c->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(c, &press);
        QMouseEvent rel(QEvent::MouseButtonRelease, p, c->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(c, &rel);
        if (dbl) {
            QMouseEvent dc(QEvent::MouseButtonDblClick, p, c->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(c, &dc);
            QMouseEvent rel2(QEvent::MouseButtonRelease, p, c->mapToGlobal(p), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(c, &rel2);
        }
        QApplication::processEvents();
    };
    QSet<VectorLayer::GeometryKind> done;
    QList<MapLayerPtr> layers = m_doc->layers(); // layers with subtypes first (subtype templates)
    std::stable_sort(layers.begin(), layers.end(), [](const MapLayerPtr &x, const MapLayerPtr &y) {
        return readSubtypes(x->catalogSource(), x->catalogLayer()).isValid() > readSubtypes(y->catalogSource(), y->catalogLayer()).isValid();
    });
    for (const MapLayerPtr &l : layers) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || done.contains(vl->geometryKind()) || vl->geometryKind() == VectorLayer::GeometryKind::Mixed ||
            vl->geometryKind() == VectorLayer::GeometryKind::None)
            continue;
        const QString kind = vl->geometryKind() == VectorLayer::GeometryKind::Point  ? QStringLiteral("point")
                             : vl->geometryKind() == VectorLayer::GeometryKind::Line ? QStringLiteral("line")
                                                                                       : QStringLiteral("polygon");
        QApplication::processEvents(); // Create Features rebuilds on layer changes
        QApplication::processEvents();
        if (!m_create->activateFirstTemplate(vl.get())) {
            out << QStringLiteral("%1 (%2): no template in Create Features").arg(vl->name, kind);
            continue;
        }
        QApplication::processEvents();
        auto target = m_sketchLayer.lock();
        if (!target || c->tool() != MapCanvas::Tool::Sketch || !m_sketch->isActive()) {
            out << QStringLiteral("FAIL %1 (%2): the template click did not start drawing (tool %3, sketch %4, layer %5)")
                       .arg(vl->name, kind).arg(int(c->tool())).arg(m_sketch->isActive()).arg(target ? target->name : QStringLiteral("-"));
            *ok = false;
            continue;
        }
        const int before = target->liveFeatureCount();
        const QPointF m(c->width() / 2.0, c->height() / 2.0);
        if (kind == QLatin1String("point")) {
            click(m, false);
        } else if (kind == QLatin1String("line")) {
            click(m + QPointF(-60, 0), false);
            click(m + QPointF(0, -30), false);
            click(m + QPointF(60, 0), true);
        } else {
            click(m + QPointF(-60, -40), false);
            click(m + QPointF(60, -40), false);
            click(m + QPointF(60, 40), false);
            click(m + QPointF(-60, 40), true);
        }
        if (m_sketch->isActive() && kind == QLatin1String("point") && target->liveFeatureCount() == before)
            m_sketch->finish();
        QApplication::processEvents();
        const int after = target->liveFeatureCount();
        const bool added = after == before + 1;
        *ok = *ok && added;
        const int fi = target->featureCount() - 1;
        out << QStringLiteral("%1 %2 (%3): features %4 -> %5, ObjectID %6, Shape_Length %7, drawn as \"%8\"")
                   .arg(added ? QStringLiteral("PASS") : QStringLiteral("FAIL"), target->name, kind)
                   .arg(before)
                   .arg(after)
                   .arg(fi >= 0 ? target->objectId(fi) : -1)
                   .arg(fi >= 0 ? target->computedValue(fi, QStringLiteral("Shape_Length")).toString() : QString())
                   .arg(fi >= 0 ? target->symbolClassLabel(fi) : QString());
        {
            QStringList tv;
            const QVariantMap tm = target->newAttributes(fi);
            for (auto it = tm.cbegin(); it != tm.cend(); ++it)
                tv << it.key() + QLatin1Char('=') + it.value().toString();
            out << QStringLiteral("    renderer %1 field %2 classes %3 · template values: %4")
                       .arg(int(target->renderer())).arg(target->rendererField()).arg(target->classes().size()).arg(tv.join(QStringLiteral(", ")));
        }
        done.insert(vl->geometryKind());
        m_sketch->cancel();
        c->setTool(MapCanvas::Tool::Explore);
    }
    if (m_edit->hasEdits()) {
        const QString err = m_edit->save();
        out << (err.isEmpty() ? QStringLiteral("PASS Save edits") : QStringLiteral("FAIL Save edits: ") + err);
        *ok = *ok && err.isEmpty();
    } else {
        out << QStringLiteral("FAIL nothing to save");
        *ok = false;
    }
    return out.join(QLatin1Char('\n'));
}

// A new map starts on the default basemap (Google Imagery), showing the whole world.
void MainWindow::addDefaultBasemap()
{
    if (property("cartova.unattended").toBool() || !currentBasemapId().isEmpty())
        return;
    const bool empty = m_doc->count() == 0;
    setBasemap(basemaps::defaultId());
    if (empty && m_doc->crs() == QLatin1String("EPSG:3857"))
        m_mapView->canvas()->setExtent(QRectF(QPointF(-20000000, -12000000), QPointF(20000000, 16000000))); // the world
}

void MainWindow::openProject() { showStartPage(false, 1); }

bool MainWindow::saveProject()
{
    if (!m_project->hasFile())
        return saveProjectAs();
    m_project->setMapExtent(m_mapView->canvas()->extent());
    m_project->setMapCrs(m_doc->crs());
    m_project->setLayers(layerRefs());
    if (const QString err = m_project->save(m_project->filePath()); !err.isEmpty()) {
        QMessageBox::critical(this, tr("Save Project"), err);
        return false;
    }
    projects::addRecent(m_project->filePath());
    if (!m_quietSave) {
        statusBar()->showMessage(tr("Project saved: %1").arg(m_project->filePath()), 4000);
        Toast::show(m_mapView, tr("Project saved."), Toast::Kind::Success);
    }
    return true;
}

bool MainWindow::saveProjectAs()
{
    const QString start = m_project->hasFile()
                              ? m_project->filePath()
                              : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
                                    QStringLiteral("/%1.geox").arg(m_project->name());
    QString path = QFileDialog::getSaveFileName(this, tr("Save Project As"),
                                                m_project->hasFile() ? start
                                                                     : projects::defaultLocation() + QStringLiteral("/%1.geox").arg(m_project->name()),
                                                kProjectFilter);
    if (path.isEmpty())
        return false;
    if (!path.endsWith(QLatin1String(".geox"), Qt::CaseInsensitive) && !path.endsWith(QLatin1String(".cartova"), Qt::CaseInsensitive))
        path += QLatin1String(".geox");
    m_project->setMapExtent(m_mapView->canvas()->extent());
    m_project->setMapCrs(m_doc->crs());
    m_project->setLayers(layerRefs());
    if (const QString err = m_project->save(path); !err.isEmpty()) {
        QMessageBox::critical(this, tr("Save Project"), err);
        return false;
    }
    // Every saved project has a geodatabase (Pro's default geodatabase): create one next to it.
    if (m_project->defaultGdb().isEmpty() || !QFileInfo::exists(m_project->defaultGdb())) {
        QString ge;
        const QString g = projects::ensureDefaultGdb(path, &ge);
        if (g.isEmpty()) {
            QMessageBox::warning(this, tr("Save Project"), tr("The project was saved, but its geodatabase could not be created: %1").arg(ge));
        } else {
            m_project->setHome(QFileInfo(path).absolutePath(), g);
            m_project->save(path);
        }
    }
    projects::addRecent(path);
    m_edit->setWorkspace(QFileInfo(path).absolutePath(), m_project->name());
    m_catalog->setProjectContext(m_project->homeFolder(), m_project->defaultGdb());
    statusBar()->showMessage(tr("Project saved: %1").arg(path), 4000);
    return true;
}

void MainWindow::showNotebook()
{
    const bool wasHidden = m_notebookDock->isHidden();
    showDock(m_notebookDock);
    if (wasHidden && !m_notebookDock->isFloating())
        resizeDocks({m_notebookDock}, {std::max(320, height() / 3)}, Qt::Vertical);
}

void MainWindow::refreshMapTabs()
{
    m_fillingMapTabs = true;
    while (m_mapTabs->count())
        m_mapTabs->removeTab(0);
    for (const QString &n : m_project->mapNames())
        m_mapTabs->addTab(Theme::icon("map"), n);
    m_mapTabs->setCurrentIndex(m_project->mapNames().indexOf(m_project->activeMap()));
    m_fillingMapTabs = false;
    m_catalog->setProjectMaps(m_project->mapNames(), m_project->activeMap());
}

// Keeps the open map's state in the project before another map is shown.
bool MainWindow::storeActiveMap()
{
    if (m_edit->hasEdits()) {
        QMessageBox::information(this, tr("Maps"), tr("Save or discard your edits before you switch maps."));
        return false;
    }
    m_project->setMapExtent(m_mapView->canvas()->extent());
    m_project->setMapCrs(m_doc->crs());
    m_project->setLayers(layerRefs());
    return true;
}

void MainWindow::switchToMap(const QString &name)
{
    if (name == m_project->activeMap() || !m_project->mapNames().contains(name))
        return;
    if (!storeActiveMap()) {
        refreshMapTabs();
        return;
    }
    m_project->switchMap(name);
    applyProjectToMap();
    refreshMapTabs();
    persistBookmarks(); // a saved project remembers the open map
    statusBar()->showMessage(tr("Map: %1").arg(name), 3000);
}

void MainWindow::newMap()
{
    if (!storeActiveMap())
        return;
    const QString name = m_project->uniqueMapName();
    m_project->addMap(name);
    applyProjectToMap();
    addDefaultBasemap(); // Pro: a new map opens with the default basemap
    m_project->setMapExtent(m_mapView->canvas()->extent());
    m_project->setMapCrs(m_doc->crs());
    refreshMapTabs();
    persistBookmarks();
    statusBar()->showMessage(tr("%1 added to the project.").arg(name), 4000);
}

void MainWindow::applyProjectToMap()
{
    m_restoring = true;
    m_doc->clear();
    m_restoring = false;
    const QString crsId = m_project->mapCrs().isEmpty() ? QStringLiteral("EPSG:4326") : m_project->mapCrs();
    applyMapCrs(crsId, m_project->mapExtent());
    m_catalog->setProjectName(m_project->name());
    m_catalog->setProjectContext(m_project->homeFolder(), m_project->defaultGdb());
    m_loadingBookmarks = true; // the project's bookmarks (older Cartova bookmarks are read too)
    m_bookmarks->load(m_project->bookmarks(), m_project->activeMap(), m_project->name());
    m_loadingBookmarks = false;
    m_undo->clear();
    if (m_project->hasFile())
        m_edit->setWorkspace(QFileInfo(m_project->filePath()).absolutePath(), m_project->name());
    reloadLayers(m_project->layers(), true);
}

void MainWindow::applyMapCrs(const QString &crsId, const QRectF &extent)
{
    m_doc->setCrs(crsId);
    m_mapView->canvas()->setCrs(crsId, extent);
    m_mapView->setCrs(crsId);
    m_crsLabel->setText(crs::displayName(crsId).left(80));
    m_crsLabel->setToolTip(tr("Map coordinate system: %1\nClick Map ▸ Coordinate System to change it.")
                               .arg(crs::displayName(crsId).left(400)));
}

void MainWindow::chooseMapCrs()
{
    QStringList layerCrs;
    for (const MapLayerPtr &l : m_doc->layers())
        if (!l->crsId.isEmpty())
            layerCrs << l->crsId;
    crs::Transformer toLonLat(m_doc->crs(), QStringLiteral("EPSG:4326"));
    const QRectF lonLatExtent = toLonLat.forward(m_mapView->canvas()->extent());

    CrsPickerDialog dlg(m_doc->crs(), layerCrs, lonLatExtent, this);
    if (dlg.exec() != QDialog::Accepted || dlg.selectedId().isEmpty() || dlg.selectedId() == m_doc->crs())
        return;
    changeMapCrs(dlg.selectedId());
}

void MainWindow::changeMapCrs(const QString &newCrs)
{
    // Keep looking at the same place: transform the current extent into the new system.
    crs::Transformer t(m_doc->crs(), newCrs);
    QRectF extent = t.forward(m_mapView->canvas()->extent());
    if (!extent.isValid() || extent.isEmpty()) {
        crs::Transformer fromLonLat(QStringLiteral("EPSG:4326"), newCrs);
        const CrsInfo *info = crs::find(newCrs);
        extent = info && !info->areaBounds.isNull() ? fromLonLat.forward(info->areaBounds) : QRectF();
    }
    const QJsonArray refs = layerRefs();
    m_restoring = true;
    m_doc->clear();
    m_restoring = false;
    applyMapCrs(newCrs, extent);
    m_project->markDirty();
    reloadLayers(refs, false);
    statusBar()->showMessage(tr("Map coordinate system: %1").arg(crs::displayName(newCrs)), 6000);
}

void MainWindow::zoomToFullExtent()
{
    MapCanvas *canvas = m_mapView->canvas();
    QRectF e = m_doc->fullExtent();
    if (e.isNull()) {
        if (canvas->isGeographic()) {
            e = MapCanvas::worldLonLat();
        } else {
            const CrsInfo *info = crs::find(m_doc->crs());
            crs::Transformer fromLonLat(QStringLiteral("EPSG:4326"), m_doc->crs());
            e = info ? fromLonLat.forward(info->areaBounds) : QRectF();
        }
    } else {
        const double pad = std::max(e.width(), e.height()) * 0.03;
        e.adjust(-pad, -pad, pad, pad);
    }
    if (e.isValid())
        canvas->setExtent(e);
}

void MainWindow::reloadLayers(const QJsonArray &refs, bool restoringProject)
{
    // Basemaps are stored by id (never by URL, which may contain a key) and re-created here.
    QJsonArray dataRefs;
    for (const QJsonValue &v : refs) {
        const QJsonObject o = v.toObject();
        if (o.value("kind").toString() == QLatin1String("basemap")) {
            const bool was = m_restoring;
            m_restoring = restoringProject;
            setBasemap(o.value("basemap").toString(), false); // keep the map's saved CRS
            m_restoring = was;
        } else {
            dataRefs.append(o);
        }
    }
    reloadDataLayers(dataRefs, restoringProject);
}

// ---------------------------------------------------------------------------
// Enterprise: live multi-user refresh (ADR-0004 E4)
// ---------------------------------------------------------------------------
// Pro-style editing: a layer becomes editable the moment an edit needs it. Files are edited through
// a working copy (ADR-0003, the source stays untouched); database layers are edited in place.
// ---------------------------------------------------------------------------
// Plugins (0.20.0)
// ---------------------------------------------------------------------------
class PluginHostImpl : public QObject, public geox::Host {
public:
    PluginHostImpl(MainWindow *w, const PluginInfo &p, RibbonGroup *group)
        : QObject(w), m_w(w), m_id(p.id), m_folder(p.folder), m_group(group)
    {
    }
    QString geoxVersion() const override { return QCoreApplication::applicationVersion(); }
    QString pluginFolder() const override { return m_folder; }
    QWidget *mainWindow() const override { return m_w; }
    void addCommand(const QString &id, const QString &label, const QString &tooltip, const QString &icon,
                    std::function<void()> run) override
    {
        const QString full = QStringLiteral("plugin.%1.%2").arg(m_id, id);
        if (m_w->m_commands->action(full))
            return; // ids are unique
        CommandSpec spec;
        spec.id = full;
        spec.text = label;
        spec.tooltip = tooltip;
        spec.icon = icon.isEmpty() ? QStringLiteral("c-tools") : QDir(m_folder).absoluteFilePath(icon);
        const QString pid = m_id;
        spec.run = [run, pid, w = QPointer<MainWindow>(m_w)] {
            try {
                if (run)
                    run();
            } catch (...) {
                if (w)
                    QMessageBox::warning(w, QObject::tr("Plugin"), QObject::tr("The plugin %1 failed while running a command.").arg(pid));
            }
        };
        spec.isEnabled = [pid] { return PluginManager::isEnabled(pid); };
        m_group->addLarge(m_w->m_commands->add(spec));
    }
    void addPane(const QString &title, QWidget *widget) override
    {
        auto *d = new QDockWidget(title, m_w);
        d->setObjectName(QStringLiteral("dock.plugin.%1.%2").arg(m_id, title));
        d->setWidget(widget);
        m_w->addDockWidget(Qt::RightDockWidgetArea, d);
    }
    QList<LayerInfo> layers() const override
    {
        QList<LayerInfo> out;
        m_index.clear();
        for (int i = 0; i < m_w->m_doc->count(); ++i) {
            auto vl = std::dynamic_pointer_cast<VectorLayer>(m_w->m_doc->at(i));
            if (!vl)
                continue;
            LayerInfo li;
            li.name = vl->name;
            li.source = vl->catalogSource();
            li.layer = vl->catalogLayer();
            li.crs = vl->crsId;
            for (int k : vl->selectedIndexes())
                li.selectedFids << vl->fid(k);
            li.readOnly = enterprise::isReadOnlySource(li.source);
            m_index << i;
            out << li;
        }
        return out;
    }
    int currentLayer() const override
    {
        layers();
        return int(m_index.indexOf(m_w->m_contents->selectedLayerIndex()));
    }
    QString mapCrs() const override { return m_w->m_doc->crs(); }
    QRectF mapExtent() const override { return m_w->m_mapView->canvas()->extent(); }
    bool addLayer(const QString &source, const QString &layer) override
    {
        if (!QFileInfo::exists(source) && !source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive))
            return false;
        m_w->addPaths({source}, false, layer.isEmpty() ? QStringList{} : QStringList{layer});
        return true;
    }
    void message(const QString &text) override
    {
        m_w->statusBar()->showMessage(QStringLiteral("%1: %2").arg(m_id, text), 10000);
        qInfo("GEOX plugin %s: %s", qPrintable(m_id), qPrintable(text));
    }

private:
    MainWindow *m_w;
    QString m_id, m_folder;
    RibbonGroup *m_group;
    mutable QList<int> m_index; // layers() index -> document index
};

void MainWindow::loadEnabledPlugins()
{
    for (const PluginInfo &p : PluginManager().scan())
        if (p.enabled && p.error.isEmpty())
            loadPlugin(p);
}

bool MainWindow::loadPlugin(const PluginInfo &p)
{
    if (m_loadedPlugins.contains(p.id) || !m_pluginsPage)
        return true;
    RibbonGroup *group = m_pluginsPage->addGroup(p.name);
    auto *host = new PluginHostImpl(this, p, group);
    for (const PluginCommand &cmd : p.commands) {
        const PluginInfo plugin = p;
        host->addCommand(cmd.id, cmd.label, cmd.tooltip, cmd.icon, [this, plugin, cmd] { runPluginCommand(plugin, cmd); });
    }
    if (!p.native.isEmpty()) {
        auto *loader = new QPluginLoader(QDir(p.folder).filePath(p.native), this);
        geox::Plugin *plugin = loader->load() ? qobject_cast<geox::Plugin *>(loader->instance()) : nullptr;
        if (!plugin) {
            const QString err = loader->errorString();
            loader->deleteLater();
            statusBar()->showMessage(tr("Plugin %1: its DLL could not be loaded: %2").arg(p.name, err), 15000);
            m_loadedPlugins << p.id;
            return false;
        }
        try {
            plugin->initialize(host);
        } catch (...) {
            statusBar()->showMessage(tr("Plugin %1 failed while starting.").arg(p.name), 15000);
        }
        m_nativePlugins << loader;
    }
    m_loadedPlugins << p.id;
    return true;
}

void MainWindow::runPluginCommand(const PluginInfo &plugin, const PluginCommand &cmd)
{
    if (!PluginManager::isEnabled(plugin.id)) {
        statusBar()->showMessage(tr("%1 is disabled (Plugins ▸ Plugin Manager).").arg(plugin.name), 8000);
        return;
    }
    // What the command can use: {layer.source} {layer.layer} {layer.name} {layer.crs} {layer.selection}
    // {map.crs} {map.extent} {project.folder} {plugin.folder} {temp} and {param:name}.
    PluginHostImpl info(this, plugin, nullptr);
    const QList<geox::Host::LayerInfo> layers = info.layers();
    const int current = info.currentLayer();
    QHash<QString, QString> vars;
    const QRectF ext = m_mapView->canvas()->extent();
    vars.insert(QStringLiteral("map.crs"), m_doc->crs());
    vars.insert(QStringLiteral("map.extent"), QStringLiteral("%1,%2,%3,%4").arg(ext.left(), 0, 'f', 6).arg(ext.top(), 0, 'f', 6)
                                                   .arg(ext.right(), 0, 'f', 6).arg(ext.bottom(), 0, 'f', 6));
    vars.insert(QStringLiteral("project.folder"), QDir::toNativeSeparators(m_project->homeFolder()));
    vars.insert(QStringLiteral("plugin.folder"), QDir::toNativeSeparators(plugin.folder));
    vars.insert(QStringLiteral("temp"), QDir::toNativeSeparators(QDir::tempPath()));
    if (current >= 0) {
        const auto &l = layers[current];
        vars.insert(QStringLiteral("layer.name"), l.name);
        vars.insert(QStringLiteral("layer.source"), QDir::toNativeSeparators(l.source));
        vars.insert(QStringLiteral("layer.layer"), l.layer);
        vars.insert(QStringLiteral("layer.crs"), l.crs);
        QStringList fids;
        for (qint64 f : l.selectedFids)
            fids << QString::number(f);
        vars.insert(QStringLiteral("layer.selection"), fids.join(QLatin1Char(',')));
        vars.insert(QStringLiteral("layer.readonly"), l.readOnly ? QStringLiteral("true") : QStringLiteral("false"));
    } else if (cmd.needsLayer) {
        QMessageBox::information(this, cmd.label, tr("Choose a layer in Contents first."));
        return;
    }
    QList<QPair<QString, QString>> layerChoices;
    for (const auto &l : layers)
        layerChoices << qMakePair(l.name, QDir::toNativeSeparators(l.source) + (l.layer.isEmpty() ? QString() : QLatin1Char('|') + l.layer));
    if (!askPluginParams(this, plugin, cmd, layerChoices, &vars))
        return;

    auto *progress = new QProgressDialog(tr("Running %1...").arg(cmd.label), tr("Stop"), 0, 0, this);
    progress->setWindowTitle(plugin.name);
    progress->setMinimumDuration(300);
    auto cancel = std::make_shared<std::atomic_bool>(false);
    connect(progress, &QProgressDialog::canceled, this, [cancel] { cancel->store(true); });
    QPointer<MainWindow> self(this);
    QThread *t = QThread::create([self, plugin, cmd, vars, cancel, progress] {
        const PluginManager::RunResult r = PluginManager::run(plugin, cmd, vars, 30 * 60 * 1000, cancel.get());
        QMetaObject::invokeMethod(qApp, [self, plugin, cmd, vars, r, progress] {
            progress->deleteLater();
            if (!self)
                return;
            if (r.ok && !cmd.addOutput.isEmpty()) {
                const QString out = PluginManager::expand(cmd.addOutput, vars);
                if (QFileInfo::exists(out))
                    self->addPaths({out}, false);
            }
            if (!r.ok || !r.output.trimmed().isEmpty()) {
                QDialog d(self);
                d.setWindowTitle(QStringLiteral("%1: %2").arg(plugin.name, cmd.label));
                d.resize(720, 420);
                auto *v = new QVBoxLayout(&d);
                auto *head = new QLabel(r.ok ? self->tr("Finished.") : self->tr("Failed (exit code %1).").arg(r.exitCode), &d);
                v->addWidget(head);
                auto *log = new QPlainTextEdit(r.program + QStringLiteral("\n\n") + r.output, &d);
                log->setReadOnly(true);
                v->addWidget(log, 1);
                auto *b = new QDialogButtonBox(QDialogButtonBox::Close, &d);
                QObject::connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
                v->addWidget(b);
                d.exec();
            } else
                self->statusBar()->showMessage(self->tr("%1: finished.").arg(cmd.label), 8000);
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void MainWindow::openPluginManager()
{
    PluginManagerDialog d(this);
    connect(&d, &PluginManagerDialog::enabledChanged, this, [this](const QString &id, bool on) {
        if (on) {
            for (const PluginInfo &p : PluginManager().scan())
                if (p.id == id && p.error.isEmpty())
                    loadPlugin(p);
        } else
            statusBar()->showMessage(tr("%1 is disabled; its buttons go away when GEOX restarts.").arg(id), 10000);
        m_commands->refreshStates();
    });
    d.exec();
}

QStringList MainWindow::geodatabasesInUse() const
{
    // The File Geodatabase behind each vector layer (an edited layer's working copy points back to it).
    QStringList out;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl)
            continue;
        for (QString src : {vl->catalogSource(), vl->source}) {
            src = QDir::fromNativeSeparators(src);
            const int at = src.indexOf(QLatin1String(".gdb"), 0, Qt::CaseInsensitive);
            if (at < 0)
                continue;
            const QString gdb = QDir::cleanPath(src.left(at + 4));
            if (QFileInfo(gdb).isDir() && !out.contains(gdb, Qt::CaseInsensitive))
                out << gdb;
            break;
        }
    }
    return out;
}

void MainWindow::applyAutoBackupSettings()
{
    QSettings st;
    const bool on = st.value(QStringLiteral("backup/autoGdb"), false).toBool();
    const int minutes = std::max(5, st.value(QStringLiteral("backup/autoGdbMinutes"), 30).toInt());
    if (!m_autoBackupTimer)
        return;
    m_autoBackupTimer->stop();
    if (on) {
        m_autoBackupTimer->setInterval(minutes * 60 * 1000);
        m_autoBackupTimer->start();
    }
}

void MainWindow::autoBackupSettingsDialog()
{
    QSettings st;
    QDialog d(this);
    d.setWindowTitle(tr("Auto Backup"));
    auto *form = new QFormLayout(&d);
    auto *on = new QCheckBox(tr("Back up the File Geodatabases on the map automatically"), &d);
    on->setChecked(st.value(QStringLiteral("backup/autoGdb"), false).toBool());
    auto *minutes = new QSpinBox(&d);
    minutes->setRange(5, 24 * 60);
    minutes->setSuffix(tr(" min"));
    minutes->setValue(std::max(5, st.value(QStringLiteral("backup/autoGdbMinutes"), 30).toInt()));
    auto *keep = new QSpinBox(&d);
    keep->setRange(1, 50);
    keep->setValue(std::max(1, st.value(QStringLiteral("backup/autoGdbKeep"), 1).toInt()));
    form->addRow(on);
    form->addRow(tr("Every:"), minutes);
    form->addRow(tr("Copies kept per geodatabase:"), keep);
    const QStringList gdbs = geodatabasesInUse();
    auto *info = new QLabel(tr("Each backup is a full, verified copy of the geodatabase (feature datasets, tables, domains, "
                               "subtypes, relationship classes, attachments), in a GEOX_AutoBackups folder next to it. A "
                               "copy is removed only after the newer one has been verified. Unsaved edits are not in the "
                               "geodatabase yet, so they are not in the copy.\n\nOn the map now: %1")
                                .arg(gdbs.isEmpty() ? tr("no File Geodatabase") : gdbs.join(QStringLiteral(", "))),
                            &d);
    info->setWordWrap(true);
    info->setMaximumWidth(520);
    form->addRow(info);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    auto *now = buttons->addButton(tr("Back Up Now"), QDialogButtonBox::ActionRole);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    bool runNow = false;
    connect(now, &QPushButton::clicked, &d, [&] {
        runNow = true;
        d.accept();
    });
    if (d.exec() != QDialog::Accepted)
        return;
    st.setValue(QStringLiteral("backup/autoGdb"), on->isChecked());
    st.setValue(QStringLiteral("backup/autoGdbMinutes"), minutes->value());
    st.setValue(QStringLiteral("backup/autoGdbKeep"), keep->value());
    applyAutoBackupSettings();
    statusBar()->showMessage(on->isChecked() ? tr("Auto Backup: every %1 min, keeping %2 cop%3 per geodatabase.")
                                                   .arg(minutes->value())
                                                   .arg(keep->value())
                                                   .arg(keep->value() == 1 ? QStringLiteral("y") : QStringLiteral("ies"))
                                             : tr("Auto Backup is off."),
                             8000);
    if (runNow)
        runAutoBackupNow();
}

void MainWindow::runAutoBackupNow()
{
    if (m_autoBackupRunning)
        return;
    const QStringList gdbs = geodatabasesInUse();
    if (gdbs.isEmpty())
        return;
    const int keep = std::max(1, QSettings().value(QStringLiteral("backup/autoGdbKeep"), 1).toInt());
    QVector<BackupScheduler::Job> jobs;
    for (const QString &gdb : gdbs) {
        BackupScheduler::Job j;
        j.kind = BackupScheduler::Kind::FileGdb;
        j.source = gdb;
        j.name = QFileInfo(gdb).completeBaseName() + QStringLiteral("_auto");
        j.folder = QDir(QFileInfo(gdb).absolutePath()).filePath(QStringLiteral("GEOX_AutoBackups"));
        j.keep = keep;
        jobs << j;
    }
    m_autoBackupRunning = true;
    statusBar()->showMessage(tr("Auto Backup: copying %1 geodatabase(s)...").arg(jobs.size()), 6000);
    QPointer<MainWindow> self(this);
    QThread *t = QThread::create([self, jobs] {
        QStringList done, failed;
        for (const BackupScheduler::Job &j : jobs) {
            const BackupScheduler::Outcome o = BackupScheduler::execute(j, {});
            (o.ok ? done : failed) << (QFileInfo(j.source).fileName() + (o.ok ? QString() : QStringLiteral(": ") + o.log.value(o.log.size() - 1)));
        }
        QMetaObject::invokeMethod(qApp, [self, done, failed] {
            if (!self)
                return;
            self->m_autoBackupRunning = false;
            const QString text = failed.isEmpty() ? self->tr("Auto Backup done and verified: %1").arg(done.join(QStringLiteral(", ")))
                                                  : self->tr("Auto Backup FAILED: %1").arg(failed.join(QStringLiteral("; ")));
            self->statusBar()->showMessage(text, 10000);
            Toast::show(self->m_mapView, text, failed.isEmpty() ? Toast::Kind::Success : Toast::Kind::Error, failed.isEmpty() ? 4000 : 9000);
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void MainWindow::fixReviewerError(const review::Finding &f, const QString &action)
{
    const QString title = tr("Fix: %1").arg(f.ruleType);
    // The error's layer on the map (a working copy is named "<layer> (edit)").
    std::shared_ptr<VectorLayer> layer;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l)) {
            if ((vl->source == f.source && (vl->subLayer == f.sourceLayer || f.sourceLayer.isEmpty())) ||
                (vl->catalogSource() == f.source && vl->catalogLayer() == f.sourceLayer) || vl->name == f.layerName ||
                vl->name == f.layerName + tr(" (edit)")) {
                layer = vl;
                break;
            }
        }
    if (!layer) {
        QMessageBox::information(this, title, tr("The layer %1 is not on the map.").arg(f.layerName));
        return;
    }
    // Extend / Trim / Snap: how far to look (map units), remembered between fixes.
    double reach = QSettings().value(QStringLiteral("qc/fixDistance"), 5.0).toDouble();
    if (action == QLatin1String("extend") || action == QLatin1String("trim") || action == QLatin1String("snap")) {
        bool ok = false;
        reach = QInputDialog::getDouble(this, title, tr("Largest distance to %1 (map units):").arg(action), reach, 0.000001, 1e9, 3, &ok);
        if (!ok)
            return;
        QSettings().setValue(QStringLiteral("qc/fixDistance"), reach);
    }
    if (action == QLatin1String("merge_features") &&
        QMessageBox::question(this, title,
                              tr("Merge feature %1 and the feature it overlaps into one polygon?\n\nThe one that comes first "
                                 "in the layer keeps its attributes; the other is deleted. Undo brings it back, and nothing "
                                 "is written before Save.")
                                  .arg(f.fid),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (action == QLatin1String("merge_lines") &&
        QMessageBox::question(this, title,
                              tr("Join the lines that meet at this pseudo node into one line?\n\nThe first line keeps its "
                                 "attributes; the other is deleted. Undo brings it back, and nothing is written before Save."),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (action == QLatin1String("delete") &&
        QMessageBox::question(this, title,
                              tr("Delete feature %1 of %2?\n\nThis is an edit: Undo brings it back, and nothing is written to the "
                                 "data until you Save (a File Geodatabase gets a verified backup on Save).")
                                  .arg(f.fid)
                                  .arg(layer->name),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    // Editing starts as for any edit tool (read-only databases are refused there).
    layer = ensureEditable(layer);
    if (!layer)
        return;
    // Only the error's feature is selected, so the fix cannot touch anything else.
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl != layer && vl->selectedCount()) {
            vl->clearSelection();
            m_doc->notifySelectionChanged(vl.get());
        }
    int index = -1;
    if (f.fid >= 0) {
        index = layer->indexOfFid(f.fid);
        if (index < 0) {
            QMessageBox::information(this, title, tr("Feature %1 is no longer in %2. Run the rules again.").arg(f.fid).arg(layer->name));
            return;
        }
        layer->select({index}, VectorLayer::SelectionMode::New);
    } else
        layer->clearSelection();
    m_doc->notifySelectionChanged(layer.get());
    QString err;
    if (action == QLatin1String("merge_lines")) {
        const QVector<int> lines = m_edit->lineEndsAt(layer, f.wkt, 1e-6);
        if (lines.size() != 2) {
            QMessageBox::information(this, title, tr("Expected two lines at this node, found %1. Run the rules again.").arg(lines.size()));
            return;
        }
        layer->select(lines, VectorLayer::SelectionMode::New);
        m_doc->notifySelectionChanged(layer.get());
        err = m_edit->mergeSelected();
    } else if (action == QLatin1String("merge_features")) {
        // The Overlap result names the other feature in its key: "<rule>|<layer>|<fid>|<other fid>".
        bool ok = false;
        const qint64 otherFid = f.key.section(QLatin1Char('|'), -1).toLongLong(&ok);
        const int other = ok ? layer->indexOfFid(otherFid) : -1;
        if (index < 0 || other < 0) {
            QMessageBox::information(this, title, tr("The other feature is no longer in %1. Run the rules again.").arg(layer->name));
            return;
        }
        layer->select({index, other}, VectorLayer::SelectionMode::New);
        m_doc->notifySelectionChanged(layer.get());
        err = m_edit->mergeSelected();
    } else if (action == QLatin1String("keep_overlap"))
        err = m_edit->keepOverlapIn(layer, index, f.wkt, title);
    else if (action == QLatin1String("merge_largest"))
        err = m_edit->mergeIntoLargestNeighbour(layer, f.wkt, title);
    else if (action == QLatin1String("extend") || action == QLatin1String("trim") || action == QLatin1String("snap"))
        err = index < 0 ? tr("This error is not on one feature.")
                        : m_edit->fixLineEnd(layer, index, f.wkt,
                                             action == QLatin1String("extend") ? EditSession::EndFix::Extend
                                             : action == QLatin1String("trim") ? EditSession::EndFix::Trim
                                                                               : EditSession::EndFix::Snap,
                                             reach, title);
    else if (action == QLatin1String("subtract"))
        err = m_edit->subtractFromFeature(layer, index, f.wkt, title);
    else if (action == QLatin1String("create_feature"))
        err = m_edit->createFeatureFromWkt(layer, f.wkt, title);
    else if (index < 0)
        err = tr("This error is not on one feature.");
    else if (action == QLatin1String("repair")) {
        int n = 0;
        err = m_edit->repairGeometry(&n);
    } else if (action == QLatin1String("explode"))
        err = m_edit->explodeSelected();
    else if (action == QLatin1String("planarize"))
        err = m_edit->planarizeSelected();
    else if (action == QLatin1String("delete"))
        m_edit->deleteSelected();
    if (!err.isEmpty()) {
        QMessageBox::information(this, title, err);
        return;
    }
    m_mapView->canvas()->refresh();
    statusBar()->showMessage(tr("%1: done. Undo with Ctrl+Z; Save writes it to the data. Run the rules again to check.").arg(title), 10000);
}

std::shared_ptr<VectorLayer> MainWindow::ensureEditable(const std::shared_ptr<VectorLayer> &layer)
{
    if (!layer || layer->isEditable())
        return layer;
    const int index = m_doc->layers().indexOf(layer);
    if (index < 0)
        return {};
    QVector<qint64> selected;
    for (int i : layer->selectedIndexes())
        selected << layer->fid(i);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QString err = m_edit->enableEditing(index);
    QApplication::restoreOverrideCursor();
    if (!err.isEmpty()) {
        QMessageBox::warning(this, tr("Edit"), err);
        return {};
    }
    auto now = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(index)); // a working copy replaces file layers
    syncAfterEnableEditing(now);
    if (now && now != layer && !selected.isEmpty()) {
        QVector<int> idx;
        for (qint64 f : selected)
            if (const int i = now->indexOfFid(f); i >= 0)
                idx << i;
        now->select(idx, VectorLayer::SelectionMode::New);
    }
    if (now && now != layer)
        applyDefaultSubtypeSymbology(now); // the working copy keeps the subtype colours
    m_create->setCurrentLayer(now);
    m_mapView->canvas()->refresh();
    return now;
}

// Modify Features ▸ Clip (Pro): a page in the Modify Features pane, with the clip area previewed.
void MainWindow::openClipTool()
{
    showDock(m_modifyDock);
    MapCanvas *canvas = m_mapView->canvas();
    m_clipPane->setUnitsPerMeter(1.0 / std::max(1e-12, canvas->metersPerUnit()));
    m_modify->showToolPage(tr("Clip"), Theme::icon("scissors"), m_clipPane);
    m_clipPane->reset(); // the current selection is the input (Pro: select the clip feature first)
    // Pro: the tool picks features on the map: Input Features first, then Target Features.
    canvas->setTool(MapCanvas::Tool::Select);
    canvas->setOverlay([this](QPainter &p, const QTransform &w2s) { m_clipPane->paintOverlay(p, w2s); });
    statusBar()->showMessage(tr("Clip: select the input feature(s), then open Target Features and select the feature(s) to clip."), 8000);
}

void MainWindow::runClipTool()
{
    const double buffer = m_clipPane->bufferMapUnits();
    const auto method = EditSession::ClipMethod(m_clipPane->method());
    // The target layers must be editable (database layers in place, files through a working copy,
    // which replaces the layer: the picked features are found again by layer name and ObjectID).
    for (const QString &name : m_clipPane->targetLayerNames())
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->name == name && !vl->isEditable()) {
                if (!ensureEditable(vl))
                    return;
                break;
            }
    QVector<EditSession::FeatureRef> targets;
    for (const EditSession::FeatureRef &t : m_clipPane->targets())
        if (t.layer->isEditable())
            targets << t;
    if (const QString err = m_edit->clipFeatures(buffer, method, targets, m_clipPane->inputs()); !err.isEmpty())
        statusBar()->showMessage(err, 8000);
    else
        statusBar()->showMessage(tr("Clipped (pending until Save; Ctrl+Z undoes)."), 6000);
    m_clipPane->refresh();
    m_mapView->canvas()->refresh();
}

bool MainWindow::ensureSelectionEditable()
{
    bool ok = true;
    const QList<MapLayerPtr> layers = m_doc->layers();
    for (const MapLayerPtr &l : layers)
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->selectedCount() && !vl->isEditable())
            ok = ensureEditable(vl) != nullptr && ok;
    return ok;
}

// Pro: while drawing, a construction toolbar floats at the bottom of the map — segment / trace /
// snapping on the left, then delete last vertex, Finish (F2) and Discard (Esc).
namespace {
class FloatingBar : public QFrame {
public:
    explicit FloatingBar(QWidget *map) : QFrame(map)
    {
        setObjectName("ConstructionToolbar");
        setFrameShape(QFrame::StyledPanel);
        setAutoFillBackground(true);
        map->installEventFilter(this);
    }
    void place()
    {
        adjustSize();
        QWidget *map = parentWidget();
        move((map->width() - width()) / 2, map->height() - height() - 14);
        raise();
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (o == parentWidget() && e->type() == QEvent::Resize)
            place();
        return QFrame::eventFilter(o, e);
    }
};
} // namespace

bool MainWindow::triggerCommand(const QString &id) { return m_commands->trigger(id); }

void MainWindow::selectFirstFeatures(const QString &layerName, int count)
{
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->name.compare(layerName, Qt::CaseInsensitive) == 0) {
            QVector<int> idx;
            for (int i = 0; i < std::min(count, vl->featureCount()); ++i)
                idx << i;
            vl->select(idx, VectorLayer::SelectionMode::New);
            m_doc->notifySelectionChanged(vl.get());
            if (!idx.isEmpty())
                m_mapView->canvas()->setExtent(vl->selectionExtent().adjusted(-vl->selectionExtent().width(), -vl->selectionExtent().height(),
                                                                              vl->selectionExtent().width(), vl->selectionExtent().height()));
        }
}

void MainWindow::demoBookmarks()
{
    m_loadingBookmarks = true;
    const QRectF e = m_mapView->canvas()->extent();
    const QString crs = m_doc->crs();
    const double sc = m_mapView->canvas()->scaleDenominator();
    auto part = [&](double fx, double fy, double fw) {
        const double w = e.width() * fw, h = e.height() * fw;
        return QRectF(e.left() + e.width() * fx, e.top() + e.height() * fy, w, h);
    };
    m_bookmarks->create(tr("Full extent"), "Map", m_project->name(), crs, e, sc, 0);
    m_bookmarks->create(tr("Main gate"), "Map", m_project->name(), crs, part(0.2, 0.3, 0.2), sc * 0.2, 0);
    m_bookmarks->create(tr("North parking"), "Map", m_project->name(), crs, part(0.5, 0.6, 0.15), sc * 0.15, 0);
    m_bookmarks->create(tr("Stadium bowl"), "Map 2", m_project->name(), crs, part(0.4, 0.4, 0.3), sc * 0.3, 0);
    Bookmark imp;
    imp.name = tr("Survey area (from Ahmed)");
    imp.mapName = "Map";
    imp.crs = crs;
    imp.extent = part(0.1, 0.1, 0.25);
    imp.scale = sc * 0.25;
    imp.created = imp.modified = QDateTime::currentDateTime();
    QString why;
    if (imp.isValid(&why))
        bookmarkio::importInto(*m_bookmarks, {{imp, bookmarkio::Conflict::ImportRenamed}}, "Map", m_project->name(), "survey.geobookmarks");
    m_loadingBookmarks = false;
    m_bookmarksPane->refresh();
}

QWidget *MainWindow::demoBookmarkDialog(const QString &kind)
{
    QDialog *dlg = nullptr;
    if (kind == QLatin1String("basemaps")) {
        auto *g = new BasemapGallery([this] { return currentBasemapId(); }, this);
        g->setWindowFlag(Qt::Window);
        g->setAttribute(Qt::WA_DeleteOnClose);
        g->resize(560, 520);
        g->show();
        return g;
    }
    if (kind == QLatin1String("environments")) {
        gp::Environment e;
        e.outputCoordinateSystem.clear(); // same as the input
        e.transferDomainDescriptions = true;
        dlg = new EnvironmentsDialog(e, tr("Environments"), this);
    } else if (kind == QLatin1String("export")) {
        QStringList pre;
        for (const Bookmark &b : m_bookmarks->forMap("Map").mid(0, 2))
            pre << b.id;
        dlg = new ExportBookmarksDialog(m_bookmarks->all(), pre, QDir::home().filePath("Documents/Stadium_bookmarks.geobookmarks"), this);
    } else {
        const QString f = QDir::temp().filePath("geox-demo.geobookmarks");
        QVector<Bookmark> items = m_bookmarks->forMap("Map");
        Bookmark extra = items.value(0);
        extra.name = tr("Pitch centre");
        extra.id.clear(); // a new id when read
        items << extra;
        bookmarkio::exportFile(f, items, QCoreApplication::applicationVersion());
        dlg = new ImportBookmarksDialog(bookmarkio::readFile(f), *m_bookmarks, {"Map", "Map 2"}, f, this);
    }
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
    return dlg;
}

void MainWindow::demoSketch()
{
    MapCanvas *c = m_mapView->canvas();
    const QRectF e = c->extent();
    const QPointF o = e.center();
    const double w = e.width() / 8, hgt = e.height() / 8;
    m_sketch->start(Sketch::Tool::Polygon);
    c->setTool(MapCanvas::Tool::Sketch);
    m_sketch->addVertex(o + QPointF(-w, -hgt));
    m_sketch->addVertex(o + QPointF(-w * 0.2, hgt));
    m_sketch->addVertex(o + QPointF(w, hgt * 0.6));
    m_sketch->setHover(o + QPointF(w * 0.8, -hgt * 0.8));
    c->update();
}

void MainWindow::buildConstructionToolbar()
{
    // Like Pro's construction toolbar: segment types, Trace, Snapping, Edit Vertices, then Finish /
    // Discard. Multi-colour icons (green start, red end vertex), GEOX surface colours, light and dark.
    MapCanvas *canvas = m_mapView->canvas();
    auto *bar = new FloatingBar(canvas);
    auto *shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(13, 27, 42, 50));
    bar->setGraphicsEffect(shadow);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 6, 8, 6);
    h->setSpacing(3);
    QList<QPair<QToolButton *, QString>> themed; // (button, construct icon) for theme changes
    auto makeButton = [bar, h, &themed](const QString &icon, const QString &tip) {
        auto *b = new QToolButton(bar);
        b->setIcon(Theme::constructIcon(icon));
        b->setIconSize(QSize(26, 26));
        b->setFixedHeight(38);
        b->setMinimumWidth(38);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        h->addWidget(b);
        themed.append({b, icon});
        return b;
    };
    auto sep = [bar, h] {
        auto *line = new QFrame(bar);
        line->setObjectName(QStringLiteral("BarSep"));
        line->setFixedSize(1, 26);
        h->addSpacing(4);
        h->addWidget(line);
        h->addSpacing(4);
    };
    // A button bound to a registered command (state, check and menu follow the command).
    auto commandButton = [&](const char *id, const QString &icon) {
        QAction *a = m_commands->action(id);
        QToolButton *b = makeButton(icon, a->toolTip());
        b->setCheckable(a->isCheckable());
        b->setChecked(a->isChecked());
        b->setEnabled(a->isEnabled());
        if (a->menu()) {
            b->setMenu(a->menu());
            b->setPopupMode(QToolButton::MenuButtonPopup);
            b->setMinimumWidth(50);
        }
        connect(b, &QToolButton::clicked, a, [a, b] {
            a->trigger();
            b->setChecked(a->isChecked());
        });
        connect(a, &QAction::changed, b, [a, b] {
            b->setEnabled(a->isEnabled());
            b->setChecked(a->isChecked());
            b->setToolTip(a->toolTip());
        });
        return b;
    };
    // The active tool's name (Create, Reshape, Split, ...), like the tool title in Pro's toolbar.
    auto *chip = new QLabel(bar);
    chip->setObjectName(QStringLiteral("ToolChip"));
    h->addWidget(chip);
    m_toolChip = chip;
    // Segment types (Pro): Line, Right Angle, Arc — one is always on.
    {
        auto *group = new QButtonGroup(bar);
        group->setExclusive(true);
        auto seg = [&](const QString &icon, const QString &tip, MapCanvas::Segment sgm) {
            QToolButton *b = makeButton(icon, tip);
            b->setCheckable(true);
            b->setChecked(sgm == MapCanvas::Segment::Line);
            group->addButton(b);
            connect(b, &QToolButton::clicked, this, [this, sgm] { m_mapView->canvas()->setSegment(sgm); });
        };
        seg(QStringLiteral("seg-line"), tr("Line: straight segment between vertices"), MapCanvas::Segment::Line);
        seg(QStringLiteral("seg-right-angle"), tr("Right Angle: segment perpendicular to the previous one"), MapCanvas::Segment::RightAngle);
        seg(QStringLiteral("seg-arc"), tr("Arc Segment: click a point on the arc, then its end"), MapCanvas::Segment::Arc);
        seg(QStringLiteral("seg-arc-end"), tr("Endpoint Arc Segment: click the end point, then a point that bends the arc"),
            MapCanvas::Segment::EndpointArc);
        seg(QStringLiteral("seg-arc-tangent"), tr("Tangent Curve Segment: an arc tangent to the previous segment; click its end"),
            MapCanvas::Segment::TangentArc);
    }
    commandButton("edit.trace", QStringLiteral("trace"));
    sep();
    commandButton("edit.snapping", QStringLiteral("snapping"));
    commandButton("edit.vertices", QStringLiteral("edit-vertices"));
    QToolButton *del = makeButton(QStringLiteral("delete-vertex"), tr("Delete last vertex (Backspace)"));
    connect(del, &QToolButton::clicked, this, [this] {
        m_sketch->removeLastVertex();
        m_mapView->canvas()->update();
    });
    sep();
    // Finish with Pro's options: Finish Part (F4), Square and Finish (F3).
    QToolButton *finish = makeButton(QStringLiteral("finish"), tr("Finish (F2)"));
    finish->setMinimumWidth(50);
    auto *finishMenu = new QMenu(finish);
    finishMenu->addAction(Theme::constructIcon(QStringLiteral("finish")), tr("Finish\tF2"), this, [this] { m_sketch->finish(); });
    finishMenu->addAction(tr("Finish Part\tF4"), this, [this] {
        m_sketch->finishPart();
        m_mapView->canvas()->update();
    });
    finishMenu->addAction(tr("Square and Finish\tF3"), this, [this] {
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_F3, Qt::NoModifier);
        QCoreApplication::sendEvent(m_mapView->canvas(), &ev);
    });
    finish->setMenu(finishMenu);
    finish->setPopupMode(QToolButton::MenuButtonPopup);
    connect(finish, &QToolButton::clicked, this, [this] { m_sketch->finish(); });
    QToolButton *discard = makeButton(QStringLiteral("discard"), tr("Discard (Esc)"));
    connect(discard, &QToolButton::clicked, this, [this] {
        m_sketch->cancel();
        m_mapView->canvas()->update();
    });
    m_constructButtons = themed;
    bar->hide();
    auto update = [this, bar, canvas] {
        const bool on = m_sketch->isActive() && canvas->tool() == MapCanvas::Tool::Sketch;
        static const QHash<int, QString> names{
            {int(SketchPurpose::Create), tr("Create")},        {int(SketchPurpose::Split), tr("Split")},
            {int(SketchPurpose::Reshape), tr("Reshape")},      {int(SketchPurpose::MeasureDistance), tr("Measure")},
            {int(SketchPurpose::MeasureArea), tr("Measure Area")}, {int(SketchPurpose::ReplaceGeometry), tr("Replace Geometry")},
            {int(SketchPurpose::Continue), tr("Continue")},    {int(SketchPurpose::Clip), tr("Clip")},
            {int(SketchPurpose::Mirror), tr("Mirror")},        {int(SketchPurpose::Geodetic), tr("Geodetic")}};
        m_toolChip->setText(names.value(int(m_sketchPurpose), tr("Sketch")));
        if (on && !bar->isVisible()) {
            bar->place();
            bar->show();
        } else if (!on && bar->isVisible()) {
            bar->hide();
        }
    };
    connect(m_sketch, &Sketch::changed, this, update);
    connect(m_sketch, &Sketch::changed, m_commands, &CommandRegistry::refreshStates); // Undo / Redo follow the sketch
    connect(m_sketch, &Sketch::finished, this, [update] { QTimer::singleShot(0, update); });
    connect(m_sketch, &Sketch::cancelled, this, [update] { QTimer::singleShot(0, update); });
    connect(canvas, &MapCanvas::toolChanged, this, update);
    buildVertexToolbar();
    buildTransformToolbar();
}

// Move / Rotate toolbar (Pro: the Move tool's toolbar): switch Move / Rotate, Scale, Rotate By Angle,
// Undo, Done. Move: drag the selection where you want it. Rotate: drag around the circle.
void MainWindow::buildTransformToolbar()
{
    MapCanvas *canvas = m_mapView->canvas();
    auto *bar = new FloatingBar(canvas);
    auto *shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(13, 27, 42, 50));
    bar->setGraphicsEffect(shadow);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 6, 8, 6);
    h->setSpacing(3);
    auto *chip = new QLabel(bar);
    chip->setObjectName(QStringLiteral("ToolChip"));
    h->addWidget(chip);
    auto makeButton = [this, bar, h](const QString &icon, const QString &tip) {
        auto *b = new QToolButton(bar);
        b->setIcon(Theme::constructIcon(icon));
        b->setIconSize(QSize(26, 26));
        b->setFixedSize(38, 38);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        h->addWidget(b);
        m_constructButtons.append({b, icon});
        return b;
    };
    auto sep = [bar, h] {
        auto *line = new QFrame(bar);
        line->setObjectName(QStringLiteral("BarSep"));
        line->setFixedSize(1, 26);
        h->addSpacing(4);
        h->addWidget(line);
        h->addSpacing(4);
    };
    QToolButton *moveB = makeButton(QStringLiteral("c-move"), tr("Move: drag the selected features to their new place"));
    QToolButton *rotB = makeButton(QStringLiteral("c-rotate"), tr("Rotate: drag around the circle (Shift: 15° steps)"));
    moveB->setCheckable(true);
    rotB->setCheckable(true);
    auto *modes = new QButtonGroup(bar);
    modes->addButton(moveB);
    modes->addButton(rotB);
    connect(moveB, &QToolButton::clicked, this, [this] { m_commands->trigger(QStringLiteral("edit.move")); });
    connect(rotB, &QToolButton::clicked, this, [this] { m_commands->trigger(QStringLiteral("edit.rotate")); });
    sep();
    connect(makeButton(QStringLiteral("c-scale"), tr("Scale: by a factor you type")), &QToolButton::clicked, this,
            [this] { m_commands->trigger(QStringLiteral("edit.scale")); });
    connect(makeButton(QStringLiteral("c-goto-xy"), tr("Rotate By Angle: type the angle")), &QToolButton::clicked, this,
            [this] { m_commands->trigger(QStringLiteral("edit.rotate_by")); });
    connect(makeButton(QStringLiteral("c-undo"), tr("Undo (Ctrl+Z)")), &QToolButton::clicked, this, [this] { m_undo->undo(); });
    sep();
    connect(makeButton(QStringLiteral("finish"), tr("Done: back to Explore")), &QToolButton::clicked, this,
            [this] { m_commands->trigger(QStringLiteral("map.explore")); });
    bar->hide();
    auto update = [this, bar, canvas, chip, moveB, rotB] {
        const auto t = canvas->tool();
        const bool on = t == MapCanvas::Tool::MoveFeatures || t == MapCanvas::Tool::RotateFeatures;
        if (on) {
            const bool rot = t == MapCanvas::Tool::RotateFeatures;
            chip->setText(rot ? tr("Rotate") : tr("Move"));
            (rot ? rotB : moveB)->setChecked(true);
            if (!bar->isVisible()) {
                bar->place();
                bar->show();
                Motion::fadeIn(bar, Motion::kFast);
            } else {
                bar->place();
            }
        } else if (bar->isVisible()) {
            bar->hide();
        }
    };
    connect(canvas, &MapCanvas::toolChanged, this, update);
}

// Pro's Edit Vertices toolbar: Select / Add Vertex / Delete Vertex, Map Topology, Finish, Discard.
void MainWindow::buildVertexToolbar()
{
    MapCanvas *canvas = m_mapView->canvas();
    auto *bar = new FloatingBar(canvas);
    auto *shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(13, 27, 42, 50));
    bar->setGraphicsEffect(shadow);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(8, 6, 8, 6);
    h->setSpacing(3);
    auto *chip = new QLabel(tr("Edit Vertices"), bar);
    chip->setObjectName(QStringLiteral("ToolChip"));
    h->addWidget(chip);
    auto makeButton = [this, bar, h](const QString &icon, const QString &tip) {
        auto *b = new QToolButton(bar);
        b->setIcon(Theme::constructIcon(icon));
        b->setIconSize(QSize(26, 26));
        b->setFixedSize(38, 38);
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        h->addWidget(b);
        m_constructButtons.append({b, icon});
        return b;
    };
    auto sep = [bar, h] {
        auto *line = new QFrame(bar);
        line->setObjectName(QStringLiteral("BarSep"));
        line->setFixedSize(1, 26);
        h->addSpacing(4);
        h->addWidget(line);
        h->addSpacing(4);
    };
    auto *modes = new QButtonGroup(bar);
    auto mode = [&](const QString &icon, const QString &tip, VertexEditor::Mode m) {
        QToolButton *b = makeButton(icon, tip);
        b->setCheckable(true);
        b->setChecked(m == VertexEditor::Mode::Select);
        modes->addButton(b);
        connect(b, &QToolButton::clicked, this, [this, m] { m_vertexEditor->setMode(m); });
    };
    mode(QStringLiteral("vertex-select"), tr("Select: drag vertices or edges (Ctrl+click adds, right-click deletes)"), VertexEditor::Mode::Select);
    mode(QStringLiteral("vertex-add"), tr("Add Vertex: click an edge to insert a vertex"), VertexEditor::Mode::Add);
    mode(QStringLiteral("vertex-delete"), tr("Delete Vertex: click a vertex to remove it"), VertexEditor::Mode::Delete);
    sep();
    QAction *topo = m_commands->action("edit.map_topology");
    QToolButton *tb = makeButton(QStringLiteral("topology"), topo ? topo->toolTip() : tr("Map Topology"));
    if (topo) {
        tb->setCheckable(true);
        tb->setChecked(topo->isChecked());
        connect(tb, &QToolButton::clicked, topo, [topo, tb] {
            topo->trigger();
            tb->setChecked(topo->isChecked());
        });
        connect(topo, &QAction::changed, tb, [topo, tb] { tb->setChecked(topo->isChecked()); });
    }
    QAction *snap = m_commands->action("edit.snapping");
    QToolButton *sb = makeButton(QStringLiteral("snapping"), snap->toolTip());
    sb->setCheckable(snap->isCheckable());
    sb->setChecked(snap->isChecked());
    if (snap->menu()) {
        sb->setMenu(snap->menu());
        sb->setPopupMode(QToolButton::MenuButtonPopup);
        sb->setFixedSize(50, 38);
    }
    connect(sb, &QToolButton::clicked, snap, [snap, sb] {
        snap->trigger();
        sb->setChecked(snap->isChecked());
    });
    sep();
    connect(makeButton(QStringLiteral("finish"), tr("Finish (F2): keep the changes")), &QToolButton::clicked, this, [this] {
        m_vertexEditor->finish();
        m_mapView->canvas()->update();
    });
    connect(makeButton(QStringLiteral("discard"), tr("Discard (Esc): undo the changes to this feature")), &QToolButton::clicked, this, [this] {
        m_vertexEditor->cancel();
        m_mapView->canvas()->update();
    });
    bar->hide();
    auto update = [this, bar, canvas, modes] {
        const bool on = canvas->tool() == MapCanvas::Tool::Vertices;
        if (on && !bar->isVisible()) {
            m_vertexEditor->setMode(VertexEditor::Mode::Select);
            if (auto *first = modes->buttons().value(0))
                first->setChecked(true);
            bar->place();
            bar->show();
            Motion::fadeIn(bar, Motion::kFast);
        } else if (!on && bar->isVisible()) {
            bar->hide();
        }
    };
    connect(canvas, &MapCanvas::toolChanged, this, update);
}

// Snapping settings (Pro: Snapping ▸ Snapping Settings): agents, tolerance in pixels or map units,
// and the priority order between agents. Per-layer snapping is in Contents ▸ List By Snapping.
void MainWindow::snappingSettings()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Snapping Settings"));
    auto *v = new QVBoxLayout(&dlg);
    auto *enabled = new QCheckBox(tr("Snapping on (hold Space to suspend while drawing)"), &dlg);
    enabled->setChecked(m_snap->isEnabled());
    v->addWidget(enabled);
    auto *f = new QFormLayout;
    auto *px = new QSpinBox(&dlg);
    px->setRange(1, 50);
    px->setSuffix(tr(" pixels"));
    px->setValue(m_snap->tolerancePixels());
    auto *useMap = new QCheckBox(tr("Use a map-unit tolerance instead"), &dlg);
    auto *mapTol = new QDoubleSpinBox(&dlg);
    mapTol->setRange(0.0001, 1e6);
    mapTol->setDecimals(4);
    mapTol->setValue(m_snap->toleranceMapUnits() > 0 ? m_snap->toleranceMapUnits() : 0.5);
    useMap->setChecked(m_snap->toleranceMapUnits() > 0);
    mapTol->setEnabled(useMap->isChecked());
    connect(useMap, &QCheckBox::toggled, mapTol, &QWidget::setEnabled);
    f->addRow(tr("Tolerance"), px);
    f->addRow(useMap);
    f->addRow(tr("Map units (%1)").arg(crs::displayName(m_doc->crs()).section(QLatin1Char('('), 0, 0).trimmed()), mapTol);
    v->addLayout(f);
    v->addWidget(new QLabel(tr("Agents and priority (drag to reorder; the first agent within tolerance wins):"), &dlg));
    auto *list = new QListWidget(&dlg);
    list->setDragDropMode(QAbstractItemView::InternalMove);
    for (SnapEngine::Mode m : m_snap->priority()) {
        auto *it = new QListWidgetItem(SnapEngine::modeName(m), list);
        it->setData(Qt::UserRole, unsigned(m));
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
        it->setCheckState(m_snap->hasMode(m) ? Qt::Checked : Qt::Unchecked);
    }
    v->addWidget(list, 1);
    auto *note = new QLabel(tr("Perpendicular and Parallel are measured from the last vertex you placed. "
                               "Turn snapping to a layer on or off in Contents ▸ List By Snapping."), &dlg);
    note->setWordWrap(true);
    note->setObjectName("PaneHint");
    v->addWidget(note);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(bb);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QList<SnapEngine::Mode> order;
    unsigned modes = 0;
    for (int i = 0; i < list->count(); ++i) {
        const auto m = SnapEngine::Mode(list->item(i)->data(Qt::UserRole).toUInt());
        order << m;
        if (list->item(i)->checkState() == Qt::Checked)
            modes |= m;
    }
    m_snap->setPriority(order);
    m_snap->setModes(modes);
    m_snap->setTolerancePixels(px->value());
    m_snap->setToleranceMapUnits(useMap->isChecked() ? mapTol->value() : 0.0);
    m_snap->setEnabled(enabled->isChecked());
    m_snap->saveSettings();
    m_commands->refreshStates();
}

// A database layer needs its connection's password for GDAL: the saved one, or ask for it (kept in
// memory only, like Pro's "Save user/password" unchecked).
bool MainWindow::ensureDatabasePassword(const QString &source)
{
    if (gdal::hasPassword(source))
        return true;
    registerSavedDatabasePasswords();
    if (gdal::hasPassword(source))
        return true;
    for (const PgConnectionInfo &c : dbconnections::load()) {
        const QString prefix = dbconnections::sourcePrefix(c);
        if (!source.startsWith(prefix))
            continue;
        bool ok = false;
        const QString pw = QInputDialog::getText(this, tr("Database Password"),
                                                 tr("Password for %1 on %2 (database %3):").arg(c.user, c.host, c.database),
                                                 QLineEdit::Password, {}, &ok);
        if (!ok)
            return false;
        QString err;
        if (!PgConnection::open(c, pw, &err)) {
            QMessageBox::warning(this, tr("Database Password"), tr("Cannot connect to %1: %2").arg(c.name, err));
            return false;
        }
        gdal::registerPassword(prefix, pw); // memory only
        return true;
    }
    return true; // not a saved connection: GDAL tries as it is
}

void MainWindow::registerSavedDatabasePasswords()
{
    // Projects store database layers without passwords; give GDAL the saved ones (memory only).
    for (const PgConnectionInfo &c : dbconnections::load()) {
        QString user, password;
        if (credentials::load(c.name, &user, &password))
            gdal::registerPassword(dbconnections::sourcePrefix(c), password);
    }
}

void MainWindow::startEnterpriseListener(const QString &connectionName)
{
    PgConnectionInfo info;
    for (const PgConnectionInfo &c : dbconnections::load())
        if (c.name == connectionName)
            info = c;
    if (info.name.isEmpty())
        return;
    if (!m_listener) {
        m_listener = new EditListener(this);
        connect(m_listener, &EditListener::edited, this,
                [this](const QString &schema, const QString &table, const QString &, const QString &op,
                       const QString &user) { onEnterpriseEdit(schema, table, user, op); });
        connect(m_listener, &EditListener::connectionLost, this, [this](const QString &err) {
            m_dbState->setText(tr("Database: connection lost"));
            m_dbState->setToolTip(err);
            statusBar()->showMessage(tr("Lost the live connection to the database: %1").arg(err), 8000);
        });
    }
    QString user, password, err;
    credentials::load(info.name, &user, &password);
    if (!m_listener->start(info, password, &err)) {
        m_dbState->setText(tr("Database: not connected"));
        m_dbState->setToolTip(err);
        return;
    }
    gdal::registerPassword(dbconnections::sourcePrefix(info), password); // memory only
    m_dbState->setText(tr("● Live: %1@%2").arg(info.user, info.host));
    m_dbState->setToolTip(tr("Connected to %1 (%2). Edits by other users appear on the map as soon as they save.")
                              .arg(info.database, info.name));
}

void MainWindow::onEnterpriseEdit(const QString &schema, const QString &table, const QString &user, const QString &op)
{
    const QString key = schema + QLatin1Char('.') + table;
    const QString me = m_listener ? m_listener->info().user : QString();
    if (!user.isEmpty() && user != me) {
        const QString verb = op == QLatin1String("INSERT") ? tr("added a feature to")
                             : op == QLatin1String("DELETE") ? tr("deleted a feature from")
                                                             : tr("edited");
        m_dbState->setText(tr("● Live: %1 %2 %3").arg(user, verb, table));
        statusBar()->showMessage(tr("%1 %2 %3").arg(user, verb, key), 6000);
    }
    if (m_pendingRefresh.contains(key))
        return;
    m_pendingRefresh << key;
    // Debounce: one refresh for a burst of edits (e.g. a save of many features).
    QTimer::singleShot(400, this, [this, key] {
        m_pendingRefresh.removeAll(key);
        refreshEnterpriseLayers(key);
    });
}

void MainWindow::refreshEnterpriseLayers(const QString &schemaTable)
{
    const QString suffix = QStringLiteral(" tables=") + schemaTable;
    bool changed = false;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->source.startsWith(QLatin1String("PG:")) || !vl->source.endsWith(suffix))
            continue;
        if (vl->isEditable() && m_edit->hasEdits()) {
            // Never pull other users' rows under our unsaved edits; catch up after Save / Discard.
            if (!m_heldRefresh.contains(schemaTable))
                m_heldRefresh << schemaTable;
            continue;
        }
        std::atomic_bool cancel{false};
        VectorLayer::LoadResult r = VectorLayer::load(vl->source, vl->subLayer, m_doc->crs(), cancel);
        if (!r.layer)
            continue;
        vl->replaceFeaturesFrom(*r.layer);
        m_edit->refreshRevisions(vl.get());
        changed = true;
    }
    if (changed)
        m_mapView->canvas()->refresh();
}

// ---------------------------------------------------------------------------
// Esri enterprise geodatabases: other users' saves (ArcGIS Pro, other GEOX)
// ---------------------------------------------------------------------------
// The layer is re-read from the database: first the conflict baseline, then the features, so
// what is drawn is never older than the baseline. While there are unsaved edits nothing is
// replaced (the next Save re-reads it).
void MainWindow::reloadFromDatabase(const std::shared_ptr<VectorLayer> &vl, bool wait, bool rebase)
{
    if (!vl || !vl->source.startsWith(QLatin1String("PG:")) || m_reloading.contains(vl.get()))
        return;
    struct Fresh {
        EditSession::EsriBaseline base;
        VectorLayer::LoadResult load;
        QString token;
    };
    const auto reader = rebase ? m_edit->esriBaselineReader(vl.get()) : std::function<EditSession::EsriBaseline()>();
    const QString source = vl->source, sub = vl->subLayer, crs = m_doc->crs();
    auto job = [reader, source, sub, crs] {
        auto f = std::make_shared<Fresh>();
        f->token = EditSession::esriChangeToken(source); // before the read: a later save is seen next time
        if (reader)
            f->base = reader();
        std::atomic_bool cancel{false};
        f->load = VectorLayer::load(source, sub, crs, cancel);
        return f;
    };
    std::weak_ptr<VectorLayer> weak = vl;
    const VectorLayer *raw = vl.get();
    auto apply = [this, weak, raw, rebase](const std::shared_ptr<Fresh> &f) {
        m_reloading.remove(raw);
        auto layer = weak.lock();
        if (!layer)
            return;
        if (!f->load.layer || m_doc->layers().indexOf(layer) < 0)
            return;
        if (layer->isEditable() && m_edit->hasEdits())
            return; // never under unsaved edits; Save / Discard re-reads it
        if (rebase && m_edit->isEsriEditing(layer.get())) {
            if (!f->base.ok)
                return; // keep the old baseline and the old features together
            m_edit->setEsriBaseline(layer.get(), f->base);
        }
        layer->replaceFeaturesFrom(*f->load.layer);
        m_edit->refreshRevisions(layer.get());
        refreshClassesAndLabels(layer);
        if (!f->token.isEmpty())
            m_syncTokens.insert(layer.get(), f->token);
        m_mapView->canvas()->refresh();
        m_doc->notifySelectionChanged(nullptr);
    };
    m_reloading.insert(vl.get());
    if (wait) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        auto f = job();
        QApplication::restoreOverrideCursor();
        apply(f);
        return;
    }
    QPointer<MainWindow> self(this);
    QThread *t = QThread::create([self, job, apply] {
        auto f = job();
        QMetaObject::invokeMethod(qApp, [self, apply, f] {
            if (self)
                apply(f);
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void MainWindow::refreshFromDatabase(bool userAsked)
{
    int n = 0, held = 0;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->source.startsWith(QLatin1String("PG:")))
            continue;
        if (vl->isEditable() && m_edit->hasEdits()) {
            ++held;
            continue;
        }
        reloadFromDatabase(vl, false);
        ++n;
    }
    m_mapView->canvas()->refresh();
    if (userAsked && n + held > 0)
        statusBar()->showMessage(held ? tr("Refreshing %n database layer(s); edited layers refresh after Save or Discard.", nullptr, n)
                                      : tr("Refreshing %n database layer(s) from the database...", nullptr, n),
                                 6000);
}

// Every few seconds (off the UI thread, read-only): has anyone saved into a drawn Esri layer?
void MainWindow::pollDatabaseChanges()
{
    if (m_polling)
        return;
    QVector<std::weak_ptr<VectorLayer>> layers;
    QStringList sources;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->source.startsWith(QLatin1String("PG:")) && vl->drawn()) {
            layers << vl;
            sources << vl->source;
        }
    if (layers.isEmpty())
        return;
    m_polling = true;
    QPointer<MainWindow> self(this);
    QThread *t = QThread::create([self, layers, sources] {
        QHash<QString, QString> tokens; // one query per table, even when it is in the map twice
        for (const QString &s : sources)
            if (!tokens.contains(s))
                tokens.insert(s, EditSession::esriChangeToken(s));
        QMetaObject::invokeMethod(qApp, [self, layers, tokens] {
            if (!self)
                return;
            self->m_polling = false;
            for (const auto &w : layers) {
                auto vl = w.lock();
                if (!vl)
                    continue;
                const QString now = tokens.value(vl->source);
                if (now.isEmpty())
                    continue;
                const auto it = self->m_syncTokens.constFind(vl.get());
                if (it == self->m_syncTokens.cend()) {
                    self->m_syncTokens.insert(vl.get(), now); // first look: nothing to compare yet
                    continue;
                }
                if (*it == now || (vl->isEditable() && self->m_edit->hasEdits()))
                    continue;
                self->statusBar()->showMessage(tr("%1 was changed in the database by another user; refreshing.").arg(vl->name), 5000);
                self->reloadFromDatabase(vl, false);
            }
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

// Editing starts on what the database holds NOW (the layer may have been opened long ago).
void MainWindow::syncAfterEnableEditing(const std::shared_ptr<VectorLayer> &vl)
{
    if (vl && m_edit->isEsriEditing(vl.get()) && !m_edit->hasEdits())
        reloadFromDatabase(vl, true, false); // the baseline was just read: older than what is drawn = safe
}

bool MainWindow::waitForDatabaseSync(int ms)
{
    QElapsedTimer t;
    t.start();
    while ((!m_reloading.isEmpty() || m_polling) && t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return m_reloading.isEmpty() && !m_polling;
}

void MainWindow::importToDatabase(const QString &connectionName)
{
    const QList<PgConnectionInfo> conns = dbconnections::load();
    if (conns.isEmpty()) {
        QMessageBox::information(this, tr("Import"),
                                 tr("There is no database connection yet. Use Insert ▸ Create Enterprise (administrator) "
                                    "or Insert ▸ Add Database ▸ New Connection first."));
        return;
    }
    QString name = connectionName;
    if (name.isEmpty()) {
        QStringList names;
        for (const PgConnectionInfo &c : conns)
            names << c.name;
        bool ok = false;
        name = names.size() == 1 ? names.first()
                                 : QInputDialog::getItem(this, tr("Import"), tr("Into database connection"), names, 0, false, &ok);
        if (names.size() > 1 && !ok)
            return;
    }
    PgConnectionInfo info;
    for (const PgConnectionInfo &c : conns)
        if (c.name == name)
            info = c;

    QMessageBox pick(QMessageBox::Question, tr("Import"), tr("What do you want to import into %1?").arg(info.database),
                     QMessageBox::Cancel, this);
    QPushButton *gdbBtn = pick.addButton(tr("File Geodatabase (.gdb)..."), QMessageBox::AcceptRole);
    QPushButton *fileBtn = pick.addButton(tr("Shapefile / GeoPackage / other file..."), QMessageBox::AcceptRole);
    pick.exec();
    QSettings s = settings();
    const QString startDir = s.value("data/lastDir").toString();
    QString path;
    if (pick.clickedButton() == gdbBtn)
        path = QFileDialog::getExistingDirectory(this, tr("Choose the .gdb folder"), startDir);
    else if (pick.clickedButton() == fileBtn)
        path = QFileDialog::getOpenFileName(this, tr("Choose a dataset"), startDir,
                                            tr("GIS data (*.shp *.gpkg *.geojson *.json *.kml *.gml *.tab *.dxf *.sqlite);;All files (*)"));
    if (path.isEmpty())
        return;
    s.setValue("data/lastDir", QFileInfo(path).absolutePath());

    QApplication::setOverrideCursor(Qt::WaitCursor);
    statusBar()->showMessage(tr("Importing %1 into %2...").arg(QFileInfo(path).fileName(), info.database));
    bool ok = false;
    const QStringList log = dbconnections::importDataset(info, path, &ok);
    QApplication::restoreOverrideCursor();
    statusBar()->clearMessage();
    m_catalog->refreshIcons();
    showDock(m_catalogDock);
    QMessageBox box(ok ? QMessageBox::Information : QMessageBox::Warning, tr("Import"), log.join('\n'), QMessageBox::Ok, this);
    box.exec();
}

bool MainWindow::applyProSymbol(const QString &layerName, const QString &symbolName)
{
    const QVector<styles::StyleItem> items = styles::readStyle(styles::proSystemStyle());
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->name.compare(layerName, Qt::CaseInsensitive) != 0)
            continue;
        const cim::Kind want = vl->geometryKind() == VectorLayer::GeometryKind::Point  ? cim::Kind::Point
                               : vl->geometryKind() == VectorLayer::GeometryKind::Line ? cim::Kind::Line
                                                                                         : cim::Kind::Polygon;
        for (const styles::StyleItem &it : items)
            if (it.kind == want && it.name.compare(symbolName, Qt::CaseInsensitive) == 0) {
                VectorLayer::Symbol s = vl->symbol();
                s.cim = QJsonDocument::fromJson(it.json).object();
                vl->setSymbol(s);
                if (vl->renderer() != VectorLayer::Renderer::SingleSymbol)
                    for (int c = 0; c < vl->classes().size(); ++c) {
                        auto k = vl->classes()[c];
                        k.cim = s.cim;
                        vl->setClassStyle(c, k);
                    }
                m_doc->notifyAppearanceChanged();
                return true;
            }
    }
    return false;
}

// Symbology saved with the project: apply it, put each feature in its class, and rebuild labels.
void MainWindow::restoreLayerStyle(const std::shared_ptr<VectorLayer> &vl, const QJsonObject &style)
{
    vl->applyStyleJson(style);
    refreshClassesAndLabels(vl);
}

// Puts each feature in its symbol class and rebuilds the label texts (after a load or reload).
void MainWindow::refreshClassesAndLabels(const std::shared_ptr<VectorLayer> &vl)
{
    const bool classed =vl->renderer() != VectorLayer::Renderer::SingleSymbol && !vl->rendererField().isEmpty();
    const VectorLayer::LabelStyle ls = vl->labelStyle();
    if (!classed && !(ls.enabled && !ls.field.isEmpty()))
        return;
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src)
        return;
    QVector<qint64> fids(vl->featureCount());
    for (int i = 0; i < fids.size(); ++i)
        fids[i] = vl->fid(i);
    if (classed)
        vl->reclassify(src->column(vl->rendererField(), fids));
    if (ls.enabled && !ls.field.isEmpty()) {
        const QVector<QVariant> values = src->column(ls.field, fids);
        QVector<QString> texts(values.size());
        for (int i = 0; i < values.size(); ++i)
            texts[i] = values[i].isNull() ? QString() : values[i].toString();
        vl->setLabels(ls, texts);
    }
}

void MainWindow::reloadDataLayers(const QJsonArray &refs, bool restoringProject)
{
    // Loads finish in any order, so collect them and add them together,
    // keeping the saved drawing order (index 0 = top).
    if (refs.isEmpty())
        return;
    auto loaded = std::make_shared<QVector<MapLayerPtr>>(refs.size());
    auto remaining = std::make_shared<int>(refs.size());
    auto errors = std::make_shared<QStringList>();
    for (int i = 0; i < refs.size(); ++i) {
        const QJsonObject o = refs[i].toObject();
        DatasetItem item;
        item.kind = o.value("kind").toString() == QLatin1String("raster") ? DatasetItem::Kind::Raster
                                                                         : DatasetItem::Kind::Vector;
        item.source = o.value("source").toString();
        item.layerName = o.value("layer").toString();
        const bool visible = o.value("visible").toBool(true);
        const bool selectable = o.value("selectable").toBool(true), snappable = o.value("snappable").toBool(true);
        const QString group = o.value("group").toString();
        const bool groupVisible = o.value("groupVisible").toBool(true);
        const QJsonObject style = o.value("style").toObject();
        const QString savedName = o.value("name").toString();
        loadItem(item, [this, i, visible, selectable, snappable, group, groupVisible, loaded, remaining, errors, restoringProject, style, savedName](MapLayerPtr layer,
                                                                                      const QString &err) {
            if (layer) {
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(layer); vl && !style.isEmpty())
                    restoreLayerStyle(vl, style);
                if (!savedName.isEmpty())
                    layer->name = savedName;
                layer->visible = visible;
                layer->selectable = selectable; // List By Selection / Snapping survive reloads
                layer->snappable = snappable;
                layer->group = group;
                layer->groupVisible = groupVisible;
                (*loaded)[i] = layer;
            } else {
                errors->append(err);
            }
            if (--(*remaining) > 0)
                return;
            m_restoring = restoringProject;
            for (auto it = loaded->crbegin(); it != loaded->crend(); ++it)
                if (*it)
                    m_doc->addLayer(*it);
            m_restoring = false;
            if (!errors->isEmpty())
                QMessageBox::warning(this, tr("Layers"),
                                     tr("Some layers could not be opened:\n\n%1").arg(errors->join("\n")));
        });
    }
}

// ---------------------------------------------------------------------------
// Data: Add Data, drag & drop, loading
// ---------------------------------------------------------------------------
void MainWindow::addData()
{
    QSettings s = settings();
    const QString dir = s.value("data/lastDir", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
                            .toString();
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add Data"), dir, gdal::openFileFilter());
    if (files.isEmpty())
        return;
    s.setValue("data/lastDir", QFileInfo(files.first()).absolutePath());
    addPaths(files);
}

void MainWindow::addGeodatabase()
{
    QSettings s = settings();
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Add File Geodatabase (choose the .gdb folder)"),
        s.value("data/lastDir", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString());
    if (dir.isEmpty())
        return;
    s.setValue("data/lastDir", QFileInfo(dir).absolutePath());
    addPaths({dir});
}

void MainWindow::addPaths(const QStringList &paths, bool promptForLayers, const QStringList &onlyLayers)
{
    QStringList seen;
    QStringList errors;
    for (const QString &raw : paths) {
        if (raw.endsWith(QLatin1String(".geobookmarks"), Qt::CaseInsensitive)) { // shared bookmarks: import them
            showDock(m_bookmarksDock);
            m_bookmarksPane->importBookmarks(raw);
            continue;
        }
        const QString path = gdal::normalizeDatasetPath(raw);
        if (seen.contains(path, Qt::CaseInsensitive))
            continue; // several files picked inside the same .gdb
        seen << path;
        if (path.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive) && !ensureDatabasePassword(path))
            continue;

        const DatasetContents contents = inspectDataset(path);
        if (!contents.error.isEmpty()) {
            errors << contents.error;
            continue;
        }
        QList<DatasetItem> chosen = contents.items;
        if (!onlyLayers.isEmpty()) {
            chosen.clear();
            for (const DatasetItem &it : contents.items)
                if (onlyLayers.contains(it.layerName, Qt::CaseInsensitive))
                    chosen << it;
        } else if (contents.items.size() > 1 && promptForLayers) {
            LayerPickerDialog picker(contents, this);
            if (picker.exec() != QDialog::Accepted)
                continue;
            chosen = picker.selectedItems();
        }
        // Like Pro ("Use spatial reference of the first operational layer"): a map without data takes
        // the coordinate system of the first layer added. Basemaps are not operational layers, so a
        // map that only has a basemap still adopts it, and the basemap is redrawn in that system.
        int dataLayers = 0;
        for (const MapLayerPtr &l : m_doc->layers())
            dataLayers += l->basemapId.isEmpty() ? 1 : 0;
        const bool startEmpty = dataLayers == 0 && m_pendingLoads == 0;
        if (startEmpty && !chosen.isEmpty() && !chosen.first().crsId.isEmpty() && chosen.first().crsId != m_doc->crs()) {
            if (m_doc->count() > 0)
                changeMapCrs(chosen.first().crsId); // only a basemap: reload it in the new system
            else
                applyMapCrs(chosen.first().crsId, QRectF());
        }
        // A map without data zooms to everything that was added (first layer right away, all at the end).
        for (const DatasetItem &item : std::as_const(chosen)) {
            loadItem(item, [this, startEmpty](MapLayerPtr layer, const QString &err) {
                if (!layer) {
                    if (err != tr("Cancelled"))
                        statusBar()->showMessage(err, 10000);
                    if (m_pendingLoads == 0)
                        m_dropActive = false;
                    return;
                }
                m_doc->addLayer(layer);
                if (m_dropActive) { // dropped on Contents: move it to the drop position
                    if (auto anchor = m_dropAnchor.lock(); anchor && m_doc->indexOf(anchor.get()) > 0)
                        m_doc->moveLayer(0, m_doc->indexOf(anchor.get()) - 1);
                    else if (m_dropToBottom) {
                        int bottom = m_doc->count() - 1;
                        while (bottom > 0 && !m_doc->at(bottom)->basemapId.isEmpty())
                            --bottom; // the basemap stays at the bottom
                        m_doc->moveLayer(0, bottom);
                    }
                    if (m_pendingLoads == 0)
                        m_dropActive = false;
                }
                if (startEmpty && (m_doc->count() == 1 || m_pendingLoads == 0))
                    zoomToFullExtent();
                onLayerAdded(layer, false);
            });
        }
    }
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Add Data"), errors.join("\n\n"));
}

void MainWindow::loadItem(const DatasetItem &item, const LayerCallback &done)
{
    crash::note(QStringLiteral("Load %1 %2").arg(item.source.left(120), item.layerName));
    if (item.kind == DatasetItem::Kind::Raster) {
        RasterLayer::OpenResult r = RasterLayer::open(item.source, m_doc->crs());
        done(r.layer, r.error);
        return;
    }

    // Vector layers load on a worker thread (own GDAL handle); the UI stays responsive.
    ++m_pendingLoads;
    showLoadStatus();
    auto cancel = m_cancelLoads;
    QPointer<MainWindow> self(this);
    const QString name = item.layerName.isEmpty() ? QFileInfo(item.source).fileName() : item.layerName;
    auto progress = [self, name](qint64 n, qint64 total) {
        QMetaObject::invokeMethod(qApp, [self, name, n, total] {
            if (self)
                self->statusBar()->showMessage(total > 0 ? tr("Loading %1: %L2 / %L3 features").arg(name).arg(n).arg(total)
                                                         : tr("Loading %1: %L2 features").arg(name).arg(n));
        }, Qt::QueuedConnection);
    };
    const QString mapCrs = m_doc->crs();
    auto *watcher = new QFutureWatcher<VectorLayer::LoadResult>(this);
    connect(watcher, &QFutureWatcher<VectorLayer::LoadResult>::finished, this, [this, watcher, done, item, mapCrs] {
        const VectorLayer::LoadResult r = watcher->result();
        watcher->deleteLater();
        --m_pendingLoads;
        if (r.layer && mapCrs != m_doc->crs()) {
            // The map changed coordinate system while this layer loaded (e.g. a basemap was added):
            // load it again in the new system, so it is drawn in the right place.
            loadItem(item, done);
            return;
        }
        QTimer::singleShot(0, this, &MainWindow::updateMapEmptyState);
        showLoadStatus();
        done(r.layer, r.error);
    });
    watcher->setFuture(QtConcurrent::run([item, mapCrs, cancel, progress] {
        return VectorLayer::load(item.source, item.layerName, mapCrs, *cancel, progress);
    }));
}

void MainWindow::onLayerAdded(const MapLayerPtr &layer, bool wasEmpty)
{
    if (wasEmpty && !layer->extent.isNull()) {
        QRectF r = layer->extent;
        const double pad = std::max({r.width(), r.height(), 0.002}) * 0.05;
        r.adjust(-pad, -pad, pad, pad);
        m_mapView->canvas()->setExtent(r);
    }
    if (!layer->warning.isEmpty())
        statusBar()->showMessage(tr("%1: %2").arg(layer->name, layer->warning), 8000);
    applyDefaultSubtypeSymbology(layer);
}

// Pro: a feature class with subtypes is drawn with Unique Values on the subtype field, one class per
// subtype, labelled with the subtype names.
void MainWindow::applyDefaultSubtypeSymbology(const MapLayerPtr &layer)
{
    auto vl = std::dynamic_pointer_cast<VectorLayer>(layer);
    if (!vl || vl->renderer() != VectorLayer::Renderer::SingleSymbol)
        return;
    const SubtypeInfo st = readSubtypes(vl->catalogSource(), vl->catalogLayer());
    if (!st.isValid())
        return;
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src)
        return;
    QVector<qint64> fids(vl->featureCount());
    for (int i = 0; i < fids.size(); ++i)
        fids[i] = vl->fid(i);
    QVector<QVariant> values = src->column(st.field, fids);
    if (values.size() != fids.size())
        return;
    for (QVariant &v : values)
        if (!v.isNull())
            v = st.names.value(v.toLongLong(), v.toString());
    if (vl->setUniqueValues(st.field, values)) {
        QHash<QString, QString> labels; // new features carry the code; the classes are named
        for (auto it = st.names.cbegin(); it != st.names.cend(); ++it)
            labels.insert(QString::number(it.key()), it.value());
        vl->setClassValueLabels(labels);
        vl->ensureClasses(st.names.values()); // every subtype has a symbol, even before it is used (Pro)
        m_doc->notifyAppearanceChanged();
    }
}

void MainWindow::showLoadStatus()
{
    if (m_pendingLoads == 0)
        statusBar()->showMessage(tr("Ready"), 2000);
}

QJsonArray MainWindow::layerRefs() const
{
    QJsonArray arr;
    QString basemap;
    for (const MapLayerPtr &l : m_doc->layers()) {
        if (!l->basemapId.isEmpty()) {
            basemap = l->basemapId;
            continue;
        }
        QJsonObject ref{{"kind", l->kind() == MapLayer::Kind::Raster ? "raster" : "vector"},
                        {"source", l->source},
                        {"layer", l->subLayer},
                        {"name", l->name},
                        {"visible", l->visible},
                        {"selectable", l->selectable},
                        {"snappable", l->snappable},
                        {"group", l->group},
                        {"groupVisible", l->groupVisible}};
        if (const auto *vl = dynamic_cast<const VectorLayer *>(l.get()))
            ref.insert("style", vl->styleJson()); // symbology, classes, Pro symbols, labels (like Pro)
        arr.append(ref);
    }
    if (!basemap.isEmpty())
        arr.append(QJsonObject{{"kind", "basemap"}, {"basemap", basemap}});
    return arr;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls() || event->mimeData()->hasFormat(QStringLiteral("application/x-cartova-catalog")))
        event->acceptProposedAction();
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls() || event->mimeData()->hasFormat(QStringLiteral("application/x-cartova-catalog")))
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    if (addDroppedData(event->mimeData()))
        event->acceptProposedAction();
}

// Files / folders from Explorer or the Catalog, geodatabase classes and database layers from the
// Catalog (Pro: drag from the Catalog onto the map or the Contents pane adds the data).
bool MainWindow::addDroppedData(const QMimeData *mime)
{
    bool any = false;
    QStringList paths;
    for (const QUrl &url : mime->urls())
        if (url.isLocalFile())
            paths << url.toLocalFile();
    if (!paths.isEmpty()) {
        addPaths(paths);
        any = true;
    }
    const QJsonArray items = QJsonDocument::fromJson(mime->data(QStringLiteral("application/x-cartova-catalog"))).array();
    QMap<QString, QStringList> gdbLayers;      // .gdb -> class names
    QMap<QString, QStringList> databaseLayers; // connection -> PG sources
    for (const QJsonValue &v : items) {
        const QJsonObject o = v.toObject();
        const QString kind = o.value("kind").toString();
        if (kind == QLatin1String("gdbclass") || kind == QLatin1String("gdbtable"))
            gdbLayers[o.value("path").toString()] << o.value("name").toString();
        else if (kind == QLatin1String("dblayer"))
            databaseLayers[o.value("conn").toString()] << o.value("path").toString();
    }
    for (auto it = gdbLayers.cbegin(); it != gdbLayers.cend(); ++it) {
        addPaths({it.key()}, false, it.value());
        any = true;
    }
    for (auto it = databaseLayers.cbegin(); it != databaseLayers.cend(); ++it) {
        if (!m_listener || !m_listener->isListening() || m_listener->info().name != it.key())
            startEnterpriseListener(it.key());
        addPaths(it.value());
        any = true;
    }
    return any;
}

void MainWindow::updateTitle()
{
    setWindowTitle(QStringLiteral("%1[*] — GEOX").arg(m_project->name()));
    setWindowModified(m_project->isDirty());
    m_projectTitle->setText(m_project->name());
    m_projectTitle->setToolTip(m_project->hasFile() ? m_project->filePath() : tr("Not saved yet"));
}

// ---------------------------------------------------------------------------
// Map / view commands
// ---------------------------------------------------------------------------
void MainWindow::goToXY()
{
    MapCanvas *canvas = m_mapView->canvas();
    const QPointF centre = canvas->extent().center();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Go To XY"));
    auto *form = new QFormLayout(&dlg);
    auto *lon = new QDoubleSpinBox(&dlg);
    lon->setRange(-180, 180);
    lon->setDecimals(7);
    lon->setValue(std::clamp(centre.x(), -180.0, 180.0));
    lon->setSuffix(QStringLiteral(" °"));
    auto *lat = new QDoubleSpinBox(&dlg);
    lat->setRange(-90, 90);
    lat->setDecimals(7);
    lat->setValue(std::clamp(centre.y(), -90.0, 90.0));
    lat->setSuffix(QStringLiteral(" °"));
    form->addRow(tr("Longitude (X)"), lon);
    form->addRow(tr("Latitude (Y)"), lat);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;

    QRectF e = canvas->extent();
    e.moveCenter(QPointF(lon->value(), lat->value()));
    canvas->setExtent(e);
}

void MainWindow::setTheme(bool dark)
{
    Theme::setMode(dark ? Theme::Mode::Dark : Theme::Mode::Light);
    QSettings s = settings();
    s.setValue("ui/theme", dark ? "dark" : "light");
    m_commands->refreshIcons();
    m_commands->refreshStates();
    for (QToolButton *b : std::as_const(m_quickAccess))
        b->setIcon(Theme::icon(b->property("geoxIcon").toString(), Theme::tokens().chromeText));
    m_brandMark->setPixmap(Theme::brand(dark ? QStringLiteral("GEOX-wordmark-for-dark-bg.svg") : QStringLiteral("GEOX-wordmark-color.svg"),
                                        QSize(0, 18)));
    m_topSep->setStyleSheet(QStringLiteral("background: %1;").arg(Theme::tokens().border.name()));
    if (m_mapEmpty)
        m_mapEmpty->refreshTheme();
    m_bookmarksPane->refreshTheme();
    DockTitleBar::install(this);
    for (const auto &[b, icon] : std::as_const(m_constructButtons))
        b->setIcon(Theme::constructIcon(icon));
    m_contents->refreshIcons();
    m_catalog->refreshIcons();
    m_mapView->refreshIcons();
    m_search->rebuild();
    m_mapView->canvas()->refresh();
}

void MainWindow::setRightToLeft(bool rtl)
{
    qApp->setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
    QSettings s = settings();
    s.setValue("ui/rtl", rtl);
    m_commands->refreshStates();
}

void MainWindow::showShortcuts()
{
    ShortcutsDialog dlg(m_commands, this);
    dlg.exec();
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, tr("About GEOX"),
                       tr("<h3>GEOX %1</h3>"
                          "<p>GIS desktop platform for road digitizing, editing and QC.</p>"
                          "<p>© 2026 Amr Khaled.</p>"
                          "<p>Built with Qt %2 (LGPLv3). Icons: Lucide (ISC).</p>")
                           .arg(QStringLiteral(CARTOVA_VERSION), QString::fromLatin1(qVersion())));
}

} // namespace cartova

namespace cartova {

// ---------------------------------------------------------------------------
// Map ▸ Templates: shapes saved with the project, drawn with one click
// ---------------------------------------------------------------------------
QString MainWindow::addSelectionAsTemplateForTest(const QString &name)
{
    VectorLayer::GeometryKind kind;
    const QVector<EditSession::ClipFeature> feats = m_edit->selectedAsFeatures(&kind);
    if (feats.isEmpty())
        return tr("Select the feature(s) to keep as a template first.");
    if (kind != VectorLayer::GeometryKind::Polygon && kind != VectorLayer::GeometryKind::Line &&
        kind != VectorLayer::GeometryKind::Point)
        return tr("Select features of one geometry type (polygons, lines or points).");
    QRectF box;
    auto grow = [&box](const QPointF &p) {
        box = box.isNull() ? QRectF(p, QSizeF(1e-12, 1e-12)) : box.united(QRectF(p, QSizeF(1e-12, 1e-12)));
    };
    for (const auto &f : feats) {
        for (const auto &part : f.parts)
            for (const QPointF &p : part)
                grow(p);
        for (const QPointF &p : f.points)
            grow(p);
    }
    const QPointF c = box.center();
    const double mpu = m_mapView->canvas()->metersPerUnit();
    ShapeTemplate t;
    t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    t.name = name;
    t.kind = kind;
    t.sourceLayer = feats.first().layerName;
    for (const auto &f : feats) {
        ShapeTemplate::Item it;
        it.type = f.type;
        it.attributes = f.attributes;
        for (const auto &part : f.parts) {
            QVector<QPointF> m;
            for (const QPointF &p : part)
                m << (p - c) * mpu;
            it.parts << m;
        }
        for (const QPointF &p : f.points)
            it.points << (p - c) * mpu;
        t.items << it;
    }
    QVector<ShapeTemplate> list = shapetemplates::fromJson(m_project->shapeTemplates());
    list << t;
    m_project->setShapeTemplates(shapetemplates::toJson(list));
    return {};
}

void MainWindow::addSelectionAsTemplate()
{
    VectorLayer::GeometryKind kind;
    const QVector<EditSession::ClipFeature> feats = m_edit->selectedAsFeatures(&kind);
    if (feats.isEmpty()) {
        QMessageBox::information(this, tr("Templates"),
                                 tr("Select the feature(s) to keep as a template first, then click Add Selection as Template."));
        return;
    }
    bool ok = false;
    const int n = int(shapetemplates::fromJson(m_project->shapeTemplates()).size()) + 1;
    const QString name = QInputDialog::getText(this, tr("New Template"),
                                               tr("Name of the template (%n feature(s) of %1):", nullptr, int(feats.size()))
                                                   .arg(feats.first().layerName),
                                               QLineEdit::Normal, tr("%1 %2").arg(feats.first().layerName).arg(n), &ok)
                             .trimmed();
    if (!ok || name.isEmpty())
        return;
    if (const QString e = addSelectionAsTemplateForTest(name); !e.isEmpty()) {
        QMessageBox::information(this, tr("Templates"), e);
        return;
    }
    statusBar()->showMessage(tr("Template \"%1\" added (saved with the project). Map > Templates draws it.").arg(name), 8000);
}

void MainWindow::manageTemplates()
{
    QDialog d(this);
    d.setWindowTitle(tr("Manage Templates"));
    d.resize(460, 420);
    auto *v = new QVBoxLayout(&d);
    auto *list = new QListWidget(&d);
    list->setIconSize(QSize(32, 32));
    v->addWidget(list, 1);
    QVector<ShapeTemplate> items = shapetemplates::fromJson(m_project->shapeTemplates());
    auto fill = [&] {
        list->clear();
        for (const ShapeTemplate &t : std::as_const(items)) {
            auto *it = new QListWidgetItem(t.icon(32),
                                           tr("%1\n%2, %n feature(s), from %3", nullptr, int(t.items.size()))
                                               .arg(t.name, t.kindName(), t.sourceLayer),
                                           list);
            it->setData(Qt::UserRole, t.id);
        }
    };
    fill();
    auto *row = new QHBoxLayout;
    auto *rename = new QPushButton(tr("Rename"), &d);
    auto *remove = new QPushButton(tr("Delete"), &d);
    auto *up = new QPushButton(tr("Move Up"), &d);
    auto *draw = new QPushButton(tr("Draw"), &d);
    row->addWidget(rename);
    row->addWidget(remove);
    row->addWidget(up);
    row->addStretch(1);
    row->addWidget(draw);
    v->addLayout(row);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto store = [&] { m_project->setShapeTemplates(shapetemplates::toJson(items)); };
    connect(rename, &QPushButton::clicked, &d, [&] {
        const int r = list->currentRow();
        if (r < 0)
            return;
        bool ok = false;
        const QString n = QInputDialog::getText(&d, tr("Rename"), tr("Name:"), QLineEdit::Normal, items[r].name, &ok).trimmed();
        if (ok && !n.isEmpty()) {
            items[r].name = n;
            store();
            fill();
            list->setCurrentRow(r);
        }
    });
    connect(remove, &QPushButton::clicked, &d, [&] {
        const int r = list->currentRow();
        if (r < 0 || QMessageBox::question(&d, tr("Delete"), tr("Delete the template \"%1\"?").arg(items[r].name)) != QMessageBox::Yes)
            return;
        items.removeAt(r);
        store();
        fill();
    });
    connect(up, &QPushButton::clicked, &d, [&] {
        const int r = list->currentRow();
        if (r <= 0)
            return;
        items.swapItemsAt(r, r - 1);
        store();
        fill();
        list->setCurrentRow(r - 1);
    });
    QString chosen;
    auto pick = [&] {
        if (QListWidgetItem *it = list->currentItem()) {
            chosen = it->data(Qt::UserRole).toString();
            d.accept();
        }
    };
    connect(draw, &QPushButton::clicked, &d, pick);
    connect(list, &QListWidget::itemDoubleClicked, &d, pick);
    d.exec();
    if (!chosen.isEmpty())
        startPlacingTemplate(chosen);
}

void MainWindow::importTemplates()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Templates"), m_project->homeFolder(),
                                                      tr("GEOX templates (*.geoxshapes);;All files (*)"));
    if (path.isEmpty())
        return;
    QString err;
    const QVector<ShapeTemplate> in = shapetemplates::importFile(path, &err);
    if (!err.isEmpty()) {
        QMessageBox::warning(this, tr("Import Templates"), err);
        return;
    }
    QVector<ShapeTemplate> list = shapetemplates::fromJson(m_project->shapeTemplates());
    int added = 0;
    for (ShapeTemplate t : in) {
        bool exists = false;
        for (const ShapeTemplate &x : std::as_const(list))
            exists = exists || x.id == t.id;
        if (exists)
            t.id = QUuid::createUuid().toString(QUuid::WithoutBraces); // a second copy, not a replacement
        list << t;
        ++added;
    }
    m_project->setShapeTemplates(shapetemplates::toJson(list));
    statusBar()->showMessage(tr("Imported %n template(s).", nullptr, added), 6000);
}

void MainWindow::exportTemplates()
{
    const QVector<ShapeTemplate> list = shapetemplates::fromJson(m_project->shapeTemplates());
    if (list.isEmpty()) {
        QMessageBox::information(this, tr("Export Templates"), tr("The project has no templates yet."));
        return;
    }
    QDialog d(this); // which ones (all checked)
    d.setWindowTitle(tr("Export Templates"));
    auto *v = new QVBoxLayout(&d);
    auto *w = new QListWidget(&d);
    w->setIconSize(QSize(24, 24));
    for (const ShapeTemplate &t : list) {
        auto *it = new QListWidgetItem(t.icon(24), t.name, w);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
    }
    v->addWidget(w);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return;
    QVector<ShapeTemplate> chosen;
    for (int i = 0; i < w->count(); ++i)
        if (w->item(i)->checkState() == Qt::Checked)
            chosen << list[i];
    if (chosen.isEmpty())
        return;
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Export Templates"),
                                     QDir(m_project->homeFolder()).filePath(m_project->name() + QStringLiteral(".geoxshapes")),
                                     tr("GEOX templates (*.geoxshapes)"));
    if (path.isEmpty())
        return;
    if (const QString e = shapetemplates::exportFile(path, chosen); !e.isEmpty())
        QMessageBox::warning(this, tr("Export Templates"), e);
    else
        statusBar()->showMessage(
            tr("Exported %n template(s) to %1.", nullptr, int(chosen.size())).arg(QDir::toNativeSeparators(path)), 8000);
}

void MainWindow::startPlacingTemplate(const QString &id)
{
    ShapeTemplate tpl;
    for (const ShapeTemplate &t : shapetemplates::fromJson(m_project->shapeTemplates()))
        if (t.id == id)
            tpl = t;
    if (tpl.items.isEmpty())
        return;
    // The layer chosen for drawing (Create Features), else the layer selected in Contents.
    std::shared_ptr<VectorLayer> target = m_create->currentLayer();
    if (!target || target->geometryKind() != tpl.kind) {
        const int ci = m_contents->selectedLayerIndex();
        if (auto vl = ci >= 0 ? std::dynamic_pointer_cast<VectorLayer>(m_doc->at(ci)) : nullptr;
            vl && vl->geometryKind() == tpl.kind)
            target = vl;
    }
    if (!target || target->geometryKind() != tpl.kind) // else the layer the shape was taken from
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->name == tpl.sourceLayer && vl->geometryKind() == tpl.kind) {
                target = vl;
                break;
            }
    if (!target || target->geometryKind() != tpl.kind) {
        QMessageBox::information(this, tr("Templates"),
                                 tr("\"%1\" is a %2 template. Choose a %2 layer to draw in (a template in Create Features, "
                                    "or select the layer in Contents), then choose the template again.")
                                     .arg(tpl.name, tpl.kindName()));
        return;
    }
    target = ensureEditable(target);
    if (!target)
        return;
    stopPlacingTemplate();
    m_placeId = id;
    m_placeLayer = target;
    m_placeAngle = 0;
    MapCanvas *canvas = m_mapView->canvas();
    canvas->setTool(MapCanvas::Tool::PickPoint);
    m_pickPurpose = PickPurpose::PlaceTemplate;
    canvas->setFocus();
    const ShapeTemplate shown = tpl;
    canvas->setOverlay([this, shown](QPainter &p, const QTransform &w2s) {
        if (!m_placeHasPos)
            return;
        const double mpu = m_mapView->canvas()->metersPerUnit();
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0, 150, 255), 1.6, Qt::DashLine));
        p.setBrush(shown.kind == VectorLayer::GeometryKind::Polygon ? QBrush(QColor(0, 150, 255, 50)) : QBrush(Qt::NoBrush));
        for (const ShapeTemplate::Item &it : shown.items) {
            for (const QPointF &q : shapetemplates::place(it.points, m_placeAt, mpu, m_placeAngle))
                p.drawEllipse(w2s.map(q), 4, 4);
            QPainterPath path;
            for (const auto &part : it.parts) {
                const QVector<QPointF> pts = shapetemplates::place(part, m_placeAt, mpu, m_placeAngle);
                if (pts.isEmpty())
                    continue;
                path.moveTo(w2s.map(pts.first()));
                for (int k = 1; k < pts.size(); ++k)
                    path.lineTo(w2s.map(pts[k]));
                if (shown.kind == VectorLayer::GeometryKind::Polygon)
                    path.closeSubpath();
            }
            path.setFillRule(Qt::OddEvenFill);
            p.drawPath(path);
        }
        p.restore();
    });
    // R / Shift+R rotate by 15 degrees, Esc stops (only while placing).
    auto key = [this, canvas](const QKeySequence &seq, std::function<void()> f) {
        auto *s = new QShortcut(seq, canvas);
        s->setContext(Qt::WidgetShortcut);
        connect(s, &QShortcut::activated, this, std::move(f));
        m_placeKeys << s;
    };
    key(QKeySequence(Qt::Key_R), [this, canvas] { m_placeAngle += 15; canvas->update(); });
    key(QKeySequence(Qt::SHIFT | Qt::Key_R), [this, canvas] { m_placeAngle -= 15; canvas->update(); });
    key(QKeySequence(Qt::Key_Escape), [canvas] { canvas->setTool(MapCanvas::Tool::Select); });
    statusBar()->showMessage(tr("Template \"%1\": click on the map to draw it in %2 (as many times as needed). "
                                "R / Shift+R rotate 15 degrees, Esc stops.")
                                 .arg(tpl.name, target->name));
}

void MainWindow::stopPlacingTemplate()
{
    if (m_placeId.isEmpty())
        return;
    m_placeId.clear();
    m_placeHasPos = false;
    qDeleteAll(m_placeKeys);
    m_placeKeys.clear();
    if (m_pickPurpose == PickPurpose::PlaceTemplate)
        m_pickPurpose = PickPurpose::None;
    m_mapView->canvas()->setOverlay({});
    statusBar()->clearMessage();
}

void MainWindow::placeTemplateAt(const QPointF &at)
{
    ShapeTemplate tpl;
    for (const ShapeTemplate &t : shapetemplates::fromJson(m_project->shapeTemplates()))
        if (t.id == m_placeId)
            tpl = t;
    auto target = m_placeLayer.lock();
    if (tpl.items.isEmpty() || !target)
        return;
    const double mpu = m_mapView->canvas()->metersPerUnit();
    QVector<EditSession::ClipFeature> feats;
    for (const ShapeTemplate::Item &it : tpl.items) {
        EditSession::ClipFeature f;
        f.type = it.type;
        f.attributes = it.attributes;
        f.layerName = tpl.sourceLayer;
        for (const auto &part : it.parts)
            f.parts << shapetemplates::place(part, at, mpu, m_placeAngle);
        f.points = shapetemplates::place(it.points, at, mpu, m_placeAngle);
        feats << f;
    }
    // The drawing template's values (subtype, defaults) fill the fields the shape has no value for.
    const QVariantMap values = m_create->currentLayer() == target ? m_create->currentTemplateValues() : QVariantMap();
    if (const QString e = m_edit->addFeatures(target, feats, tpl.kind, values, false, true, tr("Template %1").arg(tpl.name));
        !e.isEmpty())
        statusBar()->showMessage(e, 8000);
    m_mapView->canvas()->refresh();
}

QString MainWindow::placeTemplateForTest(const QString &name, const QPointF &at, double degrees)
{
    for (const ShapeTemplate &t : shapetemplates::fromJson(m_project->shapeTemplates()))
        if (t.name == name) {
            startPlacingTemplate(t.id);
            if (m_placeId.isEmpty())
                return tr("not placing");
            m_placeAngle = degrees;
            placeTemplateAt(at);
            m_mapView->canvas()->setTool(MapCanvas::Tool::Select);
            return {};
        }
    return tr("no template %1").arg(name);
}

int MainWindow::featureCountForTest(const QString &layer) const
{
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
            vl && (vl->name == layer || vl->name == layer + QStringLiteral(" (edit)"))) {
            int n = 0;
            for (int i = 0; i < vl->featureCount(); ++i)
                n += vl->isDeleted(i) ? 0 : 1;
            return n;
        }
    return -1;
}

// Name, kind, item count, size in metres and the area of each placed polygon (last features).
QString MainWindow::templateInfoForTest(const QString &name) const
{
    for (const ShapeTemplate &t : shapetemplates::fromJson(m_project->shapeTemplates()))
        if (t.name == name) {
            const QRectF b = t.bounds();
            QStringList areas; // shoelace area of every polygon of the source layer, in m2
            const double mpu = m_mapView->canvas()->metersPerUnit();
            for (const MapLayerPtr &l : m_doc->layers())
                if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->name.startsWith(t.sourceLayer))
                    for (int i = 0; i < vl->featureCount(); ++i) {
                        double a = 0;
                        QPointF c;
                        for (const auto &part : vl->parts(i))
                            for (int k = 0; k + 1 < part.size(); ++k) {
                                a += part[k].x() * part[k + 1].y() - part[k + 1].x() * part[k].y();
                                c += part[k];
                            }
                        const int n = vl->parts(i).isEmpty() ? 1 : std::max<int>(1, int(vl->parts(i).first().size()) - 1);
                        areas << QStringLiteral("#%1 area %2 m2 at (%3, %4)")
                                     .arg(i)
                                     .arg(std::abs(a) / 2 * mpu * mpu, 0, 'f', 1)
                                     .arg(c.x() / n, 0, 'f', 1)
                                     .arg(c.y() / n, 0, 'f', 1);
                    }
            return QStringLiteral("template %1: %2, %3 item(s), %4 x %5 m\n%6")
                .arg(t.name, t.kindName())
                .arg(t.items.size())
                .arg(b.width(), 0, 'f', 2)
                .arg(b.height(), 0, 'f', 2)
                .arg(areas.join(QStringLiteral("\n")));
        }
    return QStringLiteral("template %1: not found").arg(name);
}

// Project > Backups
void MainWindow::openScheduledBackups(int kind, const QString &source)
{
    ScheduledBackupsDialog d(m_backups, this);
    if (kind >= 0)
        d.addJobFor(BackupScheduler::Kind(kind), source);
    d.exec();
}

} // namespace cartova
