#include "core/ShapeTemplates.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSaveFile>
#include <QUuid>

#include <cmath>

namespace cartova {

namespace {
QJsonArray ptsToJson(const QVector<QPointF> &pts)
{
    QJsonArray a;
    for (const QPointF &p : pts)
        a.append(QJsonArray{std::round(p.x() * 1000.0) / 1000.0, std::round(p.y() * 1000.0) / 1000.0}); // mm
    return a;
}

QVector<QPointF> ptsFromJson(const QJsonArray &a)
{
    QVector<QPointF> pts;
    pts.reserve(a.size());
    for (const QJsonValue &v : a) {
        const QJsonArray xy = v.toArray();
        if (xy.size() >= 2)
            pts << QPointF(xy[0].toDouble(), xy[1].toDouble());
    }
    return pts;
}

QString tr(const char *s) { return QCoreApplication::translate("ShapeTemplates", s); }
} // namespace

QJsonObject ShapeTemplate::toJson() const
{
    QJsonArray its;
    for (const Item &i : items) {
        QJsonArray parts;
        for (const auto &p : i.parts)
            parts.append(ptsToJson(p));
        QJsonObject attrs;
        for (auto it = i.attributes.cbegin(); it != i.attributes.cend(); ++it)
            attrs.insert(it.key(), QJsonValue::fromVariant(it.value()));
        its.append(QJsonObject{{"type", int(i.type)}, {"parts", parts}, {"points", ptsToJson(i.points)}, {"attributes", attrs}});
    }
    return {{"id", id}, {"name", name}, {"kind", int(kind)}, {"sourceLayer", sourceLayer}, {"units", "m"}, {"items", its}};
}

ShapeTemplate ShapeTemplate::fromJson(const QJsonObject &o)
{
    ShapeTemplate t;
    t.id = o.value("id").toString();
    if (t.id.isEmpty())
        t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    t.name = o.value("name").toString();
    t.kind = VectorLayer::GeometryKind(o.value("kind").toInt(int(VectorLayer::GeometryKind::Polygon)));
    t.sourceLayer = o.value("sourceLayer").toString();
    for (const QJsonValue &v : o.value("items").toArray()) {
        const QJsonObject io = v.toObject();
        Item i;
        i.type = VectorLayer::EditGeometry(io.value("type").toInt(int(VectorLayer::EditGeometry::Polygon)));
        for (const QJsonValue &p : io.value("parts").toArray())
            i.parts << ptsFromJson(p.toArray());
        i.points = ptsFromJson(io.value("points").toArray());
        i.attributes = io.value("attributes").toObject().toVariantMap();
        if (!i.parts.isEmpty() || !i.points.isEmpty())
            t.items << i;
    }
    return t;
}

QRectF ShapeTemplate::bounds() const
{
    QRectF r;
    auto add = [&r](const QPointF &p) { r = r.isNull() ? QRectF(p, QSizeF(1e-9, 1e-9)) : r.united(QRectF(p, QSizeF(1e-9, 1e-9))); };
    for (const Item &i : items) {
        for (const auto &part : i.parts)
            for (const QPointF &p : part)
                add(p);
        for (const QPointF &p : i.points)
            add(p);
    }
    return r;
}

QString ShapeTemplate::kindName() const
{
    switch (kind) {
    case VectorLayer::GeometryKind::Polygon: return tr("polygon");
    case VectorLayer::GeometryKind::Line: return tr("line");
    case VectorLayer::GeometryKind::Point: return tr("point");
    default: return tr("shape");
    }
}

QIcon ShapeTemplate::icon(int size) const
{
    QPixmap pm(size * 2, size * 2); // drawn at 2x for crisp high-DPI menus
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(2.0);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF b = bounds();
    const double m = 3.0, span = std::max({b.width(), b.height(), 1e-6});
    const double s = (size - 2 * m) / span;
    auto map = [&](const QPointF &q) {
        // Centred, north up (map y grows upwards).
        return QPointF(size / 2.0 + (q.x() - b.center().x()) * s, size / 2.0 - (q.y() - b.center().y()) * s);
    };
    const QColor line(40, 90, 150), fill(120, 170, 220, 170);
    for (const Item &i : items) {
        if (!i.points.isEmpty()) {
            p.setPen(QPen(line, 1.2));
            p.setBrush(fill);
            for (const QPointF &q : i.points)
                p.drawEllipse(map(q), 2.5, 2.5);
            continue;
        }
        QPainterPath path;
        for (const auto &part : i.parts) {
            if (part.isEmpty())
                continue;
            path.moveTo(map(part.first()));
            for (int k = 1; k < part.size(); ++k)
                path.lineTo(map(part[k]));
            if (kind == VectorLayer::GeometryKind::Polygon)
                path.closeSubpath();
        }
        path.setFillRule(Qt::OddEvenFill);
        p.setPen(QPen(line, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(kind == VectorLayer::GeometryKind::Polygon ? QBrush(fill) : QBrush(Qt::NoBrush));
        p.drawPath(path);
    }
    p.end();
    return QIcon(pm);
}

namespace shapetemplates {

QVector<ShapeTemplate> fromJson(const QJsonArray &a)
{
    QVector<ShapeTemplate> out;
    for (const QJsonValue &v : a) {
        ShapeTemplate t = ShapeTemplate::fromJson(v.toObject());
        if (!t.items.isEmpty())
            out << t;
    }
    return out;
}

QJsonArray toJson(const QVector<ShapeTemplate> &list)
{
    QJsonArray a;
    for (const ShapeTemplate &t : list)
        a.append(t.toJson());
    return a;
}

QString exportFile(const QString &path, const QVector<ShapeTemplate> &list)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return tr("Cannot write %1: %2").arg(path, f.errorString());
    const QJsonObject root{{"format", "geox-shape-templates"}, {"formatVersion", 1}, {"templates", toJson(list)}};
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit())
        return tr("Cannot save %1: %2").arg(path, f.errorString());
    return {};
}

QVector<ShapeTemplate> importFile(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = tr("Cannot open %1: %2").arg(path, f.errorString());
        return {};
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || doc.object().value("format").toString() != QLatin1String("geox-shape-templates")) {
        *error = tr("%1 is not a GEOX templates file.").arg(path);
        return {};
    }
    return fromJson(doc.object().value("templates").toArray());
}

QVector<QPointF> place(const QVector<QPointF> &metres, const QPointF &at, double metersPerUnit, double degrees)
{
    const double k = 1.0 / std::max(1e-12, metersPerUnit);
    const double a = degrees * M_PI / 180.0, c = std::cos(a), s = std::sin(a);
    QVector<QPointF> out;
    out.reserve(metres.size());
    for (const QPointF &p : metres) // counter-clockwise rotation, like the map's angles
        out << at + QPointF((p.x() * c - p.y() * s) * k, (p.x() * s + p.y() * c) * k);
    return out;
}

} // namespace shapetemplates

} // namespace cartova
