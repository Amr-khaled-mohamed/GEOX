#include "data/VectorLayer.h"
#include "symbology/Cim.h"

#include <QJsonArray>

#include <QSet>
#include <QRegularExpression>

#include "data/GdalEnv.h"

#include <QFileInfo>
#include <QObject>
#include <QPainter>

#include <gdal_priv.h>
#include <ogr_geometry.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace cartova {

namespace {

// QRectF::united() ignores zero-size rectangles (single points, straight lines); this does not.
QRectF unite(const QRectF &a, const QRectF &b)
{
    return QRectF(QPointF(std::min(a.left(), b.left()), std::min(a.top(), b.top())),
                  QPointF(std::max(a.right(), b.right()), std::max(a.bottom(), b.bottom())));
}

// Like QRectF::intersects, but also true for zero-width/height boxes (straight lines, points).
bool overlaps(const QRectF &a, const QRectF &b)
{
    return a.left() <= b.right() && b.left() <= a.right() && a.top() <= b.bottom() && b.top() <= a.bottom();
}

QColor colorFor(const QString &key)
{
    static const QColor palette[] = {QColor("#2B7BBA"), QColor("#D95F02"), QColor("#1B9E77"), QColor("#7570B3"),
                                     QColor("#E7298A"), QColor("#66A61E"), QColor("#A6761D"), QColor("#E6AB02"),
                                     QColor("#1F78B4"), QColor("#B2182B")};
    return palette[qHash(key) % (sizeof(palette) / sizeof(palette[0]))];
}

void appendGeometry(const OGRGeometry *g, QPainterPath &path, QVector<QPointF> &points, bool &isPolygon)
{
    switch (wkbFlatten(g->getGeometryType())) {
    case wkbPoint: {
        const auto *p = g->toPoint();
        points.append(QPointF(p->getX(), p->getY()));
        break;
    }
    case wkbLineString:
    case wkbLinearRing: {
        const auto *ls = g->toSimpleCurve();
        const int n = ls->getNumPoints();
        if (n == 0)
            break;
        path.moveTo(ls->getX(0), ls->getY(0));
        for (int i = 1; i < n; ++i)
            path.lineTo(ls->getX(i), ls->getY(i));
        break;
    }
    case wkbPolygon: {
        isPolygon = true;
        for (const OGRLinearRing *ring : *g->toPolygon()) {
            const int n = ring->getNumPoints();
            if (n == 0)
                continue;
            path.moveTo(ring->getX(0), ring->getY(0));
            for (int i = 1; i < n; ++i)
                path.lineTo(ring->getX(i), ring->getY(i));
            path.closeSubpath();
        }
        break;
    }
    case wkbMultiPoint:
    case wkbMultiLineString:
    case wkbMultiPolygon:
    case wkbGeometryCollection:
        for (const OGRGeometry *part : *g->toGeometryCollection())
            appendGeometry(part, path, points, isPolygon);
        break;
    default:
        break; // TIN/polyhedral surfaces etc.: not drawn yet
    }
}

VectorLayer::GeometryKind kindOf(OGRwkbGeometryType t)
{
    switch (wkbFlatten(t)) {
    case wkbPoint:
    case wkbMultiPoint: return VectorLayer::GeometryKind::Point;
    case wkbLineString:
    case wkbMultiLineString:
    case wkbCircularString:
    case wkbCompoundCurve:
    case wkbMultiCurve: return VectorLayer::GeometryKind::Line;
    case wkbPolygon:
    case wkbMultiPolygon:
    case wkbCurvePolygon:
    case wkbMultiSurface: return VectorLayer::GeometryKind::Polygon;
    case wkbNone: return VectorLayer::GeometryKind::None;
    default: return VectorLayer::GeometryKind::Mixed;
    }
}

// Enterprise geodatabase layers often store shapes in a generic "geometry" column, so GDAL
// reports an unknown type. ArcGIS keeps the real type in the class definition (sde.gdb_items
// ShapeType); read it from there like Pro does. Returns Mixed when it is not a geodatabase class.
VectorLayer::GeometryKind enterpriseShapeKind(const QString &source, const QString &layerName)
{
    if (!source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive))
        return VectorLayer::GeometryKind::Mixed;
    QString table = layerName.toLower();
    if (const int t = source.indexOf(QLatin1String(" tables=")); t >= 0)
        table = source.mid(t + 8).section(QLatin1Char(' '), 0, 0).toLower();
    if (table.endsWith(QLatin1String("_evw")))
        table.chop(4);
    if (!QRegularExpression(QStringLiteral("^[a-z0-9_]+(\\.[a-z0-9_]+)?$")).match(table).hasMatch())
        return VectorLayer::GeometryKind::Mixed;
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds)
        return VectorLayer::GeometryKind::Mixed;
    QString definition;
    auto scalar = [&](const QByteArray &sql) {
        QString v;
        CPLPushErrorHandler(CPLQuietErrorHandler);
        if (OGRLayer *res = ds->ExecuteSQL(sql.constData(), nullptr, nullptr)) {
            if (OGRFeatureUniquePtr f{res->GetNextFeature()})
                v = QString::fromUtf8(f->GetFieldAsString(0));
            ds->ReleaseResultSet(res);
        }
        CPLPopErrorHandler();
        return v;
    };
    if (scalar("SELECT to_regclass('sde.gdb_items')::text").isEmpty())
        return VectorLayer::GeometryKind::Mixed; // not a geodatabase: no sde schema
    definition = scalar(QStringLiteral("SELECT definition FROM sde.gdb_items WHERE lower(physicalname) = '%1' "
                                       "OR lower(physicalname) LIKE '%.%1' LIMIT 1").arg(table).toUtf8());
    const QString shape = QRegularExpression(QStringLiteral("<ShapeType>\\s*(\\w+)\\s*</ShapeType>"))
                              .match(definition).captured(1);
    if (shape == QLatin1String("esriGeometryPolyline") || shape == QLatin1String("esriGeometryLine"))
        return VectorLayer::GeometryKind::Line;
    if (shape == QLatin1String("esriGeometryPolygon") || shape == QLatin1String("esriGeometryEnvelope"))
        return VectorLayer::GeometryKind::Polygon;
    if (shape == QLatin1String("esriGeometryPoint") || shape == QLatin1String("esriGeometryMultipoint"))
        return VectorLayer::GeometryKind::Point;
    return VectorLayer::GeometryKind::Mixed;
}

} // namespace

