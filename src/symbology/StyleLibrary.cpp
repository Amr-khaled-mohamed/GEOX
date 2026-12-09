#include "symbology/StyleLibrary.h"

#include <QDir>
#include <QFontDatabase>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QSettings>

#include <sqlite3.h>
#include <zlib.h>

namespace cartova::styles {

namespace {
QByteArray inflate(const QByteArray &in)
{
    if (in.size() < 2 || static_cast<unsigned char>(in[0]) != 0x78)
        return in; // not zlib: plain JSON
    QByteArray out;
    out.resize(std::max<qsizetype>(in.size() * 8, 4096));
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK)
        return {};
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    zs.avail_in = uInt(in.size());
    int rc = Z_OK;
    while (rc == Z_OK) {
        if (zs.total_out >= uLong(out.size()))
            out.resize(out.size() * 2);
        zs.next_out = reinterpret_cast<Bytef *>(out.data() + zs.total_out);
        zs.avail_out = uInt(out.size() - zs.total_out);
        rc = ::inflate(&zs, Z_NO_FLUSH);
    }
    const uLong n = zs.total_out;
    inflateEnd(&zs);
    if (rc != Z_STREAM_END)
        return {};
    out.resize(qsizetype(n));
    return out;
}

QMutex g_mutex;
QHash<QString, QVector<StyleItem>> g_cache;
} // namespace

QString proSystemStyle()
{
    QStringList roots;
    const QSettings reg(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\ESRI\\ArcGISPro"), QSettings::NativeFormat);
    if (const QString dir = reg.value(QStringLiteral("InstallDir")).toString(); !dir.isEmpty())
        roots << dir;
    roots << QStringLiteral("C:/Program Files/ArcGIS/Pro");
    for (const QString &r : roots)
        for (const QString &rel : {QStringLiteral("Resources/Styles/Styles.stylx"), QStringLiteral("Resources/Style/ArcGIS 2D.stylx")})
            if (const QString p = QDir(r).filePath(rel); QFileInfo::exists(p))
                return QDir::cleanPath(p);
    return {};
}

int loadProFonts()
{
    static int loaded = -1;
    if (loaded >= 0)
        return loaded;
    loaded = 0;
    const QString style = proSystemStyle();
    if (style.isEmpty())
        return 0;
    QDir fonts(QFileInfo(style).absolutePath() + QStringLiteral("/../Fonts"));
    for (const QFileInfo &f : fonts.entryInfoList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files))
        if (QFontDatabase::addApplicationFont(f.absoluteFilePath()) >= 0)
            ++loaded;
    return loaded;
}

QStringList userStyles() { return QSettings().value(QStringLiteral("symbology/styles")).toStringList(); }

void addUserStyle(const QString &path)
{
    QStringList l = userStyles();
    const QString p = QDir::cleanPath(path);
    if (!l.contains(p, Qt::CaseInsensitive))
        l << p;
    QSettings().setValue(QStringLiteral("symbology/styles"), l);
}

void removeUserStyle(const QString &path)
{
    QStringList l = userStyles();
    l.removeAll(QDir::cleanPath(path));
    QSettings().setValue(QStringLiteral("symbology/styles"), l);
}

QString displayName(const QString &path)
{
    if (!path.isEmpty() && QDir::cleanPath(path).compare(proSystemStyle(), Qt::CaseInsensitive) == 0)
        return QStringLiteral("ArcGIS Pro");
    return QFileInfo(path).completeBaseName();
}

QVector<StyleItem> readStyle(const QString &path, QString *error)
{
    {
        QMutexLocker lock(&g_mutex);
        if (auto it = g_cache.constFind(path); it != g_cache.cend())
            return *it;
    }
    QVector<StyleItem> out;
    sqlite3 *db = nullptr;
    const QByteArray file = QDir::toNativeSeparators(path).toUtf8();
    if (!QFileInfo::exists(path) || sqlite3_open_v2(file.constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (error)
            *error = QObject::tr("Cannot open the style %1.").arg(QDir::toNativeSeparators(path));
        sqlite3_close(db);
        return out;
    }
    auto hasTable = [db](const char *name) {
        sqlite3_stmt *st = nullptr;
        sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", -1, &st, nullptr);
        sqlite3_bind_text(st, 1, name, -1, SQLITE_STATIC);
        const bool ok = sqlite3_step(st) == SQLITE_ROW;
        sqlite3_finalize(st);
        return ok;
    };
    const QString styleName = displayName(path);
    auto add = [&](const QString &name, const QString &category, const QString &key, const QByteArray &content) {
        QByteArray json = inflate(content);
        while (!json.isEmpty() && (json.back() == char(0) || json.back() == ' ' || json.back() == char(10)))
            json.chop(1); // Pro stores the JSON with a trailing NUL
        if (json.isEmpty() || json.at(0) != '{')
            return;
        // Cheap type test before parsing (most rows of Pro's style are colours).
        const int t = json.indexOf("\"type\":\"");
        const QByteArray type = t >= 0 ? json.mid(t + 8, 20) : QByteArray();
        if (!type.startsWith("CIMPointSymbol") && !type.startsWith("CIMLineSymbol") && !type.startsWith("CIMPolygonSymbol") &&
            !type.startsWith("CIMTextSymbol"))
            return;
        const QJsonDocument doc = QJsonDocument::fromJson(json);
        if (!doc.isObject())
            return;
        StyleItem item;
        item.name = name;
        item.category = category;
        item.style = styleName;
        item.key = key;
        item.kind = cim::kindOf(doc.object());
        item.json = doc.toJson(QJsonDocument::Compact);
        out.append(item);
    };
    sqlite3_stmt *st = nullptr;
    if (hasTable("ITEMS")) { // regular .stylx
        sqlite3_prepare_v2(db, "SELECT NAME, CATEGORY, KEY, CONTENT FROM ITEMS", -1, &st, nullptr);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            auto text = [st](int i) { return QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(st, i))); };
            const QByteArray content(static_cast<const char *>(sqlite3_column_blob(st, 3)), sqlite3_column_bytes(st, 3));
            add(text(0), text(1), text(2), content);
        }
    } else if (hasTable("DATA")) { // ArcGIS Pro's system style bundle: KEY = "Name_Category_Class"
        const int prc = sqlite3_prepare_v2(db, "SELECT KEY, CONTENT FROM DATA", -1, &st, nullptr);
        int rows = 0;
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            ++rows;
            const QString key = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(st, 0)));
            const QStringList parts = key.split(QLatin1Char('_'));
            if (parts.size() < 3)
                continue; // colours etc. (no class)
            const QString category = parts.at(parts.size() - 2);
            const QString name = parts.mid(0, parts.size() - 2).join(QLatin1Char('_'));
            const QByteArray content(static_cast<const char *>(sqlite3_column_blob(st, 1)), sqlite3_column_bytes(st, 1));
            add(name, category, key, content);
        }
        if (error && out.isEmpty())
            *error = QStringLiteral("prepare %1, rows %2, sqlite: %3").arg(prc).arg(rows).arg(QString::fromUtf8(sqlite3_errmsg(db)));
    } else if (error) {
        *error = QObject::tr("%1 is not an ArcGIS Pro style.").arg(QFileInfo(path).fileName());
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    QMutexLocker lock(&g_mutex);
    g_cache.insert(path, out);
    return out;
}

} // namespace cartova::styles
