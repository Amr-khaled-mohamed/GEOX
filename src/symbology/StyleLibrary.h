#pragma once

#include "symbology/Cim.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace cartova::styles {

// One symbol of an ArcGIS Pro style (.stylx).
struct StyleItem {
    QString name, category, style, key;
    cim::Kind kind = cim::Kind::Other;
    QByteArray json; // CIM symbol (compact JSON)
};

// The styles GEOX offers in the symbol gallery:
//  - ArcGIS Pro's own styles, read from the Pro installed on this computer (if any; nothing is
//    copied into GEOX: Esri's styles and fonts stay licensed with ArcGIS Pro);
//  - any .stylx the user adds (Add Style...), e.g. company styles. They are opened read-only.
QString proSystemStyle();               // ...\ArcGIS\Pro\Resources\Styles\Styles.stylx, or empty
QStringList userStyles();               // added .stylx files (settings)
void addUserStyle(const QString &path);
void removeUserStyle(const QString &path);

// All point / line / polygon / text symbols of a style (read once, cached). Thread-safe.
QVector<StyleItem> readStyle(const QString &path, QString *error = nullptr);
QString displayName(const QString &path); // "ArcGIS Pro" for the system style, else the file name
// Makes ArcGIS Pro's fonts (ESRI marker fonts...) usable by GEOX for this session, from the Pro
// installed on this computer (nothing is copied). Returns the number of fonts loaded.
int loadProFonts();

} // namespace cartova::styles
