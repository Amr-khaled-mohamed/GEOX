#pragma once

#include "data/VectorLayer.h"

#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QVariantMap>
#include <QVector>

namespace cartova {

// Map ▸ Templates: a shape (one or more features of one geometry type) saved with the project
// and drawn again with one click into the layer chosen for drawing, instead of copy / paste.
// Coordinates are kept in METRES relative to the shape's centre, so a template drawn in one map
// fits any map and coordinate system. Exported / imported as *.geoxshapes (JSON).
struct ShapeTemplate {
    struct Item {
        QVector<QVector<QPointF>> parts; // lines / polygons (rings), metres from the centre
        QVector<QPointF> points;         // points / multipoints
        VectorLayer::EditGeometry type = VectorLayer::EditGeometry::Polygon;
        QVariantMap attributes;          // values of the original feature (optional on placement)
    };
    QString id;
    QString name;
    VectorLayer::GeometryKind kind = VectorLayer::GeometryKind::Polygon;
    QString sourceLayer;
    QVector<Item> items;

    QJsonObject toJson() const;
    static ShapeTemplate fromJson(const QJsonObject &o);
    QRectF bounds() const; // metres
    QIcon icon(int size = 32) const;
    QString kindName() const;
};

namespace shapetemplates {
QVector<ShapeTemplate> fromJson(const QJsonArray &a);
QJsonArray toJson(const QVector<ShapeTemplate> &list);
QString exportFile(const QString &path, const QVector<ShapeTemplate> &list); // empty = ok
QVector<ShapeTemplate> importFile(const QString &path, QString *error);
// The item's map coordinates for a placement at `at` (map units), rotated by `degrees`.
QVector<QPointF> place(const QVector<QPointF> &metres, const QPointF &at, double metersPerUnit, double degrees);
} // namespace shapetemplates

} // namespace cartova
