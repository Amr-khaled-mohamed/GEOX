#include "data/RasterLayer.h"

#include "data/GdalEnv.h"

#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QPainter>

#include <gdal.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>
#include <ogr_srs_api.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace cartova {

namespace {
bool overlaps(const QRectF &a, const QRectF &b)
{
    return a.left() <= b.right() && b.left() <= a.right() && a.top() <= b.bottom() && b.top() <= a.bottom();
}
} // namespace

RasterLayer::OpenResult RasterLayer::open(const QString &source, const QString &mapCrs, const QStringList &warpArgs)
{
    OpenResult result;
    CPLErrorReset();
    GDALDatasetH src = GDALOpenEx(source.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR,
                                  nullptr, nullptr, nullptr);
    if (!src) {
        result.error = QObject::tr("Cannot open raster %1: %2").arg(source, gdal::lastErrorMessage());
        return result;
    }
    const int bands = GDALGetRasterCount(src);
    if (bands == 0) {
        GDALClose(src);
        result.error = QObject::tr("%1 has no raster bands (it may contain sub-datasets).").arg(source);
        return result;
    }
    double gt[6];
    const bool hasGt = GDALGetGeoTransform(src, gt) == CE_None;
    if (!hasGt && GDALGetGCPCount(src) == 0) {
        GDALClose(src);
        result.error = QObject::tr("%1 is not georeferenced (no geotransform or control points).").arg(source);
        return result;
    }

    std::shared_ptr<RasterLayer> layer(new RasterLayer());
    layer->m_src = src;
    layer->source = source;
    layer->driver = QString::fromUtf8(GDALGetDriverShortName(GDALGetDatasetDriver(src)));
    layer->name = QFileInfo(source).fileName();
    layer->m_bands = bands;
    layer->m_hasColorTable = GDALGetRasterColorTable(GDALGetRasterBand(src, 1)) != nullptr;

    OGRSpatialReferenceH srs = GDALGetSpatialRef(src);
    if (!srs && GDALGetGCPCount(src) > 0)
        srs = GDALGetGCPSpatialRef(src);
    if (srs) {
        layer->crsName = gdal::crsNameFromSrs(OGRSpatialReference::FromHandle(srs));
        layer->crsId = gdal::crsIdFromSrs(OGRSpatialReference::FromHandle(srs));
    } else {
        layer->crsName = QObject::tr("Unknown");
        layer->warning = QObject::tr("No coordinate system; assumed WGS 84 longitude/latitude. "
                                     "Use Define Projection or Georeference to fix it.");
    }

    // View the raster in the map CRS through an in-memory warped VRT with an alpha band,
    // so areas outside the image are transparent. The source file is never modified.
    {
        const QByteArray target = mapCrs.toUtf8();
        QList<QByteArray> args{"-of", "VRT", "-t_srs", target, "-dstalpha", "-r",
                               layer->m_hasColorTable ? "near" : "bilinear"};
        if (!srs)
            args << "-s_srs" << "EPSG:4326";
        for (const QString &w : warpArgs)
            args << w.toUtf8();
        std::vector<char *> argv;
        for (QByteArray &a : args)
            argv.push_back(a.data());
        argv.push_back(nullptr);
        GDALWarpAppOptions *opts = GDALWarpAppOptionsNew(argv.data(), nullptr);
        int usageError = 0;
        GDALDatasetH srcs[] = {src};
        layer->m_view = GDALWarp("", nullptr, 1, srcs, opts, &usageError);
        GDALWarpAppOptionsFree(opts);
        if (!layer->m_view) {
            result.error = QObject::tr("Cannot reproject %1 to the map coordinate system: %2")
                               .arg(source, gdal::lastErrorMessage());
            return result; // destructor closes m_src
        }
    }

    GDALGetGeoTransform(layer->m_view, layer->m_gt);
    layer->m_width = GDALGetRasterXSize(layer->m_view);
    layer->m_height = GDALGetRasterYSize(layer->m_view);
    const double *g = layer->m_gt;
    const double x0 = g[0], x1 = g[0] + layer->m_width * g[1];
    const double y0 = g[3], y1 = g[3] + layer->m_height * g[5];
    layer->extent = QRectF(QPointF(std::min(x0, x1), std::min(y0, y1)), QPointF(std::max(x0, x1), std::max(y0, y1)));

    // Band choice: RGB for 3+ colour bands, otherwise the first band (grey or palette).
    if (bands >= 3 && !layer->m_hasColorTable)
        layer->m_rgbBands = {1, 2, 3};
    else
        layer->m_rgbBands = {1};
    layer->computeStretch();

    result.layer = layer;
    return result;
}

RasterLayer::~RasterLayer()
{
    if (m_view)
        GDALClose(m_view);
    if (m_src)
        GDALClose(m_src);
}

