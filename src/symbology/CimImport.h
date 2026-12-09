#pragma once

#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace cartova {
class VectorLayer;
}

namespace cartova::cim {

// Import of ArcGIS Pro symbology (Apply Symbology From Layer): reads the CIM JSON of a layer file
// (.lyrx) or of the layers inside a project (.aprx is a zip; map/*.json hold CIMFeatureLayer
// definitions) and applies it to a Cartova layer. Supported: Simple and Unique Values renderers with
// solid fills / strokes (colour, width, transparency) and point markers (colour, size). Other
// renderers and effects are reported, not guessed.

struct Symbol {
    bool valid = false;
    bool hasFill = false;
    QColor fill;
    QColor outline;
    double outlineWidth = -1; // points
    double size = -1;         // point marker size, points
    QJsonObject cim;          // the full Pro symbol (drawn as in Pro by GEOX's CIM renderer)
};

struct Class {
    QString label;
    QStringList values; // field values (strings, as Pro stores them)
    Symbol symbol;
    bool visible = true;
};

struct Renderer {
    QString layerName;
    QString dataset;   // featureTable dataConnection dataset (table / class name)
    QString type;      // "simple", "unique", or the CIM type when unsupported
    QString field;
    Symbol simple;
    QVector<Class> classes;
    bool useDefault = false;
    Symbol defaultSymbol;
    QString defaultLabel;
};

QVector<Renderer> readLyrx(const QString &path, QString *error);
QVector<Renderer> readAprx(const QString &path, QString *error);

// Applies to `layer` (reads the renderer field's values from the layer's source). Returns a message
// describing what was applied; `ok` is false when nothing could be applied.
QString apply(const Renderer &r, VectorLayer &layer, bool *ok);

} // namespace cartova::cim
