#pragma once

#include <QRectF>
#include <QWidget>

class QComboBox;
class QLabel;
class QTreeWidget;

namespace cartova {

class MapDocument;

// Identify (Pro's pop-up): every feature under the click, grouped by layer, with its attributes.
// Choose which layers to identify from (top-most, visible, selectable, all).
class IdentifyPane : public QWidget {
    Q_OBJECT
public:
    explicit IdentifyPane(MapDocument *doc, QWidget *parent = nullptr);
    void identify(const QPointF &point, const QRectF &mapRect);

Q_SIGNALS:
    void zoomTo(const QRectF &extent);

private:
    MapDocument *m_doc;
    QComboBox *m_from;
    QLabel *m_summary;
    QTreeWidget *m_tree;
};

} // namespace cartova
