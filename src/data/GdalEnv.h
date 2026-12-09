#pragma once

#include <QString>
#include <QStringList>

class OGRSpatialReference;

namespace cartova::gdal {

// One-time GDAL/OGR/PROJ setup: registers every driver and points GDAL and PROJ
// at the data files shipped next to the executable (share/gdal, share/proj).
void initialize();

struct DriverInfo {
    QString shortName;   // e.g. "ESRI Shapefile"
    QString longName;    // e.g. "ESRI Shapefile"
    QStringList extensions;
    bool vector = false;
    bool raster = false;
};

QList<DriverInfo> drivers();

// File-dialog filter string covering every extension GDAL can open,
// plus one entry per well-known format family.
QString openFileFilter();

// If `path` is a file inside a File Geodatabase folder, returns the .gdb folder;
// otherwise returns `path` unchanged.
QString normalizeDatasetPath(const QString &path);

QString lastErrorMessage();

// Database sources ("PG:host=... user=... tables=...") never carry a password, because they are
// stored in projects. The password is kept in memory for this process (registerPassword, keyed by
// the source prefix) and added only to the string handed to GDAL (openName).
void registerPassword(const QString &sourcePrefix, const QString &password);
QByteArray openName(const QString &source);
bool hasPassword(const QString &source); // a password is registered for this PG: source

// Best identifier for a spatial reference: "EPSG:22992" / "ESRI:102100" when it has an
// authority code or confidently matches one (Esri .prj files usually carry no code);
// otherwise its WKT. Empty for null.
QString crsIdFromSrs(const ::OGRSpatialReference *srs);
QString crsNameFromSrs(const ::OGRSpatialReference *srs);

} // namespace cartova::gdal
