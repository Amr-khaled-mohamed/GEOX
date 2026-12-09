#pragma once

#include "edit/EditSession.h"

#include <QPointF>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPainter;
class QPushButton;
class QTabWidget;
class QTransform;
class QTreeWidget;

namespace cartova {

class MapDocument;

// Modify Features ▸ Clip, as in ArcGIS Pro:
//   (i) Make a selection.
//   [Input Features | Target Features]
//   Buffer Distance [ 0 ] [m]
//   When clipping features:  o Discard (Remainder)  o Preserve  o Contain  o Split
//   [ ] Clip all editable features                                    [Clip]
// With the Input Features tab open, the features selected on the map become the inputs (the clip
// area is their union, buffered); with the Target Features tab open, they become the targets (the
// features that are clipped). On the map the inputs are hatched orange and the targets green.
// "Clip all editable features" hides the tabs: the selection is the input and every visible
// editable feature it touches is a target.
class ClipToolPane : public QWidget {
    Q_OBJECT
public:
    ClipToolPane(MapDocument *doc, EditSession *edit, QWidget *parent = nullptr);

    void setUnitsPerMeter(double f) { m_unitsPerMeter = f; }
    void refresh();
    double bufferMapUnits() const;
    int method() const; // EditSession::ClipMethod
    bool clipAll() const;
    // Resolved against the current map layers (a layer may have been replaced by its editable copy).
    QVector<EditSession::FeatureRef> inputs() const;
    QVector<EditSession::FeatureRef> targets() const;
    QStringList targetLayerNames() const;
    void paintOverlay(QPainter &p, const QTransform &w2s) const;
    void reset(); // forget the picked features (when the tool opens)
    static QString key(const QString &layerName, qint64 fid, int index);

Q_SIGNALS:
    void clipRequested();
    void previewChanged();
    void featureMenuRequested(const QPoint &globalPos, const std::shared_ptr<cartova::VectorLayer> &layer, qint64 fid);

private:
    void captureSelection();
    void showTabSelection(int tab);
    QVector<EditSession::FeatureRef> resolve(const QStringList &keys) const;
    QStringList selectionKeys() const;
    void fillTree(QTreeWidget *tree, const QVector<EditSession::FeatureRef> &refs);

    MapDocument *m_doc;
    EditSession *m_edit;
    double m_unitsPerMeter = 1;
    QLabel *m_info;
    QTabWidget *m_tabs;
    QTreeWidget *m_input, *m_target;
    QDoubleSpinBox *m_buffer;
    QComboBox *m_unit;
    QButtonGroup *m_methods;
    QCheckBox *m_all;
    QPushButton *m_clip;
    QStringList m_inputKeys, m_targetKeys;
    QVector<QVector<QPointF>> m_area;
    bool m_selecting = false; // the pane itself is changing the map selection
};

} // namespace cartova
