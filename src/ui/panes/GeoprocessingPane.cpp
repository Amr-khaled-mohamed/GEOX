#include "ui/panes/GeoprocessingPane.h"

#include "core/Crs.h"
#include "data/AttributeSource.h"
#include "data/GdalEnv.h"
#include "gp/GpTools.h"
#include "gp/NativeTools.h"
#include "gp/ToolTypes.h"
#include "ui/panes/ToolForm.h"
#include "ui/EmptyState.h"
#include <QShowEvent>
#include <QTreeWidget>
#include "map/MapDocument.h"
#include "ui/Theme.h"
#include "ui/dialogs/CrsPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QTime>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace cartova {

namespace {
constexpr int kToolRole = Qt::UserRole + 1;
constexpr int kSourceRole = Qt::UserRole + 2;
constexpr int kLayerRole = Qt::UserRole + 3;

struct ToolDef {
    GeoprocessingPane::Tool tool;
    const char *name;
    const char *toolbox;
    const char *help;
};
const ToolDef kTools[] = {
    {GeoprocessingPane::Tool::DefineProjection, QT_TRANSLATE_NOOP("Gp", "Define Projection"),
     QT_TRANSLATE_NOOP("Gp", "Data Management Tools ▸ Projections and Transformations"),
     QT_TRANSLATE_NOOP("Gp", "Records the coordinate system of a dataset whose system is unknown or wrong. "
                             "Coordinates are NOT changed — only the projection information (.prj for "
                             "Shapefiles, .aux.xml for rasters). The previous file is backed up.")},
    {GeoprocessingPane::Tool::Project, QT_TRANSLATE_NOOP("Gp", "Project"),
     QT_TRANSLATE_NOOP("Gp", "Data Management Tools ▸ Projections and Transformations"),
     QT_TRANSLATE_NOOP("Gp", "Converts a feature layer to another coordinate system and writes a new dataset. "
                             "The input is not modified.")},
    {GeoprocessingPane::Tool::ProjectRaster, QT_TRANSLATE_NOOP("Gp", "Project Raster"),
     QT_TRANSLATE_NOOP("Gp", "Data Management Tools ▸ Projections and Transformations ▸ Raster"),
     QT_TRANSLATE_NOOP("Gp", "Reprojects a raster to another coordinate system and writes a new GeoTIFF "
                             "(tiled, compressed).")},
    {GeoprocessingPane::Tool::CheckGeometry, QT_TRANSLATE_NOOP("Gp", "Check Geometry"),
     QT_TRANSLATE_NOOP("Gp", "Data Management Tools ▸ Features"),
     QT_TRANSLATE_NOOP("Gp", "Finds null/empty geometries, too few points, duplicate vertices and self-intersections. "
                             "The problem features are selected on the map. Use Edit ▸ Repair Geometry to fix them.")},
    {GeoprocessingPane::Tool::CheckRoadNetwork, QT_TRANSLATE_NOOP("Gp", "Check Road Network"),
     QT_TRANSLATE_NOOP("Gp", "GEOX QC ▸ Road Network Integrity"),
     QT_TRANSLATE_NOOP("Gp", "Finds dangles, undershoots/gaps and overshoots (within the search distance), duplicate lines and "
                             "disconnected parts of a road centerline layer. Writes an issues point layer and selects the "
                             "affected roads.")},
    {GeoprocessingPane::Tool::Buffer, QT_TRANSLATE_NOOP("Gp", "Buffer"), QT_TRANSLATE_NOOP("Gp", "Analysis Tools ▸ Proximity"),
     QT_TRANSLATE_NOOP("Gp", "Creates buffer polygons around input features at a distance (in the input's units).")},
    {GeoprocessingPane::Tool::Clip, QT_TRANSLATE_NOOP("Gp", "Clip"), QT_TRANSLATE_NOOP("Gp", "Analysis Tools ▸ Extract"),
     QT_TRANSLATE_NOOP("Gp", "Keeps the parts of the input features that fall inside the clip features.")},
    {GeoprocessingPane::Tool::Intersect, QT_TRANSLATE_NOOP("Gp", "Intersect"), QT_TRANSLATE_NOOP("Gp", "Analysis Tools ▸ Overlay"),
     QT_TRANSLATE_NOOP("Gp", "Computes the geometric intersection of two layers, with the attributes of both.")},
    {GeoprocessingPane::Tool::Union, QT_TRANSLATE_NOOP("Gp", "Union"), QT_TRANSLATE_NOOP("Gp", "Analysis Tools ▸ Overlay"),
     QT_TRANSLATE_NOOP("Gp", "Combines two polygon layers; every overlapping part becomes a feature with both attribute sets.")},
    {GeoprocessingPane::Tool::Erase, QT_TRANSLATE_NOOP("Gp", "Erase"), QT_TRANSLATE_NOOP("Gp", "Analysis Tools ▸ Overlay"),
     QT_TRANSLATE_NOOP("Gp", "Removes the parts of the input features covered by the erase features.")},
    {GeoprocessingPane::Tool::Dissolve, QT_TRANSLATE_NOOP("Gp", "Dissolve"), QT_TRANSLATE_NOOP("Gp", "Data Management Tools ▸ Generalization"),
     QT_TRANSLATE_NOOP("Gp", "Merges features that share a field value (or all features) into single features.")},
    {GeoprocessingPane::Tool::ExportFeatures, QT_TRANSLATE_NOOP("Gp", "Export Features"),
     QT_TRANSLATE_NOOP("Gp", "Conversion Tools"),
     QT_TRANSLATE_NOOP("Gp", "Copies a feature layer to a new Shapefile, GeoPackage, File Geodatabase, GeoJSON, "
                             "KML, CSV, DXF...")},
};
const ToolDef &def(GeoprocessingPane::Tool t)
{
    for (const ToolDef &d : kTools)
        if (d.tool == t)
            return d;
    return kTools[0];
}
bool isRasterTool(GeoprocessingPane::Tool t) { return t == GeoprocessingPane::Tool::ProjectRaster; }
} // namespace

