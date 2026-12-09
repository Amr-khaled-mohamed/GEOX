#include "edit/EditSession.h"
#include "data/Subtypes.h"
#include "data/AttributeSource.h"

#include "core/Crs.h"
#include "data/GdalEnv.h"
#include "db/Enterprise.h"
#include "db/PgConnection.h"
#include "gdb/GdbManager.h"
#include "gdb/WriteBack.h"
#include "map/MapDocument.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QSet>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUndoCommand>
#include <QUuid>
#include <QUndoStack>

#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <functional>
#include <cmath>
#include <limits>
#include <cstdio>
#include <numbers>
#include <vector>

namespace cartova {

namespace {

QString sanitize(QString name)
{
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (name.isEmpty() || name.front().isDigit())
        name.prepend(QLatin1Char('L'));
    return name.left(50);
}

// --- Undo commands -----------------------------------------------------------

class AddFeatureCommand : public QUndoCommand {
public:
    AddFeatureCommand(MapDocument *doc, std::shared_ptr<VectorLayer> layer, QVector<QPointF> v,
                      VectorLayer::EditGeometry t)
        : QUndoCommand(QObject::tr("Create feature")), m_doc(doc), m_layer(std::move(layer)), m_vertices(std::move(v)),
          m_type(t)
    {
    }
    void redo() override
    {
        if (m_index < 0)
            m_index = m_layer->appendFeature(m_vertices, m_type);
        else
            m_layer->setDeleted(m_index, false);
        m_doc->notifyAppearanceChanged();
    }
    void undo() override
    {
        m_layer->setDeleted(m_index, true);
        m_doc->notifyAppearanceChanged();
    }

private:
    MapDocument *m_doc;
    std::shared_ptr<VectorLayer> m_layer;
    QVector<QPointF> m_vertices;
    VectorLayer::EditGeometry m_type;
    int m_index = -1;
};

// A pasted feature: geometry plus the attribute values written when it is saved.
class PasteFeatureCommand : public QUndoCommand {
public:
    PasteFeatureCommand(MapDocument *doc, std::shared_ptr<VectorLayer> layer, QVector<QPointF> v, VectorLayer::EditGeometry t,
                        QVariantMap attrs)
        : QUndoCommand(QObject::tr("Paste feature")), m_doc(doc), m_layer(std::move(layer)), m_vertices(std::move(v)),
          m_type(t), m_attrs(std::move(attrs))
    {
    }
    void setParts(const QVector<QVector<QPointF>> &parts) { m_parts = parts; }
    void redo() override
    {
        if (m_index < 0) {
            m_index = m_layer->appendFeature(m_vertices, m_type);
            if (m_parts.size() > 1)
                m_layer->setGeometry(m_index, m_parts, {}, m_type == VectorLayer::EditGeometry::Polygon);
            if (!m_attrs.isEmpty())
                m_layer->setNewAttributes(m_index, m_attrs);
        } else {
            m_layer->setDeleted(m_index, false);
        }
        m_doc->notifyAppearanceChanged();
    }
    void undo() override
    {
        m_layer->setDeleted(m_index, true);
        m_doc->notifyAppearanceChanged();
    }

private:
    MapDocument *m_doc;
    std::shared_ptr<VectorLayer> m_layer;
    QVector<QPointF> m_vertices;
    VectorLayer::EditGeometry m_type;
    QVariantMap m_attrs;
    QVector<QVector<QPointF>> m_parts;
    int m_index = -1;
};

class AddMultipartCommand : public QUndoCommand {
public:
    AddMultipartCommand(MapDocument *doc, std::shared_ptr<VectorLayer> layer, QVector<QVector<QPointF>> parts,
                        VectorLayer::EditGeometry t)
        : QUndoCommand(QObject::tr("Create multipart feature")), m_doc(doc), m_layer(std::move(layer)),
          m_parts(std::move(parts)), m_type(t)
    {
    }
    void redo() override
    {
        if (m_index < 0) {
            m_index = m_layer->appendFeature(m_parts.first(), m_type);
            m_layer->setGeometry(m_index, m_parts, {}, m_type == VectorLayer::EditGeometry::Polygon);
        } else {
            m_layer->setDeleted(m_index, false);
        }
        m_doc->notifyAppearanceChanged();
    }
    void undo() override
    {
        m_layer->setDeleted(m_index, true);
        m_doc->notifyAppearanceChanged();
    }

private:
    MapDocument *m_doc;
    std::shared_ptr<VectorLayer> m_layer;
    QVector<QVector<QPointF>> m_parts;
    VectorLayer::EditGeometry m_type;
    int m_index = -1;
};

class DeleteFeaturesCommand : public QUndoCommand {
public:
    DeleteFeaturesCommand(MapDocument *doc, QList<QPair<std::shared_ptr<VectorLayer>, QVector<int>>> items)
        : QUndoCommand(QObject::tr("Delete features")), m_doc(doc), m_items(std::move(items))
    {
    }
    void redo() override { apply(true); }
    void undo() override { apply(false); }

private:
    void apply(bool deleted)
    {
        for (const auto &it : std::as_const(m_items))
            for (int i : it.second)
                it.first->setDeleted(i, deleted);
        m_doc->notifySelectionChanged(nullptr);
    }
    MapDocument *m_doc;
    QList<QPair<std::shared_ptr<VectorLayer>, QVector<int>>> m_items;
};

// Geometry of one feature, in map coordinates.
struct Geom {
    QVector<QVector<QPointF>> parts;
    QVector<QPointF> points;
    bool polygon = false;
};

// Sets several feature geometries at once; undo restores the previous ones.
// Attribute edit of one feature (Attributes pane): pending until Save, undoable like geometry.
class SetAttributesCommand : public QUndoCommand {
public:
    SetAttributesCommand(MapDocument *doc, std::shared_ptr<VectorLayer> layer, int index, QVariantMap values)
        : QUndoCommand(QObject::tr("Edit attributes")), m_doc(doc), m_layer(std::move(layer)), m_index(index),
          m_values(std::move(values))
    {
        const QVariantMap before = m_layer->pendingAttributes(m_index);
        for (auto it = m_values.cbegin(); it != m_values.cend(); ++it)
            m_before.insert(it.key(), before.contains(it.key()) ? QVariant::fromValue(before.value(it.key())) : QVariant());
        for (auto it = m_values.cbegin(); it != m_values.cend(); ++it)
            m_wasPending.insert(it.key(), before.contains(it.key()));
    }
    void redo() override
    {
        for (auto it = m_values.cbegin(); it != m_values.cend(); ++it)
            m_layer->setPendingAttribute(m_index, it.key(), it.value());
        m_doc->notifyAppearanceChanged();
    }
    void undo() override
    {
        for (auto it = m_values.cbegin(); it != m_values.cend(); ++it) {
            if (m_wasPending.value(it.key()))
                m_layer->setPendingAttribute(m_index, it.key(), m_before.value(it.key()));
            else
                m_layer->clearPendingAttribute(m_index, it.key());
        }
        m_doc->notifyAppearanceChanged();
    }

private:
    MapDocument *m_doc;
    std::shared_ptr<VectorLayer> m_layer;
    int m_index;
    QVariantMap m_values, m_before;
    QHash<QString, bool> m_wasPending;
};

class SetGeometriesCommand : public QUndoCommand {
public:
    struct Item {
        std::shared_ptr<VectorLayer> layer;
        int index;
        Geom before, after;
    };
    SetGeometriesCommand(MapDocument *doc, QVector<Item> items, const QString &label)
        : QUndoCommand(label), m_doc(doc), m_items(std::move(items))
    {
    }
    void redo() override { apply(true); }
    void undo() override { apply(false); }

private:
    void apply(bool after)
    {
        for (const Item &it : std::as_const(m_items)) {
            const Geom &g = after ? it.after : it.before;
            it.layer->setGeometry(it.index, g.parts, g.points, g.polygon);
        }
        m_doc->notifyAppearanceChanged();
    }
    MapDocument *m_doc;
    QVector<Item> m_items;
};

Geom geomOf(VectorLayer &l, int i) { return {l.parts(i), l.points(i), l.isPolygon(i)}; }

// Rings -> Polygon or MultiPolygon. Which rings are shells and which are holes is decided by
// containment (OGRGeometryFactory::organizePolygons), so multi-part results stay valid.
std::unique_ptr<OGRGeometry> polygonFromRings(const QVector<QVector<QPointF>> &rings)
{
    std::vector<OGRGeometry *> polys;
    for (const auto &part : rings) {
        auto ring = new OGRLinearRing();
        for (const QPointF &p : part)
            ring->addPoint(p.x(), p.y());
        ring->closeRings();
        auto *poly = new OGRPolygon();
        poly->addRingDirectly(ring);
        polys.push_back(poly);
    }
    if (polys.size() == 1)
        return std::unique_ptr<OGRGeometry>(polys.front());
    int valid = FALSE;
    const char *opts[] = {"METHOD=DEFAULT", nullptr};
    return std::unique_ptr<OGRGeometry>(
        OGRGeometryFactory::organizePolygons(polys.data(), static_cast<int>(polys.size()), &valid, opts));
}

// OGR geometry (map coordinates) -> Geom.
void appendOgr(const OGRGeometry *g, Geom &out)
{
    switch (wkbFlatten(g->getGeometryType())) {
    case wkbPoint: out.points.append(QPointF(g->toPoint()->getX(), g->toPoint()->getY())); break;
    case wkbLineString:
    case wkbLinearRing: {
        QVector<QPointF> part;
        const auto *ls = g->toSimpleCurve();
        for (int i = 0; i < ls->getNumPoints(); ++i)
            part.append(QPointF(ls->getX(i), ls->getY(i)));
        out.parts.append(part);
        break;
    }
    case wkbPolygon:
        out.polygon = true;
        for (const OGRLinearRing *r : *g->toPolygon())
            appendOgr(r, out);
        break;
    case wkbMultiPoint:
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection:
        for (const OGRGeometry *p : *g->toGeometryCollection())
            appendOgr(p, out);
        break;
    default: break;
    }
}

std::unique_ptr<OGRGeometry> toOgr(const Geom &g)
{
    if (!g.points.isEmpty()) {
        if (g.points.size() == 1)
            return std::make_unique<OGRPoint>(g.points[0].x(), g.points[0].y());
        auto mp = std::make_unique<OGRMultiPoint>();
        for (const QPointF &p : g.points)
            mp->addGeometry(std::make_unique<OGRPoint>(p.x(), p.y()));
        return mp;
    }
    if (g.polygon)
        return polygonFromRings(g.parts);
    if (g.parts.size() == 1) {
        auto ls = std::make_unique<OGRLineString>();
        for (const QPointF &p : g.parts[0])
            ls->addPoint(p.x(), p.y());
        return ls;
    }
    auto ml = std::make_unique<OGRMultiLineString>();
    for (const auto &part : g.parts) {
        auto ls = std::make_unique<OGRLineString>();
        for (const QPointF &p : part)
            ls->addPoint(p.x(), p.y());
        ml->addGeometry(std::move(ls));
    }
    return ml;
}

// Splits a line at every point where it meets cutter. GEOS Difference does not break a line at a
// crossing point (the difference is still the whole line), so node both with Union and keep the
// pieces that lie on the original line.
std::unique_ptr<OGRGeometry> splitLine(const OGRGeometry *line, const OGRGeometry *cutter)
{
    std::unique_ptr<OGRGeometry> noded(line->Union(cutter));
    if (!noded)
        return nullptr;
    auto out = std::make_unique<OGRMultiLineString>();
    auto keep = [&](const OGRGeometry *g) {
        if (wkbFlatten(g->getGeometryType()) != wkbLineString)
            return;
        // A noded piece belongs to the original line when its midpoint lies on it.
        const auto *ls = g->toLineString();
        OGRPoint mid;
        ls->Value(ls->get_Length() / 2, &mid);
        if (line->Distance(&mid) < 1e-7)
            out->addGeometry(g);
    };
    if (OGR_GT_IsSubClassOf(wkbFlatten(noded->getGeometryType()), wkbGeometryCollection))
        for (const OGRGeometry *g : *noded->toGeometryCollection())
            keep(g);
    else
        keep(noded.get());
    // Re-join pieces that GEOS split only at vertices of the line itself.
    std::unique_ptr<OGRGeometry> merged(out->clone());
    return merged;
}

// Builds an OGR geometry for a feature (map coordinates) matching the layer's geometry type.

std::unique_ptr<OGRGeometry> buildGeometry(VectorLayer &layer, int i, OGRwkbGeometryType target)
{
    std::unique_ptr<OGRGeometry> g;
    const QVector<QPointF> pts = layer.points(i);
    if (!pts.isEmpty()) {
        if (pts.size() == 1) {
            g = std::make_unique<OGRPoint>(pts[0].x(), pts[0].y());
        } else {
            auto mp = std::make_unique<OGRMultiPoint>();
            for (const QPointF &p : pts)
                mp->addGeometry(std::make_unique<OGRPoint>(p.x(), p.y()));
            g = std::move(mp);
        }
    } else if (layer.isPolygon(i)) {
        g = polygonFromRings(layer.parts(i));
    } else {
        const auto parts = layer.parts(i);
        if (parts.size() == 1) {
            auto ls = std::make_unique<OGRLineString>();
            for (const QPointF &p : parts[0])
                ls->addPoint(p.x(), p.y());
            g = std::move(ls);
        } else {
            auto ml = std::make_unique<OGRMultiLineString>();
            for (const auto &part : parts) {
                auto ls = std::make_unique<OGRLineString>();
                for (const QPointF &p : part)
                    ls->addPoint(p.x(), p.y());
                ml->addGeometry(std::move(ls));
            }
            g = std::move(ml);
        }
    }
    // Promote single parts to the layer's multi type (Polygon -> MultiPolygon for GDB-derived
    // layers). Never demote a real multi-part geometry: that would merge parts into one invalid shape.
    const OGRwkbGeometryType have = wkbFlatten(g->getGeometryType()), want = wkbFlatten(target);
    if (want != wkbUnknown && want != have && OGR_GT_IsSubClassOf(want, wkbGeometryCollection))
        g.reset(OGRGeometryFactory::forceTo(g.release(), want));
    return g;
}

} // namespace

EditSession::EditSession(MapDocument *doc, QUndoStack *undo, QObject *parent)
    : QObject(parent), m_doc(doc), m_undo(undo)
{
    connect(m_undo, &QUndoStack::indexChanged, this, &EditSession::editsChanged);
    connect(m_undo, &QUndoStack::cleanChanged, this, &EditSession::editsChanged);
}

void EditSession::setWorkspace(const QString &dir, const QString &name)
{
    QDir().mkpath(dir);
    m_gpkg = QDir(dir).filePath(sanitize(name) + QStringLiteral("_edits.gpkg"));
}

QString EditSession::enableEditing(int index)
{
    auto layer = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(index));
    if (!layer)
        return tr("Only feature layers can be edited.");
    if (isEnterprise(layer.get())) {
        const QString db = enterprise::databaseOfSource(layer->source);
        if (enterprise::isReadOnlySource(layer->source))
            return tr("%1 is in the database %2, which is read-only in GEOX. No changes can be made to it.")
                .arg(layer->name, db);
        if (const QString e = enableEsriEditing(layer.get()); e != QLatin1String("not-esri")) {
            if (!e.isEmpty())
                return e;
            layer->setEditable(true);
            Q_EMIT message(tr("Editing %1 directly in the geodatabase %2. Save writes your edits to the server.")
                               .arg(layer->name, db));
            Q_EMIT editsChanged();
            return {};
        }
        // Shared database: edit in place (that is what makes edits visible to other users).
        QString err;
        const QHash<qint64, int> revs = readRevisions(layer.get(), &err);
        if (!err.isEmpty())
            return err;
        m_baseRev[layer.get()] = revs;
        layer->setEditable(true);
        Q_EMIT message(tr("Editing %1 in the shared database. Other users see your changes when you Save.").arg(layer->name));
        Q_EMIT editsChanged();
        return {};
    }
    if (QFileInfo(layer->source) == QFileInfo(m_gpkg)) {
        layer->setEditable(true);
        Q_EMIT editsChanged();
        return {};
    }

