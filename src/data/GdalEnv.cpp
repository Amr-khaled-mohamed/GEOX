#include "data/GdalEnv.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QHash>
#include <QMutex>
#include <QSet>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <gdal.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <ogr_srs_api.h>

namespace cartova::gdal {

void initialize()
{
    // Esri enterprise geodatabase tables have an ObjectID but often no primary key: use it as the FID.
    CPLSetConfigOption("PGSQL_OGR_FID", "objectid");
    static bool done = false;
    if (done)
        return;
    done = true;

    const QString appDir = QCoreApplication::applicationDirPath();
    const QString gdalData = QDir(appDir).filePath("share/gdal");
    const QString projData = QDir(appDir).filePath("share/proj");
    if (QFileInfo::exists(gdalData))
        CPLSetConfigOption("GDAL_DATA", QDir::toNativeSeparators(gdalData).toUtf8().constData());
    if (QFileInfo::exists(projData)) {
        const QByteArray p = QDir::toNativeSeparators(projData).toUtf8();
        const char *paths[] = {p.constData(), nullptr};
        OSRSetPROJSearchPaths(paths);
    }

    // File names and attribute text are UTF-8 everywhere in Cartova.
    CPLSetConfigOption("GDAL_FILENAME_IS_UTF8", "YES");
    // Never modify source files: Shapefile driver must not write .cpg/.qix etc. on open.
    CPLSetConfigOption("SHAPE_RESTORE_SHX", "NO");
    // Respect .cpg (e.g. CP1256 for Arabic shapefiles) and recode to UTF-8.
    CPLSetConfigOption("SHAPE_ENCODING", nullptr);
    // PAM stays enabled so .aux.xml side-cars written by ArcGIS Pro (georeferencing, projection)
    // are read. Cartova only computes approximate min/max in memory, which never writes them;
    // the only writer is the explicit, backed-up Define Projection tool.
    CPLSetConfigOption("GDAL_PAM_ENABLED", "YES");

    GDALAllRegister();
}

QList<DriverInfo> drivers()
{
    QList<DriverInfo> out;
    GDALDriverManager *mgr = GetGDALDriverManager();
    for (int i = 0; i < mgr->GetDriverCount(); ++i) {
        GDALDriver *d = mgr->GetDriver(i);
        DriverInfo info;
        info.shortName = QString::fromUtf8(d->GetDescription());
        info.longName = QString::fromUtf8(d->GetMetadataItem(GDAL_DMD_LONGNAME));
        info.vector = d->GetMetadataItem(GDAL_DCAP_VECTOR) != nullptr;
        info.raster = d->GetMetadataItem(GDAL_DCAP_RASTER) != nullptr;
        if (const char *ext = d->GetMetadataItem(GDAL_DMD_EXTENSIONS))
            info.extensions = QString::fromUtf8(ext).split(' ', Qt::SkipEmptyParts);
        out.append(info);
    }
    return out;
}

QString openFileFilter()
{
    QSet<QString> all;
    QStringList perDriver;
    for (const DriverInfo &d : drivers()) {
        if (d.extensions.isEmpty())
            continue;
        QStringList globs;
        for (const QString &e : d.extensions) {
            const QString g = QStringLiteral("*.") + e.toLower();
            globs << g;
            all.insert(g);
        }
        perDriver << QStringLiteral("%1 (%2)").arg(d.longName, globs.join(' '));
    }
    perDriver.sort(Qt::CaseInsensitive);

    // Files that live inside an Esri File Geodatabase folder: picking one opens the whole .gdb.
    all.insert(QStringLiteral("*.gdbtable"));
    all.insert(QStringLiteral("timestamps"));
    all.insert(QStringLiteral("gdb"));
    all.insert(QStringLiteral("*.zip"));

    QStringList allList(all.begin(), all.end());
    allList.sort();
    QStringList filters;
    filters << QObject::tr("All supported GIS files (%1)").arg(allList.join(' '));
    filters << QObject::tr("Esri Shapefile (*.shp)");
    filters << QObject::tr("Esri File Geodatabase — pick any file inside the .gdb folder (*.gdbtable timestamps gdb)");
    filters << QObject::tr("GeoPackage (*.gpkg)");
    filters << QObject::tr("Images / rasters (*.tif *.tiff *.img *.jp2 *.png *.jpg *.vrt *.asc *.dem)");
    filters << perDriver;
    filters << QObject::tr("All files (*)");
    return filters.join(QStringLiteral(";;"));
}

QString normalizeDatasetPath(const QString &path)
{
    QFileInfo fi(path);
    QDir dir = fi.isDir() ? QDir(path) : fi.dir();
    // Walk up a couple of levels looking for a "*.gdb" folder.
    for (int i = 0; i < 3; ++i) {
        if (dir.dirName().endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
            return dir.absolutePath();
        if (!dir.cdUp())
            break;
    }
    return path;
}

QString crsIdFromSrs(const OGRSpatialReference *srs)
{
    if (!srs || srs->IsEmpty())
        return {};
    const char *auth = srs->GetAuthorityName(nullptr);
    const char *code = srs->GetAuthorityCode(nullptr);
    if (auth && code)
        return QStringLiteral("%1:%2").arg(QString::fromUtf8(auth).toUpper(), QString::fromUtf8(code));

    // No code: ask PROJ for equivalent definitions and accept a confident match.
    int n = 0;
    int *confidence = nullptr;
    OGRSpatialReferenceH *matches = srs->FindMatches(nullptr, &n, &confidence);
    QString id;
    for (int i = 0; i < n && id.isEmpty(); ++i) {
        if (confidence[i] < 70)
            continue;
        auto *m = OGRSpatialReference::FromHandle(matches[i]);
        const char *a = m->GetAuthorityName(nullptr);
        const char *c = m->GetAuthorityCode(nullptr);
        if (a && c)
            id = QStringLiteral("%1:%2").arg(QString::fromUtf8(a).toUpper(), QString::fromUtf8(c));
    }
    OSRFreeSRSArray(matches);
    CPLFree(confidence);
    if (!id.isEmpty())
        return id;

    char *wkt = nullptr;
    const char *opts[] = {"FORMAT=WKT2_2019", nullptr};
    srs->exportToWkt(&wkt, opts);
    const QString out = wkt ? QString::fromUtf8(wkt) : QString();
    CPLFree(wkt);
    return out;
}

QString crsNameFromSrs(const OGRSpatialReference *srs)
{
    if (!srs || srs->IsEmpty())
        return QObject::tr("Unknown");
    QString name = QString::fromUtf8(srs->GetName() ? srs->GetName() : "?");
    const QString id = crsIdFromSrs(srs);
    if (!id.isEmpty() && !id.contains(QLatin1Char('[')))
        name += QStringLiteral(" (%1)").arg(id);
    return name;
}

QString lastErrorMessage()
{
    const char *msg = CPLGetLastErrorMsg();
    return msg && *msg ? QString::fromUtf8(msg) : QObject::tr("Unknown GDAL error");
}

namespace {
QMutex g_pwMutex;
QHash<QString, QString> g_passwords; // source prefix -> password (memory only)
} // namespace

void registerPassword(const QString &sourcePrefix, const QString &password)
{
    QMutexLocker lock(&g_pwMutex);
    g_passwords.insert(sourcePrefix, password);
}

bool hasPassword(const QString &source)
{
    QMutexLocker lock(&g_pwMutex);
    for (auto it = g_passwords.cbegin(); it != g_passwords.cend(); ++it)
        if (source.startsWith(it.key()) && !it.value().isEmpty())
            return true;
    return false;
}

QByteArray openName(const QString &source)
{
    if (!source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive))
        return source.toUtf8();
    QMutexLocker lock(&g_pwMutex);
    for (auto it = g_passwords.cbegin(); it != g_passwords.cend(); ++it) {
        if (!source.startsWith(it.key()) || it.value().isEmpty())
            continue;
        QString pw = it.value();
        pw.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('\''), QStringLiteral("\\'"));
        return (it.key() + QStringLiteral(" password='") + pw + QLatin1Char('\'') + source.mid(it.key().size())).toUtf8();
    }
    return source.toUtf8();
}

} // namespace cartova::gdal