GeoprocessingPane::GeoprocessingPane(MapDocument *doc, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_cancel(std::make_shared<std::atomic_bool>(false))
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(8, 6, 8, 6);
    m_stack = new QStackedWidget(this);
    outer->addWidget(m_stack);

    // --- Page 0: toolbox list with search
    auto *listPage = new QWidget(m_stack);
    auto *lv = new QVBoxLayout(listPage);
    lv->setContentsMargins(0, 0, 0, 0);
    m_search = new QLineEdit(listPage);
    m_search->setPlaceholderText(tr("Find Tools"));
    m_search->setClearButtonEnabled(true);
    lv->addWidget(m_search);
    m_tools = new QListWidget(listPage); // Cartova's own tools (kept for openTool); shown in the tree
    m_tools->setVisible(false);
    for (const ToolDef &d : kTools) {
        auto *it = new QListWidgetItem(Theme::icon("wrench"), QStringLiteral("%1\n%2").arg(tr(d.name), tr(d.toolbox)),
                                       m_tools);
        it->setData(kToolRole, static_cast<int>(d.tool));
        it->setToolTip(tr(d.help));
    }
    // Toolboxes tree, like Pro's Geoprocessing pane: Cartova tools, then the ArcGIS Pro toolboxes.
    m_tree = new QTreeWidget(listPage);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    lv->addWidget(m_tree, 1);
    m_noResults = new EmptyState(QStringLiteral("illus-no-results.svg"), tr("No tools match your search."),
                                 tr("Try another word, for example buffer, clip, slope or join."), listPage);
    m_noResults->setIllustrationWidth(150);
    m_noResults->hide();
    lv->addWidget(m_noResults, 1);
    m_treeHint = new QLabel(listPage);
    m_treeHint->setObjectName("PaneHint");
    m_treeHint->setWordWrap(true);
    lv->addWidget(m_treeHint);
    m_stack->addWidget(listPage);

    // --- Page 1: tool form
    auto *form = new QWidget(m_stack);
    auto *fv = new QVBoxLayout(form);
    fv->setContentsMargins(0, 0, 0, 0);
    auto *head = new QHBoxLayout;
    auto *back = new QToolButton(form);
    back->setIcon(Theme::icon("arrow-left"));
    back->setAutoRaise(true);
    back->setToolTip(tr("Back to the tool list"));
    head->addWidget(back);
    m_toolTitle = new QLabel(form);
    m_toolTitle->setObjectName("PaneSection");
    head->addWidget(m_toolTitle, 1);
    fv->addLayout(head);
    m_toolHelp = new QLabel(form);
    m_toolHelp->setObjectName("PaneHint");
    m_toolHelp->setWordWrap(true);
    fv->addWidget(m_toolHelp);

    auto *params = new QFormLayout;
    params->setRowWrapPolicy(QFormLayout::WrapAllRows);
    auto *inRow = new QWidget(form);
    auto *ih = new QHBoxLayout(inRow);
    ih->setContentsMargins(0, 0, 0, 0);
    m_input = new QComboBox(inRow);
    m_input->setMinimumContentsLength(18);
    m_input->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ih->addWidget(m_input, 1);
    auto *inBrowse = new QToolButton(inRow);
    inBrowse->setIcon(Theme::icon("folder-open"));
    inBrowse->setToolTip(tr("Browse for a dataset"));
    ih->addWidget(inBrowse);
    params->addRow(tr("Input dataset or layer"), inRow);

    m_outputRow = new QWidget(form);
    auto *oh = new QHBoxLayout(m_outputRow);
    oh->setContentsMargins(0, 0, 0, 0);
    m_output = new QLineEdit(m_outputRow);
    oh->addWidget(m_output, 1);
    auto *outBrowse = new QToolButton(m_outputRow);
    outBrowse->setIcon(Theme::icon("save"));
    oh->addWidget(outBrowse);
    params->addRow(tr("Output dataset"), m_outputRow);

    m_crsRow = new QWidget(form);
    auto *ch = new QHBoxLayout(m_crsRow);
    ch->setContentsMargins(0, 0, 0, 0);
    m_crs = new QLineEdit(m_crsRow);
    m_crs->setReadOnly(true);
    m_crs->setPlaceholderText(tr("Choose a coordinate system"));
    ch->addWidget(m_crs, 1);
    auto *crsButton = new QToolButton(m_crsRow);
    crsButton->setIcon(Theme::icon("globe"));
    crsButton->setToolTip(tr("Coordinate system…"));
    ch->addWidget(crsButton);
    auto *useMap = new QToolButton(m_crsRow);
    useMap->setIcon(Theme::icon("map"));
    useMap->setToolTip(tr("Use the map's coordinate system"));
    ch->addWidget(useMap);
    params->addRow(tr("Coordinate system"), m_crsRow);

    m_resampleRow = new QWidget(form);
    auto *rh = new QHBoxLayout(m_resampleRow);
    rh->setContentsMargins(0, 0, 0, 0);
    m_resample = new QComboBox(m_resampleRow);
    m_resample->addItem(tr("Nearest"), "near");
    m_resample->addItem(tr("Bilinear"), "bilinear");
    m_resample->addItem(tr("Cubic"), "cubic");
    m_resample->addItem(tr("Majority"), "mode");
    m_resample->setCurrentIndex(1);
    rh->addWidget(m_resample, 1);
    params->addRow(tr("Resampling technique"), m_resampleRow);

    m_input2Row = new QWidget(form);
    auto *i2 = new QHBoxLayout(m_input2Row);
    i2->setContentsMargins(0, 0, 0, 0);
    m_input2 = new QComboBox(m_input2Row);
    m_input2->setMinimumContentsLength(18);
    m_input2->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    i2->addWidget(m_input2, 1);
    params->addRow(tr("Clip / overlay features"), m_input2Row);

    m_distanceRow = new QWidget(form);
    auto *dh = new QHBoxLayout(m_distanceRow);
    dh->setContentsMargins(0, 0, 0, 0);
    m_distance = new QDoubleSpinBox(m_distanceRow);
    m_distance->setRange(-1e7, 1e7);
    m_distance->setDecimals(3);
    m_distance->setValue(10);
    dh->addWidget(m_distance, 1);
    dh->addWidget(new QLabel(tr("(input's units, e.g. metres)"), m_distanceRow));
    params->addRow(tr("Distance"), m_distanceRow);

    m_fieldRow = new QWidget(form);
    auto *fh = new QHBoxLayout(m_fieldRow);
    fh->setContentsMargins(0, 0, 0, 0);
    m_field = new QComboBox(m_fieldRow);
    fh->addWidget(m_field, 1);
    params->addRow(tr("Dissolve field"), m_fieldRow);
    m_params = params;
    fv->addLayout(params);

    m_addToMap = new QCheckBox(tr("Add output to the map"), form);
    m_addToMap->setChecked(true);
    fv->addWidget(m_addToMap);

    auto *runRow = new QHBoxLayout;
    m_run = new QPushButton(Theme::icon("play"), tr("Run"), form);
    m_run->setDefault(true);
    m_cancelButton = new QPushButton(tr("Cancel"), form);
    m_cancelButton->setEnabled(false);
    runRow->addWidget(m_run);
    runRow->addWidget(m_cancelButton);
    runRow->addStretch();
    fv->addLayout(runRow);
    m_progress = new QProgressBar(form);
    m_progress->setRange(0, 100);
    m_progress->setTextVisible(true);
    m_progress->hide();
    fv->addWidget(m_progress);
    m_messages = new QPlainTextEdit(form);
    m_messages->setReadOnly(true);
    m_messages->setPlaceholderText(tr("Messages"));
    fv->addWidget(m_messages, 1);
    m_stack->addWidget(form);

    // --- Page 2: a GEOX tool dialog (built from the tool definition)
    m_toolForm = new ToolForm(m_doc, [this] { return m_defaultGdb ? m_defaultGdb() : QString(); }, m_stack);
    m_stack->addWidget(m_toolForm);
    connect(m_toolForm, &ToolForm::backRequested, this, &GeoprocessingPane::showList);
    connect(m_toolForm, &ToolForm::addOutputToMap, this, &GeoprocessingPane::addOutputToMap);
    connect(m_toolForm, &ToolForm::sourceChanged, this, &GeoprocessingPane::sourceRedefined);
    connect(m_toolForm, &ToolForm::toolFinished, this, &GeoprocessingPane::toolFinished);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
        if (it->data(0, kToolRole).isValid())
            openTool(static_cast<Tool>(it->data(0, kToolRole).toInt()));
        else if (!it->data(0, kToolRole + 1).toString().isEmpty())
            openToolByName(it->data(0, kToolRole + 1).toString());
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it) {
        if (it->childCount() == 0)
            Q_EMIT m_tree->itemActivated(it, 0);
    });

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &t) {
        for (int i = 0; i < m_tools->count(); ++i)
            m_tools->item(i)->setHidden(!m_tools->item(i)->text().contains(t, Qt::CaseInsensitive));
        filterTree(t);
    });
    connect(m_tools, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        openTool(static_cast<Tool>(it->data(kToolRole).toInt()));
    });
    connect(m_tools, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        openTool(static_cast<Tool>(it->data(kToolRole).toInt()));
    });
    connect(back, &QToolButton::clicked, this, &GeoprocessingPane::showList);
    connect(inBrowse, &QToolButton::clicked, this, &GeoprocessingPane::browseInput);
    connect(outBrowse, &QToolButton::clicked, this, &GeoprocessingPane::browseOutput);
    connect(crsButton, &QToolButton::clicked, this, &GeoprocessingPane::pickCrs);
    connect(useMap, &QToolButton::clicked, this, [this] {
        m_crsId = m_doc->crs();
        m_crs->setText(crs::displayName(m_crsId).left(200));
    });
    connect(m_run, &QPushButton::clicked, this, &GeoprocessingPane::run);
    connect(m_cancelButton, &QPushButton::clicked, this, [this] { m_cancel->store(true); });
    connect(m_doc, &MapDocument::layersChanged, this, &GeoprocessingPane::refreshInputs);
    connect(m_input, &QComboBox::currentIndexChanged, this, [this] {
        if (m_tool == Tool::Dissolve)
            refreshFields();
    });
}

