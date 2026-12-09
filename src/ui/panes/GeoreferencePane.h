#pragma once

#include "gp/Georeference.h"
#include "map/MapLayer.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPainter;
class QPushButton;
class QTableWidget;
class QTransform;

namespace cartova {

class MapCanvas;
class MapDocument;

// Georeference (Pro: Imagery ▸ Georeference): pick a raster, add control points (click the
// raster location, then the true location on the reference data), choose the transformation,
// watch residuals / RMS, preview, then Save (world file + .aux.xml) or Save As New (GeoTIFF).
class GeoreferencePane : public QWidget {
    Q_OBJECT
public:
    GeoreferencePane(MapDocument *doc, MapCanvas *canvas, QWidget *parent = nullptr);

    void paintOverlay(QPainter &p, const QTransform &w2s) const;

private:
    void refreshRasters();
    void setAdding(bool on);
    void onPick(const QPointF &map);
    void recompute();
    void fillTable();
    void updatePreview();
    MapLayerPtr currentRaster() const;
    georef::Transform transform() const;

    MapDocument *m_doc;
    MapCanvas *m_canvas;
    QString m_source;     // raster dataset being georeferenced
    QVector<georef::ControlPoint> m_points;
    QVector<QPointF> m_sourceMap; // where each source click was on the map (for drawing links)
    bool m_adding = false;
    bool m_waitingTarget = false;
    QPointF m_pendingPixel, m_pendingMap;
    MapLayerPtr m_preview;

    QComboBox *m_raster;
    QPushButton *m_add;
    QComboBox *m_transform;
    QTableWidget *m_table;
    QLabel *m_rms;
    QCheckBox *m_previewBox;
    QPushButton *m_delete;
    QPushButton *m_reset;
    QPushButton *m_save;
    QPushButton *m_saveAs;
};

} // namespace cartova