VectorLayer::LoadResult VectorLayer::load(const QString &source, const QString &layerName, const QString &mapCrs,
                                          const std::atomic_bool &cancel, const Progress &progress)
{
    LoadResult result;
    CPLErrorReset();
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(source).constData(),
                                              GDAL_OF_VECTOR | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR));
    if (!ds) {
        result.error = QObject::tr("Cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return result;
    }
    OGRLayer *lyr = layerName.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layerName.toUtf8().constData());
    if (!lyr) {
        result.error = QObject::tr("Layer \"%1\" not found in %2").arg(layerName, source);
        return result;
    }

    auto layer = std::make_shared<VectorLayer>();
    layer->m_mapCrs = mapCrs;
    layer->source = source;
    layer->subLayer = QString::fromUtf8(lyr->GetName());
    layer->driver = QString::fromUtf8(ds->GetDriverName());
    layer->name = layer->subLayer.isEmpty() ? QFileInfo(source).completeBaseName() : layer->subLayer;
    const QColor base = colorFor(source + layer->subLayer);
    layer->m_symbol.fill = base;
    layer->m_symbol.outline = base.darker(130);
    layer->m_geomKind = kindOf(lyr->GetGeomType());
    layer->m_geomTypeName = QString::fromUtf8(OGRGeometryTypeToName(lyr->GetGeomType()));

    // Reprojection to the map CRS (traditional x=east/lon, y=north/lat order).
    OGRSpatialReference target;
    if (target.SetFromUserInput(mapCrs.toUtf8().constData()) != OGRERR_NONE) {
        result.error = QObject::tr("Invalid map coordinate system: %1").arg(mapCrs.left(120));
        return result;
    }
    target.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> ct;
    if (const OGRSpatialReference *srcRef = lyr->GetSpatialRef()) {
        OGRSpatialReference src(*srcRef);
        src.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        layer->crsName = gdal::crsNameFromSrs(&src);
        layer->crsId = gdal::crsIdFromSrs(&src);
        char *srcWkt = nullptr;
        if (src.exportToWkt(&srcWkt) == OGRERR_NONE && srcWkt)
            layer->m_sourceSrsWkt = QString::fromUtf8(srcWkt);
        CPLFree(srcWkt);
        if (!src.IsSame(&target)) {
            ct.reset(OGRCreateCoordinateTransformation(&src, &target));
            if (!ct) {
                result.error = QObject::tr("Cannot transform %1 from %2 to the map coordinate system: %3")
                                   .arg(layer->name, layer->crsName, gdal::lastErrorMessage());
                return result;
            }
        }
    } else {
        layer->crsName = QObject::tr("Unknown");
        OGREnvelope env;
        const bool looksGeographic = lyr->GetExtent(&env, FALSE) == OGRERR_NONE && env.MinX >= -180.5 &&
                                     env.MaxX <= 180.5 && env.MinY >= -90.5 && env.MaxY <= 90.5;
        layer->warning = looksGeographic
                             ? QObject::tr("No coordinate system; assumed WGS 84 longitude/latitude. "
                                           "Use Define Projection to set the correct one.")
                             : QObject::tr("No coordinate system; drawn in map units without reprojection and may be "
                                           "misplaced. Use Define Projection to set the correct one.");
        if (looksGeographic) {
            OGRSpatialReference wgs84;
            wgs84.importFromEPSG(4326);
            wgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (!wgs84.IsSame(&target))
                ct.reset(OGRCreateCoordinateTransformation(&wgs84, &target));
        }
    }

    // Geometry only: skip attribute decoding while loading (attributes are read on demand).
    {
        OGRFeatureDefn *defn = lyr->GetLayerDefn();
        QList<QByteArray> names;
        for (int i = 0; i < defn->GetFieldCount(); ++i)
            names << QByteArray(defn->GetFieldDefn(i)->GetNameRef());
        std::vector<const char *> ignored;
        for (const QByteArray &n : names)
            ignored.push_back(n.constData());
        ignored.push_back("OGR_STYLE");
        ignored.push_back(nullptr);
        lyr->SetIgnoredFields(ignored.data());
    }

    const qint64 total = lyr->GetFeatureCount(TRUE);
    qint64 done = 0;
    QRectF extent;
    bool hasExtent = false;
    auto grow = [&extent, &hasExtent](const QRectF &r) {
        extent = hasExtent ? unite(extent, r) : r;
        hasExtent = true;
    };
    // Kinds actually present, for layers whose declared type is generic (Unknown / Geometry).
    QSet<int> seenKinds;
    lyr->ResetReading();
    for (OGRFeatureUniquePtr f(lyr->GetNextFeature()); f; f.reset(lyr->GetNextFeature())) {
        if (cancel.load()) {
            result.error = QObject::tr("Cancelled");
            return result;
        }
        if (++done % 5000 == 0 && progress)
            progress(done, total);

        const OGRGeometry *g = f->GetGeometryRef();
        if (!g || g->IsEmpty()) {
            ++layer->m_skipped;
            continue;
        }
        std::unique_ptr<OGRGeometry> geom(g->hasCurveGeometry() ? g->getLinearGeometry() : g->clone());
        if (!geom || (ct && geom->transform(ct.get()) != OGRERR_NONE)) {
            ++layer->m_skipped;
            continue;
        }

        seenKinds.insert(int(kindOf(geom->getGeometryType())));
        Feature feat;
        feat.fid = f->GetFID();
        const int pointsBefore = layer->m_points.size();
        appendGeometry(geom.get(), feat.path, layer->m_points, feat.polygon);
        if (layer->m_points.size() > pointsBefore) {
            feat.ptStart = pointsBefore;
            feat.ptCount = layer->m_points.size() - pointsBefore;
            QRectF pb(layer->m_points[pointsBefore], QSizeF(0, 0));
            for (int i = pointsBefore; i < layer->m_points.size(); ++i)
                pb = unite(pb, QRectF(layer->m_points[i], QSizeF(0, 0)));
            feat.bbox = pb;
        }
        if (!feat.path.isEmpty()) {
            if (feat.polygon)
                feat.path.setFillRule(Qt::OddEvenFill);
            const QRectF r = feat.path.controlPointRect();
            feat.bbox = feat.ptStart >= 0 ? unite(feat.bbox, r) : r;
        }
        if (feat.path.isEmpty() && feat.ptStart < 0) {
            ++layer->m_skipped;
            continue;
        }
        grow(feat.bbox);
        layer->m_fidIndex.insert(feat.fid, layer->m_features.size());
        layer->m_features.append(std::move(feat));
    }
    if (progress)
        progress(done, total);

    if (layer->m_geomKind == GeometryKind::Mixed) {
        // Generic geometry column (common in SDE / PostGIS): the geodatabase definition decides,
        // else the shapes themselves when they are all of one kind. Drawing tools depend on this.
        GeometryKind k = enterpriseShapeKind(source, layer->subLayer);
        if (k == GeometryKind::Mixed && seenKinds.size() == 1)
            k = GeometryKind(*seenKinds.cbegin());
        if (k != GeometryKind::Mixed && k != GeometryKind::None) {
            layer->m_geomKind = k;
            layer->m_geomTypeName = k == GeometryKind::Point  ? QStringLiteral("Point")
                                  : k == GeometryKind::Line   ? QStringLiteral("Multi Line String")
                                                              : QStringLiteral("Multi Polygon");
        }
    }

    layer->m_selected = QVector<char>(layer->m_features.size(), 0);
    layer->extent = extent;
    result.layer = layer;
    return result;
}

