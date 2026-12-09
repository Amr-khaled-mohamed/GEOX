#pragma once

#include "data/VectorLayer.h"

#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QVector>
#include <QHash>
#include <QVariantMap>
#include <functional>
#include <map>
#include <memory>

class QUndoStack;

namespace cartova {

class MapDocument;
class PgConnection;

// Edit session over working-copy layers (ADR-0003). Every edit is a QUndoCommand on the
// shared undo stack, applied in memory; Save Edits writes all pending changes of each edited
// layer in one OGR transaction (all-or-nothing); Discard undoes them.
class EditSession : public QObject {
    Q_OBJECT
public:
    EditSession(MapDocument *doc, QUndoStack *undo, QObject *parent = nullptr);

    // Working copies live in <dir>/<name>_edits.gpkg (dir = project folder, or Documents/Cartova).
    void setWorkspace(const QString &dir, const QString &name);
    QString workspacePath() const { return m_gpkg; }

    // Makes the layer at `index` editable: copies it into the working GeoPackage (unless it already
    // is a working copy) and swaps the map layer for the copy. Returns an error message or empty.
    QString enableEditing(int index);
    // Creates a new empty feature class in the working GeoPackage, in the map CRS, and adds it.
    QString createFeatureClass(const QString &name, VectorLayer::EditGeometry type);

    // Edits (each is one undoable operation)
    void addFeature(const std::shared_ptr<VectorLayer> &layer, const QVector<QPointF> &vertices,
                    VectorLayer::EditGeometry type);
    // A multipart line / polygon (sketch with Finish Part): one feature, one undo step.
    void addMultipartFeature(const std::shared_ptr<VectorLayer> &layer, const QVector<QVector<QPointF>> &parts,
                             VectorLayer::EditGeometry type);
    void deleteSelected();
    void moveSelected(const QPointF &delta);
    // Rotate (degrees, counter-clockwise) / scale the selection about its centre.
    void rotateSelected(double degrees);
    void scaleSelected(double factor);
    // Replace one feature's geometry (Edit Vertices, Reshape...).
    void replaceGeometry(const std::shared_ptr<VectorLayer> &layer, int index, const QVector<QVector<QPointF>> &parts,
                         const QVector<QPointF> &points, bool polygon, const QString &label);
    // Reshape (Pro): a sketch line that leaves and re-enters the selected line/polygon replaces the
    // boundary section between the two crossing points.
    QString reshapeSelected(const QVector<QPointF> &sketch);
    // Merge the selected features of one editable layer into the first one (others deleted).
    QString mergeSelected();
    // Split selected (or, if none, all crossing) lines/polygons of editable layers with a cutting line.
    // `snapTol` (map units): cutting-line ends that stop on a boundary (snapped to an edge or a
    // vertex) are extended by this much so the line really crosses it, as in Pro.
    QString splitWith(const QVector<QPointF> &cutter, double snapTol = 0);
    // Repair Geometry: removes duplicate vertices and fixes invalid geometries (GEOS MakeValid) of the
    // selected features (or all features) of editable layers, as one undoable operation.
    QString repairGeometry(int *repaired = nullptr);
    // QC ▸ Fix (topology fixes, 0.19.0). Ordinary undoable edits: nothing is written before Save.
    // Subtract: removes the area `wkt` (map coordinates) from feature `index` of `layer`.
    QString subtractFromFeature(const std::shared_ptr<VectorLayer> &layer, int index, const QString &wkt, const QString &label);
    // Create Feature: adds the polygon `wkt` (map coordinates, e.g. a gap) to `layer` as a new feature.
    QString createFeatureFromWkt(const std::shared_ptr<VectorLayer> &layer, const QString &wkt, const QString &label);
    // Extend / Trim / Snap the line end at `pointWkt` (a dangle, map coordinates) of feature `index`, to the
    // lines and polygon boundaries within `maxDistance` (map units), as Pro's topology fixes. Targets: `layer`
    // and every other visible line or polygon layer on the map.
    enum class EndFix { Extend, Trim, Snap };
    QString fixLineEnd(const std::shared_ptr<VectorLayer> &layer, int index, const QString &pointWkt, EndFix how,
                       double maxDistance, const QString &label);
    // Merge (overlap): keeps the area `wkt` in feature `index` and removes it from every other polygon of
    // `layer` that covers part of it, in one undoable edit. Refused when that would remove a whole polygon.
    QString keepOverlapIn(const std::shared_ptr<VectorLayer> &layer, int index, const QString &wkt, const QString &label);
    // Merge To Largest: adds the area `wkt` (e.g. a gap) to the largest polygon of `layer` that touches it.
    QString mergeIntoLargestNeighbour(const std::shared_ptr<VectorLayer> &layer, const QString &wkt, const QString &label);
    // The live line features of `layer` with an end at `pointWkt` (within `tol`), e.g. the two lines of a pseudo node.
    QVector<int> lineEndsAt(const std::shared_ptr<VectorLayer> &layer, const QString &pointWkt, double tol) const;