void GeoprocessingPane::showList()
{
    m_stack->setCurrentIndex(0);
}

void GeoprocessingPane::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    populateTree();
}

void GeoprocessingPane::populateTree()
{
    if (m_treeBuilt)
        return;
    m_treeBuilt = true;
    m_tree->clear();
    // Cartova's own toolboxes, organised like ArcGIS Pro's (no ArcGIS needed).
    {
        QHash<QString, QTreeWidgetItem *> boxes, sets;
        for (const gp::native::ToolDef &d : gp::native::registry()) {
            QTreeWidgetItem *&box = boxes[d.tool.toolboxTitle];
            if (!box) {
                box = new QTreeWidgetItem(m_tree, {d.tool.toolboxTitle});
                box->setIcon(0, Theme::icon("square-stack"));
            }
            QTreeWidgetItem *parent = box;
            QString key = d.tool.toolboxTitle;
            for (const QString &s : d.tool.toolset) {
                key += QLatin1Char('/') + s;
                QTreeWidgetItem *&node = sets[key];
                if (!node) {
                    node = new QTreeWidgetItem(parent, {s});
                    node->setIcon(0, Theme::icon("folder"));
                }
                parent = node;
            }
            auto *it = new QTreeWidgetItem(parent, {d.tool.label});
            it->setIcon(0, Theme::icon("wrench"));
            it->setToolTip(0, QStringLiteral("%1\n\n%2 ▸ %3").arg(d.tool.description, d.tool.toolboxTitle, d.tool.callName()));
            it->setData(0, kToolRole + 1, d.tool.callName());
            it->setData(0, kToolRole + 2, false);
        }
        for (QTreeWidgetItem *b : std::as_const(boxes))
            b->sortChildren(0, Qt::AscendingOrder);
        m_tree->sortItems(0, Qt::AscendingOrder);
    }
    auto *own = new QTreeWidgetItem(m_tree, {tr("GEOX Quality Tools")});
    own->setIcon(0, Theme::icon("wrench"));
    for (const ToolDef &d : kTools) {
        if (d.tool != Tool::CheckRoadNetwork && d.tool != Tool::CheckGeometry)
            continue; // the others are in the toolboxes above
        auto *it = new QTreeWidgetItem(own, {tr(d.name)});
        it->setIcon(0, Theme::icon("wrench"));
        it->setToolTip(0, tr(d.help));
        it->setData(0, kToolRole, static_cast<int>(d.tool));
    }
    m_treeHint->setText(tr("%1 GEOX tools in toolboxes. Search above, or open a toolbox. Outputs go to the project "
                           "geodatabase.").arg(gp::native::registry().size()));
}