void VectorLayer::classifyFeature(int i)
{
    if (i < 0 || i >= m_features.size() || m_renderer == Renderer::SingleSymbol || m_rendererField.isEmpty())
        return;
    const QVariantMap attrs = m_newAttrs.value(i);
    QVariant v;
    bool found = false;
    for (auto it = attrs.cbegin(); it != attrs.cend(); ++it)
        if (it.key().compare(m_rendererField, Qt::CaseInsensitive) == 0) {
            v = it.value();
            found = true;
        }
    if (!found)
        return; // the stored value decides (existing features keep their class)
    m_features[i].cls = classFor(v);
}

void VectorLayer::copyStyleFrom(const VectorLayer &o)
{
    m_symbol = o.m_symbol;
    m_renderer = o.m_renderer;
    m_rendererField = o.m_rendererField;
    m_classes = o.m_classes;
    m_valueLabels = o.m_valueLabels;
    m_label = o.m_label;
    opacity = o.opacity;
}

namespace {
QColor paletteColor(int i);
}

void VectorLayer::ensureClasses(const QStringList &labels)
{
    if (m_renderer != Renderer::UniqueValues)
        return;
    for (const QString &l : labels) {
        bool have = false;
        for (const SymbolClass &c : std::as_const(m_classes))
            have = have || c.label == l;
        if (!have)
            m_classes.append({l, l, paletteColor(m_classes.size()), 0, true});
    }
}

QJsonObject VectorLayer::styleJson() const
{
    auto col = [](const QColor &c) { return c.isValid() ? c.name(QColor::HexArgb) : QString(); };
    QJsonObject sym{{"fill", col(m_symbol.fill)},
                    {"outline", col(m_symbol.outline)},
                    {"width", m_symbol.outlineWidth},
                    {"size", m_symbol.pointSize},
                    {"alpha", m_symbol.fillAlpha}};
    if (!m_symbol.cim.isEmpty())
        sym.insert("cim", m_symbol.cim);
    QJsonArray classes;
    for (const SymbolClass &c : m_classes) {
        QJsonObject o{{"label", c.label},
                      {"value", QJsonValue::fromVariant(c.value)},
                      {"color", col(c.color)},
                      {"visible", c.visible},
                      {"outline", col(c.outline)},
                      {"width", c.outlineWidth},
                      {"alpha", c.fillAlpha}};
        if (!c.cim.isEmpty())
            o.insert("cim", c.cim);
        classes.append(o);
    }
    QJsonObject labels;
    for (auto it = m_valueLabels.cbegin(); it != m_valueLabels.cend(); ++it)
        labels.insert(it.key(), it.value());
    return {{"symbol", sym},
            {"renderer", m_renderer == Renderer::UniqueValues ? "unique" : m_renderer == Renderer::GraduatedColors ? "graduated" : "single"},
            {"field", m_rendererField},
            {"classes", classes},
            {"valueLabels", labels},
            {"opacity", opacity},
            {"label", QJsonObject{{"enabled", m_label.enabled},
                                  {"field", m_label.field},
                                  {"size", m_label.size},
                                  {"color", col(m_label.color)},
                                  {"halo", m_label.halo},
                                  {"minScale", m_label.minScale}}}};
}

void VectorLayer::applyStyleJson(const QJsonObject &o)
{
    if (o.isEmpty())
        return;
    const QJsonObject s = o.value("symbol").toObject();
    if (!s.isEmpty()) {
        m_symbol.fill = QColor(s.value("fill").toString());
        m_symbol.outline = QColor(s.value("outline").toString());
        m_symbol.outlineWidth = s.value("width").toDouble(m_symbol.outlineWidth);
        m_symbol.pointSize = s.value("size").toDouble(m_symbol.pointSize);
        m_symbol.fillAlpha = s.value("alpha").toInt(m_symbol.fillAlpha);
        if (m_symbol.fillAlpha == 90)
            m_symbol.fillAlpha = 255; // 90 was GEOX's old default (35%); Pro fills are 100% opaque
        m_symbol.cim = s.value("cim").toObject();
    }
    const QString r = o.value("renderer").toString();
    m_renderer = r == QLatin1String("unique") ? Renderer::UniqueValues : r == QLatin1String("graduated") ? Renderer::GraduatedColors : Renderer::SingleSymbol;
    m_rendererField = o.value("field").toString();
    m_classes.clear();
    for (const QJsonValue &v : o.value("classes").toArray()) {
        const QJsonObject c = v.toObject();
        SymbolClass k;
        k.label = c.value("label").toString();
        k.value = c.value("value").toVariant();
        k.color = QColor(c.value("color").toString());
        k.visible = c.value("visible").toBool(true);
        k.outline = QColor(c.value("outline").toString());
        k.outlineWidth = c.value("width").toDouble(-1);
        k.fillAlpha = c.value("alpha").toInt(-1);
        k.cim = c.value("cim").toObject();
        m_classes.append(k);
    }
    m_valueLabels.clear();
    const QJsonObject vl = o.value("valueLabels").toObject();
    for (auto it = vl.begin(); it != vl.end(); ++it)
        m_valueLabels.insert(it.key(), it.value().toString());
    opacity = o.value("opacity").toDouble(1.0);
    const QJsonObject l = o.value("label").toObject();
    m_label.enabled = l.value("enabled").toBool(false);
    m_label.field = l.value("field").toString();
    m_label.size = l.value("size").toDouble(m_label.size);
    if (const QColor c(l.value("color").toString()); c.isValid())
        m_label.color = c;
    m_label.halo = l.value("halo").toBool(true);
    m_label.minScale = l.value("minScale").toDouble(0);
}