    // --- Pro "Modify Features" gallery tools (see docs/ui/edit-tools.md) ---------------------
    QString moveSelectedTo(const QPointF &target);                 // Move To: selection centre -> point
    QString transformSelected(double dx, double dy, double rotationDeg, double scale); // Transform (similarity)
    QString generalizeSelected(double tolerance);                  // Generalize (Douglas-Peucker, topology-safe)
    QString explodeSelected();                                     // Explode multipart -> single parts
    QString divideSelected(int parts);                             // Divide lines into equal parts
    QString planarizeSelected();                                   // Planarize / Line Intersection
    QString copyParallelSelected(double distance, bool bothSides); // Copy Parallel (new features)
    QString offsetSelected(double distance);                       // Offset (in place; + left, - right)
    QString bufferSelected(double distance, const std::shared_ptr<VectorLayer> &target);
    QString arraySelected(int rows, int cols, double dx, double dy);

    // Copy / Paste features (Pro: Ctrl+C / Ctrl+V on the map). Copy takes the selected features of
    // any layer (geometry + attribute values); paste adds them to `target` as one undo step, keeping
    // the values of fields with the same name. Returns the number copied / an error message.
    struct ClipFeature {
        QVector<QVector<QPointF>> parts;
        QVector<QPointF> points;
        VectorLayer::EditGeometry type;
        QVariantMap attributes;
        QString layerName; // the layer it was copied from
    };
    int copySelected();
    bool hasCopiedFeatures() const { return !m_clipboard.isEmpty(); }
    int copiedCount() const { return int(m_clipboard.size()); }
    VectorLayer::GeometryKind copiedKind() const { return m_clipKind; }
    // `templateValues`: the feature template's values (subtype, defaults, domain value). With
    // `templateWins` they replace copied values (Paste Special); otherwise they fill only fields the
    // copy has no value for. `keepCopied` false pastes the geometry with the template values only.
    QString pasteFeatures(const std::shared_ptr<VectorLayer> &target, const QVariantMap &templateValues = {},
                          bool templateWins = false, bool keepCopied = true);
    // The selected features (any layer) as ClipFeatures, without touching the clipboard.
    QVector<ClipFeature> selectedAsFeatures(VectorLayer::GeometryKind *kind) const;
    // Adds features (map coordinates) to `target` as one undo step, like Paste (Map ▸ Templates).
    QString addFeatures(const std::shared_ptr<VectorLayer> &target, const QVector<ClipFeature> &features,
                        VectorLayer::GeometryKind kind, const QVariantMap &templateValues, bool templateWins,
                        bool keepCopied, const QString &label);
    QString mirrorSelected(const QPointF &a, const QPointF &b);    // Mirror across a line
    QString constructPolygonsFromSelected(const std::shared_ptr<VectorLayer> &target);
    QString replaceGeometryOfSelected(const QVector<QPointF> &sketch);
    QString continueSelected(const QVector<QPointF> &sketch);      // Continue Feature (extend a line)
    QString clipSelected(const QVector<QPointF> &polygon, bool discardInside);

    // --- Clip (Pro: Modify Features > Clip) -----------------------------------------------
    // Input features = the selected features (any layer); the clip area is their union buffered
    // by `buffer` map units (lines/points need a buffer > 0). Target features = line/polygon
    // features of visible layers that touch the clip area (Contain: that lie in its extent), never
    // the input features themselves.
    //   Discard  - delete the part of each target inside the clip area (the remainder stays)
    //   Preserve - keep only the part inside the clip area
    //   Contain  - keep the part inside, and delete targets that are completely outside
    //   Split    - keep both: the inside part becomes a new feature with the same attributes
    enum class ClipMethod { Discard, Preserve, Contain, Split };
    struct FeatureRef {
        std::shared_ptr<VectorLayer> layer;
        int index = -1;
    };
    // Clip area rings (map units) for the current selection, or empty + error.
    // `inputs` empty = the selected features (Clip all editable features).
    QVector<QVector<QPointF>> clipArea(double buffer, QString *error, const QVector<FeatureRef> &inputs = {}) const;
    QVector<FeatureRef> clipCandidates(double buffer, ClipMethod method, const QVector<FeatureRef> &inputs = {}) const;
    QString clipFeatures(double buffer, ClipMethod method, const QVector<FeatureRef> &targets, const QVector<FeatureRef> &inputs = {});
    // Attribute values of a feature for a copy (system fields left out): stored + pending edits.
    QVariantMap copyableAttributes(const std::shared_ptr<VectorLayer> &layer, int index) const;
    QString extendTrimSelectedTo(const QPointF &near);             // Extend or Trim to the line under `near`
    QString addGeodetic(const std::shared_ptr<VectorLayer> &layer, const QPointF &a, const QPointF &b); // Construct Geodetic
    QVector<std::pair<std::shared_ptr<VectorLayer>, int>> editableSelection() const;

