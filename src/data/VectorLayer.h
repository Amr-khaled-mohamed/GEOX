#pragma once

#include "map/MapLayer.h"

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QPainterPath>
#include <QVariant>
#include <QVariantMap>
#include <QVector>
#include <functional>

namespace cartova {

// Read-only vector layer loaded through GDAL/OGR and reprojected to the map CRS.
// Holds geometry for drawing, hit-testing and selection; attributes stay in the source
// and are read on demand (AttributeSource). Sources are never written to (spec 0.2).
class VectorLayer : public MapLayer {
public:
    enum class GeometryKind { Point, Line, Polygon, Mixed, None };
    enum class SelectionMode { New, Add, Remove, Intersect };
    enum class Renderer { SingleSymbol, UniqueValues, GraduatedColors };

    struct LoadResult {
        std::shared_ptr<VectorLayer> layer;
        QString error;
    };
    using Progress = std::function<void(qint64 done, qint64 total)>;

    // Thread-safe: opens its own dataset handle. `layerName` empty => first layer.
    // Geometries are reprojected to `mapCrs` (an id like "EPSG:22992" or a WKT string).
    static LoadResult load(const QString &source, const QString &layerName, const QString &mapCrs,
                           const std::atomic_bool &cancel, const Progress &progress = {});

    ~VectorLayer() override;
    Kind kind() const override { return Kind::Vector; }
    void render(QPainter &painter, const RenderContext &ctx) override;
    QString details() const override;

    // --- Symbology --------------------------------------------------------
    struct Symbol {
        QColor fill;
        QColor outline;
        double outlineWidth = 1.0; // points
        double pointSize = 7.0;    // points (diameter)
        int fillAlpha = 255;       // polygon fill alpha 0..255 (Pro: 100% opaque by default)
        QJsonObject cim;           // an ArcGIS Pro (CIM) symbol: drawn as Pro does when set
    };
    struct SymbolClass {
        QString label;
        QVariant value;            // unique value, or upper bound for graduated classes
        QColor color;
        qint64 count = 0;
        bool visible = true;
        // Optional per-class overrides (imported Pro symbols): invalid / negative = the layer's.
        QColor outline;
        double outlineWidth = -1; // points
        int fillAlpha = -1;       // 0 = hollow polygon
        QJsonObject cim;          // the class's ArcGIS Pro (CIM) symbol, when set
    };
    GeometryKind geometryKind() const { return m_geomKind; }
    Symbol symbol() const { return m_symbol; }
    void setSymbol(const Symbol &s) { m_symbol = s; }
    Renderer renderer() const { return m_renderer; }
    QString rendererField() const { return m_rendererField; }
    const QVector<SymbolClass> &classes() const { return m_classes; }
    void setClassColor(int cls, const QColor &c) { if (cls >= 0 && cls < m_classes.size()) m_classes[cls].color = c; }
    void setClassVisible(int cls, bool v) { if (cls >= 0 && cls < m_classes.size()) m_classes[cls].visible = v; }
    void setClassStyle(int cls, const SymbolClass &style)
    {
        if (cls < 0 || cls >= m_classes.size())
            return;
        const qint64 n = m_classes[cls].count;
        const QVariant v = m_classes[cls].value;
        m_classes[cls] = style;
        m_classes[cls].count = n;
        m_classes[cls].value = v;
    }
    void setSingleSymbol() { m_renderer = Renderer::SingleSymbol; m_classes.clear(); m_rendererField.clear(); }
    // values: one per feature (index-aligned). Returns false when there are too many distinct values.
    bool setUniqueValues(const QString &field, const QVector<QVariant> &values, int maxClasses = 500);
    bool setGraduatedColors(const QString &field, const QVector<QVariant> &values, int classCount,
                            const QColor &from, const QColor &to);