void VectorLayer::reclassify(const QVector<QVariant> &values)
{
    for (int i = 0; i < m_features.size() && i < values.size(); ++i)
        m_features[i].cls = classFor(values[i]);
}

int VectorLayer::classFor(const QVariant &v) const
{
    const QString raw = v.isNull() ? QString() : v.toString();
    const QString label = m_valueLabels.value(raw, raw);
    int cls = -1;
    if (m_renderer == Renderer::UniqueValues) {
        for (int c = 0; c < m_classes.size() && cls < 0; ++c) {
            const SymbolClass &k = m_classes[c];
            if (k.label == label || k.label == raw || (!k.value.isNull() && (k.value.toString() == raw || k.value.toString() == label)))
                cls = c;
        }
        if (cls < 0) // "<all other values>" when the renderer has it
            for (int c = 0; c < m_classes.size() && cls < 0; ++c)
                if (m_classes[c].label.startsWith(QLatin1String("<all other")))
                    cls = c;
    } else if (m_renderer == Renderer::GraduatedColors) {
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (ok)
            for (int c = 0; c < m_classes.size() && cls < 0; ++c)
                if (d <= m_classes[c].value.toDouble())
                    cls = c;
    }
    return cls;
}

QColor VectorLayer::fillFor(const Feature &f) const
{
    if (m_renderer != Renderer::SingleSymbol && f.cls >= 0 && f.cls < m_classes.size())
        return m_classes[f.cls].color;
    return m_symbol.fill;
}

void VectorLayer::render(QPainter &p, const RenderContext &ctx)
{
    const double minSize = ctx.unitsPerPixel; // features smaller than ~1px are drawn as a dot
    const double pxPerPt = p.device() ? p.device()->logicalDpiX() / 72.0 : 96.0 / 72.0;
    const bool classed = m_renderer != Renderer::SingleSymbol;
    const double r = m_symbol.pointSize * pxPerPt / 2.0;

    QPen outlinePen(m_symbol.outline, std::max(0.0, m_symbol.outlineWidth * pxPerPt));
    outlinePen.setCosmetic(true);
    if (m_symbol.outlineWidth <= 0)
        outlinePen = Qt::NoPen;

    // Pro's selection: a cyan outline, no fill.
    QPen selPen(QColor(0, 255, 255), 2.0);
    selPen.setCosmetic(true);

    p.save();
    p.setRenderHint(QPainter::Antialiasing, m_features.size() < 50000);

    // Two passes: everything, then the selection on top (Pro-style cyan highlight).
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && m_selectedCount == 0)
            break;
        int n = 0;
        for (int i = 0; i < m_features.size(); ++i) {
            const Feature &f = m_features[i];
            if ((++n & 1023) == 0 && ctx.cancel && ctx.cancel->load())
                break;
            if (f.deleted || (pass == 1 && !m_selected[i]))
                continue;
            if (!overlaps(f.bbox, ctx.extent))
                continue;
            if (classed && pass == 0 &&
                ((f.cls >= 0 && (f.cls >= m_classes.size() || !m_classes[f.cls].visible)) || (f.cls < 0 && !f.isNew)))
                continue; // new features with no class yet are drawn with the layer's symbol

            // ArcGIS Pro symbol (from a style or a .lyrx): drawn with the CIM renderer, in screen pixels.
            if (pass == 0) {
                const QJsonObject &cimSym = classed && f.cls >= 0 && f.cls < m_classes.size() && !m_classes[f.cls].cim.isEmpty()
                                                ? m_classes[f.cls].cim
                                                : m_symbol.cim;
                if (!cimSym.isEmpty() && (!classed || (f.cls >= 0 && f.cls < m_classes.size() && !m_classes[f.cls].cim.isEmpty()) ||
                                          m_classes.isEmpty())) {
                    p.resetTransform();
                    if (!f.path.isEmpty()) {
                        const QPainterPath sp = ctx.worldToScreen.map(f.path);
                        if (f.polygon)
                            cim::drawPolygon(p, cimSym, sp, pxPerPt);
                        else
                            cim::drawLine(p, cimSym, sp, pxPerPt);
                    }
                    for (int k = f.ptStart; f.ptStart >= 0 && k < f.ptStart + f.ptCount; ++k)
                        cim::drawPoint(p, cimSym, ctx.worldToScreen.map(m_points[k]), pxPerPt);
                    continue;
                }
            }
            const QColor base = fillFor(f);
            if (!f.path.isEmpty()) {
                p.setTransform(ctx.worldToScreen);
                if (pass == 1) {
                    p.setPen(selPen);
                    p.setBrush(Qt::NoBrush);
                } else if (f.polygon) {
                    QColor fill = base;
                    const SymbolClass *sc = classed && f.cls >= 0 && f.cls < m_classes.size() ? &m_classes[f.cls] : nullptr;
                    fill.setAlpha(sc && sc->fillAlpha >= 0 ? sc->fillAlpha : m_symbol.fillAlpha);
                    if (sc && (sc->outline.isValid() || sc->outlineWidth >= 0)) {
                        const double w = sc->outlineWidth >= 0 ? sc->outlineWidth : m_symbol.outlineWidth;
                        QPen pen(sc->outline.isValid() ? sc->outline : m_symbol.outline, std::max(0.0, w * pxPerPt));
                        pen.setCosmetic(true);
                        p.setPen(w > 0 ? pen : QPen(Qt::NoPen));
                    } else {
                        p.setPen(outlinePen);
                    }
                    p.setBrush(fill.alpha() > 0 ? QBrush(fill) : QBrush(Qt::NoBrush));
                } else {
                    // Lines: the stroke carries the colour (class colour when classed).
                    QPen linePen = outlinePen;
                    if (classed)
                        linePen.setColor(base);
                    if (classed && f.cls >= 0 && f.cls < m_classes.size() && m_classes[f.cls].outlineWidth > 0)
                        linePen.setWidthF(m_classes[f.cls].outlineWidth * pxPerPt);
                    p.setPen(linePen);
                    p.setBrush(Qt::NoBrush);
                }
                if (f.bbox.width() < minSize && f.bbox.height() < minSize)
                    p.drawPoint(f.bbox.center());
                else
                    p.drawPath(f.path);
            }
            if (f.ptStart >= 0) {
                p.resetTransform();
                if (pass == 1) {
                    p.setPen(selPen);
                    p.setBrush(Qt::NoBrush);
                } else {
                    p.setPen(m_symbol.outlineWidth > 0 ? QPen(m_symbol.outline, m_symbol.outlineWidth * pxPerPt)
                                                       : QPen(Qt::NoPen));
                    p.setBrush(base);
                }
                for (int k = f.ptStart; k < f.ptStart + f.ptCount; ++k)
                    p.drawEllipse(ctx.worldToScreen.map(m_points[k]), r + (pass ? 2 : 0), r + (pass ? 2 : 0));
            }
        }
    }
    p.restore();
}