    // Copy the source layer into the working GeoPackage (never write to the source).
    GDALDatasetUniquePtr src(GDALDataset::Open(gdal::openName(layer->source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!src)
        return tr("Cannot open %1: %2").arg(layer->source, gdal::lastErrorMessage());
    QString outName = sanitize(layer->subLayer.isEmpty() ? layer->name : layer->subLayer);
    if (QFileInfo::exists(m_gpkg)) {
        GDALDatasetUniquePtr existing(GDALDataset::Open(m_gpkg.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
        const QString base = outName;
        for (int n = 2; existing && existing->GetLayerByName(outName.toUtf8().constData()); ++n)
            outName = QStringLiteral("%1_%2").arg(base).arg(n);
    }
    QList<QByteArray> args{"-f", "GPKG", "-nln", outName.toUtf8(), "-preserve_fid"};
    if (QFileInfo::exists(m_gpkg))
        args << "-update";
    if (!layer->subLayer.isEmpty())
        args << layer->subLayer.toUtf8();
    std::vector<char *> argv;
    for (QByteArray &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    GDALVectorTranslateOptions *opts = GDALVectorTranslateOptionsNew(argv.data(), nullptr);
    GDALDatasetH srcH = GDALDataset::ToHandle(src.get());
    int usage = 0;
    CPLErrorReset();
    GDALDatasetH out = GDALVectorTranslate(m_gpkg.toUtf8().constData(), nullptr, 1, &srcH, opts, &usage);
    GDALVectorTranslateOptionsFree(opts);
    if (!out)
        return tr("Cannot create the working copy: %1").arg(gdal::lastErrorMessage());
    GDALClose(out);

    std::atomic_bool cancel{false};
    VectorLayer::LoadResult r = VectorLayer::load(m_gpkg, outName, m_doc->crs(), cancel);
    if (!r.layer)
        return r.error;
    // Same look as the original: symbol, Unique Values / Graduated classes (e.g. subtypes), labels.
    r.layer->copyStyleFrom(*layer);
    if (layer->renderer() != VectorLayer::Renderer::SingleSymbol && !layer->rendererField().isEmpty()) {
        QString err;
        if (auto src = AttributeSource::open(m_gpkg, outName, &err)) {
            QVector<qint64> fids(r.layer->featureCount());
            for (int i = 0; i < fids.size(); ++i)
                fids[i] = r.layer->fid(i);
            r.layer->reclassify(src->column(layer->rendererField(), fids));
        }
    }
    r.layer->originSource = layer->catalogSource();
    r.layer->originLayer = layer->catalogLayer();
    // A File Geodatabase layer keeps its name: Save writes into the .gdb itself (like Pro).
    r.layer->name = m_writeToSource && r.layer->originSource.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive)
                        ? layer->name
                        : layer->name + tr(" (edit)");
    r.layer->setEditable(true);
    r.layer->visible = layer->visible;
    r.layer->selectable = layer->selectable; // the working copy keeps List By Selection / Snapping
    r.layer->snappable = layer->snappable;
    r.layer->group = layer->group; // the working copy stays in the layer's group
    r.layer->groupVisible = layer->groupVisible;
    m_doc->removeLayer(index);
    m_doc->insertLayer(index, r.layer);
    if (m_writeToSource && r.layer->originSource.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        Q_EMIT message(tr("Editing %1. Save writes your edits into %2 (a verified backup is made first).")
                           .arg(layer->name, QDir::toNativeSeparators(r.layer->originSource)));
    else
        Q_EMIT message(tr("Editing a working copy of %1 in %2. The original data is not modified.")
                           .arg(layer->name, QDir::toNativeSeparators(m_gpkg)));
    Q_EMIT editsChanged();
    return {};
}

QString EditSession::createFeatureClass(const QString &rawName, VectorLayer::EditGeometry type)
{
    const QString name = sanitize(rawName);
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    GDALDatasetUniquePtr ds;
    if (QFileInfo::exists(m_gpkg))
        ds.reset(GDALDataset::Open(m_gpkg.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    else if (drv)
        ds.reset(drv->Create(m_gpkg.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!ds)
        return tr("Cannot open the working GeoPackage %1: %2").arg(m_gpkg, gdal::lastErrorMessage());
    if (ds->GetLayerByName(name.toUtf8().constData()))
        return tr("A feature class named %1 already exists.").arg(name);

    OGRSpatialReference srs;
    srs.SetFromUserInput(m_doc->crs().toUtf8().constData());
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    // Lines and polygons are created multi-part (like File Geodatabase feature classes), so Split,
    // Merge and Repair results are always storable.
    const OGRwkbGeometryType gt = type == VectorLayer::EditGeometry::Point        ? wkbPoint
                                  : type == VectorLayer::EditGeometry::Multipoint ? wkbMultiPoint
                                  : type == VectorLayer::EditGeometry::Line       ? wkbMultiLineString
                                                                                  : wkbMultiPolygon;
    OGRLayer *lyr = ds->CreateLayer(name.toUtf8().constData(), &srs, gt, nullptr);
    if (!lyr)
        return tr("Cannot create %1: %2").arg(name, gdal::lastErrorMessage());
    OGRFieldDefn nameField("Name", OFTString);
    nameField.SetWidth(255);
    lyr->CreateField(&nameField);
    ds.reset(); // flush

    std::atomic_bool cancel{false};
    VectorLayer::LoadResult r = VectorLayer::load(m_gpkg, name, m_doc->crs(), cancel);
    if (!r.layer)
        return r.error;
    r.layer->setEditable(true);
    m_doc->addLayer(r.layer);
    Q_EMIT editsChanged();
    return {};
}

void EditSession::addFeature(const std::shared_ptr<VectorLayer> &layer, const QVector<QPointF> &vertices,
                             VectorLayer::EditGeometry type)
{
    if (!layer || !layer->isEditable())
        return;
    m_undo->push(new AddFeatureCommand(m_doc, layer, vertices, type));
}

void EditSession::addMultipartFeature(const std::shared_ptr<VectorLayer> &layer, const QVector<QVector<QPointF>> &parts,
                                      VectorLayer::EditGeometry type)
{
    if (!layer || parts.isEmpty())
        return;
    if (parts.size() == 1) {
        addFeature(layer, parts.first(), type);
        return;
    }
    m_undo->push(new AddMultipartCommand(m_doc, layer, parts, type));
    Q_EMIT editsChanged();
}

void EditSession::deleteSelected()
{
    QList<QPair<std::shared_ptr<VectorLayer>, QVector<int>>> items;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (vl && vl->isEditable() && vl->selectedCount())
            items.append({vl, vl->selectedIndexes()});
    }
    if (items.isEmpty()) {
        Q_EMIT message(tr("Select features in an editable layer first."));
        return;
    }
    m_undo->push(new DeleteFeaturesCommand(m_doc, items));
}

void EditSession::transformSelected(const std::function<QPointF(const QPointF &)> &f, const QString &label)
{
    QVector<SetGeometriesCommand::Item> items;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable())
            continue;
        for (int i : vl->selectedIndexes()) {
            Geom before = geomOf(*vl, i), after = before;
            for (auto &part : after.parts)
                for (QPointF &p : part)
                    p = f(p);
            for (QPointF &p : after.points)
                p = f(p);
            items.append({vl, i, before, after});
        }
    }
    if (items.isEmpty()) {
        Q_EMIT message(tr("Select features in an editable layer first."));
        return;
    }
    m_undo->push(new SetGeometriesCommand(m_doc, items, label));
}

QRectF EditSession::selectionBounds() const
{
    QRectF r;
    bool has = false;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable() || !vl->selectedCount())
            continue;
        const QRectF e = vl->selectionExtent();
        r = has ? QRectF(QPointF(std::min(r.left(), e.left()), std::min(r.top(), e.top())),
                         QPointF(std::max(r.right(), e.right()), std::max(r.bottom(), e.bottom())))
                : e;
        has = true;
    }
    return r;
}

void EditSession::moveSelected(const QPointF &delta)
{
    transformSelected([delta](const QPointF &p) { return p + delta; }, tr("Move"));
}

void EditSession::rotateSelected(double degrees)
{
    const QPointF c = selectionBounds().center();
    const double a = degrees * std::numbers::pi / 180.0, cs = std::cos(a), sn = std::sin(a);
    transformSelected(
        [c, cs, sn](const QPointF &p) {
            const QPointF d = p - c;
            return c + QPointF(d.x() * cs - d.y() * sn, d.x() * sn + d.y() * cs);
        },
        tr("Rotate"));
}

void EditSession::scaleSelected(double factor)
{
    const QPointF c = selectionBounds().center();
    transformSelected([c, factor](const QPointF &p) { return c + (p - c) * factor; }, tr("Scale"));
}

void EditSession::replaceGeometry(const std::shared_ptr<VectorLayer> &layer, int index,
                                  const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points, bool polygon,
                                  const QString &label)
{
    if (!layer || !layer->isEditable())
        return;
    SetGeometriesCommand::Item item{layer, index, geomOf(*layer, index), Geom{parts, points, polygon}};
    m_undo->push(new SetGeometriesCommand(m_doc, {item}, label));
}

QString EditSession::mergeSelected()
{
    std::shared_ptr<VectorLayer> target;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (vl && vl->isEditable() && vl->selectedCount() >= 2) {
            if (target)
                return tr("Select features from one layer only to merge.");
            target = vl;
        }
    }
    if (!target)
        return tr("Select two or more features in one editable layer.");

    const QVector<int> sel = target->selectedIndexes();
    std::unique_ptr<OGRGeometry> merged = toOgr(geomOf(*target, sel[0]));
    for (int k = 1; k < sel.size(); ++k) {
        std::unique_ptr<OGRGeometry> g = toOgr(geomOf(*target, sel[k]));
        std::unique_ptr<OGRGeometry> u(merged->Union(g.get()));
        if (!u)
            return tr("The geometries could not be merged: %1").arg(gdal::lastErrorMessage());
        merged = std::move(u);
    }
    if (auto *ml = dynamic_cast<OGRMultiLineString *>(merged.get())) {
        // Join touching line parts into one line where possible (Pro merges into a single part).
        std::unique_ptr<OGRGeometry> joined(ml->clone());
        if (OGRGeometry *lm = OGRGeometryFactory::forceToLineString(joined.release(), false))
            merged.reset(lm);
    }
    Geom result;
    appendOgr(merged.get(), result);
    result.polygon = target->isPolygon(sel[0]);

    // Survivor = first selected feature (keeps its FID/attributes); the others are deleted.
    m_undo->beginMacro(tr("Merge"));
    m_undo->push(new SetGeometriesCommand(m_doc, {{target, sel[0], geomOf(*target, sel[0]), result}}, tr("Merge")));
    m_undo->push(new DeleteFeaturesCommand(m_doc, {{target, sel.mid(1)}}));
    m_undo->endMacro();
    return {};
}

QString EditSession::reshapeSelected(const QVector<QPointF> &sketch)
{
    if (sketch.size() < 2)
        return tr("Draw a reshape line with at least two vertices.");
    std::shared_ptr<VectorLayer> layer;
    int index = -1;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (vl && vl->isEditable() && vl->selectedCount() == 1) {
            layer = vl;
            index = vl->selectedIndexes().first();
            break;
        }
    }
    if (!layer)
        return tr("Select exactly one line or polygon of an editable layer to reshape.");
    const Geom g = geomOf(*layer, index);
    if (!g.points.isEmpty())
        return tr("Points cannot be reshaped; use Move or Edit Vertices.");

    Geom result = g;
    if (!g.polygon) {
        // Lines: replace the section between the projections of the sketch's ends.
        QVector<QPointF> line = g.parts.value(0);
        auto project = [&line](const QPointF &p, int &seg) {
            double best = 1e300;
            QPointF bestPt;
            for (int k = 0; k + 1 < line.size(); ++k) {
                const QPointF a = line[k], b = line[k + 1], ab = b - a;
                const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
                const double t = len2 > 0 ? std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2, 0.0, 1.0) : 0;
                const QPointF c = a + t * ab;
                const double d = std::hypot(p.x() - c.x(), p.y() - c.y());
                if (d < best) {
                    best = d;
                    bestPt = c;
                    seg = k;
                }
            }
            return bestPt;
        };
        QVector<QPointF> s = sketch;
        int segA = 0, segB = 0;
        project(s.first(), segA);
        project(s.last(), segB);
        if (segA > segB) {
            std::reverse(s.begin(), s.end());
            std::swap(segA, segB);
        }
        QVector<QPointF> out = line.mid(0, segA + 1);
        out += s;
        out += line.mid(segB + 1);
        result.parts = {out};
    } else {
        std::unique_ptr<OGRGeometry> poly = toOgr(g);
        std::unique_ptr<OGRGeometry> cut = toOgr(Geom{{sketch}, {}, false});
        std::unique_ptr<OGRGeometry> boundary(poly->Boundary());
        std::unique_ptr<OGRGeometry> noded(boundary ? boundary->Union(cut.get()) : nullptr);
        std::unique_ptr<OGRGeometry> pieces(noded ? noded->Polygonize() : nullptr);
        if (!pieces)
            return tr("The reshape line must cross the polygon boundary.");
        std::unique_ptr<OGRGeometry> outside, largestInside;
        double largest = -1;
        for (const OGRGeometry *p : *pieces->toGeometryCollection()) {
            if (!poly->Contains(p)) {
                outside.reset(outside ? outside->Union(p) : p->clone());
            } else if (p->toPolygon()->get_Area() > largest) {
                largest = p->toPolygon()->get_Area();
                largestInside.reset(p->clone());
            }
        }
        std::unique_ptr<OGRGeometry> shaped;
        if (outside)
            shaped.reset(poly->Union(outside.get())); // sketch went out and came back: grow
        else if (largestInside && largestInside->toPolygon()->get_Area() < poly->toPolygon()->get_Area() - 1e-12)
            shaped = std::move(largestInside);         // sketch cut across: keep the larger part
        if (!shaped)
            return tr("The reshape line must leave and re-enter the polygon (or cut across it).");
        result = Geom{};
        appendOgr(shaped.get(), result);
        result.polygon = true;
    }
    m_undo->push(new SetGeometriesCommand(m_doc, {{layer, index, g, result}}, tr("Reshape")));
    return {};
}

QString EditSession::repairGeometry(int *repairedOut)
{
    QVector<SetGeometriesCommand::Item> items;
    bool anyEditable = false;
    // With a selection anywhere, only selected features are repaired (before 0.19.0 an editable layer
    // with nothing selected had all its features repaired too, even when another layer had a selection).
    bool anySelected = false;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable() && vl->selectedCount())
            anySelected = true;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable())
            continue;
        anyEditable = true;
        QVector<int> targets = vl->selectedIndexes();
        if (targets.isEmpty() && anySelected)
            continue;
        if (targets.isEmpty())
            for (int i = 0; i < vl->featureCount(); ++i)
                if (!vl->isDeleted(i))
                    targets.append(i);
        for (int i : targets) {
            const Geom before = geomOf(*vl, i);
            Geom cleaned = before;
            bool changed = false;
            for (auto &part : cleaned.parts) {
                QVector<QPointF> dedup;
                for (const QPointF &p : part)
                    if (dedup.isEmpty() || dedup.last() != p)
                        dedup.append(p);
                if (dedup.size() != part.size()) {
                    part = dedup;
                    changed = true;
                }
            }
            std::unique_ptr<OGRGeometry> g = toOgr(cleaned);
            if (g && !g->IsValid()) {
                std::unique_ptr<OGRGeometry> fixed(g->MakeValid());
                if (fixed) {
                    Geom f;
                    appendOgr(fixed.get(), f);
                    f.polygon = cleaned.polygon && (f.points.isEmpty());
                    if (!f.parts.isEmpty() || !f.points.isEmpty()) {
                        cleaned = f;
                        changed = true;
                    }
                }
            }
            if (changed)
                items.append({vl, i, before, cleaned});
        }
    }
    if (!anyEditable)
        return tr("Repair Geometry works on editable layers (Edit ▸ Create ▸ Edit Selected Layer).");
    if (repairedOut)
        *repairedOut = items.size();
    if (items.isEmpty()) {
        Q_EMIT message(tr("No geometry needed repair."));
        return {};
    }
    m_undo->push(new SetGeometriesCommand(m_doc, items, tr("Repair Geometry")));
    Q_EMIT message(tr("Repaired %n feature(s).", nullptr, items.size()));
    return {};
}

namespace {
// The polygonal parts of a GEOS result (a difference can also return lines or points where shapes touch).
std::unique_ptr<OGRGeometry> polygonalParts(const OGRGeometry *g)
{
    if (!g)
        return {};
    const OGRwkbGeometryType t = wkbFlatten(g->getGeometryType());
    if (t == wkbPolygon || t == wkbMultiPolygon)
        return std::unique_ptr<OGRGeometry>(g->clone());
    auto mp = std::make_unique<OGRMultiPolygon>();
    if (OGR_GT_IsSubClassOf(t, wkbGeometryCollection))
        for (const OGRGeometry *p : *g->toGeometryCollection()) {
            const OGRwkbGeometryType pt = wkbFlatten(p->getGeometryType());
            if (pt == wkbPolygon)
                mp->addGeometry(p);
            else if (pt == wkbMultiPolygon)
                for (const OGRPolygon *q : *p->toMultiPolygon())
                    mp->addGeometry(q);
        }
    if (mp->IsEmpty())
        return {};
    return mp;
}

std::unique_ptr<OGRGeometry> fromWkt(const QString &wkt)
{
    OGRGeometry *g = nullptr;
    const QByteArray w = wkt.toUtf8();
    if (OGRGeometryFactory::createFromWkt(w.constData(), nullptr, &g) != OGRERR_NONE)
        return {};
    return std::unique_ptr<OGRGeometry>(g);
}
} // namespace