void GeoprocessingPane::filterTree(const QString &text)
{
    populateTree();
    const QString t = text.trimmed();
    std::function<bool(QTreeWidgetItem *)> apply = [&](QTreeWidgetItem *it) {
        bool any = false;
        for (int i = 0; i < it->childCount(); ++i)
            any = apply(it->child(i)) || any;
        const bool leaf = it->childCount() == 0;
        const bool match = t.isEmpty() || (leaf && (it->text(0).contains(t, Qt::CaseInsensitive) ||
                                                     it->data(0, kToolRole + 1).toString().contains(t, Qt::CaseInsensitive)));
        const bool show = leaf ? match : (t.isEmpty() || any);
        it->setHidden(!show);
        if (!leaf)
            it->setExpanded(!t.isEmpty() && any);
        return show;
    };
    bool anyShown = false;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        anyShown = apply(m_tree->topLevelItem(i)) || anyShown;
    m_tree->setVisible(anyShown);
    m_noResults->setVisible(!anyShown);
}

bool GeoprocessingPane::openToolByName(const QString &name)
{
    const gp::native::ToolDef *nd = gp::native::find(name);
    if (!nd)
        return false;
    const gp::ToolInfo *t = &nd->tool;
    QString err;
    if (!m_toolForm->openTool(*t, &err)) {
        QMessageBox::warning(this, t->label, err);
        return false;
    }
    m_stack->setCurrentWidget(m_toolForm);
    return true;
}

