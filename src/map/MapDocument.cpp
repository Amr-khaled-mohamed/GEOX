#include "map/MapDocument.h"

namespace cartova {

int MapDocument::indexOf(const MapLayer *layer) const
{
    for (int i = 0; i < m_layers.size(); ++i)
        if (m_layers[i].get() == layer)
            return i;
    return -1;
}

void MapDocument::addLayer(const MapLayerPtr &layer)
{
    if (!layer)
        return;
    m_layers.prepend(layer);
    Q_EMIT layersChanged();
}

void MapDocument::removeLayer(int index)
{
    if (index < 0 || index >= m_layers.size())
        return;
    m_layers.removeAt(index);
    Q_EMIT layersChanged();
}

void MapDocument::moveLayer(int from, int to)
{
    if (from < 0 || from >= m_layers.size() || to < 0 || to >= m_layers.size() || from == to)
        return;
    m_layers.move(from, to);
    // Pro: dropping a layer between two members of a group puts it in that group; moving a member
    // away from its group takes it out.
    MapLayer &l = *m_layers[to];
    const QString above = to > 0 ? m_layers[to - 1]->group : QString();
    const QString below = to + 1 < m_layers.size() ? m_layers[to + 1]->group : QString();
    if (!above.isEmpty() && above == below) {
        l.group = above;
        l.groupVisible = isGroupVisible(above);
    } else if (!l.group.isEmpty() && l.group != above && l.group != below) {
        l.group.clear();
        l.groupVisible = true;
    }
    Q_EMIT layersChanged();
}

QStringList MapDocument::groups() const
{
    QStringList out;
    for (const MapLayerPtr &l : m_layers)
        if (!l->group.isEmpty() && !out.contains(l->group))
            out << l->group;
    return out;
}

QList<int> MapDocument::groupMembers(const QString &group) const
{
    QList<int> out;
    for (int i = 0; i < m_layers.size(); ++i)
        if (!group.isEmpty() && m_layers[i]->group == group)
            out << i;
    return out;
}

bool MapDocument::isGroupVisible(const QString &group) const
{
    for (const MapLayerPtr &l : m_layers)
        if (l->group == group)
            return l->groupVisible;
    return true;
}

void MapDocument::setGroupVisible(const QString &group, bool visible)
{
    for (const MapLayerPtr &l : m_layers)
        if (l->group == group)
            l->groupVisible = visible;
    Q_EMIT appearanceChanged();
}

QString MapDocument::groupLayers(QList<int> indices, const QString &name)
{
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    indices.erase(std::remove_if(indices.begin(), indices.end(), [this](int i) { return i < 0 || i >= m_layers.size(); }),
                  indices.end());
    if (indices.isEmpty())
        return {};
    QString g = name.trimmed();
    const QStringList existing = groups();
    if (g.isEmpty()) {
        g = tr("New Group Layer");
        for (int k = 2; existing.contains(g); ++k)
            g = tr("New Group Layer %1").arg(k);
    }
    QList<MapLayerPtr> moved;
    for (int k = indices.size() - 1; k >= 0; --k)
        moved.prepend(m_layers.takeAt(indices[k]));
    const int at = indices.first();
    for (int k = 0; k < moved.size(); ++k) {
        moved[k]->group = g;
        moved[k]->groupVisible = true;
        m_layers.insert(at + k, moved[k]);
    }
    Q_EMIT layersChanged();
    Q_EMIT appearanceChanged();
    return g;
}

void MapDocument::ungroup(const QString &group)
{
    for (const MapLayerPtr &l : m_layers)
        if (l->group == group) {
            l->group.clear();
            l->groupVisible = true;
        }
    Q_EMIT layersChanged();
    Q_EMIT appearanceChanged();
}

void MapDocument::renameGroup(const QString &from, const QString &to)
{
    if (to.trimmed().isEmpty() || groups().contains(to.trimmed()))
        return;
    for (const MapLayerPtr &l : m_layers)
        if (l->group == from)
            l->group = to.trimmed();
    Q_EMIT layersChanged();
}

void MapDocument::moveIntoGroup(int index, const QString &group)
{
    const QList<int> members = groupMembers(group);
    if (index < 0 || index >= m_layers.size() || members.isEmpty() || members.contains(index))
        return;
    MapLayerPtr l = m_layers.takeAt(index);
    const int first = groupMembers(group).value(0, 0);
    l->group = group;
    l->groupVisible = isGroupVisible(group);
    m_layers.insert(first, l);
    Q_EMIT layersChanged();
    Q_EMIT appearanceChanged();
}

void MapDocument::moveGroup(const QString &group, int to)
{
    const QList<int> members = groupMembers(group);
    if (members.isEmpty())
        return;
    if (to > members.first() && to <= members.last() + 1)
        return; // inside itself
    QList<MapLayerPtr> block;
    for (int k = members.size() - 1; k >= 0; --k)
        block.prepend(m_layers.takeAt(members[k]));
    if (to > members.last())
        to -= block.size();
    to = std::clamp(to, 0, int(m_layers.size()));
    // Never split another group: snap to that group's edge.
    if (to > 0 && to < m_layers.size() && !m_layers[to]->group.isEmpty() && m_layers[to]->group == m_layers[to - 1]->group)
        to = groupMembers(m_layers[to]->group).first();
    for (int k = 0; k < block.size(); ++k)
        m_layers.insert(to + k, block[k]);
    Q_EMIT layersChanged();
    Q_EMIT appearanceChanged();
}

void MapDocument::setVisible(int index, bool visible)
{
    if (index < 0 || index >= m_layers.size() || m_layers[index]->visible == visible)
        return;
    m_layers[index]->visible = visible;
    Q_EMIT appearanceChanged();
}

void MapDocument::clear()
{
    if (m_layers.isEmpty())
        return;
    m_layers.clear();
    Q_EMIT layersChanged();
}

int MapDocument::totalSelected() const
{
    int n = 0;
    for (const MapLayerPtr &l : m_layers)
        n += l->selectedCount();
    return n;
}

QRectF MapDocument::fullExtent() const
{
    // Basemaps cover the world; "full extent" means the data layers (as in Pro).
    QRectF r;
    bool has = false;
    for (const MapLayerPtr &l : m_layers) {
        if (!l->basemapId.isEmpty() || (l->extent.isNull() && l->extent.topLeft().isNull()))
            continue;
        const QRectF &e = l->extent;
        r = has ? QRectF(QPointF(std::min(r.left(), e.left()), std::min(r.top(), e.top())),
                         QPointF(std::max(r.right(), e.right()), std::max(r.bottom(), e.bottom())))
                : e;
        has = true;
    }
    return r;
}

} // namespace cartova
