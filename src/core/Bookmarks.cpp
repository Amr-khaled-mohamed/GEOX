#include "core/Bookmarks.h"

#include "core/Crs.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <ogr_spatialref.h>

#include <cmath>

namespace cartova {

namespace {
QString tr(const char *s) { return QObject::tr(s); }
QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool finite(double v) { return std::isfinite(v); }
bool crsUsable(const QString &crs)
{
    if (crs.trimmed().isEmpty())
        return false;
    OGRSpatialReference s;
    return s.SetFromUserInput(crs.toUtf8().constData()) == OGRERR_NONE;
}
} // namespace

// ---------------------------------------------------------------------------
QJsonObject Bookmark::toJson() const
{
    QJsonObject o{{"id", id},
                  {"name", name},
                  {"map", mapName},
                  {"project", projectName},
                  {"spatialReference", crs},
                  {"extent", QJsonObject{{"xmin", extent.left()}, {"ymin", extent.top()}, {"xmax", extent.right()}, {"ymax", extent.bottom()}}},
                  {"scale", scale},
                  {"rotation", rotation},
                  {"created", created.toUTC().toString(Qt::ISODate)},
                  {"modified", modified.toUTC().toString(Qt::ISODate)},
                  {"source", source}};
    if (!sourceInfo.isEmpty())
        o.insert(QStringLiteral("sourceInfo"), sourceInfo);
    return o;
}

Bookmark Bookmark::fromJson(const QJsonObject &o, QString *error)
{
    Bookmark b;
    b.id = o.value("id").toString();
    b.name = o.value("name").toString().trimmed();
    b.mapName = o.value("map").toString(QStringLiteral("Map"));
    b.projectName = o.value("project").toString();
    b.crs = o.value("spatialReference").toString(o.value("crs").toString());
    const QJsonObject e = o.value("extent").toObject();
    const auto num = [](const QJsonValue &v, bool *ok) {
        *ok = v.isDouble();
        return v.toDouble();
    };
    bool ok1 = false, ok2 = false, ok3 = false, ok4 = false;
    double xmin, ymin, xmax, ymax;
    if (!e.isEmpty()) {
        xmin = num(e.value("xmin"), &ok1);
        ymin = num(e.value("ymin"), &ok2);
        xmax = num(e.value("xmax"), &ok3);
        ymax = num(e.value("ymax"), &ok4);
    } else { // older Cartova bookmarks: flat fields
        xmin = num(o.value("xmin"), &ok1);
        ymin = num(o.value("ymin"), &ok2);
        xmax = num(o.value("xmax"), &ok3);
        ymax = num(o.value("ymax"), &ok4);
    }
    if (!(ok1 && ok2 && ok3 && ok4)) {
        if (error)
            *error = tr("the extent is missing or not numeric");
        return b;
    }
    b.extent = QRectF(QPointF(xmin, ymin), QPointF(xmax, ymax));
    b.scale = o.value("scale").toDouble(0);
    b.rotation = o.value("rotation").toDouble(0);
    b.created = QDateTime::fromString(o.value("created").toString(), Qt::ISODate);
    b.modified = QDateTime::fromString(o.value("modified").toString(), Qt::ISODate);
    if (!b.created.isValid())
        b.created = QDateTime::currentDateTimeUtc();
    if (!b.modified.isValid())
        b.modified = b.created;
    b.source = o.value("source").toString(QStringLiteral("local"));
    b.sourceInfo = o.value("sourceInfo").toObject();
    if (error)
        error->clear();
    return b;
}

bool Bookmark::isValid(QString *error) const
{
    auto fail = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    if (name.trimmed().isEmpty())
        return fail(tr("the name is empty"));
    if (!finite(extent.left()) || !finite(extent.top()) || !finite(extent.right()) || !finite(extent.bottom()))
        return fail(tr("the extent has invalid numbers"));
    if (!(extent.right() > extent.left()) || !(extent.bottom() > extent.top()))
        return fail(tr("the extent is empty or reversed (xmin must be < xmax and ymin < ymax)"));
    if (!crsUsable(crs))
        return fail(tr("the coordinate system \"%1\" is not recognised").arg(crs.left(60)));
    if (!finite(scale) || scale < 0 || !finite(rotation))
        return fail(tr("the scale or rotation is invalid"));
    return true;
}

// ---------------------------------------------------------------------------
int BookmarkStore::indexOf(const QString &id) const
{
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items[i].id == id)
            return i;
    return -1;
}