QString VectorLayer::details() const
{
    QString s = QObject::tr("Type: Vector (%1)\nFormat: %2\nSource: %3\nLayer: %4\nCRS: %5\nFeatures: %6")
                    .arg(m_geomTypeName, driver, source, subLayer, crsName)
                    .arg(featureCount());
    if (m_skipped)
        s += QObject::tr("\nSkipped (empty/invalid geometry): %1").arg(m_skipped);
    if (!warning.isEmpty())
        s += QStringLiteral("\n⚠ ") + warning;
    return s;
}

// --- Hit testing & selection -----------------------------------------------

namespace {
bool segmentHitsRect(const QPointF &a, const QPointF &b, const QRectF &r)
{
    if (r.contains(a) || r.contains(b))
        return true;
    const QLineF seg(a, b);
    const QPointF c[4] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    for (int i = 0; i < 4; ++i)
        if (seg.intersects(QLineF(c[i], c[(i + 1) % 4]), nullptr) == QLineF::BoundedIntersection)
            return true;
    return false;
}

bool pathHitsRect(const QPainterPath &path, bool polygon, const QRectF &r)
{
    if (polygon && path.intersects(r))
        return true; // area overlap (handles rect fully inside a polygon)
    QPointF prev;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        const QPointF pt(e.x, e.y);
        if (e.isLineTo() && segmentHitsRect(prev, pt, r))
            return true;
        if (e.isMoveTo() && r.contains(pt))
            return true;
        prev = pt;
    }
    return false;
}
} // namespace

QRectF VectorLayer::featureExtent(int i) const { return m_features.value(i).bbox; }