    // Attributes pane: write field values of one feature (field name -> value; empty = NULL).
    QString setAttributes(VectorLayer *layer, qint64 fid, const QVariantMap &values);
    // Undoable attribute edit, written on Save in the same transaction as the geometry edits.
    QString editAttributes(const std::shared_ptr<VectorLayer> &layer, qint64 fid, const QVariantMap &values);
    // Several rows in one undo step (table edits, paste, find & replace, calculate).
    QString editAttributesMany(const std::shared_ptr<VectorLayer> &layer, const QHash<qint64, QVariantMap> &rows,
                               const QString &label);
    bool hasEdits() const;
    // After a live refresh of an Enterprise layer: re-read the revisions we now hold.
    void refreshRevisions(const VectorLayer *layer)
    {
        QString err;
        if (isEnterprise(layer) && layer->isEditable())
            m_baseRev[layer] = readRevisions(layer, &err);
    }
    // Esri enterprise layers edited in place: the conflict baseline is what the database holds
    // now. Call it right BEFORE re-reading the layer's features, so what is drawn is never older
    // than the baseline (an edit by another user in between is then reported as a conflict,
    // never silently overwritten).
    bool isEsriEditing(const VectorLayer *layer) const { return m_esri.count(layer) > 0; }
    void refreshEsriBaseline(const VectorLayer *layer);
    // The same in two halves, for a refresh off the UI thread: `reader` (any thread) reads the
    // baseline with its own connection; `setEsriBaseline` (UI thread) installs it together with
    // the re-read features. An empty reader = the layer is not edited in place.
    struct EsriBaseline {
        QHash<qint64, QString> md5, attrMd5;
        bool ok = false;
    };
    std::function<EsriBaseline()> esriBaselineReader(const VectorLayer *layer) const;
    void setEsriBaseline(const VectorLayer *layer, const EsriBaseline &b);
    // Any thread: a short token that changes whenever the table behind a PG: source of an Esri
    // geodatabase is edited (DEFAULT's state and the table's write counters). Empty when it is not
    // an Esri geodatabase table or the database cannot be reached. Read-only.
    static QString esriChangeToken(const QString &source);
    QString save();    // returns an error message or empty
    void discard();
    // Save also writes File Geodatabase edits into the original .gdb (Pro behaviour), after a
    // verified backup of that geodatabase (once per geodatabase per session). Default on.
    void setWriteToSource(bool on) { m_writeToSource = on; }
    bool writeToSource() const { return m_writeToSource; }
    const QStringList &lastSaveLog() const { return m_saveLog; }

Q_SIGNALS:
    void editsChanged();
    void message(const QString &text);

private:
    QString layerWriteError(VectorLayer *layer);
    QString writeBackToSource();
    bool m_writeToSource = true;
    QHash<QString, QString> m_sourceBackups; // gdb path -> verified backup made this session
    QStringList m_saveLog;
    // Enterprise (PostGIS) layers are edited in place; cartova_rev per fid as last read, for the
    // optimistic concurrency check on Save (ADR-0004 E3).
    static bool isEnterprise(const VectorLayer *layer);
    QHash<qint64, int> readRevisions(const VectorLayer *layer, QString *error) const;
    std::map<const VectorLayer *, QHash<qint64, int>> m_baseRev;

    // Esri enterprise geodatabase layers, edited in place with the SQL methods Esri supports:
    // ObjectIDs from sde.next_rowid, GlobalIDs from sde.next_globalid, versioned classes through
    // their versioned view (<table>_evw, DEFAULT version). Conflicts: geometry checksum per ObjectID.
    struct EsriTarget {
        QString owner, table;   // registered feature class
        QString target;         // owner.table, or owner.table_evw when versioned
        QString oidCol, geomCol, globalIdCol;
        int srid = 0;
        bool versioned = false;
        QStringList trackingCols; // Esri editor tracking columns present (created_user, ... )
        QHash<qint64, QString> md5;     // geometry checksum per ObjectID, as last read
        QHash<qint64, QString> attrMd5; // attribute checksum per ObjectID (tracking columns excluded)
        QString attrExpr;               // SQL expression of that checksum
    };
    std::map<const VectorLayer *, EsriTarget> m_esri;
    // Reads the checksums of all rows, or only of `oids` (then the others keep their baseline).
    static void readEsriBaseline(PgConnection &c, EsriTarget &t, const QList<qint64> *oids = nullptr);
    QString enableEsriEditing(VectorLayer *layer);
    QString writeEsri(VectorLayer *layer);
    void transformSelected(const std::function<QPointF(const QPointF &)> &f, const QString &label);
    QRectF selectionBounds() const;

    MapDocument *m_doc;
    QUndoStack *m_undo;
    QString m_gpkg;
    QVector<ClipFeature> m_clipboard;
    VectorLayer::GeometryKind m_clipKind = VectorLayer::GeometryKind::None;
};

} // namespace cartova
