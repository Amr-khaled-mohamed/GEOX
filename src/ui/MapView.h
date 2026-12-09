#pragma once

#include "core/Crs.h"

#include <QWidget>
#include <memory>

class QComboBox;
class QLabel;
class QToolButton;

namespace cartova {

class MapCanvas;

// A map view tab: the canvas plus its bottom bar
// (scale, coordinates + format, selected-feature count, refresh).
class MapView : public QWidget {
    Q_OBJECT
public:
    enum class CoordFormat { MapUnits, DecimalDegrees, DegreesMinutesSeconds };

    explicit MapView(QWidget *parent = nullptr);
    ~MapView() override;
    MapCanvas *canvas() const { return m_canvas; }
    void setCrs(const QString &crsId);

    void setSelectedCount(int count);
    void refreshIcons();

Q_SIGNALS:
    // The refresh button: redraw, and re-read database layers from the database.
    void refreshRequested();

private:
    void updateScaleText(double denominator);
    void applyScaleText();
    void showCoordinates(const QPointF &p);
    QString formatCoordinate(double value, bool isLon) const;

    MapCanvas *m_canvas;
    QComboBox *m_scale;
    QLabel *m_coords;
    QToolButton *m_coordFormatButton;
    QLabel *m_selected;
    QToolButton *m_refresh;
    CoordFormat m_format = CoordFormat::DecimalDegrees;
    std::unique_ptr<crs::Transformer> m_toLonLat;
    QString m_unitSuffix;
};

} // namespace cartova