void GeoprocessingPane::openTool(Tool tool, int layerIndex)
{
    m_tool = tool;
    const ToolDef &d = def(tool);
    m_toolTitle->setText(tr(d.name));
    m_toolHelp->setText(tr(d.help));
    const bool noOutput = tool == Tool::DefineProjection || tool == Tool::CheckGeometry;
    const bool overlay = tool == Tool::Clip || tool == Tool::Intersect || tool == Tool::Union || tool == Tool::Erase;
    const bool needsCrs = tool == Tool::DefineProjection || tool == Tool::Project || tool == Tool::ProjectRaster;
    // setRowVisible hides the label too (hiding only the field widget would leave the label behind).
    m_params->setRowVisible(m_outputRow, !noOutput);
    m_params->setRowVisible(m_crsRow, needsCrs);
    m_params->setRowVisible(m_resampleRow, tool == Tool::ProjectRaster);
    m_params->setRowVisible(m_input2Row, overlay);
    m_params->setRowVisible(m_distanceRow, tool == Tool::Buffer || tool == Tool::CheckRoadNetwork);
    if (tool == Tool::CheckRoadNetwork)
        m_distance->setValue(5.0); // search distance for undershoots/overshoots
    m_params->setRowVisible(m_fieldRow, tool == Tool::Dissolve);
    m_addToMap->setVisible(!noOutput);
    m_output->clear();
    m_messages->clear();
    refreshInputs();
    if (layerIndex >= 0) {
        if (MapLayerPtr l = m_doc->at(layerIndex)) {
            for (int i = 0; i < m_input->count(); ++i)
                if (m_input->itemData(i, kSourceRole).toString() == l->source &&
                    m_input->itemData(i, kLayerRole).toString() == l->subLayer)
                    m_input->setCurrentIndex(i);
        }
    }
    m_stack->setCurrentIndex(1);
}