QString EditSession::subtractFromFeature(const std::shared_ptr<VectorLayer> &layer, int index, const QString &wkt, const QString &label)
{
    if (!layer || !layer->isEditable())
        return tr("The layer is not editable.");
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    if (index < 0 || index >= layer->featureCount() || layer->isDeleted(index))
        return tr("The feature is no longer in %1.").arg(layer->name);
    if (!layer->isPolygon(index))
        return tr("Subtract works on polygons.");
    std::unique_ptr<OGRGeometry> cutter = fromWkt(wkt);
    if (!cutter || cutter->IsEmpty())
        return tr("The error has no area to subtract.");
    const Geom before = geomOf(*layer, index);
    std::unique_ptr<OGRGeometry> g = toOgr(before);
    if (!g)
        return tr("The feature has no shape.");
    CPLPushErrorHandler(CPLQuietErrorHandler);
    std::unique_ptr<OGRGeometry> diff(g->Difference(cutter.get()));
    CPLPopErrorHandler();
    std::unique_ptr<OGRGeometry> rest = polygonalParts(diff.get());
    if (!diff)
        return tr("The area could not be subtracted (invalid geometry? Repair it first).");
    if (!rest || rest->IsEmpty())
        return tr("Subtracting would remove the whole feature. Delete it instead if that is intended.");
    Geom after;
    appendOgr(rest.get(), after);
    after.polygon = true;
    m_undo->push(new SetGeometriesCommand(m_doc, {{layer, index, before, after}}, label));
    return {};
}

QString EditSession::createFeatureFromWkt(const std::shared_ptr<VectorLayer> &layer, const QString &wkt, const QString &label)
{
    if (!layer || !layer->isEditable())
        return tr("The layer is not editable.");
    std::unique_ptr<OGRGeometry> g = polygonalParts(fromWkt(wkt).get());
    if (!g || g->IsEmpty())
        return tr("The error has no area to make a feature from.");
    Geom shape;
    appendOgr(g.get(), shape);
    ClipFeature f;
    f.parts = shape.parts;
    f.type = VectorLayer::EditGeometry::Polygon;
    f.layerName = layer->name;
    return addFeatures(layer, {f}, VectorLayer::GeometryKind::Polygon, {}, false, false, label);
}

namespace {
bool pointFromWkt(const QString &wkt, QPointF *p)
{
    std::unique_ptr<OGRGeometry> g = fromWkt(wkt);
    if (!g || g->IsEmpty() || wkbFlatten(g->getGeometryType()) != wkbPoint)
        return false;
    *p = QPointF(g->toPoint()->getX(), g->toPoint()->getY());
    return true;
}

double dist(const QPointF &a, const QPointF &b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

// Intersection of segments PQ and AB: t along PQ, u along AB (both 0..1 inside).
bool segCross(const QPointF &p, const QPointF &q, const QPointF &a, const QPointF &b, double *t, double *u)
{
    const double rx = q.x() - p.x(), ry = q.y() - p.y(), sx = b.x() - a.x(), sy = b.y() - a.y();
    const double den = rx * sy - ry * sx;
    if (std::abs(den) < 1e-18)
        return false;
    *t = ((a.x() - p.x()) * sy - (a.y() - p.y()) * sx) / den;
    *u = ((a.x() - p.x()) * ry - (a.y() - p.y()) * rx) / den;
    return *u >= -1e-12 && *u <= 1 + 1e-12;
}

QPointF closestOnSegment(const QPointF &p, const QPointF &a, const QPointF &b)
{
    const double dx = b.x() - a.x(), dy = b.y() - a.y(), l2 = dx * dx + dy * dy;
    if (l2 == 0)
        return a;
    const double t = std::clamp(((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / l2, 0.0, 1.0);
    return QPointF(a.x() + t * dx, a.y() + t * dy);
}
} // namespace

QVector<int> EditSession::lineEndsAt(const std::shared_ptr<VectorLayer> &layer, const QString &pointWkt, double tol) const
{
    QVector<int> out;
    QPointF p;
    if (!layer || !pointFromWkt(pointWkt, &p))
        return out;
    for (int i = 0; i < layer->featureCount(); ++i) {
        if (layer->isDeleted(i) || layer->isPolygon(i))
            continue;
        const Geom g = geomOf(*layer, i);
        for (const QVector<QPointF> &part : g.parts)
            if (part.size() >= 2 && (dist(part.first(), p) <= tol || dist(part.last(), p) <= tol)) {
                out << i;
                break;
            }
    }
    return out;
}

QString EditSession::fixLineEnd(const std::shared_ptr<VectorLayer> &layer, int index, const QString &pointWkt, EndFix how,
                                double maxDistance, const QString &label)
{
    if (!layer || !layer->isEditable())
        return tr("The layer is not editable.");
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    if (index < 0 || index >= layer->featureCount() || layer->isDeleted(index) || layer->isPolygon(index))
        return tr("The line is no longer in %1.").arg(layer->name);
    QPointF end;
    if (!pointFromWkt(pointWkt, &end))
        return tr("The error is not a line end.");
    const Geom before = geomOf(*layer, index);
    // The part and end of the line at the error.
    int part = -1;
    bool atStart = false;
    double best = std::numeric_limits<double>::max();
    for (int k = 0; k < before.parts.size(); ++k) {
        const QVector<QPointF> &pl = before.parts[k];
        if (pl.size() < 2)
            continue;
        if (const double d = dist(pl.first(), end); d < best) {
            best = d;
            part = k;
            atStart = true;
        }
        if (const double d = dist(pl.last(), end); d < best) {
            best = d;
            part = k;
            atStart = false;
        }
    }
    if (part < 0)
        return tr("The line has no end here.");
    QVector<QPointF> line = before.parts[part];
    if (atStart)
        std::reverse(line.begin(), line.end()); // work on the last vertex; reversed back at the end
    const QPointF e = line.last();

    // Target segments: the other features' lines and polygon boundaries, and the line's own other parts.
    // Target segments: lines and polygon boundaries of this layer (its other features, and the line's own
    // other parts) and of every other visible line / polygon layer on the map.
    QVector<QPair<QPointF, QPointF>> targets;
    const QRectF near(e.x() - maxDistance, e.y() - maxDistance, 2 * maxDistance, 2 * maxDistance);
    QRectF lineBox; // Trim walks the whole line: every segment near it can be a crossing
    for (const QPointF &v : line)
        lineBox = lineBox.isNull() ? QRectF(v, QSizeF(1e-9, 1e-9)) : lineBox.united(QRectF(v, QSizeF(1e-9, 1e-9)));
    const QRectF reach = how == EndFix::Trim ? lineBox : near;
    for (const MapLayerPtr &ml : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(ml);
        if (!vl || (vl != layer && (!vl->visible || vl->geometryKind() == VectorLayer::GeometryKind::Point)))
            continue;
        for (int i = 0; i < vl->featureCount(); ++i) {
            if (vl->isDeleted(i))
                continue;
            const Geom g = geomOf(*vl, i);
            for (int k = 0; k < g.parts.size(); ++k) {
                if (vl == layer && i == index && k == part)
                    continue;
                const QVector<QPointF> &pl = g.parts[k];
                for (int v = 0; v + 1 < pl.size(); ++v) {
                    const QRectF box = QRectF(pl[v], pl[v + 1]).normalized().adjusted(-1e-9, -1e-9, 1e-9, 1e-9);
                    if (box.intersects(reach))
                        targets.append({pl[v], pl[v + 1]});
                }
            }
        }
    }
    if (targets.isEmpty())
        return tr("No other line within %1.").arg(maxDistance);

    QVector<QPointF> fixed = line;
    if (how == EndFix::Snap) {
        // The nearest vertex within the distance, else the nearest point on a segment.
        double bv = std::numeric_limits<double>::max(), bs = bv;
        QPointF vtx, onSeg;
        for (const auto &[a, b] : targets) {
            for (const QPointF &c : {a, b})
                if (const double d = dist(c, e); d < bv) {
                    bv = d;
                    vtx = c;
                }
            const QPointF c = closestOnSegment(e, a, b);
            if (const double d = dist(c, e); d < bs) {
                bs = d;
                onSeg = c;
            }
        }
        if (bv <= maxDistance)
            fixed.last() = vtx;
        else if (bs <= maxDistance)
            fixed.last() = onSeg;
        else
            return tr("Nothing to snap to within %1 (nearest: %2).").arg(maxDistance).arg(bs);
    } else if (how == EndFix::Extend) {
        const QPointF prev = line[line.size() - 2];
        const double len = dist(prev, e);
        if (len == 0)
            return tr("The last segment has no length; repair the geometry first.");
        const QPointF far(e.x() + (e.x() - prev.x()) / len * maxDistance, e.y() + (e.y() - prev.y()) / len * maxDistance);
        double bt = std::numeric_limits<double>::max();
        for (const auto &[a, b] : targets) {
            double t = 0, u = 0;
            if (segCross(e, far, a, b, &t, &u) && t > 1e-12 && t <= 1 && t < bt)
                bt = t;
        }
        if (bt > 1)
            return tr("The line does not reach another line within %1 in its direction.").arg(maxDistance);
        fixed.append(QPointF(e.x() + (far.x() - e.x()) * bt, e.y() + (far.y() - e.y()) * bt));
    } else { // Trim: cut back to the first crossing seen from the end
        double walked = 0;
        bool cut = false;
        for (int v = line.size() - 1; v > 0 && !cut; --v) {
            const QPointF q = line[v], p = line[v - 1]; // walking from q towards p
            double bt = 2;
            for (const auto &[a, b] : targets) {
                double t = 0, u = 0;
                if (segCross(q, p, a, b, &t, &u) && t > 1e-9 && t <= 1 && t < bt)
                    bt = t;
            }
            if (bt <= 1) {
                const QPointF x(q.x() + (p.x() - q.x()) * bt, q.y() + (p.y() - q.y()) * bt);
                if (walked + dist(q, x) > maxDistance)
                    return tr("The first crossing is %1 from the end, more than %2.").arg(walked + dist(q, x)).arg(maxDistance);
                fixed = line.mid(0, v);
                fixed.append(x);
                cut = true;
            }
            walked += dist(q, p);
            if (walked > maxDistance)
                break;
        }
        if (!cut)
            return tr("The line does not cross another line within %1 of its end.").arg(maxDistance);
    }
    if (atStart)
        std::reverse(fixed.begin(), fixed.end());
    Geom after = before;
    after.parts[part] = fixed;
    m_undo->push(new SetGeometriesCommand(m_doc, {{layer, index, before, after}}, label));
    return {};
}

QString EditSession::keepOverlapIn(const std::shared_ptr<VectorLayer> &layer, int index, const QString &wkt, const QString &label)
{
    if (!layer || !layer->isEditable())
        return tr("The layer is not editable.");
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    if (index < 0 || index >= layer->featureCount() || layer->isDeleted(index) || !layer->isPolygon(index))
        return tr("The polygon is no longer in %1.").arg(layer->name);
    std::unique_ptr<OGRGeometry> area = polygonalParts(fromWkt(wkt).get());
    if (!area || area->IsEmpty())
        return tr("The error has no area.");
    OGREnvelope env;
    area->getEnvelope(&env);
    QVector<SetGeometriesCommand::Item> items;
    // The kept feature gets the whole area (it normally has it already; this also closes slivers).
    {
        const Geom before = geomOf(*layer, index);
        std::unique_ptr<OGRGeometry> g = toOgr(before);
        CPLPushErrorHandler(CPLQuietErrorHandler);
        std::unique_ptr<OGRGeometry> u(g ? g->Union(area.get()) : nullptr);
        CPLPopErrorHandler();
        std::unique_ptr<OGRGeometry> poly = polygonalParts(u.get());
        if (!poly)
            return tr("The area could not be added to this feature (invalid geometry? Repair it first).");
        Geom after;
        appendOgr(poly.get(), after);
        after.polygon = true;
        items.append({layer, index, before, after});
    }
    int others = 0;
    for (int i = 0; i < layer->featureCount(); ++i) {
        if (i == index || layer->isDeleted(i) || !layer->isPolygon(i))
            continue;
        const Geom before = geomOf(*layer, i);
        std::unique_ptr<OGRGeometry> g = toOgr(before);
        if (!g)
            continue;
        OGREnvelope ge;
        g->getEnvelope(&ge);
        if (!ge.Intersects(env) || !g->Intersects(area.get()))
            continue;
        CPLPushErrorHandler(CPLQuietErrorHandler);
        std::unique_ptr<OGRGeometry> inter(g->Intersection(area.get()));
        std::unique_ptr<OGRGeometry> diff(g->Difference(area.get()));
        CPLPopErrorHandler();
        if (!inter || OGR_G_Area(OGRGeometry::ToHandle(inter.get())) <= 0)
            continue; // only touches the area
        std::unique_ptr<OGRGeometry> rest = polygonalParts(diff.get());
        if (!rest || rest->IsEmpty())
            return tr("Feature %1 lies wholly inside the overlap; nothing was changed. Delete or merge it instead.").arg(layer->fid(i));
        Geom after;
        appendOgr(rest.get(), after);
        after.polygon = true;
        items.append({layer, i, before, after});
        ++others;
    }
    if (others == 0)
        return tr("No other polygon of %1 overlaps this area any more.").arg(layer->name);
    m_undo->push(new SetGeometriesCommand(m_doc, items, label));
    return {};
}

QString EditSession::mergeIntoLargestNeighbour(const std::shared_ptr<VectorLayer> &layer, const QString &wkt, const QString &label)
{
    if (!layer || !layer->isEditable())
        return tr("The layer is not editable.");
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    std::unique_ptr<OGRGeometry> area = polygonalParts(fromWkt(wkt).get());
    if (!area || area->IsEmpty())
        return tr("The error has no area to merge.");
    OGREnvelope env;
    area->getEnvelope(&env);
    const double tol = std::max(env.MaxX - env.MinX, env.MaxY - env.MinY) * 1e-6;
    int target = -1;
    double bestArea = -1;
    for (int i = 0; i < layer->featureCount(); ++i) {
        if (layer->isDeleted(i) || !layer->isPolygon(i))
            continue;
        std::unique_ptr<OGRGeometry> g = toOgr(geomOf(*layer, i));
        if (!g || g->Distance(area.get()) > tol)
            continue;
        const double a = OGR_G_Area(OGRGeometry::ToHandle(g.get()));
        if (a > bestArea) {
            bestArea = a;
            target = i;
        }
    }
    if (target < 0)
        return tr("No polygon of %1 touches this area.").arg(layer->name);
    const Geom before = geomOf(*layer, target);
    std::unique_ptr<OGRGeometry> g = toOgr(before);
    CPLPushErrorHandler(CPLQuietErrorHandler);
    std::unique_ptr<OGRGeometry> merged(g->Union(area.get()));
    CPLPopErrorHandler();
    std::unique_ptr<OGRGeometry> poly = polygonalParts(merged.get());
    if (!poly)
        return tr("The area could not be merged (invalid geometry? Repair it first).");
    Geom after;
    appendOgr(poly.get(), after);
    after.polygon = true;
    m_undo->push(new SetGeometriesCommand(m_doc, {{layer, target, before, after}}, label));
    return {};
}

QString EditSession::splitWith(const QVector<QPointF> &cutterIn, double snapTol)
{
    if (cutterIn.size() < 2)
        return tr("Draw a cutting line with at least two vertices.");
    // Pro cuts anywhere the line crosses (not only vertex to vertex). A line whose end was snapped
    // onto an edge stops exactly on it and, in floating point, may stop a hair short: extend both
    // ends a little so it crosses.
    QVector<QPointF> cutterPts = cutterIn;
    {
        QRectF ext;
        for (const QPointF &p : cutterPts)
            ext = ext.isNull() ? QRectF(p, QSizeF(1e-12, 1e-12)) : ext.united(QRectF(p, QSizeF(1e-12, 1e-12)));
        const double e = std::max(snapTol, std::max(ext.width(), ext.height()) * 1e-7);
        auto extend = [e](const QPointF &from, const QPointF &end) {
            const QLineF l(from, end);
            if (l.length() <= 0)
                return end;
            return end + (end - from) * (e / l.length());
        };
        cutterPts.first() = extend(cutterPts[1], cutterPts.first());
        cutterPts.last() = extend(cutterPts[cutterPts.size() - 2], cutterPts.last());
    }
    std::unique_ptr<OGRGeometry> cutter = toOgr(Geom{{cutterPts}, {}, false});
    const QRectF cutBox = [&] {
        double x0 = cutterPts[0].x(), x1 = x0, y0 = cutterPts[0].y(), y1 = y0;
        for (const QPointF &p : cutterPts) {
            x0 = std::min(x0, p.x()); x1 = std::max(x1, p.x());
            y0 = std::min(y0, p.y()); y1 = std::max(y1, p.y());
        }
        // A perfectly horizontal/vertical cutter has a zero-width box; widen it a hair so the
        // feature search still finds what it crosses (GEOS decides the real intersection).
        const double eps = std::max({x1 - x0, y1 - y0, 1.0}) * 1e-6;
        return QRectF(QPointF(x0 - eps, y0 - eps), QPointF(x1 + eps, y1 + eps));
    }();

    // Split cuts the selected features only (owner's rule): never what else the line crosses.
    if (editableSelection().isEmpty())
        return tr("Select the features to split first (in an editable layer), then draw the cutting line.");
    int splitCount = 0;
    QList<QUndoCommand *> commands; // pushed together as one undoable Split
    if (qEnvironmentVariableIsSet("GEOX_SPLIT_LOG")) {
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto v = std::dynamic_pointer_cast<VectorLayer>(l))
                fprintf(stderr, "split: layer %s editable %d kind %d sel %d candidates %d box %f %f %f %f\n", qPrintable(v->name), int(v->isEditable()),
                        int(v->geometryKind()), v->selectedCount(), int(v->featuresIntersecting(cutBox).size()), cutBox.x(), cutBox.y(), cutBox.width(), cutBox.height());
        fflush(stderr);
    }
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable() || vl->geometryKind() == VectorLayer::GeometryKind::Point)
            continue;
        const QVector<int> candidates = vl->selectedIndexes(); // layers with nothing selected are not touched
        for (int i : candidates) {
            const Geom g = geomOf(*vl, i);
            std::unique_ptr<OGRGeometry> geom = toOgr(g);
            if (!geom->Intersects(cutter.get())) {
                if (qEnvironmentVariableIsSet("GEOX_SPLIT_LOG"))
                {
                    OGREnvelope e1, e2;
                    geom->getEnvelope(&e1);
                    cutter->getEnvelope(&e2);
                    fprintf(stderr, "split: feature %d of %s does not intersect (valid %d, %s, parts %d, polygon %d) env %f %f %f %f cut %f %f %f %f\n", i,
                            qPrintable(vl->name), int(geom->IsValid()), geom->getGeometryName(), int(g.parts.size()), int(g.polygon), e1.MinX, e1.MinY,
                            e1.MaxX, e1.MaxY, e2.MinX, e2.MinY, e2.MaxX, e2.MaxY);
                    fflush(stderr);
                }
                continue;
            }
            QVector<Geom> pieces;
            if (g.polygon) {
                // Node the polygon boundary with the cutter, polygonize, keep pieces inside the original.
                std::unique_ptr<OGRGeometry> boundary(geom->Boundary());
                std::unique_ptr<OGRGeometry> noded(boundary ? boundary->Union(cutter.get()) : nullptr);
                std::unique_ptr<OGRGeometry> polys(noded ? noded->Polygonize() : nullptr);
                if (!polys)
                    continue;
                for (const OGRGeometry *p : *polys->toGeometryCollection()) {
                    // Keep faces that lie inside the original (holes and outside faces are dropped).
                    // A face sharing edges with the boundary is still "contained".
                    // Test an interior point: Contains() on the face itself fails on noded rounding.
                    bool keep = geom->Contains(p);
                    if (!keep && wkbFlatten(p->getGeometryType()) == wkbPolygon && p->toPolygon()->get_Area() > 0) {
                        // GEOS point-on-surface (OGRPolygon::PointOnSurface without GEOS fails on
                        // real data, which rejected every face: "does not cross any feature").
                        if (OGRGeometryH ph = OGR_G_PointOnSurface(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(p)))) {
                            keep = geom->Intersects(OGRGeometry::FromHandle(ph));
                            OGR_G_DestroyGeometry(ph);
                        }
                        if (!keep) { // last resort: the face lies (mostly) inside the original
                            std::unique_ptr<OGRGeometry> in(geom->Intersection(p));
                            keep = in && OGR_G_Area(OGRGeometry::ToHandle(in.get())) > 0.5 * p->toPolygon()->get_Area();
                        }
                    }
                    if (!keep)
                        continue;
                    Geom piece;
                    appendOgr(p, piece);
                    piece.polygon = true;
                    pieces.append(piece);
                }
            } else {
                // Lines: the difference with the cutter is noded at every crossing.
                std::unique_ptr<OGRGeometry> diff = splitLine(geom.get(), cutter.get());
                if (!diff)
                    continue;
                Geom all;
                appendOgr(diff.get(), all);
                for (const auto &part : all.parts)
                    pieces.append(Geom{{part}, {}, false});
            }
            if (pieces.size() < 2) {
                if (qEnvironmentVariableIsSet("GEOX_SPLIT_LOG"))
                    fprintf(stderr, "split: feature %d of %s: %d piece(s), valid %d, parts %d, polygon %d", i, qPrintable(vl->name),
                             int(pieces.size()), int(geom->IsValid()), int(g.parts.size()), int(g.polygon)), fflush(stderr);
                continue;
            }
            // The largest piece keeps the original FID (spec 4.3); the others become new features.
            int keep = 0;
            auto size = [](const Geom &x) {
                std::unique_ptr<OGRGeometry> o = toOgr(x);
                return x.polygon ? o->toPolygon()->get_Area() : o->toCurve()->get_Length();
            };
            for (int k = 1; k < pieces.size(); ++k)
                if (size(pieces[k]) > size(pieces[keep]))
                    keep = k;
            commands << new SetGeometriesCommand(m_doc, {{vl, i, g, pieces[keep]}}, tr("Split"));
            // Pro: the new pieces get the attribute values of the original (split policy
            // "Duplicate"); ObjectID, GlobalID and Shape_Length/Area are new for each piece.
            const QVariantMap attrs = copyableAttributes(vl, i);
            for (int k = 0; k < pieces.size(); ++k) {
                if (k == keep)
                    continue;
                auto *cmd = new PasteFeatureCommand(m_doc, vl, pieces[k].parts.first(),
                                                    pieces[k].polygon ? VectorLayer::EditGeometry::Polygon
                                                                      : VectorLayer::EditGeometry::Line,
                                                    attrs);
                cmd->setParts(pieces[k].parts);
                commands << cmd;
            }
            ++splitCount;
        }
    }
    if (splitCount == 0)
        return tr("The cutting line does not cross any feature of an editable layer.");
    m_undo->beginMacro(tr("Split"));
    for (QUndoCommand *c : std::as_const(commands))
        m_undo->push(c);
    m_undo->endMacro();
    Q_EMIT message(tr("Split %n feature(s).", nullptr, splitCount));
    return {};
}

