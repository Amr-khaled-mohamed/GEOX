#pragma once

#include "map/MapLayer.h"

#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QTreeWidget;

namespace cartova {

class MapDocument;
class VectorLayer;

// Symbology pane (like Pro's): opened from a layer's context menu or the Feature Layer tab.
// Primary symbology: Single Symbol, Unique Values, Graduated Colors.
class SymbologyPane : public QWidget {
    Q_OBJECT
public:
    explicit SymbologyPane(MapDocument *doc, QWidget *parent = nullptr);

    void setLayer(const MapLayerPtr &layer);

private:
    void loadFromLayer();
    void apply();
    void applyClassed();
    void fillClassList();
    void pickColor(QToolButton *button, QColor &target);
    static void paintSwatch(QToolButton *button, const QColor &c);
    VectorLayer *vectorLayer() const;
    void formatSymbol(int cls); // -1: the layer's symbol

    MapDocument *m_doc;
    MapLayerPtr m_layer;
    bool m_loading = false;

    QLabel *m_title;
    QComboBox *m_primary;
    QStackedWidget *m_stack;

    // Symbol (shared by single symbol and as outline/size for classed renderers)
    QToolButton *m_symbolButton;
    QToolButton *m_fillButton;
    QToolButton *m_outlineButton;
    QLabel *m_fillLabel;
    QLabel *m_outlineLabel;
    QDoubleSpinBox *m_outlineWidth;
    QDoubleSpinBox *m_pointSize;
    QLabel *m_pointSizeLabel;
    QSlider *m_fillAlpha;
    QLabel *m_fillAlphaLabel;

    // Classed renderers
    QWidget *m_classedBox;
    QComboBox *m_field;
    QWidget *m_gradRow;
    QSpinBox *m_classCount;
    QToolButton *m_rampFrom;
    QToolButton *m_rampTo;
    QTreeWidget *m_classes;
    QLabel *m_classInfo;

    QSlider *m_transparency;
    QLabel *m_transparencyValue;
    QColor m_fill, m_outline;
    QColor m_from = QColor("#FFF5D6"), m_to = QColor("#B2182B");
};

} // namespace cartova