void RasterLayer::computeStretch()
{
    m_min.clear();
    m_max.clear();
    for (int b : std::as_const(m_rgbBands)) {
        GDALRasterBandH band = GDALGetRasterBand(m_src, b);
        double mn = 0, mx = 255;
        if (GDALGetRasterDataType(band) != GDT_Byte || m_hasColorTable) {
            double minmax[2] = {0, 255};
            if (GDALComputeRasterMinMax(band, TRUE, minmax) == CE_None) {
                mn = minmax[0];
                mx = minmax[1];
            }
        }
        if (mx <= mn)
            mx = mn + 1;
        m_min.append(mn);
        m_max.append(mx);
    }
}

void RasterLayer::render(QPainter &p, const RenderContext &ctx)
{
    if (!m_view || !overlaps(extent, ctx.extent))
        return;
    const QRectF vis = extent.intersected(ctx.extent);
    if (vis.width() <= 0 || vis.height() <= 0)
        return;

    const double *g = m_gt;
    // Pixel window covering the visible part (north-up rasters; g[5] < 0).
    int xoff = std::clamp(static_cast<int>(std::floor((vis.left() - g[0]) / g[1])), 0, m_width - 1);
    int xend = std::clamp(static_cast<int>(std::ceil((vis.right() - g[0]) / g[1])), xoff + 1, m_width);
    int yoff = std::clamp(static_cast<int>(std::floor((vis.bottom() - g[3]) / g[5])), 0, m_height - 1);
    int yend = std::clamp(static_cast<int>(std::ceil((vis.top() - g[3]) / g[5])), yoff + 1, m_height);
    const int xsize = xend - xoff, ysize = yend - yoff;

    const QPointF tl = ctx.worldToScreen.map(QPointF(g[0] + xoff * g[1], g[3] + yoff * g[5]));
    const QPointF br = ctx.worldToScreen.map(QPointF(g[0] + xend * g[1], g[3] + yend * g[5]));
    const QRectF target = QRectF(tl, br).normalized();
    const int bw = std::clamp(static_cast<int>(std::ceil(target.width())), 1, std::min(xsize, 8192));
    const int bh = std::clamp(static_cast<int>(std::ceil(target.height())), 1, std::min(ysize, 8192));

    GDALRasterIOExtraArg extra;
    INIT_RASTERIO_EXTRA_ARG(extra);
    extra.eResampleAlg = GRIORA_NearestNeighbour;

    const int n = bw * bh;
    std::vector<std::vector<float>> data(m_rgbBands.size(), std::vector<float>(n));
    for (int i = 0; i < m_rgbBands.size(); ++i) {
        GDALRasterBandH band = GDALGetRasterBand(m_view, m_rgbBands[i]);
        if (GDALRasterIOEx(band, GF_Read, xoff, yoff, xsize, ysize, data[i].data(), bw, bh, GDT_Float32, 0, 0, &extra) !=
            CE_None)
            return;
    }
    std::vector<unsigned char> alpha(n, 255);
    GDALRasterBandH alphaBand = GDALGetRasterBand(m_view, GDALGetRasterCount(m_view));
    GDALRasterIOEx(alphaBand, GF_Read, xoff, yoff, xsize, ysize, alpha.data(), bw, bh, GDT_Byte, 0, 0, &extra);

    int hasNoData = 0;
    const double noData = GDALGetRasterNoDataValue(GDALGetRasterBand(m_src, m_rgbBands[0]), &hasNoData);
    GDALColorTableH ct = m_hasColorTable ? GDALGetRasterColorTable(GDALGetRasterBand(m_src, 1)) : nullptr;

    QImage img(bw, bh, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < bh; ++y) {
        auto *line = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < bw; ++x) {
            const int i = y * bw + x;
            const float v0 = data[0][i];
            if (alpha[i] == 0 || (hasNoData && v0 == static_cast<float>(noData)) || std::isnan(v0)) {
                line[x] = 0;
                continue;
            }
            auto stretch = [this](int b, float v) {
                return static_cast<int>(std::clamp((v - m_min[b]) / (m_max[b] - m_min[b]) * 255.0, 0.0, 255.0));
            };
            int r, gg, bb;
            if (ct) {
                const GDALColorEntry *e = GDALGetColorEntry(ct, static_cast<int>(v0));
                if (!e) { line[x] = 0; continue; }
                r = e->c1; gg = e->c2; bb = e->c3;
            } else if (m_rgbBands.size() == 3) {
                r = stretch(0, v0); gg = stretch(1, data[1][i]); bb = stretch(2, data[2][i]);
            } else {
                r = gg = bb = stretch(0, v0);
            }
            const int a = alpha[i];
            line[x] = qRgba(r * a / 255, gg * a / 255, bb * a / 255, a);
        }
    }
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(target, img);
    p.restore();
}

QString RasterLayer::details() const
{
    QString s = QObject::tr("Type: Raster\nFormat: %1\nSource: %2\nSize: %3 × %4 px, %5 band(s)\nCRS: %6")
                    .arg(driver, source)
                    .arg(GDALGetRasterXSize(m_src))
                    .arg(GDALGetRasterYSize(m_src))
                    .arg(m_bands)
                    .arg(crsName);
    if (!warning.isEmpty())
        s += QStringLiteral("\n⚠ ") + warning;
    return s;
}

} // namespace cartova
