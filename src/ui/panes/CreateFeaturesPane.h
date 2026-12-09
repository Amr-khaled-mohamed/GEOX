#pragma once

#include "edit/Sketch.h"
#include "map/MapLayer.h"

#include <QIcon>
#include <QVariantMap>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QTabBar;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace cartova {

class MapDocument;
class VectorLayer;

// Create Features pane, laid out like ArcGIS Pro's:
//   [filter] [Search............] [options]
//   Templates | Favorites
//   ▾ Layer                       (bold, one group per feature layer, A→Z)
//       ▭ Template                (one per subtype, with the layer's symbol for it)
//   construction tools of the active template (Pro shows them under the template)
// Clicking a template activates it and starts its default construction tool.
class CreateFeaturesPane : public QWidget {
    Q_OBJECT
public:
    bool selectTemplate(const QString &name); // screenshots / tests
    // Tests: clicks the first template of `layer` (starts its default construction tool).
    bool activateFirstTemplate(const VectorLayer *layer);
    explicit CreateFeaturesPane(MapDocument *doc, QWidget *parent = nullptr);
    // Feature templates of a layer, like Pro: one per symbol class of a Unique Values layer (the
    // class's value, e.g. a domain code, plus the subtype defaults when it is the subtype field),
    // else one per subtype, else one for the layer. Icons are the symbols shown in Contents.
    struct FeatureTemplate {
        QString name;
        QVariantMap values;
        QIcon icon;
    };
    static QList<FeatureTemplate> templatesFor(const std::shared_ptr<VectorLayer> &layer);
    std::shared_ptr<VectorLayer> currentLayer() const;
    QVariantMap currentTemplateValues() const; // default attributes of the current template
    void setCurrentLayer(const std::shared_ptr<VectorLayer> &layer);

Q_SIGNALS:
    void startSketch(const std::shared_ptr<cartova::VectorLayer> &layer, cartova::Sketch::Tool tool);
    void createFeatureClassRequested();
    void editLayerRequested();

private:
    void rebuild();
    void showTools();
    void applyFilter();
    void showMenu(const QPoint &pos);
    QString favoriteKey(const QTreeWidgetItem *it) const;
    QString styleSignature() const;
    QString m_styleSignature;

    MapDocument *m_doc;
    QLineEdit *m_search;
    QTabBar *m_tabs;
    QTreeWidget *m_templates;
    QWidget *m_toolsBox;
    QLabel *m_toolsTitle;
    QHBoxLayout *m_toolsRow;
    QLabel *m_toolDetails = nullptr;
    QLabel *m_hint;
    bool m_editableOnly = false;
};

} // namespace cartova
