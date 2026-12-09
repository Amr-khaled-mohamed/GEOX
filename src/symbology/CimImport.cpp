#include "symbology/CimImport.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cpl_string.h>
#include <cpl_vsi.h>

namespace cartova::cim {

namespace {
QString tr(const char *s) { return QCoreApplication::translate("CimImport", s); }

QJsonDocument parse(QByteArray data)
{
    if (data.startsWith("\xEF\xBB\xBF"))
        data.remove(0, 3); // UTF-8 BOM (Pro writes one)
    return QJsonDocument::fromJson(data);
}

// CIM colours: CIMRGBColor values [r, g, b, alpha 0..100]; also HSV / CMYK / gray in some files.
QColor color(const QJsonObject &c)
{
    const QJsonArray v = c.value("values").toArray();
    const QString t = c.value("type").toString();
    auto alpha = [&](int idx) { return v.size() > idx ? int(v[idx].toDouble(100) * 2.55 + 0.5) : 255; };
    if (t == QLatin1String("CIMRGBColor") && v.size() >= 3)
        return QColor(v[0].toInt(), v[1].toInt(), v[2].toInt(), alpha(3));
    if (t == QLatin1String("CIMHSVColor") && v.size() >= 3)
        return QColor::fromHsvF(v[0].toDouble() / 360.0, v[1].toDouble() / 100.0, v[2].toDouble() / 100.0, alpha(3) / 255.0);
    if (t == QLatin1String("CIMCMYKColor") && v.size() >= 4)
        return QColor::fromCmykF(v[0].toDouble() / 100, v[1].toDouble() / 100, v[2].toDouble() / 100, v[3].toDouble() / 100,
                                 alpha(4) / 255.0);
    if (t == QLatin1String("CIMGrayColor") && v.size() >= 1)
        return QColor(v[0].toInt(), v[0].toInt(), v[0].toInt(), alpha(1));
    return {};
}

// First enabled CIMSolidFill / CIMSolidStroke found in a symbol (depth first, top layer first).
void scan(const QJsonValue &v, Symbol *s, int depth = 0)
{
    if (depth > 12)
        return;
    if (v.isArray()) {
        for (const QJsonValue &e : v.toArray())
            scan(e, s, depth + 1);
        return;
    }
    if (!v.isObject())
        return;
    const QJsonObject o = v.toObject();
    const QString t = o.value("type").toString();
    const bool enabled = o.value("enable").toBool(true);
    if (enabled && t == QLatin1String("CIMSolidFill") && !s->hasFill) {
        s->fill = color(o.value("color").toObject());
        s->hasFill = s->fill.isValid();
    } else if (enabled && t == QLatin1String("CIMSolidStroke") && !s->outline.isValid()) {
        s->outline = color(o.value("color").toObject());
        s->outlineWidth = o.value("width").toDouble(1);
    } else if (t == QLatin1String("CIMVectorMarker") || t == QLatin1String("CIMCharacterMarker") ||
               t == QLatin1String("CIMPictureMarker") || t == QLatin1String("CIMSimpleMarker")) {
        if (s->size < 0)
            s->size = o.value("size").toDouble(-1);
    }
    for (auto it = o.begin(); it != o.end(); ++it)
        if (it.value().isArray() || it.value().isObject())
            scan(it.value(), s, depth + 1);
}

Symbol symbolOf(const QJsonObject &ref)
{
    Symbol s;
    const QJsonObject sym = ref.value("symbol").toObject();
    if (sym.isEmpty())
        return s;
    scan(sym, &s);
    const QString t = sym.value("type").toString();
    if (t == QLatin1String("CIMPointSymbol") || t == QLatin1String("CIMLineSymbol") || t == QLatin1String("CIMPolygonSymbol"))
        s.cim = sym; // the whole symbol: hatches, markers, dashes... as Pro draws it
    s.valid = s.hasFill || s.outline.isValid() || !s.cim.isEmpty();
    return s;
}

Renderer fromLayer(const QJsonObject &layer)
{
    Renderer r;
    r.layerName = layer.value("name").toString();
    r.dataset = layer.value("featureTable").toObject().value("dataConnection").toObject().value("dataset").toString();
    const QJsonObject ren = layer.value("renderer").toObject();
    const QString type = ren.value("type").toString();
    if (type == QLatin1String("CIMSimpleRenderer")) {
        r.type = QStringLiteral("simple");
        r.simple = symbolOf(ren.value("symbol").toObject());
    } else if (type == QLatin1String("CIMUniqueValueRenderer")) {
        r.type = QStringLiteral("unique");
        r.field = ren.value("fields").toArray().first().toString();
        for (const QJsonValue &g : ren.value("groups").toArray())
            for (const QJsonValue &cv : g.toObject().value("classes").toArray()) {
                const QJsonObject c = cv.toObject();
                Class k;
                k.label = c.value("label").toString();
                k.visible = c.value("visible").toBool(true);
                k.symbol = symbolOf(c.value("symbol").toObject());
                for (const QJsonValue &uv : c.value("values").toArray())
                    if (const QJsonArray fv = uv.toObject().value("fieldValues").toArray(); !fv.isEmpty())
                        k.values << fv.first().toString();
                r.classes.append(k);
            }
        r.useDefault = ren.value("useDefaultSymbol").toBool(false);
        r.defaultSymbol = symbolOf(ren.value("defaultSymbol").toObject());
        r.defaultLabel = ren.value("defaultLabel").toString(tr("<all other values>"));
    } else {
        r.type = type.isEmpty() ? QStringLiteral("none") : type;
    }
    return r;
}

void collect(const QJsonValue &v, QVector<Renderer> *out)
{
    if (v.isArray()) {
        for (const QJsonValue &e : v.toArray())
            collect(e, out);
        return;
    }
    const QJsonObject o = v.toObject();
    if (o.value("type").toString() == QLatin1String("CIMFeatureLayer"))
        out->append(fromLayer(o));
    if (o.contains("layerDefinitions"))
        collect(o.value("layerDefinitions"), out);
}

QByteArray readVsi(const QString &path)
{
    QByteArray out;
    VSILFILE *f = VSIFOpenL(path.toUtf8().constData(), "rb");
    if (!f)
        return out;
    char buf[65536];
    size_t n;
    while ((n = VSIFReadL(buf, 1, sizeof buf, f)) > 0)
        out.append(buf, int(n));
    VSIFCloseL(f);
    return out;
}

void applySymbol(VectorLayer::SymbolClass &c, const Symbol &s, VectorLayer::GeometryKind kind)
{
    c.cim = s.cim;
    if (kind == VectorLayer::GeometryKind::Line) {
        c.color = s.outline.isValid() ? s.outline : s.fill; // a line's colour is its stroke
        c.outlineWidth = s.outlineWidth;
        return;
    }
    c.color = s.hasFill ? s.fill : s.outline;
    c.fillAlpha = s.hasFill ? s.fill.alpha() : 0; // no fill layer: hollow polygon
    c.outline = s.outline;
    c.outlineWidth = s.outline.isValid() ? s.outlineWidth : 0;
}
} // namespace

QVector<Renderer> readLyrx(const QString &path, QString *error)
{
    QVector<Renderer> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = tr("Cannot read %1.").arg(path);
        return out;
    }
    const QJsonDocument doc = parse(f.readAll());
    if (doc.isNull()) {
        *error = tr("%1 is not a CIM JSON layer file (ArcGIS Pro 2.x or later).").arg(path);
        return out;
    }
    collect(doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()), &out);
    if (out.isEmpty())
        *error = tr("No feature layer in %1.").arg(path);
    return out;
}

