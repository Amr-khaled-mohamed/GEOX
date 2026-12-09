#pragma once

#include "map/MapLayer.h"

#include <QList>
#include <QStringList>
#include <QObject>
#include <algorithm>

namespace cartova {

// The layers of one map. Index 0 is the top of the drawing order (as in Contents).
class MapDocument : public QObject {
    Q_OBJECT
public:
    explicit MapDocument(QObject *parent = nullptr) : QObject(parent) {}

    const QList<MapLayerPtr> &layers() const { return m_layers; }
    int count() const { return m_layers.size(); }
    MapLayerPtr at(int i) const { return m_layers.value(i); }
    int indexOf(const MapLayer *layer) const;

    void addLayer(const MapLayerPtr &layer); // added on top, like Add Data in Pro
    void removeLayer(int index);             // removes from the map only, never deletes data
    void moveLayer(int from, int to);
    void setVisible(int index, bool visible);

    // Group layers. A group is a contiguous run of layers with the same `group` name.
    QStringList groups() const;
    QList<int> groupMembers(const QString &group) const;
    bool isGroupVisible(const QString &group) const;
    void setGroupVisible(const QString &group, bool visible);
    // Moves the layers next to each other (at the topmost one) and puts them in a new group.
    QString groupLayers(QList<int> indices, const QString &name = {});
    void ungroup(const QString &group);
    void renameGroup(const QString &from, const QString &to);
    // Puts a layer at the top of an existing group.
    void moveIntoGroup(int index, const QString &group);
    // Moves a whole group so that it starts at `to` (drawing-order index, before the move).
    void moveGroup(const QString &group, int to);
    void notifyAppearanceChanged() { Q_EMIT appearanceChanged(); } // after symbology edits
    void notifySelectionChanged(MapLayer *layer)
    {
        Q_EMIT selectionChanged(layer);
        Q_EMIT appearanceChanged();
    }
    int totalSelected() const;
    void renameLayer(int index, const QString &name)
    {
        if (index < 0 || index >= m_layers.size() || name.isEmpty())
            return;
        m_layers[index]->name = name;
        Q_EMIT layersChanged();
    }
    void insertLayer(int index, const MapLayerPtr &layer)
    {
        m_layers.insert(std::clamp(index, 0, int(m_layers.size())), layer);
        Q_EMIT layersChanged();
    }
    void clear();

    QRectF fullExtent() const;

    // Map coordinate system ("EPSG:4326", "ESRI:102100", or a WKT string). Layers are
    // reprojected to it on the fly; changing it requires re-loading layers (MainWindow does that).
    QString crs() const { return m_crs; }
    void setCrs(const QString &id)
    {
        if (id == m_crs)
            return;
        m_crs = id;
        Q_EMIT crsChanged(id);
    }

Q_SIGNALS:
    void crsChanged(const QString &id);
    void selectionChanged(MapLayer *layer); // nullptr = several layers
    void layersChanged();
    void appearanceChanged(); // visibility / symbology changed: redraw only

private:
    QList<MapLayerPtr> m_layers;
    QString m_crs = QStringLiteral("EPSG:4326");
};

} // namespace cartova