void GeoprocessingPane::refreshInputs()
{
    const QString keepSource = inputSource(), keepLayer = inputLayer();
    m_input->clear();
    const bool wantRaster = isRasterTool(m_tool);
    for (const MapLayerPtr &l : m_doc->layers()) {
        const bool raster = l->kind() == MapLayer::Kind::Raster;
        if (m_tool != Tool::DefineProjection && raster != wantRaster)
            continue;
        m_input->addItem(Theme::icon(raster ? "image" : "layers"), l->name);
        m_input->setItemData(m_input->count() - 1, l->source, kSourceRole);
        m_input->setItemData(m_input->count() - 1, l->subLayer, kLayerRole);
        m_input->setItemData(m_input->count() - 1, l->source + (l->subLayer.isEmpty() ? "" : " ▸ " + l->subLayer),
                             Qt::ToolTipRole);
    }
    for (int i = 0; i < m_input->count(); ++i)
        if (m_input->itemData(i, kSourceRole).toString() == keepSource &&
            m_input->itemData(i, kLayerRole).toString() == keepLayer)
            m_input->setCurrentIndex(i);

    // Second input (overlay tools): every vector layer of the map.
    m_input2->clear();
    for (const MapLayerPtr &l : m_doc->layers()) {
        if (l->kind() != MapLayer::Kind::Vector)
            continue;
        m_input2->addItem(Theme::icon("layers"), l->name);
        m_input2->setItemData(m_input2->count() - 1, l->source, kSourceRole);
        m_input2->setItemData(m_input2->count() - 1, l->subLayer, kLayerRole);
    }
    if (m_input2->count() > 1)
        m_input2->setCurrentIndex(1); // usually a different layer than the input
    refreshFields();
}

void GeoprocessingPane::refreshFields()
{
    m_field->clear();
    m_field->addItem(tr("<none: dissolve everything>"), QString());
    QString err;
    if (auto src = AttributeSource::open(inputSource(), inputLayer(), &err))
        for (const FieldInfo &f : src->fields())
            m_field->addItem(f.displayName(), f.name);
}

QString GeoprocessingPane::inputSource() const { return m_input->currentData(kSourceRole).toString(); }
QString GeoprocessingPane::inputLayer() const { return m_input->currentData(kLayerRole).toString(); }