void VectorLayer::buildGrid() const
{
    m_gridDirty = false;
    m_grid.clear();
    m_gridRect = QRectF();
    for (const Feature &f : m_features)
        if (!f.bbox.isNull())
            m_gridRect = m_gridRect.isNull() ? f.bbox : m_gridRect.united(f.bbox);
    if (m_gridRect.isNull())
        return;
    m_gridN = std::clamp(int(std::sqrt(double(m_features.size()) / 4.0)), 8, 256);
    m_grid.resize(m_gridN * m_gridN);
    const double cw = std::max(m_gridRect.width(), 1e-12) / m_gridN, ch = std::max(m_gridRect.height(), 1e-12) / m_gridN;
    for (int i = 0; i < m_features.size(); ++i) {
        const QRectF &b = m_features[i].bbox;
        const int x0 = std::clamp(int((b.left() - m_gridRect.left()) / cw), 0, m_gridN - 1);
        const int x1 = std::clamp(int((b.right() - m_gridRect.left()) / cw), 0, m_gridN - 1);
        const int y0 = std::clamp(int((b.top() - m_gridRect.top()) / ch), 0, m_gridN - 1);
        const int y1 = std::clamp(int((b.bottom() - m_gridRect.top()) / ch), 0, m_gridN - 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                m_grid[y * m_gridN + x].append(i);
    }
}

QVector<int> VectorLayer::featuresIntersecting(const QRectF &rect) const
{
    QVector<int> out;
    QVector<int> candidates;
    const bool indexed = m_features.size() > 2000;
    if (indexed) {
        if (m_gridDirty)
            buildGrid();
        if (m_gridN == 0 || !overlaps(m_gridRect, rect))
            return out;
        const double cw = std::max(m_gridRect.width(), 1e-12) / m_gridN, ch = std::max(m_gridRect.height(), 1e-12) / m_gridN;
        const int x0 = std::clamp(int((rect.left() - m_gridRect.left()) / cw), 0, m_gridN - 1);
        const int x1 = std::clamp(int((rect.right() - m_gridRect.left()) / cw), 0, m_gridN - 1);
        const int y0 = std::clamp(int((rect.top() - m_gridRect.top()) / ch), 0, m_gridN - 1);
        const int y1 = std::clamp(int((rect.bottom() - m_gridRect.top()) / ch), 0, m_gridN - 1);
        QSet<int> seen;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
                for (int i : m_grid[y * m_gridN + x])
                    if (!seen.contains(i)) {
                        seen.insert(i);
                        candidates.append(i);
                    }
        std::sort(candidates.begin(), candidates.end());
    }
    const int n = indexed ? candidates.size() : m_features.size();
    for (int c = 0; c < n; ++c) {
        const int i = indexed ? candidates[c] : c;
        const Feature &f = m_features[i];
        if (f.deleted || !overlaps(f.bbox, rect))
            continue;
        bool hit = false;
        for (int k = f.ptStart; f.ptStart >= 0 && k < f.ptStart + f.ptCount && !hit; ++k)
            hit = rect.contains(m_points[k]);
        if (!hit && !f.path.isEmpty())
            hit = pathHitsRect(f.path, f.polygon, rect);
        if (hit)
            out.append(i);
    }
    return out;
}

QVector<int> VectorLayer::selectedIndexes() const
{
    QVector<int> out;
    out.reserve(m_selectedCount);
    for (int i = 0; i < m_selected.size(); ++i)
        if (m_selected[i])
            out.append(i);
    return out;
}

QRectF VectorLayer::selectionExtent() const
{
    QRectF r;
    bool first = true;
    for (int i = 0; i < m_selected.size(); ++i) {
        if (!m_selected[i])
            continue;
        r = first ? m_features[i].bbox : unite(r, m_features[i].bbox);
        first = false;
    }
    return r;
}

void VectorLayer::select(const QVector<int> &indexes, SelectionMode mode)
{
    if (mode == SelectionMode::New)
        std::fill(m_selected.begin(), m_selected.end(), 0);
    if (mode == SelectionMode::Intersect) {
        QVector<char> keep(m_selected.size(), 0);
        for (int i : indexes)
            if (i >= 0 && i < m_selected.size() && m_selected[i])
                keep[i] = 1;
        m_selected = keep;
    } else {
        const char v = mode == SelectionMode::Remove ? 0 : 1;
        for (int i : indexes)
            if (i >= 0 && i < m_selected.size())
                m_selected[i] = v;
    }
    m_selectedCount = static_cast<int>(std::count(m_selected.begin(), m_selected.end(), 1));
}

void VectorLayer::selectAll()
{
    // Features deleted in the edit session are not selectable (0.19.0: before, Select All picked them up
    // and Split / Delete / Move then acted on them too).
    m_selectedCount = 0;
    for (int i = 0; i < int(m_selected.size()); ++i) {
        const bool live = i >= int(m_features.size()) || !m_features[i].deleted;
        m_selected[i] = live ? 1 : 0;
        m_selectedCount += live ? 1 : 0;
    }
}

void VectorLayer::clearSelection()
{
    std::fill(m_selected.begin(), m_selected.end(), 0);
    m_selectedCount = 0;
}

void VectorLayer::switchSelection()
{
    for (char &c : m_selected)
        c = c ? 0 : 1;
    m_selectedCount = m_selected.size() - m_selectedCount;
}

// --- Unique values / graduated colours --------------------------------------

namespace {
QColor paletteColor(int i)
{
    // Golden-angle hue walk: distinct, stable colours for any number of classes.
    const int hue = static_cast<int>(std::fmod(i * 137.508, 360.0));
    return QColor::fromHsv(hue, 150 + (i % 3) * 30, 210 - (i % 2) * 30);
}
QString valueLabel(const QVariant &v) { return v.isNull() || !v.isValid() ? QObject::tr("<Null>") : v.toString(); }
} // namespace

bool VectorLayer::setUniqueValues(const QString &field, const QVector<QVariant> &values, int maxClasses)
{
    if (values.size() != m_features.size())
        return false;
    QHash<QString, int> index;
    QVector<SymbolClass> classes;
    QVector<int> cls(m_features.size(), -1);
    for (int i = 0; i < values.size(); ++i) {
        const QString key = valueLabel(values[i]);
        auto it = index.constFind(key);
        int c;
        if (it == index.constEnd()) {
            if (classes.size() >= maxClasses)
                return false;
            c = classes.size();
            index.insert(key, c);
            classes.append({key, values[i], QColor(), 0, true});
        } else {
            c = it.value();
        }
        ++classes[c].count;
        cls[i] = c;
    }
    // Sort classes by label for a stable legend, then remap.
    QVector<int> order(classes.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return QString::localeAwareCompare(classes[a].label, classes[b].label) < 0;
    });
    QVector<int> remap(classes.size());
    QVector<SymbolClass> sorted;
    for (int k = 0; k < order.size(); ++k) {
        remap[order[k]] = k;
        SymbolClass c = classes[order[k]];
        c.color = paletteColor(k);
        sorted.append(c);
    }
    for (int i = 0; i < m_features.size(); ++i)
        m_features[i].cls = remap[cls[i]];
    m_classes = sorted;
    m_renderer = Renderer::UniqueValues;
    m_rendererField = field;
    return true;
}

bool VectorLayer::setGraduatedColors(const QString &field, const QVector<QVariant> &values, int classCount,
                                     const QColor &from, const QColor &to)
{
    if (values.size() != m_features.size() || classCount < 1)
        return false;
    QVector<double> nums;
    for (const QVariant &v : values) {
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (ok && !v.isNull())
            nums.append(d);
    }
    if (nums.isEmpty())
        return false;
    std::sort(nums.begin(), nums.end());
    // Quantile breaks (equal counts per class), like Pro's "Quantile" method.
    QVector<double> breaks;
    for (int c = 1; c <= classCount; ++c)
        breaks.append(nums[std::min<qsizetype>(nums.size() - 1, (nums.size() * c) / classCount - (c == classCount ? 1 : 0))]);
    breaks.last() = nums.last();
    breaks.erase(std::unique(breaks.begin(), breaks.end()), breaks.end());

    QVector<SymbolClass> classes;
    double lower = nums.first();
    for (int c = 0; c < breaks.size(); ++c) {
        const double t = breaks.size() == 1 ? 0.0 : double(c) / (breaks.size() - 1);
        const QColor col = QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * t,
                                            from.greenF() + (to.greenF() - from.greenF()) * t,
                                            from.blueF() + (to.blueF() - from.blueF()) * t);
        classes.append({QStringLiteral("%1 – %2").arg(lower, 0, 'g', 8).arg(breaks[c], 0, 'g', 8), breaks[c], col, 0, true});
        lower = breaks[c];
    }
    for (int i = 0; i < m_features.size(); ++i) {
        bool ok = false;
        const double d = values[i].toDouble(&ok);
        int c = -1;
        if (ok && !values[i].isNull()) {
            c = static_cast<int>(std::lower_bound(breaks.begin(), breaks.end(), d) - breaks.begin());
            c = std::min<int>(c, breaks.size() - 1);
            ++classes[c].count;
        }
        m_features[i].cls = c;
    }
    m_classes = classes;
    m_renderer = Renderer::GraduatedColors;
    m_rendererField = field;
    return true;
}

