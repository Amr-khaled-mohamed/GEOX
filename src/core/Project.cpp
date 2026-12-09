#include "core/Project.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QFile>

namespace cartova {

namespace {
// Paths inside the project folder are stored relative, so a copied project folder still works.
QString relativeTo(const QString &projectFile, const QString &path)
{
    if (path.isEmpty())
        return {};
    const QDir dir = QFileInfo(projectFile).absoluteDir();
    const QString rel = dir.relativeFilePath(path);
    return rel.startsWith(QLatin1String("..")) ? QDir::cleanPath(path) : rel;
}
QString absoluteFrom(const QString &projectFile, const QString &stored)
{
    if (stored.isEmpty())
        return {};
    return QDir::cleanPath(QFileInfo(projectFile).absoluteDir().absoluteFilePath(stored));
}
} // namespace

Project::Project(QObject *parent) : QObject(parent)
{
    reset();
}

void Project::reset()
{
    m_name = tr("Untitled");
    m_filePath.clear();
    m_mapExtent = QRectF();
    m_layers = QJsonArray();
    m_mapCrs.clear();
    m_bookmarks = QJsonArray();
    m_shapeTemplates = QJsonArray();
    m_homeFolder.clear();
    m_defaultGdb.clear();
    m_folderConns.clear();
    m_dbConns.clear();
    m_hasConnList = true; // a new project starts with no extra connections (like Pro)
    m_otherMaps = QJsonObject();
    m_activeMap = QStringLiteral("Map");
    m_mapOrder = QStringList{m_activeMap};
    m_dirty = false;
    Q_EMIT changed();
    Q_EMIT loaded();
}

void Project::setMapExtent(const QRectF &extent)
{
    if (extent == m_mapExtent)
        return;
    m_mapExtent = extent;
    setDirty(true);
}

void Project::setLayers(const QJsonArray &layers)
{
    if (layers == m_layers)
        return;
    m_layers = layers;
    setDirty(true);
}

void Project::setDirty(bool dirty)
{
    if (dirty == m_dirty)
        return;
    m_dirty = dirty;
    Q_EMIT changed();
}

QJsonObject Project::activeEntry() const
{
    QJsonObject extent{{"xmin", m_mapExtent.left()},
                       {"ymin", m_mapExtent.top()},
                       {"xmax", m_mapExtent.right()},
                       {"ymax", m_mapExtent.bottom()}};
    return QJsonObject{{"crs", m_mapCrs}, {"extent", extent}, {"layers", m_layers}, {"bookmarks", m_bookmarks}};
}

void Project::loadEntry(const QJsonObject &map)
{
    const QJsonObject extent = map.value("extent").toObject();
    m_layers = map.value("layers").toArray();
    m_mapCrs = map.value("crs").toString();
    m_bookmarks = map.value("bookmarks").toArray();
    m_mapExtent = QRectF();
    if (!extent.isEmpty())
        m_mapExtent = QRectF(QPointF(extent.value("xmin").toDouble(), extent.value("ymin").toDouble()),
                             QPointF(extent.value("xmax").toDouble(), extent.value("ymax").toDouble()))
                          .normalized();
}

void Project::switchMap(const QString &name)
{
    if (name == m_activeMap || !m_otherMaps.contains(name))
        return;
    m_otherMaps.insert(m_activeMap, activeEntry());
    loadEntry(m_otherMaps.value(name).toObject());
    m_otherMaps.remove(name);
    m_activeMap = name;
    setDirty(true);
}

void Project::addMap(const QString &name)
{
    if (name.isEmpty() || m_mapOrder.contains(name))
        return;
    m_otherMaps.insert(m_activeMap, activeEntry());
    loadEntry(QJsonObject());
    m_activeMap = name;
    m_mapOrder << name;
    setDirty(true);
}

bool Project::renameMap(const QString &from, const QString &to)
{
    if (to.trimmed().isEmpty() || m_mapOrder.contains(to) || !m_mapOrder.contains(from))
        return false;
    m_mapOrder[m_mapOrder.indexOf(from)] = to;
    if (from == m_activeMap)
        m_activeMap = to;
    else {
        m_otherMaps.insert(to, m_otherMaps.value(from));
        m_otherMaps.remove(from);
    }
    setDirty(true);
    return true;
}

bool Project::removeMap(const QString &name)
{
    if (name == m_activeMap || !m_otherMaps.contains(name))
        return false;
    m_otherMaps.remove(name);
    m_mapOrder.removeAll(name);
    setDirty(true);
    return true;
}

QString Project::uniqueMapName() const
{
    for (int i = 1;; ++i)
        if (const QString n = QStringLiteral("Map%1").arg(i); !m_mapOrder.contains(n))
            return n;
}

QString Project::save(const QString &filePath)
{
    QJsonObject maps = m_otherMaps;
    maps.insert(m_activeMap, activeEntry());
    QJsonObject root{{"format", "geox-project"},
                     {"formatVersion", kFormatVersion},
                     {"appVersion", CARTOVA_VERSION},
                     {"homeFolder", relativeTo(filePath, m_homeFolder)},
                     {"defaultGeodatabase", relativeTo(filePath, m_defaultGdb)},
                     {"folderConnections", QJsonArray::fromStringList(m_folderConns)},
                     {"databaseConnections", QJsonArray::fromStringList(m_dbConns)},
                     {"maps", maps},
                     {"activeMap", m_activeMap},
                     {"mapOrder", QJsonArray::fromStringList(m_mapOrder)},
                     {"shapeTemplates", m_shapeTemplates}};

    // QSaveFile writes to a temp file and renames on commit: no half-written project files.
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly))
        return tr("Cannot write %1: %2").arg(filePath, file.errorString());
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit())
        return tr("Cannot save %1: %2").arg(filePath, file.errorString());

    m_filePath = filePath;
    m_name = QFileInfo(filePath).completeBaseName();
    m_dirty = false;
    Q_EMIT changed();
    return {};
}

