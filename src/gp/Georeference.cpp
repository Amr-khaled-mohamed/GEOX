#include "gp/Georeference.h"

#include "data/GdalEnv.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>

#include <gdal_alg.h>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>

#include <cmath>
#include <vector>

namespace cartova::georef {

namespace {

struct GcpList {
    std::vector<GDAL_GCP> gcps;
    QList<QByteArray> ids;
    explicit GcpList(const QVector<ControlPoint> &points)
    {
        for (const ControlPoint &p : points) {
            if (!p.enabled)
                continue;
            ids << QByteArray::number(gcps.size() + 1);
            GDAL_GCP g{};
            g.pszId = ids.last().data();
            g.pszInfo = const_cast<char *>("");
            g.dfGCPPixel = p.pixel.x();
            g.dfGCPLine = p.pixel.y();
            g.dfGCPX = p.target.x();
            g.dfGCPY = p.target.y();
            g.dfGCPZ = 0;
            gcps.push_back(g);
        }
    }
};

struct Args {
    QList<QByteArray> store;
    std::vector<char *> argv;
    Args &operator<<(const QString &s)
    {
        store << s.toUtf8();
        return *this;
    }
    char **data()
    {
        argv.clear();
        for (QByteArray &b : store)
            argv.push_back(b.data());
        argv.push_back(nullptr);
        return argv.data();
    }
};

void addTransformArgs(Args &a, Transform t)
{
    switch (t) {
    case Transform::Order1: a << "-order" << "1"; break;
    case Transform::Order2: a << "-order" << "2"; break;
    case Transform::Order3: a << "-order" << "3"; break;
    case Transform::Spline: a << "-tps"; break;
    }
}

// In-memory VRT of the raster carrying the control points as GCPs in mapCrs.
GDALDatasetH gcpVrt(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points, QString *error)
{
    GDALDatasetH src = GDALOpen(raster.toUtf8().constData(), GA_ReadOnly);
    if (!src) {
        if (error)
            *error = QObject::tr("Cannot open %1: %2").arg(raster, gdal::lastErrorMessage());
        return nullptr;
    }
    Args a;
    a << "-of" << "VRT" << "-a_srs" << mapCrs;
    for (const ControlPoint &p : points)
        if (p.enabled)
            a << "-gcp" << QString::number(p.pixel.x(), 'f', 6) << QString::number(p.pixel.y(), 'f', 6)
              << QString::number(p.target.x(), 'f', 9) << QString::number(p.target.y(), 'f', 9);
    GDALTranslateOptions *opts = GDALTranslateOptionsNew(a.data(), nullptr);
    int usage = 0;
    GDALDatasetH vrt = GDALTranslate("", src, opts, &usage);
    GDALTranslateOptionsFree(opts);
    GDALClose(src);
    if (!vrt && error)
        *error = QObject::tr("Cannot attach control points: %1").arg(gdal::lastErrorMessage());
    return vrt;
}

QString backup(const QString &path)
{
    if (!QFileInfo::exists(path))
        return {};
    const QString bak = path + QStringLiteral(".bak-") + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    return QFile::copy(path, bak) ? bak : QString();
}

} // namespace

int minimumPoints(Transform t)
{
    switch (t) {
    case Transform::Order1: return 3;
    case Transform::Order2: return 6;
    case Transform::Order3: return 10;
    case Transform::Spline: return 10;
    }
    return 3;
}

QString name(Transform t)
{
    switch (t) {
    case Transform::Order1: return QObject::tr("1st Order Polynomial (Affine)");
    case Transform::Order2: return QObject::tr("2nd Order Polynomial");
    case Transform::Order3: return QObject::tr("3rd Order Polynomial");
    case Transform::Spline: return QObject::tr("Spline");
    }
    return {};
}

double computeResiduals(QVector<ControlPoint> &points, Transform t, QString *error)
{
    for (ControlPoint &p : points)
        p.residual = 0;
    GcpList list(points);
    const int n = static_cast<int>(list.gcps.size());
    if (n < minimumPoints(t)) {
        if (error)
            *error = QObject::tr("%1 needs at least %2 enabled control points (%3 now).")
                         .arg(name(t))
                         .arg(minimumPoints(t))
                         .arg(n);
        return -1;
    }
    void *tr = nullptr;
    const bool tps = t == Transform::Spline;
    if (tps)
        tr = GDALCreateTPSTransformer(n, list.gcps.data(), FALSE);
    else
        tr = GDALCreateGCPTransformer(n, list.gcps.data(), t == Transform::Order1 ? 1 : t == Transform::Order2 ? 2 : 3,
                                      FALSE);
    if (!tr) {
        if (error)
            *error = QObject::tr("The control points cannot define this transformation (check for duplicates "
                                 "or points on one line): %1")
                         .arg(gdal::lastErrorMessage());
        return -1;
    }
    double sum2 = 0;
    int k = 0;
    for (ControlPoint &p : points) {
        if (!p.enabled)
            continue;
        double x = p.pixel.x(), y = p.pixel.y(), z = 0;
        int ok = 0;
        if (tps)
            GDALTPSTransform(tr, FALSE, 1, &x, &y, &z, &ok);
        else
            GDALGCPTransform(tr, FALSE, 1, &x, &y, &z, &ok);
        p.residual = ok ? std::hypot(x - p.target.x(), y - p.target.y()) : -1;
        if (ok)
            sum2 += p.residual * p.residual;
        ++k;
    }
    if (tps)
        GDALDestroyTPSTransformer(tr);
    else
        GDALDestroyGCPTransformer(tr);
    return k ? std::sqrt(sum2 / k) : -1;
}

bool mapToPixel(const QString &raster, const QString &mapCrs, const QPointF &map, QPointF &pixel)
{
    GDALDatasetH ds = GDALOpen(raster.toUtf8().constData(), GA_ReadOnly);
    if (!ds)
        return false;
    const QByteArray dst = QByteArray("DST_SRS=") + mapCrs.toUtf8();
    const char *opts[] = {dst.constData(), nullptr};
    void *tr = GDALCreateGenImgProjTransformer2(ds, nullptr, const_cast<char **>(opts));
    bool ok = false;
    if (tr) {
        double x = map.x(), y = map.y(), z = 0;
        int success = 0;
        GDALGenImgProjTransform(tr, TRUE, 1, &x, &y, &z, &success); // destination (map) -> source pixel
        ok = success != 0;
        if (ok)
            pixel = QPointF(x, y);
        GDALDestroyGenImgProjTransformer(tr);
    }
    GDALClose(ds);
    return ok;
}

QString previewVrt(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points, Transform,
                   QString *error)
{
    GDALDatasetH vrt = gcpVrt(raster, mapCrs, points, error);
    if (!vrt)
        return {};
    char **xml = GDALGetMetadata(vrt, "xml:VRT");
    const QString out = xml && xml[0] ? QString::fromUtf8(xml[0]) : QString();
    GDALClose(vrt);
    return out;
}

QString saveAsNew(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points, Transform t,
                  const QString &output)
{
    QString err;
    GDALDatasetH vrt = gcpVrt(raster, mapCrs, points, &err);
    if (!vrt)
        return err;
    Args a;
    a << "-t_srs" << mapCrs << "-r" << "bilinear" << "-of" << "GTiff" << "-co" << "TILED=YES" << "-co"
      << "COMPRESS=DEFLATE" << "-co" << "BIGTIFF=IF_SAFER" << "-dstalpha" << "-overwrite";
    addTransformArgs(a, t);
    GDALWarpAppOptions *opts = GDALWarpAppOptionsNew(a.data(), nullptr);
    int usage = 0;
    GDALDatasetH out = GDALWarp(output.toUtf8().constData(), nullptr, 1, &vrt, opts, &usage);
    GDALWarpAppOptionsFree(opts);
    GDALClose(vrt);
    if (!out)
        return QObject::tr("Cannot write %1: %2").arg(output, gdal::lastErrorMessage());
    GDALClose(out);
    return {};
}

QString saveWorldFile(const QString &raster, const QString &mapCrs, const QVector<ControlPoint> &points)
{
    GcpList list(points);
    if (list.gcps.size() < 3)
        return QObject::tr("At least 3 control points are needed.");
    double gt[6];
    if (!GDALGCPsToGeoTransform(static_cast<int>(list.gcps.size()), list.gcps.data(), gt, TRUE))
        return QObject::tr("The control points do not define an affine transformation.");

    const QFileInfo fi(raster);
    QString ext = fi.suffix().toLower();
    const QString wext = ext.size() >= 3 ? QStringLiteral("%1%2w").arg(ext.at(0)).arg(ext.at(ext.size() - 1)) : "wld";
    const QString world = fi.dir().filePath(fi.completeBaseName() + QLatin1Char('.') + wext);
    backup(world);
    QSaveFile wf(world);
    if (!wf.open(QIODevice::WriteOnly))
        return QObject::tr("Cannot write %1").arg(world);
    // World files reference the centre of the top-left pixel.
    const QString text = QStringLiteral("%1\n%2\n%3\n%4\n%5\n%6\n")
                             .arg(gt[1], 0, 'f', 12)
                             .arg(gt[4], 0, 'f', 12)
                             .arg(gt[2], 0, 'f', 12)
                             .arg(gt[5], 0, 'f', 12)
                             .arg(gt[0] + gt[1] / 2 + gt[2] / 2, 0, 'f', 12)
                             .arg(gt[3] + gt[4] / 2 + gt[5] / 2, 0, 'f', 12);
    wf.write(text.toLatin1());
    if (!wf.commit())
        return QObject::tr("Cannot write %1").arg(world);

    // Projection side-car (.prj, Esri WKT) and the .aux.xml read by GDAL/ArcGIS before world files.
    OGRSpatialReference srs;
    srs.SetFromUserInput(mapCrs.toUtf8().constData());
    char *wkt = nullptr;
    const char *wopts[] = {"FORMAT=WKT1_ESRI", nullptr};
    if (srs.exportToWkt(&wkt, wopts) == OGRERR_NONE && wkt) {
        const QString prj = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".prj"));
        backup(prj);
        QSaveFile pf(prj);
        if (pf.open(QIODevice::WriteOnly)) {
            pf.write(wkt);
            pf.commit();
        }
    }
    CPLFree(wkt);
    backup(raster + QStringLiteral(".aux.xml"));
    if (GDALDatasetH ds = GDALOpen(raster.toUtf8().constData(), GA_ReadOnly)) {
        GDALSetGeoTransform(ds, gt);
        GDALSetSpatialRef(ds, OGRSpatialReference::ToHandle(&srs));
        GDALClose(ds); // writes the PAM .aux.xml; pixels are untouched
    }
    return {};
}

} // namespace cartova::georef
