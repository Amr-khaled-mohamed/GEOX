#pragma once

#include <QString>
#include <QStringList>

namespace cartova::gdb {

// Save to Source (KNOWN_LIMITATIONS L6): writes the edits made in a GeoPackage working copy back
// into the original File Geodatabase feature class, like ArcGIS Pro saving into the .gdb.
//
// Features are matched by ObjectID (the working copy keeps the original ObjectIDs):
//   in both, values or shape differ  -> update   in the working copy only -> insert (same ObjectID)
//   in the original only            -> delete
// Only the data changes: fields, domains, subtypes, relationship classes and attribute rules of the
// class are kept as they are. Shape_Length / Shape_Area are recomputed by the geodatabase and
// GlobalIDs of existing features are kept. Attribute rules are NOT executed (no Arcade engine).
struct WriteBackPlan {
    int inserts = 0, updates = 0, deletes = 0;
    QStringList skippedFields; // working-copy fields that the original class does not have
    QString error;             // non-empty: the write-back cannot run
    bool hasChanges() const { return inserts + updates + deletes > 0; }
};

// Compares the working copy with the original (read-only, nothing is written).
WriteBackPlan planWriteBack(const QString &workingSource, const QString &workingLayer, const QString &gdbPath,
                            const QString &gdbLayer);

// Applies the plan inside one transaction (rolled back on any error), then re-reads the original
// and verifies it against the working copy feature by feature (ObjectIDs, values and shapes within
// the geodatabase's coordinate resolution). The caller makes the verified backup first.
// Returns false on failure; `log` says what was done.
bool writeBack(const QString &workingSource, const QString &workingLayer, const QString &gdbPath,
               const QString &gdbLayer, QStringList *log);

} // namespace cartova::gdb