bool EditSession::hasEdits() const { return !m_undo->isClean(); }

bool EditSession::isEnterprise(const VectorLayer *layer)
{
    return layer && layer->source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive);
}

QHash<qint64, int> EditSession::readRevisions(const VectorLayer *layer, QString *error) const
{
    QHash<qint64, int> revs;
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(layer->source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    OGRLayer *lyr = ds ? (layer->subLayer.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layer->subLayer.toUtf8().constData()))
                       : nullptr;
    if (!lyr) {
        *error = tr("Cannot open %1: %2").arg(layer->name, gdal::lastErrorMessage());
        return revs;
    }
    const int idx = lyr->GetLayerDefn()->GetFieldIndex("cartova_rev");
    if (idx < 0) {
        *error = tr("%1 is not enabled for multi-user editing. In Add Database, check it and click Enable Editing "
                    "(administrator).").arg(layer->name);
        return revs;
    }
    // Only the revision column is needed: skip geometry and the other attributes.
    QList<QByteArray> names;
    for (int i = 0; i < lyr->GetLayerDefn()->GetFieldCount(); ++i)
        if (i != idx)
            names << QByteArray(lyr->GetLayerDefn()->GetFieldDefn(i)->GetNameRef());
    names << QByteArray("OGR_GEOMETRY");
    std::vector<const char *> ignored;
    for (const QByteArray &n : names)
        ignored.push_back(n.constData());
    ignored.push_back(nullptr);
    lyr->SetIgnoredFields(ignored.data());
    for (auto &f : *lyr)
        revs.insert(f->GetFID(), f->GetFieldAsInteger(idx));
    return revs;
}

QString EditSession::layerWriteError(VectorLayer *layer)
{
    if (isEnterprise(layer) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database; nothing was written.").arg(layer->name);
    if (m_esri.count(layer))
        return writeEsri(layer);
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(layer->source).constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    if (!ds)
        return tr("Cannot open %1 for writing: %2").arg(layer->source, gdal::lastErrorMessage());
    OGRLayer *lyr = layer->subLayer.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layer->subLayer.toUtf8().constData());
    if (!lyr)
        return tr("Layer %1 not found in %2").arg(layer->subLayer, layer->name);
    const bool enterprise = isEnterprise(layer);
    const int revIdx = enterprise ? lyr->GetLayerDefn()->GetFieldIndex("cartova_rev") : -1;
    const int byIdx = enterprise ? lyr->GetLayerDefn()->GetFieldIndex("modified_by") : -1;
    const QHash<qint64, int> baseRev = enterprise ? m_baseRev[layer] : QHash<qint64, int>();
    // Optimistic concurrency (ADR-0004): the row must still be at the revision we read.
    auto conflict = [&](const OGRFeature *cur, qint64 fid) -> QString {
        if (revIdx < 0 || !baseRev.contains(fid))
            return {};
        if (!cur)
            return tr("Feature %1 of %2 was deleted by another user. Your edits were not saved; "
                      "the layer will refresh, then redo the change.").arg(fid).arg(layer->name);
        if (cur->GetFieldAsInteger(revIdx) == baseRev.value(fid))
            return {};
        const QString who = byIdx >= 0 ? QString::fromUtf8(cur->GetFieldAsString(byIdx)) : QString();
        return tr("Conflict: feature %1 of %2 was changed by %3 after you started editing. Your edits were not saved; "
                  "refresh the layer to get their version, then redo your change.")
            .arg(fid).arg(layer->name, who.isEmpty() ? tr("another user") : who);
    };

    // Map CRS -> layer CRS
    OGRSpatialReference mapSrs;
    mapSrs.SetFromUserInput(m_doc->crs().toUtf8().constData());
    mapSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> ct;
    if (const OGRSpatialReference *ls = lyr->GetSpatialRef()) {
        OGRSpatialReference target(*ls);
        target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if (!target.IsSame(&mapSrs))
            ct.reset(OGRCreateCoordinateTransformation(&mapSrs, &target));
    }
    const OGRwkbGeometryType gt = lyr->GetGeomType();

    // Editor tracking (ArcGIS "Enable Editor Tracking" on the class): who / when created and last
    // edited, filled on Save like Pro does. Read from the geodatabase's definition of the class.
    const SubtypeInfo classInfo = readSubtypes(layer->catalogSource(), layer->catalogLayer());
    const QString editUser = [] {
        const QString u = qEnvironmentVariable("USERNAME");
        return u.isEmpty() ? qEnvironmentVariable("USER") : u;
    }();
    const QDateTime editTime = classInfo.trackingUtc ? QDateTime::currentDateTimeUtc() : QDateTime::currentDateTime();
    auto setTracking = [&](OGRFeature *f, bool created) {
        if (!classInfo.editorTracking)
            return;
        auto setText = [&](const QString &field, const QString &value) {
            if (const int k = field.isEmpty() ? -1 : f->GetFieldIndex(field.toUtf8().constData()); k >= 0)
                f->SetField(k, value.toUtf8().constData());
        };
        auto setTime = [&](const QString &field) {
            if (const int k = field.isEmpty() ? -1 : f->GetFieldIndex(field.toUtf8().constData()); k >= 0)
                f->SetField(k, editTime.date().year(), editTime.date().month(), editTime.date().day(), editTime.time().hour(),
                            editTime.time().minute(), float(editTime.time().second()), classInfo.trackingUtc ? 100 : 0);
        };
        if (created) {
            setText(classInfo.creatorField, editUser);
            setTime(classInfo.createdAtField);
        }
        setText(classInfo.editorField, editUser);
        setTime(classInfo.editedAtField);
    };

    // One transaction per layer: either all its edits are written, or none.
    if (ds->StartTransaction() != OGRERR_NONE)
        return tr("Cannot start a transaction on %1").arg(layer->name);
    QVector<QPair<int, qint64>> saved;
    for (int i = 0; i < layer->featureCount(); ++i) {
        const bool isNew = layer->isNew(i), deleted = layer->isDeleted(i), dirty = layer->isGeometryDirty(i);
        if (isNew && deleted)
            continue;
        if (deleted && !isNew && layer->fid(i) >= 0) {
            if (enterprise) {
                OGRFeatureUniquePtr cur(lyr->GetFeature(layer->fid(i)));
                if (const QString c = conflict(cur.get(), layer->fid(i)); !c.isEmpty()) {
                    ds->RollbackTransaction();
                    return c;
                }
            }
            if (lyr->DeleteFeature(layer->fid(i)) != OGRERR_NONE) {
                ds->RollbackTransaction();
                return tr("Cannot delete feature %1: %2").arg(layer->fid(i)).arg(gdal::lastErrorMessage());
            }
            saved.append({i, -1});
            continue;
        }
        if (!isNew && !dirty)
            continue;
        std::unique_ptr<OGRGeometry> g = buildGeometry(*layer, i, gt);
        if (!g || (ct && g->transform(ct.get()) != OGRERR_NONE)) {
            ds->RollbackTransaction();
            return tr("Cannot convert the geometry of feature %1.").arg(layer->fid(i));
        }
        if (isNew) {
            OGRFeatureUniquePtr f(OGRFeature::CreateFeature(lyr->GetLayerDefn()));
            f->SetGeometry(g.get());
            const QVariantMap tmpl = layer->newAttributes(i);
            for (auto a = tmpl.cbegin(); a != tmpl.cend(); ++a)
                if (const int idx = f->GetFieldIndex(a.key().toUtf8().constData()); idx >= 0 && !a.value().isNull())
                    f->SetField(idx, a.value().toString().toUtf8().constData());
            // Esri GlobalID (NOT NULL in a geodatabase class): a new feature gets a new GUID, like Pro.
            if (const int gi = f->GetFieldIndex("GlobalID"); gi >= 0 && !f->IsFieldSetAndNotNull(gi))
                f->SetField(gi, QUuid::createUuid().toString(QUuid::WithBraces).toUpper().toUtf8().constData());
            f->FillUnsetWithDefault(FALSE, nullptr); // field default values (Pro fills them on create)
            setTracking(f.get(), true);
            // The ObjectID shown while editing (last ObjectID + 1) is the one written.
            const qint64 wanted = layer->objectId(i);
            if (wanted > 0 && !enterprise)
                f->SetFID(wanted);
            CPLPushErrorHandler(CPLQuietErrorHandler);
            OGRErr ce = lyr->CreateFeature(f.get());
            CPLPopErrorHandler();
            if (ce != OGRERR_NONE && f->GetFID() != OGRNullFID) { // ObjectID taken: let the source choose
                f->SetFID(OGRNullFID);
                ce = lyr->CreateFeature(f.get());
            }
            if (ce != OGRERR_NONE) {
                ds->RollbackTransaction();
                return tr("Cannot create a feature: %1").arg(gdal::lastErrorMessage());
            }
            saved.append({i, f->GetFID()});
        } else {
            OGRFeatureUniquePtr f(lyr->GetFeature(layer->fid(i)));
            if (!f) {
                ds->RollbackTransaction();
                return enterprise ? conflict(nullptr, layer->fid(i)) : tr("Feature %1 no longer exists.").arg(layer->fid(i));
            }
            if (const QString c = conflict(f.get(), layer->fid(i)); !c.isEmpty()) {
                ds->RollbackTransaction();
                return c;
            }
            f->SetGeometry(g.get());
            setTracking(f.get(), false);
            if (lyr->SetFeature(f.get()) != OGRERR_NONE) {
                ds->RollbackTransaction();
                return tr("Cannot update feature %1: %2").arg(layer->fid(i)).arg(gdal::lastErrorMessage());
            }
            saved.append({i, layer->fid(i)});
        }
    }
    // Pending attribute edits of existing features (new features got theirs on insert).
    for (int i : layer->featuresWithPendingAttributes()) {
        if (i < 0 || i >= layer->featureCount() || layer->isNew(i) || layer->isDeleted(i) || layer->fid(i) < 0)
            continue;
        OGRFeatureUniquePtr f(lyr->GetFeature(layer->fid(i)));
        if (!f) {
            ds->RollbackTransaction();
            return tr("Feature %1 no longer exists.").arg(layer->fid(i));
        }
        if (enterprise) {
            if (const QString c = conflict(f.get(), layer->fid(i)); !c.isEmpty()) {
                ds->RollbackTransaction();
                return c;
            }
        }
        const QVariantMap vals = layer->pendingAttributes(i);
        for (auto a = vals.cbegin(); a != vals.cend(); ++a) {
            const int idx = f->GetFieldIndex(a.key().toUtf8().constData());
            if (idx < 0)
                continue;
            if (a.value().isNull() || a.value().toString().isEmpty())
                f->SetFieldNull(idx);
            else
                f->SetField(idx, a.value().toString().toUtf8().constData());
        }
        setTracking(f.get(), false);
        if (lyr->SetFeature(f.get()) != OGRERR_NONE) {
            ds->RollbackTransaction();
            return tr("Cannot update the attributes of feature %1: %2").arg(layer->fid(i)).arg(gdal::lastErrorMessage());
        }
    }
    if (ds->CommitTransaction() != OGRERR_NONE)
        return tr("Cannot commit the edits of %1: %2").arg(layer->name, gdal::lastErrorMessage());
    for (const auto &s : std::as_const(saved))
        layer->markSaved(s.first, s.second);
    if (enterprise) { // our own writes bumped the revisions
        QString err;
        m_baseRev[layer] = readRevisions(layer, &err);
    }
    return {};
}

