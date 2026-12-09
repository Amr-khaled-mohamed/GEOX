#pragma once

#include "map/MapLayer.h"

#include <QStringList>
#include <QVector>

typedef void *GDALDatasetH;

namespace cartova {

// Read-only raster layer (GeoTIFF, COG, IMG, JPEG2000, Esri grid, VRT, ...).
// Rasters are viewed through an on-the-fly warped VRT in the map CRS.
// Reading uses GDAL overviews automatically when zoomed out.
class RasterLayer : public MapLayer {
public:
    struct OpenResult {
        std::shared_ptr<RasterLayer> layer;
        QString error;
    };
    // `mapCrs`: id ("EPSG:22992") or WKT of the map; the raster is warped to it on the fly.
    // `warpArgs`: extra gdalwarp options (e.g. "-order" "2" or "-tps" for GCP-based previews).
    static OpenResult open(const QString &source, const QString &mapCrs, const QStringList &warpArgs = {});
    ~RasterLayer() override;

    Kind kind() const override { return Kind::Raster; }
    void render(QPainter &painter, const RenderContext &ctx) override;
    QString details() const override;

private:
    RasterLayer() = default;
    void computeStretch();

    GDALDatasetH m_src = nullptr;    // the source dataset
    GDALDatasetH m_view = nullptr;   // m_src or a warped VRT in WGS 84
    double m_gt[6] = {0, 1, 0, 0, 0, -1};
    int m_width = 0, m_height = 0, m_bands = 0;
    QVector<int> m_rgbBands;         // 1-based band indices drawn as R,G,B (or a single grey band)
    QVector<double> m_min, m_max;    // per drawn band stretch
    bool m_hasColorTable = false;
};

} // namespace cartova