QString Project::load(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return tr("Cannot open %1: %2").arg(filePath, file.errorString());

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError)
        return tr("%1 is not a valid project file: %2").arg(filePath, err.errorString());

    const QJsonObject root = doc.object();
    if (root.value("format").toString() != QLatin1String("geox-project") &&
        root.value("format").toString() != QLatin1String("cartova-project")) // projects saved before the rename
        return tr("%1 is not a GEOX project.").arg(filePath);
    const int version = root.value("formatVersion").toInt();
    if (version > kFormatVersion)
        return tr("%1 was saved by a newer GEOX (format %2).").arg(filePath).arg(version);

    // Maps: the active one is loaded, the others kept until opened (projects before 0.16.2 have "Map").
    m_otherMaps = root.value("maps").toObject();
    m_mapOrder.clear();
    for (const QJsonValue &v : root.value("mapOrder").toArray())
        if (m_otherMaps.contains(v.toString()) && !m_mapOrder.contains(v.toString()))
            m_mapOrder << v.toString();
    for (auto it = m_otherMaps.constBegin(); it != m_otherMaps.constEnd(); ++it)
        if (!m_mapOrder.contains(it.key()))
            m_mapOrder << it.key();
    m_activeMap = root.value("activeMap").toString();
    if (!m_otherMaps.contains(m_activeMap))
        m_activeMap = m_otherMaps.contains(QStringLiteral("Map")) || m_mapOrder.isEmpty() ? QStringLiteral("Map") : m_mapOrder.first();
    if (m_mapOrder.isEmpty())
        m_mapOrder << m_activeMap;
    loadEntry(m_otherMaps.value(m_activeMap).toObject());
    m_otherMaps.remove(m_activeMap);
    const QRectF rect = m_mapExtent;

    m_hasConnList = root.contains("folderConnections") || root.contains("databaseConnections");
    m_folderConns.clear();
    m_dbConns.clear();
    for (const QJsonValue &v : root.value("folderConnections").toArray())
        m_folderConns << v.toString();
    for (const QJsonValue &v : root.value("databaseConnections").toArray())
        m_dbConns << v.toString();
    m_shapeTemplates = root.value("shapeTemplates").toArray();
    m_homeFolder = absoluteFrom(filePath, root.value("homeFolder").toString());
    m_defaultGdb = absoluteFrom(filePath, root.value("defaultGeodatabase").toString());
    if (m_homeFolder.isEmpty())
        m_homeFolder = QFileInfo(filePath).absolutePath();
    m_filePath = filePath;
    m_name = QFileInfo(filePath).completeBaseName();
    m_mapExtent = rect;
    m_dirty = false;
    Q_EMIT changed();
    Q_EMIT loaded();
    return {};
}

} // namespace cartova
