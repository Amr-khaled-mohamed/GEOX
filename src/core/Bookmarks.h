#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace cartova {

// A GEOX bookmark: a saved map view (extent in its own coordinate system, scale, rotation) that
// the map can return to. Bookmarks belong to a map of a project and are saved in the project file.
struct Bookmark {
    QString id;          // unique (UUID), stable across rename / update
    QString name;
    QString mapName = QStringLiteral("Map");
    QString projectName; // reference metadata
    QString crs;         // coordinate system of `extent` (EPSG:xxxx or WKT)
    QRectF extent;       // xmin, ymin, xmax, ymax in `crs`
    double scale = 0;    // map scale denominator when saved (0 = unknown)
    double rotation = 0; // map rotation in degrees (GEOX maps are north-up: 0)
    QDateTime created, modified;
    QString source = QStringLiteral("local"); // "local" or "imported"
    QJsonObject sourceInfo; // imported: original id, project, map, file, exporter version

    QJsonObject toJson() const;
    static Bookmark fromJson(const QJsonObject &o, QString *error = nullptr);
    bool isValid(QString *error = nullptr) const; // name, extent and coordinate system usable
};

// The bookmarks of the open project (all maps). Changes emit changed(); the main window saves them
// with the project (and writes the project file right away when it has one).
class BookmarkStore : public QObject {
    Q_OBJECT
public:
    explicit BookmarkStore(QObject *parent = nullptr) : QObject(parent) {}

    const QVector<Bookmark> &all() const { return m_items; }
    QVector<Bookmark> forMap(const QString &mapName) const;
    const Bookmark *find(const QString &id) const;
    bool nameExists(const QString &name, const QString &mapName, const QString &exceptId = {}) const;
    QString uniqueName(const QString &base, const QString &mapName) const; // "Name", "Name (2)", ...

    // Each returns an error message, empty on success.
    QString create(const QString &name, const QString &mapName, const QString &projectName, const QString &crs,
                   const QRectF &extent, double scale, double rotation, QString *newId = nullptr);
    QString rename(const QString &id, const QString &newName);
    QString update(const QString &id, const QString &crs, const QRectF &extent, double scale, double rotation);
    QString remove(const QString &id);
    void add(const Bookmark &b); // already validated (import)
    void replace(const QString &id, const Bookmark &b);

    // Project file: maps.<map>.bookmarks. Older Cartova bookmarks ({name, crs, xmin..}) are read too.
    void load(const QJsonArray &array, const QString &mapName, const QString &projectName);
    QJsonArray toJson() const;
    void clear();

Q_SIGNALS:
    void changed();

private:
    int indexOf(const QString &id) const;
    QVector<Bookmark> m_items;
};

// .geobookmarks exchange files (JSON, documented in docs/BOOKMARKS.md).
namespace bookmarkio {
constexpr const char *kFormat = "geox-bookmarks";
constexpr int kVersion = 1;

QString exportFile(const QString &path, const QVector<Bookmark> &items, const QString &appVersion);

struct ReadResult {
    QVector<Bookmark> items;  // valid records
    QStringList problems;     // records that were skipped and why
    QString error;            // the file cannot be used at all
    QString exportedWith;     // application version in the file
    QDateTime exportedAt;
};
ReadResult readFile(const QString &path);

enum class Conflict { KeepExisting, ImportRenamed, ReplaceExisting, Skip };
struct ImportItem {
    Bookmark bookmark;
    Conflict onConflict = Conflict::ImportRenamed;
};
struct ImportReport {
    int imported = 0, replaced = 0, renamed = 0, skipped = 0;
};
// Adds the items to `store` for `destMap`: new local ids, source = imported (original ids kept in
// sourceInfo). Existing bookmarks are never overwritten unless the item says ReplaceExisting.
ImportReport importInto(BookmarkStore &store, const QVector<ImportItem> &items, const QString &destMap,
                        const QString &destProject, const QString &fileName);
} // namespace bookmarkio

// The extent to show for a bookmark in a map with coordinate system `mapCrs` (transformed when the
// systems differ). Returns an empty rect and an error when the bookmark cannot be shown.
QRectF bookmarkTargetExtent(const Bookmark &b, const QString &mapCrs, QString *error);
// True when one of the layer extents (map coordinates) overlaps the bookmark's target extent.
bool extentCovered(const QVector<QRectF> &layerExtents, const QRectF &target);

} // namespace cartova
