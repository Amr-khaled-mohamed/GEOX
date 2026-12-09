#pragma once

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

namespace cartova::gp {

// Definition of a GEOX geoprocessing tool and its parameters (shown by the tool dialog,
// ui/panes/ToolForm). The tools themselves are GEOX code on GDAL / GEOS (gp/NativeTools.h);
// names follow the common GIS conventions (Buffer_analysis, in_features, ...).

struct Param {
    QString name;        // keyword (in_features)
    QString label;       // Input Features
    QString description; // plain text
    QString type;        // GPFeatureLayer, DEFeatureClass, GPString, GPMultiValue, GPComposite...
    QStringList types;   // composite member types, or the multivalue element type
    bool multi = false;
    bool required = true;
    bool derived = false; // derived output: the tool changes the input it depends on
    bool output = false;
    QString defaultValue;
    QVector<QPair<QString, QString>> codes; // coded values: (keyword, label)
    QStringList fieldTypes;                 // Field domain: allowed field types
    QStringList geometryTypes;              // Point, Multipoint, Polyline, Polygon
    QStringList fileTypes;                  // file extensions
    QStringList units;                      // Meters, Kilometers, ...
    QString boolTrue, boolFalse;            // boolean keywords (CLIP / NO_CLIP), empty = true / false
    QStringList depends;                    // parameter names this one depends on (fields of an input)
    QString category;                       // collapsible group in the tool dialog
    bool hasRange = false;
    double rangeMin = 0, rangeMax = 0;
    int order = 0;
};

struct ToolInfo {
    QString toolbox;      // alias: analysis, management, sa, ...
    QString toolboxTitle; // Analysis Tools
    QString name;         // Buffer
    QString label;        // Buffer
    QString description;
    QStringList toolset;  // nested toolset path (Raster, Mosaic Dataset)
    QString kind = QStringLiteral("Native");
    QString callName() const { return name + QLatin1Char('_') + toolbox; } // Buffer_analysis
};

struct ToolArg {
    QString name;
    QVariant value;                       // QString, QStringList or bool
    QString kind = QStringLiteral("str"); // str, list, bool, sr
};

struct ToolResult {
    bool ok = false;
    QStringList outputs;
    QVector<QPair<int, QString>> messages; // severity 0 info, 1 warning, 2 error
    double seconds = 0;
};

} // namespace cartova::gp
