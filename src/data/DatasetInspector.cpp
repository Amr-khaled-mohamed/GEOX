#include "data/DatasetInspector.h"

#include "data/GdalEnv.h"

#include <QFileInfo>
#include <QObject>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <QRegularExpression>
#include <cpl_error.h>

namespace cartova {

DatasetContents inspectDataset(const QString &rawPath)
{
    DatasetContents out;
    out.path = gdal::normalizeDatasetPath(rawPath);
    CPLErrorReset();
    // Keep every message: for a database, the useful one ("password authentication failed",
    // "timeout expired"...) comes before GDAL's generic "Couldn't establish a database connection".
    QStringList messages;
    CPLPushErrorHandlerEx(
        [](CPLErr, CPLErrorNum, const char *msg) {
            auto *list = static_cast<QStringList *>(CPLGetErrorHandlerUserData());
            const QString m = QString::fromUtf8(msg).trimmed();
            if (list && !m.isEmpty() && !list->contains(m))
                list->append(m);
        },
        &messages);
    // A "PG:... tables=" source is a vector layer: let only the PostgreSQL driver open it. With the
    // raster flag, the PostGIS Raster driver tries it first, passes "tables=" to libpq ("invalid
    // connection option") and stops the open before the vector driver is tried.
    const bool pg = out.path.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive);
    static const char *const pgOnly[] = {"PostgreSQL", nullptr};
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(out.path).constData(),
                                              (pg ? GDAL_OF_VECTOR : GDAL_OF_VECTOR | GDAL_OF_RASTER) | GDAL_OF_READONLY,
                                              pg ? pgOnly : nullptr));
    CPLPopErrorHandler();
    if (!ds) {
        QString detail = messages.isEmpty() ? gdal::lastErrorMessage() : messages.join(QStringLiteral("\n"));
        detail.replace(QRegularExpression(QStringLiteral("password\\s*=\\s*'[^']*'")), QStringLiteral("password=***"));
        QString shown = out.path;
        out.error = QObject::tr("GEOX cannot read %1:\n%2").arg(shown, detail);
        return out;
    }
    out.driver = QString::fromUtf8(ds->GetDriverName());

    for (OGRLayer *lyr : ds->GetLayers()) {
        DatasetItem item;
        item.kind = DatasetItem::Kind::Vector;
        item.source = out.path;
        item.layerName = QString::fromUtf8(lyr->GetName());
        item.title = item.layerName;
        item.crsId = gdal::crsIdFromSrs(lyr->GetSpatialRef());
        const GIntBig n = lyr->GetFeatureCount(FALSE); // -1 when it would need a full scan
        item.description = QStringLiteral("%1%2")
                               .arg(QString::fromUtf8(OGRGeometryTypeToName(lyr->GetGeomType())))
                               .arg(n >= 0 ? QObject::tr(" · %L1 features").arg(n) : QString());
        out.items.append(item);
    }

    if (ds->GetRasterCount() > 0) {
        DatasetItem item;
        item.kind = DatasetItem::Kind::Raster;
        item.source = out.path;
        item.title = QFileInfo(out.path).fileName();
        item.crsId = gdal::crsIdFromSrs(ds->GetSpatialRef());
        item.description = QObject::tr("Raster · %1 × %2 px · %3 band(s)")
                               .arg(ds->GetRasterXSize())
                               .arg(ds->GetRasterYSize())
                               .arg(ds->GetRasterCount());
        out.items.append(item);
    }

    // Sub-datasets (NetCDF/HDF variables, GDB raster datasets, GeoPackage tile tables...).
    char **sub = ds->GetMetadata("SUBDATASETS");
    for (int i = 1; sub && CSLFetchNameValue(sub, QStringLiteral("SUBDATASET_%1_NAME").arg(i).toUtf8().constData());
         ++i) {
        DatasetItem item;
        item.kind = DatasetItem::Kind::Raster;
        item.source = QString::fromUtf8(
            CSLFetchNameValue(sub, QStringLiteral("SUBDATASET_%1_NAME").arg(i).toUtf8().constData()));
        const char *desc = CSLFetchNameValue(sub, QStringLiteral("SUBDATASET_%1_DESC").arg(i).toUtf8().constData());
        item.title = desc ? QString::fromUtf8(desc) : item.source;
        item.description = QObject::tr("Raster sub-dataset");
        out.items.append(item);
    }

    if (out.items.isEmpty())
        out.error = QObject::tr("%1 opened, but it contains no layers or rasters.").arg(out.path);
    return out;
}

} // namespace cartova