QString EditSession::save()
{
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable())
            continue;
        if (const QString err = layerWriteError(vl.get()); !err.isEmpty())
            return err;
    }
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->isEditable())
            vl->clearPendingAttributes();
    // Spec 4.1: after Save, a new undo history starts; reverting saved edits is a new edit.
    m_undo->clear();
    const QString wb = m_writeToSource ? writeBackToSource() : QString();
    Q_EMIT message(wb.isEmpty() ? tr("Edits saved.") : wb);
    Q_EMIT editsChanged();
    return wb.startsWith(QLatin1String("!")) ? wb.mid(1) : QString();
}

QString EditSession::writeBackToSource()
{
    // Working copies of File Geodatabase classes: write the saved edits into the original .gdb.
    m_saveLog.clear();
    QStringList done;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable() || vl->originSource.isEmpty())
            continue;
        QString gdbPath = vl->originSource;
        if (!gdbPath.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) &&
            !gdbPath.endsWith(QLatin1String(".gdb/"), Qt::CaseInsensitive))
            continue;
        const gdb::WriteBackPlan plan = gdb::planWriteBack(vl->source, vl->subLayer, gdbPath, vl->originLayer);
        if (!plan.error.isEmpty()) {
            m_saveLog << plan.error;
            return QStringLiteral("!") + tr("Edits are saved in the working copy, but not in %1:\n%2")
                                             .arg(QDir::toNativeSeparators(gdbPath), plan.error);
        }
        if (!plan.hasChanges())
            continue;
        if (!m_sourceBackups.contains(gdbPath)) {
            QString e;
            const QString bk = gdb::backupBeforeChange(gdbPath, &e);
            if (bk.isEmpty()) {
                m_saveLog << e;
                return QStringLiteral("!") + tr("The backup of %1 could not be verified, so nothing was written to it "
                                                "(your edits are kept in the working copy):\n%2")
                                                 .arg(QDir::toNativeSeparators(gdbPath), e);
            }
            m_sourceBackups.insert(gdbPath, bk);
            m_saveLog << tr("Verified backup: %1").arg(QDir::toNativeSeparators(bk));
        }
        if (!gdb::writeBack(vl->source, vl->subLayer, gdbPath, vl->originLayer, &m_saveLog))
            return QStringLiteral("!") + tr("Writing to %1 failed. Your edits are kept in the working copy; the backup "
                                            "is %2.\n\n%3")
                                             .arg(QDir::toNativeSeparators(gdbPath),
                                                  QDir::toNativeSeparators(m_sourceBackups.value(gdbPath)),
                                                  m_saveLog.join(QLatin1Char(10)));
        done << QStringLiteral("%1 (%2)").arg(vl->originLayer, QFileInfo(gdbPath).fileName());
    }
    if (done.isEmpty())
        return {};
    return tr("Edits saved to %1.").arg(done.join(QStringLiteral(", ")));
}

void EditSession::discard()
{
    m_undo->setIndex(m_undo->cleanIndex() < 0 ? 0 : m_undo->cleanIndex());
    m_undo->clear();
    Q_EMIT message(tr("Edits discarded."));
    Q_EMIT editsChanged();
}

// ============================================================================
// Pro "Modify Features" gallery tools
// ============================================================================

namespace {

// Offsets a polyline sideways (left = positive), mitring at vertices (limited for sharp angles).
QVector<QPointF> offsetPolyline(const QVector<QPointF> &v, double d)
{
    QVector<QPointF> out;
    const int n = v.size();
    if (n < 2)
        return v;
    auto normal = [](const QPointF &a, const QPointF &b) {
        const double dx = b.x() - a.x(), dy = b.y() - a.y();
        const double len = std::hypot(dx, dy);
        return len > 0 ? QPointF(-dy / len, dx / len) : QPointF(0, 0);
    };
    for (int i = 0; i < n; ++i) {
        QPointF nrm;
        if (i == 0)
            nrm = normal(v[0], v[1]);
        else if (i == n - 1)
            nrm = normal(v[n - 2], v[n - 1]);
        else {
            const QPointF n1 = normal(v[i - 1], v[i]), n2 = normal(v[i], v[i + 1]);
            QPointF m = n1 + n2;
            const double len = std::hypot(m.x(), m.y());
            if (len < 1e-9) {
                nrm = n1;
            } else {
                m /= len;
                const double cosHalf = m.x() * n1.x() + m.y() * n1.y();
                nrm = m / std::max(cosHalf, 0.25); // miter limit 4
            }
        }
        out.append(v[i] + nrm * d);
    }
    return out;
}

VectorLayer::EditGeometry editTypeOf(const VectorLayer &l, int i)
{
    if (!l.points(i).isEmpty())
        return l.points(i).size() > 1 ? VectorLayer::EditGeometry::Multipoint : VectorLayer::EditGeometry::Point;
    return l.isPolygon(i) ? VectorLayer::EditGeometry::Polygon : VectorLayer::EditGeometry::Line;
}

QVector<QPointF> densifyGeodesic(const QPointF &a, const QPointF &b, const QString &crsId)
{
    // Great-circle (geodesic) line: densify in WGS 84 with intermediate points, then back to the map CRS.
    crs::Transformer toLL(crsId, QStringLiteral("EPSG:4326")), fromLL(QStringLiteral("EPSG:4326"), crsId);
    bool ok1 = false, ok2 = false;
    const QPointF A = toLL.forward(a, &ok1), B = toLL.forward(b, &ok2);
    if (!ok1 || !ok2)
        return {a, b};
    const double d2r = std::numbers::pi / 180.0;
    const double lat1 = A.y() * d2r, lon1 = A.x() * d2r, lat2 = B.y() * d2r, lon2 = B.x() * d2r;
    const double d = 2 * std::asin(std::sqrt(std::pow(std::sin((lat2 - lat1) / 2), 2) +
                                             std::cos(lat1) * std::cos(lat2) * std::pow(std::sin((lon2 - lon1) / 2), 2)));
    QVector<QPointF> out;
    const int steps = std::max(2, int(d / d2r * 4)); // ~4 points per degree
    for (int i = 0; i <= steps; ++i) {
        const double f = double(i) / steps;
        if (d < 1e-12) {
            out << a;
            break;
        }
        const double A1 = std::sin((1 - f) * d) / std::sin(d), B1 = std::sin(f * d) / std::sin(d);
        const double x = A1 * std::cos(lat1) * std::cos(lon1) + B1 * std::cos(lat2) * std::cos(lon2);
        const double y = A1 * std::cos(lat1) * std::sin(lon1) + B1 * std::cos(lat2) * std::sin(lon2);
        const double z = A1 * std::sin(lat1) + B1 * std::sin(lat2);
        const QPointF ll(std::atan2(y, x) / d2r, std::atan2(z, std::hypot(x, y)) / d2r);
        out << fromLL.forward(ll);
    }
    return out;
}

} // namespace

QVector<std::pair<std::shared_ptr<VectorLayer>, int>> EditSession::editableSelection() const
{
    QVector<std::pair<std::shared_ptr<VectorLayer>, int>> out;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->isEditable())
            continue;
        for (int i : vl->selectedIndexes())
            out.append({vl, i});
    }
    return out;
}

QString EditSession::moveSelectedTo(const QPointF &target)
{
    const QRectF b = selectionBounds();
    if (b.isNull() && b.width() == 0 && editableSelection().isEmpty())
        return tr("Select features in an editable layer first.");
    moveSelected(target - b.center());
    return {};
}

QString EditSession::transformSelected(double dx, double dy, double rotationDeg, double scale)
{
    if (editableSelection().isEmpty())
        return tr("Select features in an editable layer first.");
    const QPointF c = selectionBounds().center();
    const double a = rotationDeg * std::numbers::pi / 180.0, cs = std::cos(a) * scale, sn = std::sin(a) * scale;
    transformSelected(
        [c, cs, sn, dx, dy](const QPointF &p) {
            const QPointF d = p - c;
            return c + QPointF(d.x() * cs - d.y() * sn + dx, d.x() * sn + d.y() * cs + dy);
        },
        tr("Transform"));
    return {};
}

QString EditSession::generalizeSelected(double tolerance)
{
    QVector<SetGeometriesCommand::Item> items;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (!g.points.isEmpty())
            continue;
        std::unique_ptr<OGRGeometry> o = toOgr(g);
        std::unique_ptr<OGRGeometry> s(o->SimplifyPreserveTopology(tolerance));
        if (!s)
            continue;
        Geom out;
        appendOgr(s.get(), out);
        out.polygon = g.polygon;
        items.append({vl, i, g, out});
    }
    if (items.isEmpty())
        return tr("Select lines or polygons in an editable layer first.");
    m_undo->push(new SetGeometriesCommand(m_doc, items, tr("Generalize")));
    return {};
}

