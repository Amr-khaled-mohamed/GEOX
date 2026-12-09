#pragma once

#include "data/VectorLayer.h"

#include <QDialog>
#include <QVariantMap>

class QCheckBox;
class QTreeWidget;

namespace cartova {

class MapDocument;

// Paste Special (Pro): choose the target layer AND its feature template. A layer with subtypes or
// a Unique Values symbology (domain values) shows its templates with the symbols of Contents, as
// in Create Features. The template's values (subtype code, defaults, domain value) are given to
// the pasted features.
class PasteSpecialDialog : public QDialog {
    Q_OBJECT
public:
    PasteSpecialDialog(MapDocument *doc, VectorLayer::GeometryKind kind, int count, QWidget *parent = nullptr);
    std::shared_ptr<VectorLayer> layer() const;
    QVariantMap templateValues() const;
    bool keepAttributes() const;

private:
    QTreeWidget *m_tree;
    QCheckBox *m_keep;
    QList<std::shared_ptr<VectorLayer>> m_layers;
};

} // namespace cartova