// --- Editing ----------------------------------------------------------------

void VectorLayer::rebuildFeatureGeometry(Feature &f, const QVector<QVector<QPointF>> &parts,
                                         const QVector<QPointF> &points)
{
    m_gridDirty = true;
    f.path = QPainterPath();
    for (const QVector<QPointF> &part : parts) {
        if (part.isEmpty())
            continue;
        f.path.moveTo(part.first());
        for (int k = 1; k < part.size(); ++k)
            f.path.lineTo(part[k]);
        if (f.polygon)
            f.path.closeSubpath();
    }
    if (f.polygon)
        f.path.setFillRule(Qt::OddEvenFill);
    // Points are stored in the shared array; edited point geometries get a fresh slot.
    if (!points.isEmpty()) {
        f.ptStart = m_points.size();
        f.ptCount = points.size();
        m_points += points;
    } else {
        f.ptStart = -1;
        f.ptCount = 0;
    }
    bool has = !f.path.isEmpty();
    QRectF bb = has ? f.path.controlPointRect() : QRectF();
    for (const QPointF &p : points) {
        const QRectF pr(p, QSizeF(0, 0));
        bb = has ? unite(bb, pr) : pr;
        has = true;
    }
    f.bbox = bb;
    if (has)
        extent = m_featureCountForExtent++ == 0 && m_features.isEmpty() ? bb : unite(extent, bb);
}

VectorLayer::~VectorLayer()
{
    if (m_toSource)
        OGRCoordinateTransformation::DestroyCT(static_cast<OGRCoordinateTransformation *>(m_toSource));
}

int VectorLayer::appendFeature(const QVector<QPointF> &vertices, EditGeometry type)
{
    m_gridDirty = true;
    Feature f;
    f.oid = m_oidSource ? m_oidSource() : nextObjectId();
    f.fid = m_nextTempFid--;
    f.isNew = true;
    f.polygon = type == EditGeometry::Polygon;
    if (type == EditGeometry::Point || type == EditGeometry::Multipoint)
        rebuildFeatureGeometry(f, {}, vertices);
    else
        rebuildFeatureGeometry(f, {vertices}, {});
    const int index = m_features.size();
    m_fidIndex.insert(f.fid, index);
    m_features.append(std::move(f));
    m_selected.append(0);
    if (m_geomKind == GeometryKind::None)
        m_geomKind = type == EditGeometry::Polygon ? GeometryKind::Polygon
                     : type == EditGeometry::Line  ? GeometryKind::Line
                                                   : GeometryKind::Point;
    return index;
}

qint64 VectorLayer::nextObjectId() const
{
    qint64 maxId = 0;
    for (const Feature &f : m_features)
        maxId = std::max({maxId, f.fid, f.isNew ? f.oid : qint64(0)});
    return maxId + 1;
}

bool VectorLayer::shapeMetrics(int i, double *length, double *area) const
{
    if (i < 0 || i >= m_features.size())
        return false;
    if (!m_toSourceTried) {
        m_toSourceTried = true;
        OGRSpatialReference mapSrs, src;
        if (!m_mapCrs.isEmpty() && !m_sourceSrsWkt.isEmpty() &&
            mapSrs.SetFromUserInput(m_mapCrs.toUtf8().constData()) == OGRERR_NONE &&
            src.SetFromUserInput(m_sourceSrsWkt.toUtf8().constData()) == OGRERR_NONE) {
            mapSrs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            src.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            if (!mapSrs.IsSame(&src))
                m_toSource = OGRCreateCoordinateTransformation(&mapSrs, &src);
        }
    }
    auto toSrc = [this](QPointF p) {
        if (auto *ct = static_cast<OGRCoordinateTransformation *>(m_toSource)) {
            double x = p.x(), y = p.y();
            if (ct->Transform(1, &x, &y))
                return QPointF(x, y);
        }
        return p;
    };
    const QVector<QVector<QPointF>> ps = parts(i);
    double len = 0, ar = 0;
    if (m_features[i].polygon) {
        // Rings: outer rings add, holes (rings inside another ring) subtract; perimeter counts all rings.
        std::vector<OGRGeometry *> rings;
        for (const QVector<QPointF> &part : ps) {
            if (part.size() < 3)
                continue;
            auto *ring = new OGRLinearRing;
            for (const QPointF &p : part) {
                const QPointF q = toSrc(p);
                ring->addPoint(q.x(), q.y());
            }
            ring->closeRings();
            len += ring->get_Length();
            auto *poly = new OGRPolygon;
            poly->addRingDirectly(ring);
            rings.push_back(poly);
        }
        if (!rings.empty()) {
            int valid = 0;
            std::unique_ptr<OGRGeometry> g(OGRGeometryFactory::organizePolygons(rings.data(), int(rings.size()), &valid, nullptr));
            if (g) {
                if (auto *pg = dynamic_cast<OGRPolygon *>(g.get()))
                    ar = pg->get_Area();
                else if (auto *mp = dynamic_cast<OGRMultiPolygon *>(g.get()))
                    ar = mp->get_Area();
            }
        }
    } else {
        for (const QVector<QPointF> &part : ps)
            for (int k = 1; k < part.size(); ++k)
                len += QLineF(toSrc(part[k - 1]), toSrc(part[k])).length();
    }
    if (length)
        *length = len;
    if (area)
        *area = ar;
    return true;
}

QVariant VectorLayer::computedValue(int i, const QString &field) const
{
    if (i < 0 || i >= m_features.size())
        return {};
    const Feature &f = m_features[i];
    const QString n = field.toLower();
    if (f.isNew && (n == QLatin1String("objectid") || n == QLatin1String("fid") || n == QLatin1String("oid")))
        return objectId(i);
    const bool length = n == QLatin1String("shape_length") || n == QLatin1String("shape__length") || n == QLatin1String("st_length(shape)");
    const bool area = n == QLatin1String("shape_area") || n == QLatin1String("shape__area") || n == QLatin1String("st_area(shape)");
    if ((!length && !area) || !(f.isNew || f.geomDirty) || f.ptStart >= 0)
        return {};
    if (area && !f.polygon)
        return {};
    double l = 0, a = 0;
    if (!shapeMetrics(i, &l, &a))
        return {};
    return length ? l : a;
}

