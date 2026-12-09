#pragma once

#include <QList>
#include <QString>

namespace cartova {

// Lists what a dataset contains before adding it to the map:
// vector layers (GDB feature classes, GPKG tables, KML folders, DXF...) and rasters
// (the main image and any sub-datasets, e.g. NetCDF/HDF variables).
struct DatasetItem {
    enum class Kind { Vector, Raster };
    Kind kind;
    QString source;     // path or GDAL sub-dataset name to open
    QString layerName;  // vector layer name (empty for rasters)
    QString title;      // display name
    QString description; // geometry type / feature count / size
    QString crsId;       // source CRS id or WKT; empty when the data has none
};

struct DatasetContents {
    QString path;
    QString driver;
    QList<DatasetItem> items;
    QString error;
};

DatasetContents inspectDataset(const QString &path);

} // namespace cartova
