#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPainterPath>

class QPainter;

namespace cartova::cim {

// Draws ArcGIS Pro CIM symbols (the JSON stored in .stylx styles and .lyrx layer files) with Qt:
// CIMPointSymbol / CIMLineSymbol / CIMPolygonSymbol with their symbol layers —
// CIMSolidStroke, CIMSolidFill, CIMHatchFill, CIMPictureFill, CIMGradientFill (as its first colour),
// CIMVectorMarker, CIMCharacterMarker (the font must be installed, e.g. ESRI fonts with Pro),
// CIMPictureMarker; dash and offset effects; markers along lines, at their ends, on the line, at
// ratio positions, on vertices, inside polygons and at the polygon centre. Unknown parts are skipped.
// Geometry is in device pixels; `pxPerPt` converts the symbol's points to pixels.

enum class Kind { Point, Line, Polygon, Text, Other };
Kind kindOf(const QJsonObject &symbol);

void drawPoint(QPainter &p, const QJsonObject &symbol, const QPointF &pos, double pxPerPt, double rotationDeg = 0);
void drawLine(QPainter &p, const QJsonObject &symbol, const QPainterPath &path, double pxPerPt);
void drawPolygon(QPainter &p, const QJsonObject &symbol, const QPainterPath &path, double pxPerPt);

// Gallery picture of a symbol (Pro-like: a marker, a line, a patch).
QImage preview(const QJsonObject &symbol, const QSize &size, qreal dpr = 2.0);

QColor color(const QJsonValue &cimColor);
// The colour a user would call "the colour" of the symbol (first fill, else stroke, else marker).
QColor primaryColor(const QJsonObject &symbol);
// Largest marker size (points) of a point symbol; line width (points) of a line symbol.
double nominalSize(const QJsonObject &symbol);

} // namespace cartova::cim