void VectorLayer::setDeleted(int i, bool deleted)
{
    if (i < 0 || i >= m_features.size())
        return;
    m_features[i].deleted = deleted;
    if (deleted && m_selected[i]) {
        m_selected[i] = 0;
        --m_selectedCount;
    }
}

QVector<QVector<QPointF>> VectorLayer::parts(int i) const
{
    QVector<QVector<QPointF>> out;
    const QPainterPath &path = m_features[i].path;
    for (int k = 0; k < path.elementCount(); ++k) {
        const QPainterPath::Element e = path.elementAt(k);
        if (e.isMoveTo())
            out.append(QVector<QPointF>());
        if (!out.isEmpty())
            out.last().append(QPointF(e.x, e.y));
    }
    // closeSubpath() adds a closing lineTo back to the start; keep rings closed exactly once.
    return out;
}

QVector<QPointF> VectorLayer::points(int i) const
{
    const Feature &f = m_features[i];
    return f.ptStart < 0 ? QVector<QPointF>() : m_points.mid(f.ptStart, f.ptCount);
}

void VectorLayer::setGeometry(int i, const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points,
                              bool polygon)
{
    Feature &f = m_features[i];
    f.polygon = polygon;
    rebuildFeatureGeometry(f, parts, points);
    f.geomDirty = true;
}

void VectorLayer::markSaved(int i, qint64 newFid)
{
    Feature &f = m_features[i];
    if (newFid < 0) {
        // Deletion written to the source: detach from its old FID so it is never deleted twice.
        m_fidIndex.remove(f.fid);
        f.fid = m_nextTempFid--;
    } else if (f.isNew) {
        m_fidIndex.remove(f.fid);
        f.fid = newFid;
        f.oid = -1;
        m_fidIndex.insert(newFid, i);
    }
    f.isNew = false;
    f.geomDirty = false;
}

int VectorLayer::liveFeatureCount() const
{
    int n = 0;
    for (const Feature &f : m_features)
        n += f.deleted ? 0 : 1;
    return n;
}

void VectorLayer::replaceFeaturesFrom(VectorLayer &fresh)
{
    m_gridDirty = true;
    QVector<char> selected(fresh.m_features.size(), 0);
    QVector<QString> labels(fresh.m_features.size());
    int selCount = 0;
    for (int i = 0; i < fresh.m_features.size(); ++i) {
        const int old = m_fidIndex.value(fresh.m_features[i].fid, -1);
        if (old < 0)
            continue;
        fresh.m_features[i].cls = m_features[old].cls; // class of the old version (re-classify on symbology change)
        if (m_selected.value(old)) {
            selected[i] = 1;
            ++selCount;
        }
        if (old < m_labelTexts.size())
            labels[i] = m_labelTexts[old];
    }
    m_features = std::move(fresh.m_features);
    m_points = std::move(fresh.m_points);
    m_fidIndex = std::move(fresh.m_fidIndex);
    m_selected = std::move(selected);
    m_selectedCount = selCount;
    if (!m_labelTexts.isEmpty())
        m_labelTexts = std::move(labels);
    if (m_geomKind == GeometryKind::None)
        m_geomKind = fresh.m_geomKind;
    if (fresh.extent.isValid())
        extent = fresh.extent;
}

// --- Labeling ------------------------------------------------------------------

void VectorLayer::setLabels(const LabelStyle &style, const QVector<QString> &texts)
{
    m_label = style;
    m_labelTexts = texts;
}

void VectorLayer::renderLabels(QPainter &p, const RenderContext &ctx, QVector<QRectF> &taken, double scale) const
{
    if (!m_label.enabled || m_labelTexts.size() != m_features.size() || !visible)
        return;
    if (m_label.minScale > 0 && scale > m_label.minScale)
        return;
    const double pxPerPt = p.device() ? p.device()->logicalDpiX() / 72.0 : 96.0 / 72.0;
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(std::max(6, int(m_label.size * pxPerPt)));
    p.save();
    p.resetTransform();
    p.setFont(font);
    const QFontMetricsF fm(font);
    QPainterPath halo;
    int drawn = 0;
    for (int i = 0; i < m_features.size() && drawn < 5000; ++i) {
        const Feature &f = m_features[i];
        if (f.deleted || m_labelTexts[i].isEmpty() || !overlaps(f.bbox, ctx.extent))
            continue;
        // Anchor: point / polygon centre / middle vertex of a line (Pro places line labels along the line;
        // a horizontal label at the middle keeps this simple and readable).
        QPointF anchor;
        if (f.ptStart >= 0)
            anchor = m_points[f.ptStart];
        else if (f.polygon)
            anchor = f.bbox.center();
        else {
            const int n = f.path.elementCount();
            const QPainterPath::Element e = f.path.elementAt(n / 2);
            anchor = QPointF(e.x, e.y);
        }
        const QPointF s = ctx.worldToScreen.map(anchor);
        const QString text = m_labelTexts[i];
        const double w = fm.horizontalAdvance(text), h = fm.height();
        // Points: label to the upper right; lines and polygons: centred.
        QRectF box = f.ptStart >= 0 ? QRectF(s.x() + 5, s.y() - h - 2, w, h) : QRectF(s.x() - w / 2, s.y() - h / 2, w, h);
        if (box.right() < 0 || box.left() > ctx.sizePx.width() || box.bottom() < 0 || box.top() > ctx.sizePx.height())
            continue;
        bool clash = false;
        for (const QRectF &r : std::as_const(taken))
            if (r.intersects(box)) {
                clash = true;
                break;
            }
        if (clash)
            continue; // no overlapping labels (simple label engine)
        taken.append(box.adjusted(-2, -1, 2, 1));
        if (m_label.halo)
            halo.addText(box.left(), box.top() + fm.ascent(), font, text);
        else {
            p.setPen(m_label.color);
            p.drawText(QPointF(box.left(), box.top() + fm.ascent()), text);
        }
        ++drawn;
    }
    if (m_label.halo && !halo.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(255, 255, 255, 230), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(halo);
        p.setPen(Qt::NoPen);
        p.setBrush(m_label.color);
        p.drawPath(halo);
    }
    p.restore();
}

} // namespace cartova