    // --- Labeling (Pro: Label / Labeling Properties) ----------------------------
    struct LabelStyle {
        bool enabled = false;
        QString field;
        double size = 9;           // points
        QColor color = QColor(30, 30, 30);
        bool halo = true;          // white halo for legibility on imagery
        double minScale = 0;       // hide labels when zoomed out beyond 1:minScale (0 = always)
    };
    LabelStyle labelStyle() const { return m_label; }
    // `texts` index-aligned with features (read from the label field by the caller).
    void setLabels(const LabelStyle &style, const QVector<QString> &texts);
    void setLabelsEnabled(bool on) { m_label.enabled = on; }
    // Draws labels after all layers so they sit on top; skips labels that would overlap (`taken`).
    void renderLabels(QPainter &painter, const RenderContext &ctx, QVector<QRectF> &taken, double scaleDenominator) const;

    // --- Features, hit testing, selection -----------------------------------
    int featureCount() const { return m_features.size(); }
    qint64 fid(int i) const { return m_features[i].fid; }
    int indexOfFid(qint64 fid) const { return m_fidIndex.value(fid, -1); }
    QRectF featureExtent(int i) const;
    QVector<int> featuresIntersecting(const QRectF &rect) const;

    int selectedCount() const override { return m_selectedCount; }
    bool isSelected(int i) const { return m_selected[i] != 0; }
    QVector<int> selectedIndexes() const;
    QRectF selectionExtent() const;
    void select(const QVector<int> &indexes, SelectionMode mode);
    void selectAll();
    void clearSelection();
    void switchSelection();

    // --- Editing (working copies only; see ADR-0003) -------------------------
    enum class EditGeometry { Point, Multipoint, Line, Polygon };
    bool isEditable() const { return m_editable; }
    void setEditable(bool on) { m_editable = on; }
    // Adds a feature drawn in map coordinates; returns its index. fid < 0 until saved, but the
    // feature gets its ObjectID right away (objectId(): the last ObjectID + 1, like ArcGIS Pro),
    // and Save writes it with that ObjectID.
    int appendFeature(const QVector<QPointF> &vertices, EditGeometry type);
    qint64 objectId(int i) const { return m_features[i].isNew && m_features[i].oid > 0 ? m_features[i].oid : m_features[i].fid; }
    qint64 nextObjectId() const;
    // Where new ObjectIDs come from (Esri enterprise geodatabase: sde.next_rowid, reserved when the
    // feature is drawn, like Pro). Returns <= 0 when it cannot reserve one (then Save assigns it).
    void setObjectIdSource(std::function<qint64()> source) { m_oidSource = std::move(source); }
    bool hasObjectIdSource() const { return bool(m_oidSource); }
    // Values the geodatabase maintains itself, shown at once for new / reshaped features (Pro):
    // ObjectID, Shape_Length and Shape_Area (in the layer's own coordinate system and units).
    // Returns an invalid QVariant when `field` is not such a field or the stored value is current.
    QVariant computedValue(int i, const QString &field) const;
    // Length (lines; perimeter of polygons) and area (polygons) in the layer's coordinate system.
    bool shapeMetrics(int i, double *length, double *area) const;
    void setDeleted(int i, bool deleted);
    bool isDeleted(int i) const { return m_features[i].deleted; }
    bool isNew(int i) const { return m_features[i].isNew; }
    bool isGeometryDirty(int i) const { return m_features[i].geomDirty; }
    // Geometry of a feature in map coordinates: parts (rings / lines) or points.
    QVector<QVector<QPointF>> parts(int i) const;
    QVector<QPointF> points(int i) const;
    bool isPolygon(int i) const { return m_features[i].polygon; }
    void setGeometry(int i, const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points, bool polygon);
    void markSaved(int i, qint64 newFid);   // after Save Edits
    int liveFeatureCount() const;
    // Live refresh (Enterprise): take the features of a freshly loaded copy of this layer, keeping
    // symbology, labels and selection of features that still exist (matched by fid).
    void replaceFeaturesFrom(VectorLayer &fresh);
    // Attribute values for a new (unsaved) feature, from its feature template (e.g. the subtype code).
    void setNewAttributes(int i, const QVariantMap &values)
    {
        m_newAttrs.insert(i, values);
        classifyFeature(i);
    }
    QVariantMap newAttributes(int i) const { return m_newAttrs.value(i); }
    // Unsaved attribute edits (Attributes pane / table), written on Save in the edit transaction.
    QVariantMap pendingAttributes(int i) const { return m_newAttrs.value(i); }
    void setPendingAttribute(int i, const QString &field, const QVariant &value)
    {
        m_newAttrs[i].insert(field, value);
        if (field.compare(m_rendererField, Qt::CaseInsensitive) == 0)
            classifyFeature(i);
    }
    // Unique Values drawn by a label (e.g. subtype code 3 -> "Kerb"): value -> label used by the classes.
    void setClassValueLabels(const QHash<QString, QString> &labels) { m_valueLabels = labels; }
    // Puts feature i in the symbol class of its (pending / template) value of the renderer field.
    void classifyFeature(int i);
    // Symbology of another layer (symbol, renderer, classes, value labels, label style): the working
    // copy of an edited layer looks the same. Then `reclassify` puts each feature in its class.
    void copyStyleFrom(const VectorLayer &other);
    // Symbology saved in the project: symbol, renderer, classes (with Pro symbols), value labels,
    // label style, opacity. After applyStyleJson, call reclassify() with the renderer field values.
    QJsonObject styleJson() const;
    void applyStyleJson(const QJsonObject &o);
    void reclassify(const QVector<QVariant> &values); // index-aligned with features
    int classFor(const QVariant &value) const;        // -1 = no class
    // Adds an (empty) class for each label that has none yet, e.g. every subtype like Pro.
    void ensureClasses(const QStringList &labels);
    // Label of the symbol class feature i is drawn with ("" = the layer's single symbol).
    QString symbolClassLabel(int i) const
    {
        const int c = m_features.value(i).cls;
        return m_renderer != Renderer::SingleSymbol && c >= 0 && c < m_classes.size() ? m_classes[c].label : QString();
    }
    void clearPendingAttribute(int i, const QString &field)
    {
        m_newAttrs[i].remove(field);
        if (m_newAttrs[i].isEmpty())
            m_newAttrs.remove(i);
    }
    bool hasPendingAttributes(int i) const { return m_newAttrs.contains(i); }
    QList<int> featuresWithPendingAttributes() const { return m_newAttrs.keys(); }
    void clearPendingAttributes() { m_newAttrs.clear(); }

private:
    struct Feature {
        qint64 fid = -1;
        qint64 oid = -1;     // ObjectID given to a new feature (written with it on Save)
        QPainterPath path;   // lines and polygons
        QRectF bbox;
        int ptStart = -1;    // points in m_points
        int ptCount = 0;
        int cls = -1;        // symbol class (unique/graduated)
        bool polygon = false;
        bool deleted = false;   // hidden (edit delete / undone add)
        bool isNew = false;     // created in this edit session, not saved yet
        bool geomDirty = false; // geometry changed, not saved yet
    };
    void rebuildFeatureGeometry(Feature &f, const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points);