QVector<Bookmark> BookmarkStore::forMap(const QString &mapName) const
{
    QVector<Bookmark> out;
    for (const Bookmark &b : m_items)
        if (b.mapName.compare(mapName, Qt::CaseInsensitive) == 0)
            out << b;
    return out;
}

const Bookmark *BookmarkStore::find(const QString &id) const
{
    const int i = indexOf(id);
    return i >= 0 ? &m_items[i] : nullptr;
}

bool BookmarkStore::nameExists(const QString &name, const QString &mapName, const QString &exceptId) const
{
    for (const Bookmark &b : m_items)
        if (b.id != exceptId && b.mapName.compare(mapName, Qt::CaseInsensitive) == 0 &&
            b.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

QString BookmarkStore::uniqueName(const QString &base, const QString &mapName) const
{
    const QString b = base.trimmed().isEmpty() ? tr("Bookmark") : base.trimmed();
    if (!nameExists(b, mapName))
        return b;
    for (int n = 2;; ++n) {
        const QString c = QStringLiteral("%1 (%2)").arg(b).arg(n);
        if (!nameExists(c, mapName))
            return c;
    }
}

QString BookmarkStore::create(const QString &name, const QString &mapName, const QString &projectName, const QString &crs,
                              const QRectF &extent, double scale, double rotation, QString *id)
{
    Bookmark b;
    b.id = newId();
    b.name = name.trimmed();
    b.mapName = mapName;
    b.projectName = projectName;
    b.crs = crs;
    b.extent = extent.normalized();
    b.scale = scale;
    b.rotation = rotation;
    b.created = b.modified = QDateTime::currentDateTimeUtc();
    QString err;
    if (!b.isValid(&err))
        return tr("The bookmark cannot be created: %1.").arg(err);
    if (nameExists(b.name, mapName))
        return tr("A bookmark named \"%1\" already exists in %2.").arg(b.name, mapName);
    m_items.append(b);
    if (id)
        *id = b.id;
    Q_EMIT changed();
    return {};
}

QString BookmarkStore::rename(const QString &id, const QString &newName)
{
    const int i = indexOf(id);
    if (i < 0)
        return tr("The bookmark no longer exists.");
    const QString n = newName.trimmed();
    if (n.isEmpty())
        return tr("A bookmark needs a name.");
    if (nameExists(n, m_items[i].mapName, id))
        return tr("A bookmark named \"%1\" already exists in %2.").arg(n, m_items[i].mapName);
    m_items[i].name = n;
    m_items[i].modified = QDateTime::currentDateTimeUtc();
    Q_EMIT changed();
    return {};
}

QString BookmarkStore::update(const QString &id, const QString &crs, const QRectF &extent, double scale, double rotation)
{
    const int i = indexOf(id);
    if (i < 0)
        return tr("The bookmark no longer exists.");
    Bookmark b = m_items[i];
    b.crs = crs;
    b.extent = extent.normalized();
    b.scale = scale;
    b.rotation = rotation;
    b.modified = QDateTime::currentDateTimeUtc();
    QString err;
    if (!b.isValid(&err))
        return tr("The bookmark cannot be updated: %1.").arg(err);
    m_items[i] = b;
    Q_EMIT changed();
    return {};
}

QString BookmarkStore::remove(const QString &id)
{
    const int i = indexOf(id);
    if (i < 0)
        return tr("The bookmark no longer exists.");
    m_items.removeAt(i);
    Q_EMIT changed();
    return {};
}

void BookmarkStore::add(const Bookmark &b)
{
    m_items.append(b);
    Q_EMIT changed();
}

void BookmarkStore::replace(const QString &id, const Bookmark &b)
{
    const int i = indexOf(id);
    if (i < 0)
        return;
    m_items[i] = b;
    Q_EMIT changed();
}

void BookmarkStore::load(const QJsonArray &array, const QString &mapName, const QString &projectName)
{
    m_items.clear();
    QSet<QString> ids;
    for (const QJsonValue &v : array) {
        QString err;
        Bookmark b = Bookmark::fromJson(v.toObject(), &err);
        if (!err.isEmpty())
            continue;
        if (b.id.isEmpty() || ids.contains(b.id))
            b.id = newId(); // older bookmarks had no id
        if (b.mapName.isEmpty())
            b.mapName = mapName;
        if (b.projectName.isEmpty())
            b.projectName = projectName;
        if (b.name.isEmpty())
            b.name = tr("Bookmark %1").arg(m_items.size() + 1);
        ids.insert(b.id);
        m_items.append(b);
    }
    Q_EMIT changed();
}

QJsonArray BookmarkStore::toJson() const
{
    QJsonArray a;
    for (const Bookmark &b : m_items)
        a.append(b.toJson());
    return a;
}

void BookmarkStore::clear()
{
    m_items.clear();
    Q_EMIT changed();
}

// ---------------------------------------------------------------------------
namespace bookmarkio {

QString exportFile(const QString &path, const QVector<Bookmark> &items, const QString &appVersion)
{
    if (items.isEmpty())
        return tr("Select at least one bookmark to export.");
    QJsonArray list;
    for (const Bookmark &b : items) {
        QJsonObject o = b.toJson();
        // Shareable: no machine-specific information (the source file path stays out).
        o.remove(QStringLiteral("sourceInfo"));
        if (!b.sourceInfo.isEmpty()) {
            QJsonObject si = b.sourceInfo;
            si.remove(QStringLiteral("file"));
            o.insert(QStringLiteral("sourceInfo"), si);
        }
        list.append(o);
    }
    const QJsonObject root{{"format", QLatin1String(kFormat)},
                           {"formatVersion", kVersion},
                           {"exportedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                           {"application", QStringLiteral("GEOX %1").arg(appVersion)},
                           {"count", int(items.size())},
                           {"bookmarks", list}};
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return tr("Cannot write %1: %2").arg(path, f.errorString());
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit())
        return tr("Cannot save %1: %2").arg(path, f.errorString());
    return {};
}

ReadResult readFile(const QString &path)
{
    ReadResult r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        r.error = tr("Cannot open %1: %2").arg(path, f.errorString());
        return r;
    }
    if (f.size() > 50 * 1024 * 1024) {
        r.error = tr("The file is too large to be a bookmarks file.");
        return r;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        r.error = tr("This is not a GEOX bookmarks file (the content is not valid JSON: %1).").arg(pe.errorString());
        return r;
    }
    const QJsonObject root = doc.object();
    if (root.value("format").toString() != QLatin1String(kFormat)) {
        r.error = tr("This is not a GEOX bookmarks file (format \"%1\").").arg(root.value("format").toString());
        return r;
    }
    const int version = root.value("formatVersion").toInt(-1);
    if (version < 1) {
        r.error = tr("The file has no valid format version.");
        return r;
    }
    if (version > kVersion) {
        r.error = tr("The file was made by a newer GEOX (bookmarks format %1). Update GEOX to import it.").arg(version);
        return r;
    }
    if (!root.value("bookmarks").isArray()) {
        r.error = tr("The file contains no bookmark list.");
        return r;
    }
    r.exportedWith = root.value("application").toString();
    r.exportedAt = QDateTime::fromString(root.value("exportedAt").toString(), Qt::ISODate);
    QSet<QString> ids;
    int n = 0;
    for (const QJsonValue &v : root.value("bookmarks").toArray()) {
        ++n;
        if (!v.isObject()) {
            r.problems << tr("Record %1: not a bookmark.").arg(n);
            continue;
        }
        QString err;
        Bookmark b = Bookmark::fromJson(v.toObject(), &err);
        const QString label = b.name.isEmpty() ? tr("Record %1").arg(n) : QStringLiteral("\"%1\"").arg(b.name);
        if (!err.isEmpty() || !b.isValid(&err)) {
            r.problems << tr("%1: %2.").arg(label, err);
            continue;
        }
        if (b.id.isEmpty() || ids.contains(b.id)) {
            if (!b.id.isEmpty())
                r.problems << tr("%1: duplicate id in the file; it gets a new id.").arg(label);
            b.id = newId();
        }
        ids.insert(b.id);
        r.items.append(b);
    }
    if (r.items.isEmpty() && r.error.isEmpty())
        r.error = r.problems.isEmpty() ? tr("The file contains no bookmarks.") : tr("No bookmark in the file is usable.");
    return r;
}

ImportReport importInto(BookmarkStore &store, const QVector<ImportItem> &items, const QString &destMap,
                        const QString &destProject, const QString &fileName)
{
    ImportReport rep;
    for (const ImportItem &it : items) {
        Bookmark b = it.bookmark;
        QJsonObject si = b.sourceInfo;
        si.insert(QStringLiteral("originalId"), b.id);
        si.insert(QStringLiteral("originalProject"), b.projectName);
        si.insert(QStringLiteral("originalMap"), b.mapName);
        si.insert(QStringLiteral("file"), QFileInfo(fileName).fileName());
        si.insert(QStringLiteral("importedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        b.sourceInfo = si;
        b.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        b.mapName = destMap;
        b.projectName = destProject;
        b.source = QStringLiteral("imported");
        // Existing bookmark with the same name in the destination map?
        QString existingId;
        for (const Bookmark &e : store.forMap(destMap))
            if (e.name.compare(b.name, Qt::CaseInsensitive) == 0)
                existingId = e.id;
        if (existingId.isEmpty()) {
            store.add(b);
            ++rep.imported;
            continue;
        }
        switch (it.onConflict) {
        case Conflict::KeepExisting:
        case Conflict::Skip:
            ++rep.skipped;
            break;
        case Conflict::ImportRenamed:
            b.name = store.uniqueName(b.name, destMap);
            store.add(b);
            ++rep.imported;
            ++rep.renamed;
            break;
        case Conflict::ReplaceExisting:
            b.id = existingId; // keep the local identity, take the imported view
            store.replace(existingId, b);
            ++rep.replaced;
            break;
        }
    }
    return rep;
}

} // namespace bookmarkio

QRectF bookmarkTargetExtent(const Bookmark &b, const QString &mapCrs, QString *error)
{
    QString err;
    if (!b.isValid(&err)) {
        if (error)
            *error = QObject::tr("\"%1\" cannot be shown: %2.").arg(b.name, err);
        return {};
    }
    if (mapCrs.isEmpty() || b.crs == mapCrs)
        return b.extent;
    crs::Transformer t(b.crs, mapCrs);
    const QRectF r = t.forward(b.extent);
    if (!r.isValid() || !std::isfinite(r.left()) || !std::isfinite(r.right()) || r.width() <= 0 || r.height() <= 0) {
        if (error)
            *error = QObject::tr("\"%1\" cannot be shown in this map's coordinate system (the transformation failed).").arg(b.name);
        return {};
    }
    return r;
}

bool extentCovered(const QVector<QRectF> &layerExtents, const QRectF &target)
{
    for (const QRectF &e : layerExtents)
        if (e.intersects(target) || (e.width() == 0 && e.height() == 0 && target.contains(e.topLeft())))
            return true;
    return false;
}

} // namespace cartova
