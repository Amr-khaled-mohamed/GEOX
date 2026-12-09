#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QRectF>
#include <QString>
#include <QStringList>

namespace cartova {

// A Cartova project file (*.cartova, JSON). Holds project-level state only;
// GIS data stays in its sources (PostGIS / imported versions), never inside the file.
class Project : public QObject {
    Q_OBJECT
public:
    static constexpr int kFormatVersion = 1;

    explicit Project(QObject *parent = nullptr);

    QString name() const { return m_name; }
    QString filePath() const { return m_filePath; }
    bool isDirty() const { return m_dirty; }
    bool hasFile() const { return !m_filePath.isEmpty(); }

    QRectF mapExtent() const { return m_mapExtent; }
    void setMapExtent(const QRectF &extent);

    // Layer references of the map (source, sub-layer, kind, visibility) — never the data itself.
    QJsonArray layers() const { return m_layers; }
    void setLayers(const QJsonArray &layers);
    void markDirty() { setDirty(true); }

    QJsonArray bookmarks() const { return m_bookmarks; }
    void setBookmarks(const QJsonArray &b)
    {
        m_bookmarks = b;
        setDirty(true);
    }

    // Map ▸ Templates: shapes saved with the project, drawn again with one click (all maps).
    QJsonArray shapeTemplates() const { return m_shapeTemplates; }
    void setShapeTemplates(const QJsonArray &t)
    {
        m_shapeTemplates = t;
        setDirty(true);
    }

    QString mapCrs() const { return m_mapCrs; }
    void setMapCrs(const QString &id)
    {
        if (id == m_mapCrs)
            return;
        m_mapCrs = id;
        setDirty(true);
    }

    // Like an ArcGIS Pro project: a home folder and a default File Geodatabase (<name>.gdb),
    // created with the project. Stored relative to the project file when inside its folder.
    QString homeFolder() const { return m_homeFolder; }
    QString defaultGdb() const { return m_defaultGdb; }
    void setHome(const QString &folder, const QString &gdb)
    {
        m_homeFolder = folder;
        m_defaultGdb = gdb;
        setDirty(true);
    }

    // Connections that belong to this project (Pro: the project's Folders / Databases). A new
    // project has none besides its home folder and default geodatabase. `hasConnectionList` is
    // false for projects saved before 0.16.1 (they keep showing every saved connection).
    QStringList folderConnections() const { return m_folderConns; }
    QStringList databaseConnections() const { return m_dbConns; }
    bool hasConnectionList() const { return m_hasConnList; }
    void setConnections(const QStringList &folders, const QStringList &databases)
    {
        if (m_hasConnList && folders == m_folderConns && databases == m_dbConns)
            return;
        m_folderConns = folders;
        m_dbConns = databases;
        m_hasConnList = true;
        setDirty(true);
    }

    // Several maps (Pro: Insert > New Map). The active map's state is the one above (extent,
    // layers, CRS, bookmarks); the others are kept as saved entries until opened.
    QStringList mapNames() const { return m_mapOrder; }
    QString activeMap() const { return m_activeMap; }
    void switchMap(const QString &name);  // stores the active map, opens `name`
    void addMap(const QString &name);     // stores the active map, starts an empty one
    bool renameMap(const QString &from, const QString &to);
    bool removeMap(const QString &name);  // not the active map
    QString uniqueMapName() const;        // "Map1", "Map2", ...

    void reset();
    // Returns an empty string on success, otherwise a user-readable error.
    QString save(const QString &filePath);
    QString load(const QString &filePath);

Q_SIGNALS:
    void changed();      // name / path / dirty state changed
    void loaded();       // a project file was opened or a new project created

private:
    void setDirty(bool dirty);

    QString m_name;
    QString m_filePath;
    QRectF m_mapExtent;
    QJsonArray m_layers;
    QJsonArray m_bookmarks;
    QJsonArray m_shapeTemplates;
    QString m_mapCrs;
    QString m_homeFolder, m_defaultGdb;
    QStringList m_folderConns, m_dbConns;
    QJsonObject activeEntry() const;
    void loadEntry(const QJsonObject &map);
    QJsonObject m_otherMaps;            // name -> {crs, extent, layers, bookmarks}
    QString m_activeMap = QStringLiteral("Map");
    QStringList m_mapOrder{QStringLiteral("Map")};
    bool m_hasConnList = true;
    bool m_dirty = false;
};

} // namespace cartova