    QColor fillFor(const Feature &f) const;

    QVector<Feature> m_features;
    QVector<QPointF> m_points;
    QHash<qint64, int> m_fidIndex;
    QVector<char> m_selected;
    int m_selectedCount = 0;

    GeometryKind m_geomKind = GeometryKind::None;
    QString m_geomTypeName;
    qint64 m_skipped = 0;
    Symbol m_symbol;
    Renderer m_renderer = Renderer::SingleSymbol;
    QString m_rendererField;
    QVector<SymbolClass> m_classes;
    bool m_editable = false;
    LabelStyle m_label;
    QVector<QString> m_labelTexts;
    int m_featureCountForExtent = 0; // first edit on an empty layer sets the extent
    qint64 m_nextTempFid = -1;
    std::function<qint64()> m_oidSource;
    QString m_mapCrs, m_sourceSrsWkt; // for shape metrics in the layer's own coordinate system
    mutable void *m_toSource = nullptr; // OGRCoordinateTransformation map -> layer (lazy)
    mutable bool m_toSourceTried = false;
    QHash<int, QVariantMap> m_newAttrs;
    QHash<QString, QString> m_valueLabels;
    // Uniform grid spatial index over feature bounding boxes (built lazily, large layers only).
    void buildGrid() const;
    mutable bool m_gridDirty = true;
    mutable QVector<QVector<int>> m_grid;
    mutable QRectF m_gridRect;
    mutable int m_gridN = 0;
};

} // namespace cartova