QString EditSession::explodeSelected()
{
    QList<QUndoCommand *> cmds;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        std::unique_ptr<OGRGeometry> o = toOgr(g);
        const OGRwkbGeometryType t = wkbFlatten(o->getGeometryType());
        if (t != wkbMultiPolygon && t != wkbMultiLineString && t != wkbMultiPoint)
            continue;
        QVector<Geom> parts;
        for (const OGRGeometry *p : *o->toGeometryCollection()) {
            Geom pg;
            appendOgr(p, pg);
            pg.polygon = g.polygon;
            parts.append(pg);
        }
        if (parts.size() < 2)
            continue;
        cmds << new SetGeometriesCommand(m_doc, {{vl, i, g, parts[0]}}, tr("Explode"));
        for (int k = 1; k < parts.size(); ++k) {
            if (!parts[k].points.isEmpty())
                cmds << new AddFeatureCommand(m_doc, vl, parts[k].points, VectorLayer::EditGeometry::Point);
            else
                cmds << new AddFeatureCommand(m_doc, vl, parts[k].parts.first(),
                                              g.polygon ? VectorLayer::EditGeometry::Polygon : VectorLayer::EditGeometry::Line);
        }
    }
    if (cmds.isEmpty())
        return tr("Select multipart features in an editable layer.");
    m_undo->beginMacro(tr("Explode"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::divideSelected(int partsCount)
{
    if (partsCount < 2)
        return tr("Divide needs at least 2 parts.");
    QList<QUndoCommand *> cmds;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (g.polygon || !g.points.isEmpty() || g.parts.size() != 1)
            continue;
        const QVector<QPointF> &line = g.parts[0];
        double total = 0;
        for (int k = 1; k < line.size(); ++k)
            total += QLineF(line[k - 1], line[k]).length();
        // Walk the line cutting every total/n.
        QVector<QVector<QPointF>> pieces(1, {line.first()});
        double acc = 0, next = total / partsCount;
        for (int k = 1; k < line.size(); ++k) {
            QPointF a = line[k - 1];
            const QPointF b = line[k];
            double seg = QLineF(a, b).length();
            while (pieces.size() < partsCount && acc + seg >= next - 1e-12) {
                const double t = (next - acc) / seg;
                const QPointF cut = a + (b - a) * t;
                pieces.last().append(cut);
                pieces.append({cut});
                seg -= QLineF(a, cut).length();
                acc = next;
                a = cut;
                next += total / partsCount;
            }
            acc += seg;
            pieces.last().append(b);
        }
        cmds << new SetGeometriesCommand(m_doc, {{vl, i, g, Geom{{pieces[0]}, {}, false}}}, tr("Divide"));
        for (int k = 1; k < pieces.size(); ++k)
            cmds << new AddFeatureCommand(m_doc, vl, pieces[k], VectorLayer::EditGeometry::Line);
    }
    if (cmds.isEmpty())
        return tr("Select single-part lines in an editable layer.");
    m_undo->beginMacro(tr("Divide"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::planarizeSelected()
{
    // Split every selected line at its intersections with the other selected lines (noding).
    QVector<std::pair<std::shared_ptr<VectorLayer>, int>> sel;
    for (const auto &s : editableSelection())
        if (!s.first->isPolygon(s.second) && s.first->points(s.second).isEmpty())
            sel.append(s);
    if (sel.size() < 2)
        return tr("Select two or more lines in editable layers.");
    QList<QUndoCommand *> cmds;
    for (int a = 0; a < sel.size(); ++a) {
        const Geom g = geomOf(*sel[a].first, sel[a].second);
        std::unique_ptr<OGRGeometry> line = toOgr(g);
        auto others = std::make_unique<OGRMultiLineString>();
        for (int b = 0; b < sel.size(); ++b)
            if (b != a) {
                std::unique_ptr<OGRGeometry> o = toOgr(geomOf(*sel[b].first, sel[b].second));
                if (auto *ls = dynamic_cast<OGRLineString *>(o.get()))
                    others->addGeometry(ls);
                else if (auto *ml = dynamic_cast<OGRMultiLineString *>(o.get()))
                    for (const OGRLineString *p : *ml)
                        others->addGeometry(p);
            }
        // Difference with the other lines nodes this line at every crossing.
        std::unique_ptr<OGRGeometry> diff = splitLine(line.get(), others.get());
        if (!diff)
            continue;
        Geom all;
        appendOgr(diff.get(), all);
        if (all.parts.size() < 2)
            continue;
        cmds << new SetGeometriesCommand(m_doc, {{sel[a].first, sel[a].second, g, Geom{{all.parts[0]}, {}, false}}},
                                         tr("Planarize"));
        for (int k = 1; k < all.parts.size(); ++k)
            cmds << new AddFeatureCommand(m_doc, sel[a].first, all.parts[k], VectorLayer::EditGeometry::Line);
    }
    if (cmds.isEmpty())
        return tr("The selected lines do not cross each other.");
    m_undo->beginMacro(tr("Planarize"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::copyParallelSelected(double distance, bool bothSides)
{
    QList<QUndoCommand *> cmds;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (g.polygon || !g.points.isEmpty())
            continue;
        for (const auto &part : g.parts) {
            cmds << new AddFeatureCommand(m_doc, vl, offsetPolyline(part, distance), VectorLayer::EditGeometry::Line);
            if (bothSides)
                cmds << new AddFeatureCommand(m_doc, vl, offsetPolyline(part, -distance), VectorLayer::EditGeometry::Line);
        }
    }
    if (cmds.isEmpty())
        return tr("Select lines in an editable layer.");
    m_undo->beginMacro(tr("Copy Parallel"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::offsetSelected(double distance)
{
    QVector<SetGeometriesCommand::Item> items;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (!g.points.isEmpty())
            continue;
        Geom out = g;
        if (g.polygon) {
            // Polygons grow/shrink (buffer with mitred corners).
            std::unique_ptr<OGRGeometry> o = toOgr(g);
            std::unique_ptr<OGRGeometry> b(o->Buffer(distance, 8));
            if (!b)
                continue;
            out = Geom{};
            appendOgr(b.get(), out);
            out.polygon = true;
        } else {
            for (auto &part : out.parts)
                part = offsetPolyline(part, distance);
        }
        items.append({vl, i, g, out});
    }
    if (items.isEmpty())
        return tr("Select lines or polygons in an editable layer.");
    m_undo->push(new SetGeometriesCommand(m_doc, items, tr("Offset")));
    return {};
}

QString EditSession::bufferSelected(double distance, const std::shared_ptr<VectorLayer> &target)
{
    if (!target || !target->isEditable() || target->geometryKind() != VectorLayer::GeometryKind::Polygon)
        return tr("Choose an editable polygon layer to receive the buffers.");
    QList<QUndoCommand *> cmds;
    for (const auto &[vl, i] : editableSelection()) {
        std::unique_ptr<OGRGeometry> o = toOgr(geomOf(*vl, i));
        std::unique_ptr<OGRGeometry> b(o->Buffer(distance, 16));
        if (!b)
            continue;
        Geom out;
        appendOgr(b.get(), out);
        for (const auto &ring : out.parts.mid(0, 1)) // outer ring (holes are rare for buffers of selections)
            cmds << new AddFeatureCommand(m_doc, target, ring, VectorLayer::EditGeometry::Polygon);
    }
    if (cmds.isEmpty())
        return tr("Select features in an editable layer first.");
    m_undo->beginMacro(tr("Buffer"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::arraySelected(int rows, int cols, double dx, double dy)
{
    QList<QUndoCommand *> cmds;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c) {
                if (r == 0 && c == 0)
                    continue; // the original is the first cell
                const QPointF d(c * dx, r * dy);
                if (!g.points.isEmpty()) {
                    QVector<QPointF> pts = g.points;
                    for (QPointF &p : pts)
                        p += d;
                    cmds << new AddFeatureCommand(m_doc, vl, pts, editTypeOf(*vl, i));
                } else if (!g.parts.isEmpty()) {
                    QVector<QVector<QPointF>> parts = g.parts;
                    for (QVector<QPointF> &part : parts)
                        for (QPointF &p : part)
                            p += d;
                    if (parts.size() > 1) // a multipart feature stays one feature
                        cmds << new AddMultipartCommand(m_doc, vl, parts, editTypeOf(*vl, i));
                    else
                        cmds << new AddFeatureCommand(m_doc, vl, parts.first(), editTypeOf(*vl, i));
                }
            }
    }
    if (cmds.isEmpty())
        return tr("Select features in an editable layer first.");
    m_undo->beginMacro(tr("Array"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

int EditSession::copySelected()
{
    m_clipboard.clear();
    m_clipKind = VectorLayer::GeometryKind::None;
    static const QStringList system{"objectid", "fid", "gid", "ogc_fid", "globalid", "shape_length", "shape_area",
                                    "shape__length", "shape__area", "created_user", "created_date", "last_edited_user",
                                    "last_edited_date", "cartova_rev", "created_by", "created_at", "modified_by", "modified_at"};
    QStringList wkt;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->selectedCount() == 0)
            continue;
        QString err;
        auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
        for (int i : vl->selectedIndexes()) {
            const Geom g = geomOf(*vl, i);
            ClipFeature c{g.parts, g.points, editTypeOf(*vl, i), {}};
            c.attributes = copyableAttributes(vl, i);
            c.layerName = vl->name;
            m_clipboard.append(c);
            if (m_clipKind == VectorLayer::GeometryKind::None)
                m_clipKind = vl->geometryKind();
            else if (m_clipKind != vl->geometryKind())
                m_clipKind = VectorLayer::GeometryKind::Mixed;
            // WKT on the system clipboard too (map coordinates), for other programs.
            QStringList parts;
            for (const auto &part : g.parts.isEmpty() ? QVector<QVector<QPointF>>{g.points} : g.parts) {
                QStringList xy;
                for (const QPointF &p : part)
                    xy << QStringLiteral("%1 %2").arg(p.x(), 0, 'f', 6).arg(p.y(), 0, 'f', 6);
                parts << QStringLiteral("(%1)").arg(xy.join(QStringLiteral(", ")));
            }
            const QString kind = vl->geometryKind() == VectorLayer::GeometryKind::Polygon ? QStringLiteral("MULTIPOLYGON((%1))")
                                 : vl->geometryKind() == VectorLayer::GeometryKind::Line ? QStringLiteral("MULTILINESTRING(%1)")
                                                                                          : QStringLiteral("MULTIPOINT(%1)");
            wkt << kind.arg(parts.join(QStringLiteral(", ")));
        }
    }
    if (!wkt.isEmpty())
        QGuiApplication::clipboard()->setText(wkt.join(QLatin1Char('\n')));
    return m_clipboard.size();
}

QVector<EditSession::ClipFeature> EditSession::selectedAsFeatures(VectorLayer::GeometryKind *kind) const
{
    QVector<ClipFeature> out;
    *kind = VectorLayer::GeometryKind::None;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || vl->selectedCount() == 0)
            continue;
        for (int i : vl->selectedIndexes()) {
            const Geom g = geomOf(*vl, i);
            ClipFeature c{g.parts, g.points, editTypeOf(*vl, i), copyableAttributes(vl, i), vl->name};
            out.append(c);
            if (*kind == VectorLayer::GeometryKind::None)
                *kind = vl->geometryKind();
            else if (*kind != vl->geometryKind())
                *kind = VectorLayer::GeometryKind::Mixed;
        }
    }
    return out;
}

QString EditSession::pasteFeatures(const std::shared_ptr<VectorLayer> &target, const QVariantMap &templateValues,
                                   bool templateWins, bool keepCopied)
{
    if (m_clipboard.isEmpty())
        return tr("Nothing to paste: select features and press Ctrl+C first.");
    return addFeatures(target, m_clipboard, m_clipKind, templateValues, templateWins, keepCopied,
                       tr("Paste %n feature(s)", nullptr, int(m_clipboard.size())));
}

QString EditSession::addFeatures(const std::shared_ptr<VectorLayer> &target, const QVector<ClipFeature> &features,
                                 VectorLayer::GeometryKind kind, const QVariantMap &templateValues, bool templateWins,
                                 bool keepCopied, const QString &label)
{
    if (features.isEmpty())
        return tr("Nothing to add.");
    if (!target || !target->isEditable())
        return tr("Choose an editable target layer.");
    if (isEnterprise(target.get()) && enterprise::isReadOnlySource(target->source))
        return tr("%1 is in a read-only database.").arg(target->name);
    if (kind != target->geometryKind())
        return tr("The features (%1) do not match %2's geometry type.")
            .arg(kind == VectorLayer::GeometryKind::Polygon ? tr("polygons")
                 : kind == VectorLayer::GeometryKind::Line  ? tr("lines")
                 : kind == VectorLayer::GeometryKind::Point ? tr("points")
                                                            : tr("mixed"),
                 target->name);
    // Keep only the values of fields the target has.
    QSet<QString> fields;
    QString err;
    if (auto src = AttributeSource::open(target->source, target->subLayer, &err))
        for (const FieldInfo &f : src->fields())
            fields.insert(f.name.toLower());
    m_undo->beginMacro(label);
    for (const ClipFeature &c : features) {
        QVariantMap attrs;
        if (keepCopied)
            for (auto it = c.attributes.cbegin(); it != c.attributes.cend(); ++it)
                if (fields.contains(it.key().toLower()))
                    attrs.insert(it.key(), it.value());
        for (auto it = templateValues.cbegin(); it != templateValues.cend(); ++it) {
            if (!fields.isEmpty() && !fields.contains(it.key().toLower()))
                continue;
            QString existing; // the copied value under any letter case
            for (auto a = attrs.cbegin(); a != attrs.cend(); ++a)
                if (a.key().compare(it.key(), Qt::CaseInsensitive) == 0)
                    existing = a.key();
            if (!existing.isEmpty() && !templateWins)
                continue;
            if (!existing.isEmpty())
                attrs.remove(existing);
            attrs.insert(it.key(), it.value());
        }
        if (!c.points.isEmpty()) {
            m_undo->push(new PasteFeatureCommand(m_doc, target, c.points, c.type, attrs));
        } else if (!c.parts.isEmpty()) {
            // A multipart feature stays one feature.
            auto *cmd = new PasteFeatureCommand(m_doc, target, c.parts.first(), c.type, attrs);
            cmd->setParts(c.parts);
            m_undo->push(cmd);
        }
    }
    m_undo->endMacro();
    Q_EMIT editsChanged();
    return {};
}

QString EditSession::mirrorSelected(const QPointF &a, const QPointF &b)
{
    if (a == b)
        return tr("Draw a mirror line with two different points.");
    const QPointF d = b - a;
    const double len2 = d.x() * d.x() + d.y() * d.y();
    // Mirrored copies are added (Pro's Mirror creates copies; Shift keeps only the copy).
    QList<QUndoCommand *> cmds;
    auto reflect = [a, d, len2](const QPointF &p) {
        const double t = ((p.x() - a.x()) * d.x() + (p.y() - a.y()) * d.y()) / len2;
        const QPointF foot = a + d * t;
        return foot * 2 - p;
    };
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (!g.points.isEmpty()) {
            QVector<QPointF> pts = g.points;
            for (QPointF &p : pts)
                p = reflect(p);
            cmds << new AddFeatureCommand(m_doc, vl, pts, editTypeOf(*vl, i));
        } else {
            for (QVector<QPointF> part : g.parts) {
                for (QPointF &p : part)
                    p = reflect(p);
                cmds << new AddFeatureCommand(m_doc, vl, part, editTypeOf(*vl, i));
            }
        }
    }
    if (cmds.isEmpty())
        return tr("Select features in an editable layer first.");
    m_undo->beginMacro(tr("Mirror"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    m_undo->endMacro();
    return {};
}

QString EditSession::constructPolygonsFromSelected(const std::shared_ptr<VectorLayer> &target)
{
    if (!target || !target->isEditable() || target->geometryKind() != VectorLayer::GeometryKind::Polygon)
        return tr("Choose an editable polygon layer to receive the polygons.");
    auto lines = std::make_unique<OGRMultiLineString>();
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        if (!g.points.isEmpty())
            continue;
        for (const auto &part : g.parts) {
            OGRLineString ls;
            for (const QPointF &p : part)
                ls.addPoint(p.x(), p.y());
            lines->addGeometry(&ls);
        }
    }
    if (lines->IsEmpty())
        return tr("Select lines (or polygon outlines) in an editable layer.");
    std::unique_ptr<OGRGeometry> noded(lines->UnaryUnion()); // node at intersections first
    std::unique_ptr<OGRGeometry> polys(noded ? noded->Polygonize() : nullptr);
    if (!polys || polys->IsEmpty())
        return tr("The selected lines do not enclose any area.");
    m_undo->beginMacro(tr("Construct Polygons"));
    int n = 0;
    for (const OGRGeometry *p : *polys->toGeometryCollection()) {
        Geom g;
        appendOgr(p, g);
        if (!g.parts.isEmpty()) {
            m_undo->push(new AddFeatureCommand(m_doc, target, g.parts.first(), VectorLayer::EditGeometry::Polygon));
            ++n;
        }
    }
    m_undo->endMacro();
    Q_EMIT message(tr("Constructed %n polygon(s).", nullptr, n));
    return {};
}

QString EditSession::replaceGeometryOfSelected(const QVector<QPointF> &sketch)
{
    const auto sel = editableSelection();
    if (sel.size() != 1)
        return tr("Select exactly one feature in an editable layer.");
    const auto &[vl, i] = sel.first();
    const Geom before = geomOf(*vl, i);
    Geom after;
    after.polygon = before.polygon;
    if (!before.points.isEmpty())
        after.points = sketch.mid(0, before.points.size() > 1 ? sketch.size() : 1);
    else {
        QVector<QPointF> v = sketch;
        if (before.polygon && v.size() >= 3 && v.first() != v.last())
            v.append(v.first());
        after.parts = {v};
    }
    m_undo->push(new SetGeometriesCommand(m_doc, {{vl, i, before, after}}, tr("Replace Geometry")));
    return {};
}

QString EditSession::continueSelected(const QVector<QPointF> &sketch)
{
    const auto sel = editableSelection();
    if (sel.size() != 1)
        return tr("Select exactly one line in an editable layer.");
    const auto &[vl, i] = sel.first();
    Geom g = geomOf(*vl, i);
    if (g.polygon || g.parts.size() != 1 || sketch.isEmpty())
        return tr("Continue Feature works on single-part lines.");
    // Continue from whichever end is closer to the start of the sketch.
    QVector<QPointF> line = g.parts[0];
    const QPointF s = sketch.first();
    if (QLineF(line.first(), s).length() < QLineF(line.last(), s).length())
        std::reverse(line.begin(), line.end());
    for (const QPointF &p : sketch)
        if (p != line.last())
            line.append(p);
    m_undo->push(new SetGeometriesCommand(m_doc, {{vl, i, geomOf(*vl, i), Geom{{line}, {}, false}}}, tr("Continue Feature")));
    return {};
}

QString EditSession::clipSelected(const QVector<QPointF> &polygon, bool discardInside)
{
    if (polygon.size() < 3)
        return tr("Draw a clip polygon.");
    QVector<QPointF> ring = polygon;
    if (ring.first() != ring.last())
        ring.append(ring.first());
    std::unique_ptr<OGRGeometry> clipper = polygonFromRings({ring});
    QList<QUndoCommand *> cmds;
    QList<QPair<std::shared_ptr<VectorLayer>, QVector<int>>> toDelete;
    for (const auto &[vl, i] : editableSelection()) {
        const Geom g = geomOf(*vl, i);
        std::unique_ptr<OGRGeometry> o = toOgr(g);
        if (!o->Intersects(clipper.get()))
            continue;
        std::unique_ptr<OGRGeometry> r(discardInside ? o->Difference(clipper.get()) : o->Intersection(clipper.get()));
        if (!r)
            continue;
        if (r->IsEmpty()) {
            toDelete.append({vl, {i}});
            continue;
        }
        Geom out;
        appendOgr(r.get(), out);
        out.polygon = g.polygon;
        cmds << new SetGeometriesCommand(m_doc, {{vl, i, g, out}}, tr("Clip"));
    }
    if (cmds.isEmpty() && toDelete.isEmpty())
        return tr("The clip polygon does not touch the selected features.");
    m_undo->beginMacro(tr("Clip"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    if (!toDelete.isEmpty())
        m_undo->push(new DeleteFeaturesCommand(m_doc, toDelete));
    m_undo->endMacro();
    return {};
}

QVariantMap EditSession::copyableAttributes(const std::shared_ptr<VectorLayer> &vl, int i) const
{
    static const QStringList system{"objectid", "fid", "gid", "ogc_fid", "globalid", "shape_length", "shape_area",
                                    "shape__length", "shape__area", "created_user", "created_date", "last_edited_user",
                                    "last_edited_date", "cartova_rev", "created_by", "created_at", "modified_by", "modified_at",
                                    "shape", "geom", "geometry", "wkb_geometry"};
    QVariantMap values;
    if (vl->fid(i) >= 0) {
        QString err;
        if (auto src = AttributeSource::open(vl->source, vl->subLayer, &err)) {
            const QVariantList row = src->row(vl->fid(i));
            for (int k = 0; k < src->fields().size(); ++k)
                if (!system.contains(src->fields()[k].name.toLower()) && !row.value(k).isNull())
                    values.insert(src->fields()[k].name, row.value(k));
        }
    }
    const QVariantMap pending = vl->pendingAttributes(i);
    for (auto it = pending.cbegin(); it != pending.cend(); ++it)
        if (!system.contains(it.key().toLower()))
            values.insert(it.key(), it.value());
    return values;
}

namespace {
// Keeps only the parts of `g` with the dimension of the target (polygons for a polygon layer,
// lines for a line layer): an overlay result can be a collection of polygons, lines and points.
Geom partsOfKind(const OGRGeometry *g, bool polygon)
{
    Geom out;
    out.polygon = polygon;
    std::function<void(const OGRGeometry *)> walk = [&](const OGRGeometry *x) {
        const auto t = wkbFlatten(x->getGeometryType());
        if (t == wkbGeometryCollection || t == wkbMultiPolygon || t == wkbMultiLineString || t == wkbMultiPoint) {
            for (const OGRGeometry *p : *x->toGeometryCollection())
                walk(p);
        } else if (polygon && t == wkbPolygon) {
            Geom one;
            appendOgr(x, one);
            out.parts += one.parts;
        } else if (!polygon && t == wkbLineString) {
            Geom one;
            appendOgr(x, one);
            out.parts += one.parts;
        }
    };
    walk(g);
    return out;
}

double geomSize(const OGRGeometry *g)
{
    if (!g)
        return 0;
    const auto t = wkbFlatten(g->getGeometryType());
    if (t == wkbPolygon || t == wkbMultiPolygon)
        return OGR_G_Area(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(g)));
    return OGR_G_Length(OGRGeometry::ToHandle(const_cast<OGRGeometry *>(g)));
}
} // namespace

QVector<QVector<QPointF>> EditSession::clipArea(double buffer, QString *error, const QVector<FeatureRef> &inputsIn) const
{
    std::unique_ptr<OGRGeometry> area;
    bool any = false;
    QVector<FeatureRef> inputs = inputsIn;
    if (inputs.isEmpty())
        for (const MapLayerPtr &l : m_doc->layers())
            if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->drawn())
                for (int i : vl->selectedIndexes())
                    inputs.append({vl, i});
    for (const FeatureRef &in : std::as_const(inputs)) {
        const auto &vl = in.layer;
        if (!vl || in.index < 0 || in.index >= vl->featureCount() || vl->isDeleted(in.index))
            continue;
        {
            const int i = in.index;
            any = true;
            std::unique_ptr<OGRGeometry> o = toOgr(geomOf(*vl, i));
            if (!o)
                continue;
            const bool poly = vl->isPolygon(i);
            if (!poly && buffer <= 0)
                continue; // a line or point clips only with a buffer
            std::unique_ptr<OGRGeometry> b(buffer > 0 ? o->Buffer(buffer, 24) : (poly ? o->clone() : nullptr));
            if (!b)
                continue;
            area.reset(area ? area->Union(b.get()) : b.release());
        }
    }
    if (!any) {
        if (error)
            *error = tr("Make a selection: select the feature(s) to clip with.");
        return {};
    }
    if (!area || area->IsEmpty()) {
        if (error)
            *error = tr("Specify a buffer distance greater than zero to clip with line or point features.");
        return {};
    }
    return partsOfKind(area.get(), true).parts;
}

QVector<EditSession::FeatureRef> EditSession::clipCandidates(double buffer, ClipMethod method, const QVector<FeatureRef> &inputs) const
{
    QVector<FeatureRef> out;
    const QVector<QVector<QPointF>> rings = clipArea(buffer, nullptr, inputs);
    if (rings.isEmpty())
        return out;
    std::unique_ptr<OGRGeometry> area = polygonFromRings(rings);
    OGREnvelope env;
    area->getEnvelope(&env);
    const QRectF box(QPointF(env.MinX, env.MinY), QPointF(env.MaxX, env.MaxY));
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn() || vl->geometryKind() == VectorLayer::GeometryKind::Point)
            continue;
        if (isEnterprise(vl.get()) && enterprise::isReadOnlySource(vl->source))
            continue;
        QVector<int> sel;
        if (inputs.isEmpty())
            sel = vl->selectedIndexes();
        else
            for (const FeatureRef &in : inputs)
                if (in.layer == vl)
                    sel << in.index;
        for (int i : vl->featuresIntersecting(box)) {
            if (sel.contains(i) || vl->isDeleted(i))
                continue; // the input features are never clipped
            if (method != ClipMethod::Contain) {
                std::unique_ptr<OGRGeometry> o = toOgr(geomOf(*vl, i));
                if (!o || !o->Intersects(area.get()))
                    continue;
            }
            out.append({vl, i});
        }
    }
    return out;
}

QString EditSession::clipFeatures(double buffer, ClipMethod method, const QVector<FeatureRef> &targets, const QVector<FeatureRef> &inputs)
{
    QString err;
    const QVector<QVector<QPointF>> rings = clipArea(buffer, &err, inputs);
    if (rings.isEmpty())
        return err;
    if (targets.isEmpty())
        return tr("No target features: nothing visible and editable touches the clip area.");
    std::unique_ptr<OGRGeometry> area = polygonFromRings(rings);
    QList<QUndoCommand *> cmds;
    QHash<VectorLayer *, QPair<std::shared_ptr<VectorLayer>, QVector<int>>> del;
    int changed = 0;
    auto remove = [&](const FeatureRef &t) {
        auto &e = del[t.layer.get()];
        e.first = t.layer;
        e.second << t.index;
    };
    for (const FeatureRef &t : targets) {
        if (!t.layer || !t.layer->isEditable() || t.index < 0 || t.layer->isDeleted(t.index))
            continue;
        const Geom g = geomOf(*t.layer, t.index);
        std::unique_ptr<OGRGeometry> o = toOgr(g);
        if (!o)
            continue;
        const bool inter = o->Intersects(area.get());
        if (!inter) {
            if (method == ClipMethod::Contain) {
                remove(t);
                ++changed;
            }
            continue;
        }
        std::unique_ptr<OGRGeometry> inside(o->Intersection(area.get()));
        std::unique_ptr<OGRGeometry> outside(o->Difference(area.get()));
        const Geom in = inside ? partsOfKind(inside.get(), g.polygon) : Geom{};
        const Geom out = outside ? partsOfKind(outside.get(), g.polygon) : Geom{};
        const double tiny = geomSize(o.get()) * 1e-9;
        const bool hasIn = !in.parts.isEmpty() && geomSize(inside.get()) > tiny;
        const bool hasOut = !out.parts.isEmpty() && geomSize(outside.get()) > tiny;
        switch (method) {
        case ClipMethod::Discard:
            if (!hasIn)
                continue;
            if (hasOut)
                cmds << new SetGeometriesCommand(m_doc, {{t.layer, t.index, g, out}}, tr("Clip"));
            else
                remove(t);
            break;
        case ClipMethod::Preserve:
        case ClipMethod::Contain:
            if (!hasOut)
                continue;
            if (hasIn)
                cmds << new SetGeometriesCommand(m_doc, {{t.layer, t.index, g, in}}, tr("Clip"));
            else
                remove(t);
            break;
        case ClipMethod::Split: {
            if (!hasIn || !hasOut)
                continue;
            cmds << new SetGeometriesCommand(m_doc, {{t.layer, t.index, g, out}}, tr("Clip"));
            auto *add = new PasteFeatureCommand(m_doc, t.layer, in.parts.first(),
                                                g.polygon ? VectorLayer::EditGeometry::Polygon : VectorLayer::EditGeometry::Line,
                                                copyableAttributes(t.layer, t.index));
            add->setParts(in.parts);
            cmds << add;
            break;
        }
        }
        ++changed;
    }
    if (cmds.isEmpty() && del.isEmpty())
        return tr("Nothing to clip: the target features do not cross the clip area.");
    m_undo->beginMacro(tr("Clip"));
    for (QUndoCommand *c : std::as_const(cmds))
        m_undo->push(c);
    if (!del.isEmpty()) {
        QList<QPair<std::shared_ptr<VectorLayer>, QVector<int>>> list;
        for (const auto &e : std::as_const(del))
            list.append(e);
        m_undo->push(new DeleteFeaturesCommand(m_doc, list));
    }
    m_undo->endMacro();
    Q_EMIT message(tr("Clipped %n feature(s).", nullptr, changed));
    return {};
}

QString EditSession::extendTrimSelectedTo(const QPointF &near)
{
    // Target = the line (any visible vector layer) nearest to the click.
    std::unique_ptr<OGRGeometry> target;
    double best = 1e300;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->drawn())
            continue;
        const QRectF box(near - QPointF(1e9, 1e9), QSizeF(2e9, 2e9));
        OGRPoint pt(near.x(), near.y());
        for (int i : vl->featuresIntersecting(box)) {
            if (vl->isSelected(i) || !vl->points(i).isEmpty())
                continue;
            std::unique_ptr<OGRGeometry> g = toOgr(geomOf(*vl, i));
            std::unique_ptr<OGRGeometry> edge(vl->isPolygon(i) ? g->Boundary() : g->clone());
            const double d = edge->Distance(&pt);
            if (d < best) {
                best = d;
                target = std::move(edge);
            }
        }
    }
    if (!target)
        return tr("Click near the line to extend or trim to.");
    QVector<SetGeometriesCommand::Item> items;
    for (const auto &[vl, i] : editableSelection()) {
        Geom g = geomOf(*vl, i);
        if (g.polygon || g.parts.size() != 1 || g.parts[0].size() < 2)
            continue;
        QVector<QPointF> line = g.parts[0];
        std::unique_ptr<OGRGeometry> lg = toOgr(g);
        Geom after = g;
        if (lg->Intersects(target.get())) {
            // Trim: cut at the crossing and keep the longer part.
            std::unique_ptr<OGRGeometry> diff = splitLine(lg.get(), target.get());
            Geom parts;
            if (diff)
                appendOgr(diff.get(), parts);
            if (parts.parts.size() < 2)
                continue;
            int keep = 0;
            auto len = [](const QVector<QPointF> &v) {
                double s = 0;
                for (int k = 1; k < v.size(); ++k)
                    s += QLineF(v[k - 1], v[k]).length();
                return s;
            };
            for (int k = 1; k < parts.parts.size(); ++k)
                if (len(parts.parts[k]) > len(parts.parts[keep]))
                    keep = k;
            after.parts = {parts.parts[keep]};
        } else {
            // Extend: prolong the end segment nearest to the target until it meets it.
            const bool fromEnd = [&] {
                OGRPoint s(line.first().x(), line.first().y()), e(line.last().x(), line.last().y());
                return target->Distance(&e) <= target->Distance(&s);
            }();
            if (!fromEnd)
                std::reverse(line.begin(), line.end());
            const QPointF p1 = line[line.size() - 2], p2 = line.last();
            const QPointF dir = p2 - p1;
            const double dl = std::hypot(dir.x(), dir.y());
            if (dl == 0)
                continue;
            OGREnvelope env;
            target->getEnvelope(&env);
            const double reach = std::hypot(env.MaxX - env.MinX, env.MaxY - env.MinY) +
                                 std::hypot(p2.x() - env.MinX, p2.y() - env.MinY) * 2;
            OGRLineString ray;
            ray.addPoint(p2.x(), p2.y());
            ray.addPoint(p2.x() + dir.x() / dl * reach, p2.y() + dir.y() / dl * reach);
            std::unique_ptr<OGRGeometry> hit(ray.Intersection(target.get()));
            if (!hit || hit->IsEmpty())
                continue;
            // Nearest intersection point along the ray.
            Geom pts;
            appendOgr(hit.get(), pts);
            QVector<QPointF> cands = pts.points;
            for (const auto &pp : pts.parts)
                cands += pp;
            if (cands.isEmpty())
                continue;
            QPointF bestP = cands.first();
            for (const QPointF &c : cands)
                if (QLineF(p2, c).length() < QLineF(p2, bestP).length())
                    bestP = c;
            line.last() = bestP;
            if (!fromEnd)
                std::reverse(line.begin(), line.end());
            after.parts = {line};
        }
        items.append({vl, i, g, after});
    }
    if (items.isEmpty())
        return tr("Select lines in an editable layer, then click the line to extend or trim them to.");
    m_undo->push(new SetGeometriesCommand(m_doc, items, tr("Extend or Trim")));
    return {};
}

QString EditSession::addGeodetic(const std::shared_ptr<VectorLayer> &layer, const QPointF &a, const QPointF &b)
{
    if (!layer || !layer->isEditable() || layer->geometryKind() != VectorLayer::GeometryKind::Line)
        return tr("Choose an editable line layer for the geodetic line.");
    m_undo->push(new AddFeatureCommand(m_doc, layer, densifyGeodesic(a, b, m_doc->crs()), VectorLayer::EditGeometry::Line));
    return {};
}


// ============================================================================
// Esri enterprise geodatabase editing (in place)
// ============================================================================
namespace {
// libpq conninfo of a "PG:... tables=..." source, with the in-memory password.
QByteArray conninfoOf(const QString &source)
{
    QString s = QString::fromUtf8(gdal::openName(source));
    s.remove(0, 3); // "PG:"
    const int t = s.indexOf(QLatin1String(" tables="));
    if (t >= 0)
        s.truncate(t);
    return (s + QStringLiteral(" connect_timeout=8 application_name='Cartova'")).toUtf8();
}

QString tableOf(const QString &source)
{
    const int t = source.indexOf(QLatin1String(" tables="));
    return t < 0 ? QString() : source.mid(t + 8).section(QLatin1Char(' '), 0, 0).section(QLatin1Char('('), 0, 0);
}

bool ident(const QString &s) { return QRegularExpression(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,62}$")).match(s).hasMatch(); }
} // namespace

QString EditSession::enableEsriEditing(VectorLayer *layer)
{
    QString err;
    auto c = PgConnection::openConninfo(conninfoOf(layer->source), &err);
    if (!c)
        return tr("Cannot connect to the database: %1").arg(err);
    if (enterprise::geodatabaseKind(*c) != QLatin1String("esri"))
        return QStringLiteral("not-esri");

    EsriTarget t;
    const QString full = tableOf(layer->source);
    t.owner = full.section(QLatin1Char('.'), 0, 0).toLower();
    t.table = full.section(QLatin1Char('.'), 1).toLower();
    if (t.table.endsWith(QLatin1String("_evw")))
        t.table.chop(4);
    if (!ident(t.owner) || !ident(t.table))
        return tr("Unsupported table name %1.").arg(full);
    const QString base = t.owner + QLatin1Char('.') + t.table;

    QStringList cols;
    for (const QVariantList &r : c->query(QStringLiteral("SELECT lower(column_name) FROM information_schema.columns "
                                                         "WHERE table_schema = $1 AND table_name = $2"), {t.owner, t.table}))
        cols << r.value(0).toString();
    if (cols.contains(QLatin1String("gdb_branch_id")))
        return tr("%1 is branch versioned. ArcGIS only allows editing branch-versioned data through a feature service, "
                  "so GEOX does not edit it directly.").arg(layer->name);
    if (cols.contains(QLatin1String("gdb_from_date")) || cols.contains(QLatin1String("gdb_archive_oid")))
        return tr("%1 has archiving enabled. Its history is maintained by ArcGIS, so GEOX does not edit it directly.")
            .arg(layer->name);
    t.versioned = !c->scalar(QStringLiteral("SELECT to_regclass($1)::text"), {base + QStringLiteral("_evw")}).isEmpty();
    t.target = t.versioned ? base + QStringLiteral("_evw") : base;

    const QString reg = c->scalar(QStringLiteral("SELECT lower(rowid_column) FROM sde.sde_table_registry "
                                                 "WHERE lower(owner) = $1 AND lower(table_name) = $2"), {t.owner, t.table});
    t.oidCol = reg.isEmpty() ? QStringLiteral("objectid") : reg;
    if (!cols.contains(t.oidCol))
        return tr("%1 has no ObjectID column; it cannot be edited.").arg(layer->name);
    t.geomCol = c->scalar(QStringLiteral("SELECT f_geometry_column FROM geometry_columns WHERE f_table_schema = $1 "
                                         "AND f_table_name = $2"), {t.owner, t.table});
    t.srid = c->scalar(QStringLiteral("SELECT srid FROM geometry_columns WHERE f_table_schema = $1 AND f_table_name = $2"),
                       {t.owner, t.table}).toInt();
    if (t.geomCol.isEmpty())
        return tr("%1 does not use PostGIS geometry storage; GEOX cannot edit it.").arg(layer->name);
    if (cols.contains(QLatin1String("globalid")))
        t.globalIdCol = QStringLiteral("globalid");
    for (const QString &e : {QStringLiteral("created_user"), QStringLiteral("created_date"), QStringLiteral("last_edited_user"),
                             QStringLiteral("last_edited_date")})
        if (cols.contains(e))
            t.trackingCols << e;
    if (!ident(t.oidCol) || !ident(t.geomCol))
        return tr("Unsupported column names in %1.").arg(layer->name);

    // Can this login write here at all?
    if (c->scalar(QStringLiteral("SELECT has_table_privilege($1, 'UPDATE')::text"), {t.target}) != QLatin1String("true"))
        return tr("Your database user has no edit permission on %1. Ask the geodatabase administrator to grant it.")
            .arg(layer->name);

    // Attribute checksum: every column of the edited view / table except the ObjectID, the
    // geometry and the editor tracking columns (those change on every save, by anyone).
    {
        const QString view = t.target.section(QLatin1Char('.'), 1);
        QStringList attrCols;
        for (const QVariantList &r : c->query(QStringLiteral("SELECT lower(column_name) FROM information_schema.columns "
                                                             "WHERE table_schema = $1 AND table_name = $2 ORDER BY ordinal_position"),
                                              {t.owner, view})) {
            const QString col = r.value(0).toString();
            if (col == t.oidCol || col == t.geomCol || t.trackingCols.contains(col) || !ident(col))
                continue;
            attrCols << col;
        }
        if (!attrCols.isEmpty())
            t.attrExpr = QStringLiteral("md5(ROW(%1)::text)").arg(attrCols.join(QStringLiteral(", ")));
    }
    if (t.versioned)
        c->exec(QStringLiteral("SELECT sde.sde_set_current_version('sde.DEFAULT')"));
    readEsriBaseline(*c, t);
    m_esri[layer] = t;
    // New features get their ObjectID from the geodatabase when they are drawn (Pro reserves it
    // with sde.next_rowid too); Save inserts them with that ObjectID.
    if (!enterprise::isReadOnlyDatabase(c->scalar(QStringLiteral("SELECT current_database()")))) {
        const QByteArray conninfo = conninfoOf(layer->source);
        const QString owner = t.owner, table = t.table;
        auto conn = std::shared_ptr<PgConnection>(PgConnection::openConninfo(conninfo, nullptr).release());
        if (conn)
            layer->setObjectIdSource([conn, owner, table]() -> qint64 {
                bool ok = false;
                const qint64 id = conn->scalar(QStringLiteral("SELECT sde.next_rowid($1, $2)"), {owner, table}).toLongLong(&ok);
                return ok ? id : -1;
            });
    }
    return {};
}

void EditSession::readEsriBaseline(PgConnection &c, EsriTarget &t, const QList<qint64> *oids)
{
    QString where;
    if (oids) {
        if (oids->isEmpty())
            return;
        QStringList ids;
        for (qint64 o : *oids)
            ids << QString::number(o);
        where = QStringLiteral(" WHERE %1 IN (%2)").arg(t.oidCol, ids.join(QLatin1Char(',')));
        for (qint64 o : *oids) { // deleted rows disappear from the baseline
            t.md5.remove(o);
            t.attrMd5.remove(o);
        }
    } else {
        t.md5.clear();
        t.attrMd5.clear();
    }
    const QString attr = t.attrExpr.isEmpty() ? QStringLiteral("''") : t.attrExpr;
    for (const QVariantList &r : c.query(QStringLiteral("SELECT %1, md5(ST_AsBinary(%2)), %3 FROM %4%5")
                                             .arg(t.oidCol, t.geomCol, attr, t.target, where))) {
        const qint64 oid = r.value(0).toLongLong();
        t.md5.insert(oid, r.value(1).toString());
        t.attrMd5.insert(oid, r.value(2).toString());
    }
}

void EditSession::refreshEsriBaseline(const VectorLayer *layer)
{
    if (const auto reader = esriBaselineReader(layer))
        setEsriBaseline(layer, reader());
}

std::function<EditSession::EsriBaseline()> EditSession::esriBaselineReader(const VectorLayer *layer) const
{
    auto it = m_esri.find(layer);
    if (it == m_esri.end())
        return {};
    EsriTarget t = it->second; // a copy: the reader never touches the session
    t.md5.clear();
    t.attrMd5.clear();
    const QByteArray conninfo = conninfoOf(layer->source);
    return [t, conninfo]() mutable {
        EsriBaseline b;
        auto c = PgConnection::openConninfo(conninfo, nullptr);
        if (!c)
            return b;
        if (t.versioned)
            c->exec(QStringLiteral("SELECT sde.sde_set_current_version('sde.DEFAULT')"));
        readEsriBaseline(*c, t);
        b.md5 = std::move(t.md5);
        b.attrMd5 = std::move(t.attrMd5);
        b.ok = !b.md5.isEmpty() || c->scalar(QStringLiteral("SELECT count(*) FROM %1").arg(t.target)) == QLatin1String("0");
        return b;
    };
}

void EditSession::setEsriBaseline(const VectorLayer *layer, const EsriBaseline &b)
{
    auto it = m_esri.find(layer);
    if (it == m_esri.end() || !b.ok)
        return;
    it->second.md5 = b.md5;
    it->second.attrMd5 = b.attrMd5;
}

QString EditSession::esriChangeToken(const QString &source)
{
    if (!source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive))
        return {};
    const QString full = tableOf(source);
    QString owner = full.section(QLatin1Char('.'), 0, 0).toLower(), table = full.section(QLatin1Char('.'), 1).toLower();
    if (table.endsWith(QLatin1String("_evw")))
        table.chop(4);
    if (!ident(owner) || !ident(table))
        return {};
    auto c = PgConnection::openConninfo(conninfoOf(source), nullptr);
    if (!c || c->scalar(QStringLiteral("SELECT to_regclass('sde.sde_table_registry')::text")).isEmpty())
        return {};
    // Versioned edits go to the delta tables a<id> / d<id> and move DEFAULT to a new state;
    // unversioned edits go to the table itself. Write counters of all three (read-only stats).
    const QString reg = c->scalar(QStringLiteral("SELECT registration_id FROM sde.sde_table_registry "
                                                 "WHERE lower(owner) = $1 AND lower(table_name) = $2"), {owner, table});
    QStringList rels{owner + QLatin1Char('.') + table};
    if (!reg.isEmpty())
        rels << owner + QStringLiteral(".a") + reg << owner + QStringLiteral(".d") + reg;
    QString token;
    for (const QString &r : std::as_const(rels))
        token += c->scalar(QStringLiteral("SELECT n_tup_ins + n_tup_upd + n_tup_del FROM pg_stat_all_tables "
                                          "WHERE relid = to_regclass($1)"), {r}) + QLatin1Char('/');
    if (!c->scalar(QStringLiteral("SELECT to_regclass('sde.sde_versions')::text")).isEmpty())
        token += c->scalar(QStringLiteral("SELECT state_id::text FROM sde.sde_versions WHERE lower(name) = 'default' "
                                          "AND lower(owner) = 'sde'"));
    return token;
}

QString EditSession::writeEsri(VectorLayer *layer)
{
    EsriTarget &t = m_esri[layer];
    QString err;
    auto c = PgConnection::openConninfo(conninfoOf(layer->source), &err);
    if (!c)
        return tr("Cannot connect to the database: %1").arg(err);
    if (enterprise::isReadOnlyDatabase(c->scalar(QStringLiteral("SELECT current_database()"))))
        return tr("Read-only database; nothing was written.");

    // Map CRS -> layer CRS
    OGRSpatialReference mapSrs, layerSrs;
    mapSrs.SetFromUserInput(m_doc->crs().toUtf8().constData());
    mapSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    layerSrs.importFromEPSG(t.srid);
    layerSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> ct;
    if (t.srid > 0 && !layerSrs.IsSame(&mapSrs))
        ct.reset(OGRCreateCoordinateTransformation(&mapSrs, &layerSrs));
    const QStringList gc{t.owner, t.table};
    const QString gtName =
        c->scalar(QStringLiteral("SELECT type FROM geometry_columns WHERE f_table_schema = $1 AND f_table_name = $2"), gc).toUpper();
    const int dims =
        c->scalar(QStringLiteral("SELECT coord_dimension FROM geometry_columns WHERE f_table_schema = $1 AND f_table_name = $2"), gc)
            .toInt();
    OGRwkbGeometryType gt = wkbUnknown;
    if (gtName.contains(QLatin1String("POLYGON")))
        gt = wkbMultiPolygon;
    else if (gtName.contains(QLatin1String("LINE")))
        gt = wkbMultiLineString;
    else if (gtName.contains(QLatin1String("MULTIPOINT")))
        gt = wkbMultiPoint;
    else if (gtName.contains(QLatin1String("POINT")))
        gt = wkbPoint;
    else if (layer->geometryKind() == VectorLayer::GeometryKind::Polygon) // generic "geometry" column:
        gt = wkbMultiPolygon;                                              // store like ArcGIS does
    else if (layer->geometryKind() == VectorLayer::GeometryKind::Line)
        gt = wkbMultiLineString;
    auto hexWkb = [&](int i, QString *out) -> bool {
        std::unique_ptr<OGRGeometry> g = buildGeometry(*layer, i, gt);
        if (!g || (ct && g->transform(ct.get()) != OGRERR_NONE))
            return false;
        if (dims >= 3)
            g->set3D(TRUE);
        std::vector<unsigned char> buf(g->WkbSize());
        g->exportToWkb(wkbNDR, buf.data(), wkbVariantIso);
        *out = QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(buf.data()), int(buf.size())).toHex());
        return true;
    };
    const QString geomExpr = QStringLiteral("ST_SetSRID(ST_GeomFromWKB(decode($1, 'hex')), %1)").arg(t.srid);
    QString editSet, editCols, editVals;
    for (const QString &e : std::as_const(t.trackingCols)) {
        const QString v = e.endsWith(QLatin1String("_user")) ? QStringLiteral("current_user")
                                                             : QStringLiteral("(now() AT TIME ZONE 'utc')");
        editCols += QStringLiteral(", ") + e;
        editVals += QStringLiteral(", ") + v;
        if (e.startsWith(QLatin1String("last_edited")))
            editSet += QStringLiteral(", %1 = %2").arg(e, v);
    }
    auto conflict = [&](qint64 oid) -> QString {
        if (!t.md5.contains(oid))
            return {};
        const auto rows = c->query(QStringLiteral("SELECT md5(ST_AsBinary(%1)) FROM %2 WHERE %3 = $1").arg(t.geomCol, t.target, t.oidCol),
                                   {QString::number(oid)});
        if (rows.isEmpty())
            return tr("Feature %1 of %2 was deleted by another user. Nothing was saved; refresh and redo your change.")
                .arg(oid)
                .arg(layer->name);
        if (rows.first().value(0).toString() != t.md5.value(oid))
            return tr("Conflict: feature %1 of %2 was changed by another user after you started editing. Nothing was "
                      "saved; refresh the layer, then redo your change.")
                .arg(oid)
                .arg(layer->name);
        return {};
    };

    if (!c->exec(QStringLiteral("BEGIN"), &err))
        return err;
    if (t.versioned)
        c->exec(QStringLiteral("SELECT sde.sde_set_current_version('sde.DEFAULT')"));
    auto fail = [&](const QString &e) {
        c->exec(QStringLiteral("ROLLBACK"));
        return e;
    };
    QVector<QPair<int, qint64>> saved;
    for (int i = 0; i < layer->featureCount(); ++i) {
        const bool isNew = layer->isNew(i), deleted = layer->isDeleted(i), dirty = layer->isGeometryDirty(i);
        if (isNew && deleted)
            continue;
        const qint64 oid = layer->fid(i);
        if (deleted && !isNew) {
            if (const QString cf = conflict(oid); !cf.isEmpty())
                return fail(cf);
            if (!c->exec(QStringLiteral("DELETE FROM %1 WHERE %2 = %3").arg(t.target, t.oidCol).arg(oid), &err))
                return fail(tr("Cannot delete feature %1: %2").arg(oid).arg(err));
            saved.append({i, -1});
            continue;
        }
        if (!isNew && !dirty)
            continue;
        QString wkb;
        if (!hexWkb(i, &wkb))
            return fail(tr("Cannot convert the geometry of feature %1.").arg(oid));
        if (isNew) {
            QString cols = t.oidCol + QStringLiteral(", ") + t.geomCol + editCols;
            const qint64 reserved = layer->objectId(i); // reserved with sde.next_rowid when drawn
            QString vals = (reserved > 0 ? QString::number(reserved) : QStringLiteral("sde.next_rowid('%1', '%2')").arg(t.owner, t.table)) +
                           QStringLiteral(", %1").arg(geomExpr) + editVals;
            if (!t.globalIdCol.isEmpty()) {
                cols += QStringLiteral(", ") + t.globalIdCol;
                vals += QStringLiteral(", sde.next_globalid()");
            }
            QStringList params{wkb};
            const QVariantMap tmpl = layer->newAttributes(i);
            for (auto a = tmpl.cbegin(); a != tmpl.cend(); ++a) {
                const QString col = a.key().toLower();
                if (!ident(col) || a.value().isNull())
                    continue;
                params << a.value().toString();
                cols += QStringLiteral(", ") + col;
                vals += QStringLiteral(", $%1").arg(params.size());
            }
            const auto r = c->query(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3) RETURNING %4").arg(t.target, cols, vals, t.oidCol),
                                    params, &err);
            if (r.isEmpty())
                return fail(tr("Cannot add a feature: %1").arg(err));
            saved.append({i, r.first().value(0).toLongLong()});
        } else {
            if (const QString cf = conflict(oid); !cf.isEmpty())
                return fail(cf);
            err.clear();
            c->query(QStringLiteral("UPDATE %1 SET %2 = %3%4 WHERE %5 = %6")
                         .arg(t.target, t.geomCol, geomExpr, editSet, t.oidCol)
                         .arg(oid),
                     {wkb}, &err);
            if (!err.isEmpty())
                return fail(tr("Cannot update feature %1: %2").arg(oid).arg(err));
            saved.append({i, oid});
        }
    }
    // Pending attribute edits of existing features.
    for (int i : layer->featuresWithPendingAttributes()) {
        if (i < 0 || i >= layer->featureCount() || layer->isNew(i) || layer->isDeleted(i) || layer->fid(i) < 0)
            continue;
        QStringList sets, params;
        const QVariantMap vals = layer->pendingAttributes(i);
        for (auto a = vals.cbegin(); a != vals.cend(); ++a) {
            const QString col = a.key().toLower();
            if (!ident(col))
                continue;
            if (a.value().isNull() || a.value().toString().isEmpty()) {
                sets << QStringLiteral("%1 = NULL").arg(col);
            } else {
                params << a.value().toString();
                sets << QStringLiteral("%1 = $%2").arg(col).arg(params.size());
            }
        }
        if (sets.isEmpty())
            continue;
        // Attribute conflict: another user changed this row's values after we read them.
        const qint64 aoid = layer->fid(i);
        if (!t.attrExpr.isEmpty() && t.attrMd5.contains(aoid)) {
            const auto rows = c->query(QStringLiteral("SELECT %1 FROM %2 WHERE %3 = $1").arg(t.attrExpr, t.target, t.oidCol),
                                       {QString::number(aoid)});
            if (rows.isEmpty())
                return fail(tr("Feature %1 of %2 was deleted by another user. Nothing was saved; refresh and redo your change.")
                                .arg(aoid)
                                .arg(layer->name));
            if (rows.first().value(0).toString() != t.attrMd5.value(aoid))
                return fail(tr("Conflict: the attributes of feature %1 of %2 were changed by another user after you "
                               "started editing. Nothing was saved; refresh the layer, then redo your change.")
                                .arg(aoid)
                                .arg(layer->name));
        }
        err.clear();
        c->query(QStringLiteral("UPDATE %1 SET %2%3 WHERE %4 = %5")
                     .arg(t.target, sets.join(QStringLiteral(", ")), editSet, t.oidCol)
                     .arg(layer->fid(i)),
                 params, &err);
        if (!err.isEmpty())
            return fail(tr("Cannot update the attributes of feature %1: %2").arg(layer->fid(i)).arg(err));
    }
    if (!c->exec(QStringLiteral("COMMIT"), &err))
        return fail(tr("Cannot commit the edits of %1: %2").arg(layer->name, err));
    // New baseline for the rows WE wrote only. Other rows keep the baseline of what is drawn:
    // re-reading them here (without re-reading the features) would accept another user's change
    // as "seen" and let a later edit overwrite it silently. The map re-reads the layer after Save
    // (refreshEsriBaseline + reload) to show the other users' edits.
    QList<qint64> touched;
    for (const auto &sv : std::as_const(saved))
        touched << (sv.second >= 0 ? sv.second : layer->fid(sv.first));
    for (int i : layer->featuresWithPendingAttributes())
        if (i >= 0 && i < layer->featureCount() && layer->fid(i) >= 0)
            touched << layer->fid(i);
    for (const auto &sv : std::as_const(saved))
        layer->markSaved(sv.first, sv.second);
    readEsriBaseline(*c, t, &touched);
    return {};
}


// ============================================================================
// Attribute edits (Attributes pane)
// ============================================================================
QString EditSession::editAttributes(const std::shared_ptr<VectorLayer> &layer, qint64 fid, const QVariantMap &values)
{
    if (!layer || values.isEmpty())
        return {};
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    const int index = layer->indexOfFid(fid);
    if (index < 0)
        return tr("Feature %1 is not in %2.").arg(fid).arg(layer->name);
    m_undo->push(new SetAttributesCommand(m_doc, layer, index, values));
    Q_EMIT editsChanged();
    return {};
}

QString EditSession::editAttributesMany(const std::shared_ptr<VectorLayer> &layer, const QHash<qint64, QVariantMap> &rows,
                                        const QString &label)
{
    if (!layer || rows.isEmpty())
        return {};
    if (isEnterprise(layer.get()) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database.").arg(layer->name);
    for (auto it = rows.cbegin(); it != rows.cend(); ++it)
        if (layer->indexOfFid(it.key()) < 0)
            return tr("Feature %1 is not in %2.").arg(it.key()).arg(layer->name);
    m_undo->beginMacro(label);
    for (auto it = rows.cbegin(); it != rows.cend(); ++it)
        if (!it.value().isEmpty())
            m_undo->push(new SetAttributesCommand(m_doc, layer, layer->indexOfFid(it.key()), it.value()));
    m_undo->endMacro();
    Q_EMIT editsChanged();
    return {};
}

QString EditSession::setAttributes(VectorLayer *layer, qint64 fid, const QVariantMap &values)
{
    if (!layer || values.isEmpty())
        return {};
    if (fid < 0)
        return tr("Save the new feature first, then edit its attributes.");
    if (isEnterprise(layer) && enterprise::isReadOnlySource(layer->source))
        return tr("%1 is in a read-only database; nothing was written.").arg(layer->name);

    if (m_esri.count(layer)) { // Esri geodatabase: SQL on the table or its versioned view
        const EsriTarget &t = m_esri[layer];
        QString err;
        auto c = PgConnection::openConninfo(conninfoOf(layer->source), &err);
        if (!c)
            return tr("Cannot connect to the database: %1").arg(err);
        QStringList sets, params;
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const QString col = it.key().toLower();
            if (!ident(col))
                return tr("Unsupported field name %1.").arg(it.key());
            if (it.value().isNull() || it.value().toString().isEmpty()) {
                sets << QStringLiteral("%1 = NULL").arg(col);
            } else {
                params << it.value().toString();
                sets << QStringLiteral("%1 = $%2").arg(col).arg(params.size());
            }
        }
        for (const QString &e : t.trackingCols)
            if (e.startsWith(QLatin1String("last_edited")))
                sets << QStringLiteral("%1 = %2").arg(e, e.endsWith(QLatin1String("_user")) ? QStringLiteral("current_user")
                                                                                          : QStringLiteral("(now() AT TIME ZONE 'utc')"));
        if (t.versioned)
            c->exec(QStringLiteral("SELECT sde.sde_set_current_version('sde.DEFAULT')"));
        c->query(QStringLiteral("UPDATE %1 SET %2 WHERE %3 = %4").arg(t.target, sets.join(QStringLiteral(", ")), t.oidCol).arg(fid),
                 params, &err);
        if (!err.isEmpty())
            return tr("Cannot update the attributes of feature %1: %2").arg(fid).arg(err);
        Q_EMIT message(tr("Attributes of feature %1 saved to %2.").arg(fid).arg(layer->name));
        return {};
    }

    // Working copy (GeoPackage) or Cartova Enterprise table: through OGR.
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(layer->source).constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    OGRLayer *lyr = !ds ? nullptr
                        : (layer->subLayer.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layer->subLayer.toUtf8().constData()));
    if (!lyr)
        return tr("Cannot open %1 for writing: %2").arg(layer->name, gdal::lastErrorMessage());
    OGRFeatureUniquePtr f(lyr->GetFeature(fid));
    if (!f)
        return tr("Feature %1 was not found.").arg(fid);
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        const int idx = f->GetFieldIndex(it.key().toUtf8().constData());
        if (idx < 0)
            continue;
        if (it.value().isNull() || it.value().toString().isEmpty())
            f->SetFieldNull(idx);
        else
            f->SetField(idx, it.value().toString().toUtf8().constData());
    }
    if (lyr->SetFeature(f.get()) != OGRERR_NONE)
        return tr("Cannot update feature %1: %2").arg(fid).arg(gdal::lastErrorMessage());
    Q_EMIT message(tr("Attributes of feature %1 saved.").arg(fid));
    return {};
}

} // namespace cartova