void GeoprocessingPane::browseInput()
{
    QSettings s;
    const QString path = QFileDialog::getOpenFileName(this, tr("Input dataset"), s.value("data/lastDir").toString(),
                                                      gdal::openFileFilter());
    if (path.isEmpty())
        return;
    const QString ds = gdal::normalizeDatasetPath(path);
    m_input->addItem(Theme::icon("folder-open"), QFileInfo(ds).fileName());
    m_input->setItemData(m_input->count() - 1, ds, kSourceRole);
    m_input->setItemData(m_input->count() - 1, QString(), kLayerRole);
    m_input->setCurrentIndex(m_input->count() - 1);
}

void GeoprocessingPane::browseOutput()
{
    QSettings s;
    const QString dir = s.value("data/lastDir").toString();
    QString path;
    if (isRasterTool(m_tool)) {
        path = QFileDialog::getSaveFileName(this, tr("Output raster"), dir, tr("GeoTIFF (*.tif)"));
        if (!path.isEmpty() && !path.endsWith(QLatin1String(".tif"), Qt::CaseInsensitive))
            path += QLatin1String(".tif");
    } else {
        QString filter;
        path = QFileDialog::getSaveFileName(this, tr("Output dataset"), dir, gp::outputVectorFilter(), &filter,
                                            QFileDialog::DontConfirmOverwrite);
        if (!path.isEmpty() && gp::vectorDriverForPath(path).isEmpty()) {
            // No/unknown extension: take it from the chosen filter, e.g. "GeoPackage (*.gpkg)".
            const QString ext = filter.section(QLatin1String("*."), 1).section(QLatin1Char(')'), 0, 0);
            path += QLatin1Char('.') + ext;
        }
    }
    if (!path.isEmpty())
        m_output->setText(QDir::toNativeSeparators(path));
}

