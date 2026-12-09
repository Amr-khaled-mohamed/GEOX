#include "data/Basemaps.h"

#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QPointF>

#include <gdal_priv.h>

#include <cmath>
#include <vector>
#include <QObject>
#include <QStandardPaths>

namespace cartova::basemaps {

const QList<BasemapDef> &catalogue()
{
    static const QList<BasemapDef> list{
        // Google tiles (owner's choice; no key needed on google.cn). lyrs: s satellite, y hybrid, m roads.
        {"google.imagery", QObject::tr("Imagery (Google)"), QObject::tr("Imagery"),
         "http://www.google.cn/maps/vt?lyrs=s@189&gl=cn&x={x}&y={y}&z={z}", "Imagery © Google",
         QObject::tr("Google satellite imagery (google.cn tiles)."), 20, "jpg"},
        {"google.hybrid", QObject::tr("Imagery Hybrid (Google)"), QObject::tr("Imagery"),
         "http://www.google.cn/maps/vt?lyrs=y@189&gl=cn&x={x}&y={y}&z={z}", "Imagery © Google, Map data © Google",
         QObject::tr("Google satellite imagery with roads and labels (google.cn tiles)."), 20, "jpg"},
        {"google.streets", QObject::tr("Streets (Google)"), QObject::tr("Streets"),
         "http://www.google.cn/maps/vt?lyrs=m@189&gl=cn&x={x}&y={y}&z={z}", "Map data © Google",
         QObject::tr("Google road map (google.cn tiles)."), 20, "jpg"},
        {"esri.imagery", QObject::tr("Imagery (Esri World Imagery)"), QObject::tr("Imagery"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}",
         "Esri, Maxar, Earthstar Geographics, and the GIS User Community",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 19, "jpg"},
        // Reference overlay used by "Imagery Hybrid": transparent labels/boundaries on top of imagery.
        {"esri.reference", QObject::tr("Boundaries and Places (Esri reference)"), QObject::tr("Reference"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Reference/World_Boundaries_and_Places/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 19, "png"},
        {"esri.transport", QObject::tr("Roads (Esri reference)"), QObject::tr("Reference"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Reference/World_Transportation/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 19, "png"},
        {"eox.s2cloudless", QObject::tr("Imagery (Sentinel-2 Cloudless, EOX)"), QObject::tr("Imagery"),
         "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless-2020_3857/default/g/{z}/{y}/{x}.jpg",
         "Sentinel-2 cloudless - https://s2maps.eu by EOX IT Services GmbH (Contains modified Copernicus Sentinel data 2020)",
         QObject::tr("CC BY-NC-SA 4.0: free for non-commercial use."), 15, "jpg"},
        {"esri.streets", QObject::tr("Streets (Esri)"), QObject::tr("Streets"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/World_Street_Map/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin, USGS, NGA, EPA, USDA, NPS",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 19, "jpg"},
        {"osm.standard", QObject::tr("OpenStreetMap"), QObject::tr("Streets"),
         "https://tile.openstreetmap.org/{z}/{x}/{y}.png", "© OpenStreetMap contributors",
         QObject::tr("ODbL data; light use only under the OSM tile usage policy."), 19, "png"},
        {"esri.lightgray", QObject::tr("Light Gray Canvas (Esri)"), QObject::tr("Canvas"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Canvas/World_Light_Gray_Base/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin, © OpenStreetMap contributors",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 16, "jpg"},
        {"esri.topo", QObject::tr("Topographic (Esri)"), QObject::tr("Topographic"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/World_Topo_Map/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin, FAO, NOAA, USGS, © OpenStreetMap contributors",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 19, "jpg"},
        {"opentopomap", QObject::tr("OpenTopoMap"), QObject::tr("Topographic"),
         "https://tile.opentopomap.org/{z}/{x}/{y}.png", "© OpenStreetMap contributors, SRTM | © OpenTopoMap (CC-BY-SA)",
         QObject::tr("CC-BY-SA; light use only."), 17, "png"},
        {"esri.darkgray", QObject::tr("Dark Gray Canvas (Esri)"), QObject::tr("Canvas"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Canvas/World_Dark_Gray_Base/MapServer/tile/{z}/{y}/{x}",
         "Esri, HERE, Garmin, © OpenStreetMap contributors",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 16, "jpg"},
        {"esri.oceans", QObject::tr("Oceans (Esri)"), QObject::tr("Topographic"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Ocean/World_Ocean_Base/MapServer/tile/{z}/{y}/{x}",
         "Esri, GEBCO, NOAA, National Geographic, Garmin, HERE",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 13, "jpg"},
        {"esri.hillshade", QObject::tr("Hillshade (Esri)"), QObject::tr("Topographic"),
         "https://server.arcgisonline.com/ArcGIS/rest/services/Elevation/World_Hillshade/MapServer/tile/{z}/{y}/{x}",
         "Esri, USGS, NGA, NASA, CGIAR",
         QObject::tr("Esri basemap terms: attribution required; commercial use needs an ArcGIS licence."), 16, "jpg"},
    };
    return list;
}

const BasemapDef *find(const QString &id)
{
    for (const BasemapDef &b : catalogue())
        if (b.id == id)
            return &b;
    return nullptr;
}

QStringList composite(const QString &id)
{
    if (id == QLatin1String("esri.hybrid"))
        return {QStringLiteral("esri.imagery"), QStringLiteral("esri.transport"), QStringLiteral("esri.reference")};
    return {id};
}

QString defaultId() { return QStringLiteral("google.imagery"); }

QImage thumbnail(const QString &id, const QSize &size)
{
    const QString file = cacheDirectory() + QStringLiteral("/thumbs/%1_%2x%3.png").arg(QString(id).replace('.', '_')).arg(size.width()).arg(size.height());
    if (QImage cached(file); !cached.isNull())
        return cached;
    // A city centre (London) in Web Mercator, at about zoom 13.
    const auto merc = [](double lon, double lat) {
        const double R = 6378137.0;
        return QPointF(R * lon * M_PI / 180.0, R * std::log(std::tan(M_PI / 4 + lat * M_PI / 360.0)));
    };
    const QPointF c = merc(-0.1276, 51.5072);
    const double halfW = 2600, halfH = halfW * size.height() / size.width();
    QImage out(size, QImage::Format_ARGB32);
    out.fill(Qt::transparent);
    bool any = false;
    for (const QString &part : composite(id)) {
        const BasemapDef *def = find(part);
        if (!def)
            return {};
        GDALDatasetUniquePtr ds(GDALDataset::Open(gdalSource(*def, cacheDirectory()).toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY));
        if (!ds)
            return {};
        const double world = 20037508.34 * 2, px = ds->GetRasterXSize() / world;
        const int x0 = int((c.x() - halfW + 20037508.34) * px), y0 = int((20037508.34 - (c.y() + halfH)) * px);
        const int w = int(2 * halfW * px), h = int(2 * halfH * px);
        const int bands = std::min(ds->GetRasterCount(), 4);
        std::vector<unsigned char> buf(size_t(size.width()) * size.height() * 4, 255);
        CPLPushErrorHandler(CPLQuietErrorHandler);
        const int bandList[4] = {1, 2, 3, 4};
        const CPLErr e = ds->RasterIO(GF_Read, x0, y0, w, h, buf.data(), size.width(), size.height(), GDT_Byte, bands,
                                      const_cast<int *>(bandList), 4, size.width() * 4, 1, nullptr);
        CPLPopErrorHandler();
        if (e != CE_None)
            return {};
        QImage img(buf.data(), size.width(), size.height(), size.width() * 4, QImage::Format_RGBA8888);
        QPainter p(&out);
        p.drawImage(0, 0, bands >= 4 ? img : img.convertToFormat(QImage::Format_RGB32));
        any = true;
    }
    if (!any)
        return {};
    QDir().mkpath(QFileInfo(file).absolutePath());
    out.save(file);
    return out;
}

QString cacheDirectory()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/tiles");
    QDir().mkpath(dir);
    return dir;
}

QString gdalSource(const BasemapDef &def, const QString &cacheDir)
{
    // GDAL's TMS mini-driver uses ${z} ${x} ${y}. Web Mercator world extent, top-left origin.
    QString url = def.urlTemplate;
    url.replace(QStringLiteral("{z}"), QStringLiteral("${z}"))
        .replace(QStringLiteral("{x}"), QStringLiteral("${x}"))
        .replace(QStringLiteral("{y}"), QStringLiteral("${y}"));
    url = url.toHtmlEscaped();
    const QString cache = QDir::toNativeSeparators(cacheDir + QLatin1Char('/') + def.id).toHtmlEscaped();
    return QStringLiteral(
               "<GDAL_WMS><Service name=\"TMS\"><ServerUrl>%1</ServerUrl></Service>"
               "<DataWindow><UpperLeftX>-20037508.34</UpperLeftX><UpperLeftY>20037508.34</UpperLeftY>"
               "<LowerRightX>20037508.34</LowerRightX><LowerRightY>-20037508.34</LowerRightY>"
               "<TileLevel>%2</TileLevel><TileCountX>1</TileCountX><TileCountY>1</TileCountY>"
               "<YOrigin>top</YOrigin></DataWindow>"
               "<Projection>EPSG:3857</Projection><BlockSizeX>256</BlockSizeX><BlockSizeY>256</BlockSizeY>"
               "<BandsCount>%4</BandsCount><MaxConnections>6</MaxConnections>"
               "<UserAgent>GEOX/0.2 (GIS desktop)</UserAgent>"
               "<ZeroBlockHttpCodes>204,404</ZeroBlockHttpCodes><ZeroBlockOnServerException>true</ZeroBlockOnServerException>"
               "<Cache><Path>%3</Path></Cache></GDAL_WMS>")
        .arg(url)
        .arg(def.maxZoom)
        .arg(cache)
        .arg(def.format == QLatin1String("png") ? 4 : 3); // PNG tiles keep transparency (reference overlays)
}

} // namespace cartova::basemaps