QVector<Renderer> readAprx(const QString &path, QString *error)
{
    QVector<Renderer> out;
    // {braces}: GDAL does not recognise the .aprx extension as a zip archive by itself.
    const QString root = QStringLiteral("/vsizip/{%1}").arg(QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')));
    char **files = VSIReadDirRecursive(root.toUtf8().constData());
    if (!files) {
        *error = tr("Cannot open %1 (an .aprx is a zip archive).").arg(path);
        return out;
    }
    for (char **f = files; *f; ++f) {
        const QString name = QString::fromUtf8(*f);
        if (!name.endsWith(QLatin1String(".json"), Qt::CaseInsensitive))
            continue;
        const QJsonDocument doc = parse(readVsi(root + QLatin1Char('/') + name));
        if (!doc.isNull())
            collect(doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()), &out);
    }
    CSLDestroy(files);
    if (out.isEmpty())
        *error = tr("No feature layer definitions in %1 (projects saved by ArcGIS Pro 3.x store them as JSON; "
                    "older projects are not readable).").arg(path);
    return out;
}

QString apply(const Renderer &r, VectorLayer &layer, bool *ok)
{
    *ok = false;
    VectorLayer::Symbol base = layer.symbol();
    if (r.type == QLatin1String("simple")) {
        if (!r.simple.valid)
            return tr("The symbol has no solid fill or stroke GEOX can use.");
        if (layer.geometryKind() == VectorLayer::GeometryKind::Line) {
            base.outline = r.simple.outline.isValid() ? r.simple.outline : r.simple.fill;
            base.fill = base.outline;
        } else {
            if (r.simple.hasFill) {
                base.fill = r.simple.fill;
                base.fill.setAlpha(255);
                base.fillAlpha = r.simple.fill.alpha();
            } else {
                base.fillAlpha = 0;
            }
            if (r.simple.outline.isValid())
                base.outline = r.simple.outline;
        }
        if (r.simple.outlineWidth >= 0)
            base.outlineWidth = r.simple.outlineWidth;
        if (r.simple.size > 0)
            base.pointSize = r.simple.size;
        base.cim = r.simple.cim;
        layer.setSymbol(base);
        layer.setSingleSymbol();
        *ok = true;
        return tr("Single symbol applied.");
    }
    if (r.type != QLatin1String("unique"))
        return tr("%1 renderer is not supported yet (Simple and Unique Values are).").arg(r.type);
    QString err;
    auto src = AttributeSource::open(layer.source, layer.subLayer, &err);
    if (!src)
        return err;
    QString field;
    for (const FieldInfo &f : src->fields())
        if (f.name.compare(r.field, Qt::CaseInsensitive) == 0)
            field = f.name;
    if (field.isEmpty())
        return tr("%1 has no field %2.").arg(layer.name, r.field);
    QVector<qint64> fids(layer.featureCount());
    for (int i = 0; i < fids.size(); ++i)
        fids[i] = layer.fid(i);
    const QVector<QVariant> values = src->column(field, fids);
    if (!layer.setUniqueValues(field, values, 5000))
        return tr("Too many distinct values in %1.").arg(field);
    QHash<QString, int> byValue;
    for (int c = 0; c < r.classes.size(); ++c)
        for (const QString &v : r.classes[c].values)
            byValue.insert(v, c);
    int matched = 0, other = 0;
    const auto classes = layer.classes();
    for (int k = 0; k < classes.size(); ++k) {
        VectorLayer::SymbolClass sc = classes[k];
        QString key = sc.value.isNull() ? QStringLiteral("<Null>") : sc.value.toString();
        if (sc.value.typeId() == QMetaType::Double && sc.value.toDouble() == double(qint64(sc.value.toDouble())))
            key = QString::number(qint64(sc.value.toDouble())); // 3.0 is stored by Pro as "3"
        const auto it = byValue.constFind(key);
        if (it != byValue.cend()) {
            const Class &c = r.classes[*it];
            applySymbol(sc, c.symbol, layer.geometryKind());
            sc.label = c.label.isEmpty() ? key : c.label;
            sc.visible = c.visible;
            ++matched;
        } else if (r.useDefault && r.defaultSymbol.valid) {
            applySymbol(sc, r.defaultSymbol, layer.geometryKind());
            ++other;
        } else {
            sc.visible = false; // Pro does not draw values that are not listed (no "all other values")
            ++other;
        }
        layer.setClassStyle(k, sc);
    }
    *ok = true;
    return tr("Unique values on %1: %2 classes matched, %3 other value(s)%4.")
        .arg(field).arg(matched).arg(other)
        .arg(r.useDefault ? tr(" drawn with Pro's default symbol") : tr(" hidden, as in Pro"));
}

} // namespace cartova::cim