void GeoprocessingPane::pickCrs()
{
    QStringList layerCrs;
    for (const MapLayerPtr &l : m_doc->layers())
        if (!l->crsId.isEmpty())
            layerCrs << l->crsId;
    CrsPickerDialog dlg(m_crsId.isEmpty() ? m_doc->crs() : m_crsId, layerCrs, QRectF(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    m_crsId = dlg.selectedId();
    m_crs->setText(crs::displayName(m_crsId).left(200));
}

void GeoprocessingPane::run()
{
    if (m_running)
        return;
    const QString source = inputSource();
    const QString layer = inputLayer();
    const QString output = QDir::fromNativeSeparators(m_output->text().trimmed());
    QStringList missing;
    if (source.isEmpty())
        missing << tr("Input");
    const bool needsOutput = m_tool != Tool::DefineProjection && m_tool != Tool::CheckGeometry;
    if (needsOutput && output.isEmpty())
        missing << tr("Output");
    const bool needsCrs = m_tool == Tool::DefineProjection || m_tool == Tool::Project || m_tool == Tool::ProjectRaster;
    const bool overlay = m_tool == Tool::Clip || m_tool == Tool::Intersect || m_tool == Tool::Union || m_tool == Tool::Erase;
    if (overlay && m_input2->currentIndex() < 0)
        missing << tr("Clip / overlay features");
    if (needsCrs && m_crsId.isEmpty())
        missing << tr("Coordinate system");
    if (!missing.isEmpty()) {
        m_messages->appendPlainText(tr("Required parameter(s) missing: %1").arg(missing.join(", ")));
        return;
    }
    if (needsOutput && output.compare(source, Qt::CaseInsensitive) == 0) {
        m_messages->appendPlainText(tr("ERROR: the output must be different from the input."));
        return;
    }
    if (m_tool == Tool::DefineProjection) {
        const auto answer = QMessageBox::question(
            this, tr("Define Projection"),
            tr("Record %1 as the coordinate system of:\n%2\n\nThe coordinates are not changed. "
               "The existing projection file is backed up first. Continue?")
                .arg(crs::displayName(m_crsId), source));
        if (answer != QMessageBox::Yes)
            return;
    }
    if (needsOutput && QFileInfo::exists(output) &&
        !(output.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) ||
          output.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive))) {
        if (QMessageBox::question(this, tr("Output exists"), tr("%1 already exists. Overwrite it?").arg(output)) !=
            QMessageBox::Yes)
            return;
    }

    m_running = true;
    m_cancel->store(false);
    m_run->setEnabled(false);
    m_cancelButton->setEnabled(true);
    m_progress->setValue(0);
    m_progress->show();
    m_messages->appendPlainText(tr("Start: %1 — %2").arg(tr(def(m_tool).name), QTime::currentTime().toString()));

    const Tool tool = m_tool;
    const QString crsId = m_crsId;
    const QString resample = m_resample->currentData().toString();
    const QString source2 = m_input2->currentData(kSourceRole).toString();
    const QString layer2 = m_input2->currentData(kLayerRole).toString();
    const double distance = m_distance->value();
    const QString field = m_field->currentData().toString();
    auto cancel = m_cancel;
    QPointer<QProgressBar> bar(m_progress);
    gp::Progress progress = [bar](double f) {
        QMetaObject::invokeMethod(bar, [bar, f] {
            if (bar)
                bar->setValue(static_cast<int>(f * 100));
        }, Qt::QueuedConnection);
    };
    auto *watcher = new QFutureWatcher<gp::Result>(this);
    connect(watcher, &QFutureWatcher<gp::Result>::finished, this, [this, watcher, tool, source, layer] {
        const gp::Result r = watcher->result();
        watcher->deleteLater();
        for (const QString &m : r.messages)
            m_messages->appendPlainText(m);
        m_messages->appendPlainText(r.ok ? tr("Succeeded at %1").arg(QTime::currentTime().toString())
                                         : tr("Failed."));
        m_running = false;
        m_run->setEnabled(true);
        m_cancelButton->setEnabled(false);
        m_progress->hide();
        if (!r.ok)
            return;
        if (tool == Tool::CheckGeometry || tool == Tool::CheckRoadNetwork)
            Q_EMIT featuresFlagged(source, layer, r.fids);
        if (tool == Tool::CheckRoadNetwork && m_addToMap->isChecked() && !r.output.isEmpty())
            Q_EMIT addOutputToMap(r.output, r.outputLayer);
        if (tool == Tool::CheckGeometry || tool == Tool::CheckRoadNetwork)
            return;
        else if (tool == Tool::DefineProjection)
            Q_EMIT sourceRedefined(source);
        else if (m_addToMap->isChecked() && !r.output.isEmpty())
            Q_EMIT addOutputToMap(r.output, r.outputLayer);
    });
    watcher->setFuture(QtConcurrent::run([tool, source, layer, output, crsId, resample, cancel, progress, source2, layer2, distance, field] {
        switch (tool) {
        case Tool::DefineProjection: return gp::defineProjection(source, crsId);
        case Tool::Project: return gp::project(source, layer, output, crsId, *cancel, progress);
        case Tool::ProjectRaster: return gp::projectRaster(source, output, crsId, resample, *cancel, progress);
        case Tool::ExportFeatures: return gp::exportFeatures(source, layer, output, *cancel, progress);
        case Tool::CheckGeometry: return gp::checkGeometry(source, layer, *cancel, progress);
        case Tool::Buffer: return gp::buffer(source, layer, output, distance, *cancel, progress);
        case Tool::Clip: return gp::overlay(gp::Overlay::Clip, source, layer, source2, layer2, output, *cancel, progress);
        case Tool::Intersect: return gp::overlay(gp::Overlay::Intersect, source, layer, source2, layer2, output, *cancel, progress);
        case Tool::Union: return gp::overlay(gp::Overlay::Union, source, layer, source2, layer2, output, *cancel, progress);
        case Tool::Erase: return gp::overlay(gp::Overlay::Erase, source, layer, source2, layer2, output, *cancel, progress);
        case Tool::Dissolve: return gp::dissolve(source, layer, field, output, *cancel, progress);
        case Tool::CheckRoadNetwork:
            return gp::checkRoadNetwork(source, layer, 0.01, distance, output, *cancel, progress);
        }
        return gp::Result{};
    }));
}

} // namespace cartova
