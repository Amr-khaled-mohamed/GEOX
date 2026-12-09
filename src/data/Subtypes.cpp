#include "data/Subtypes.h"

#include "data/GdalEnv.h"

#include <QHash>
#include <QRegularExpression>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

namespace cartova {

namespace {
SubtypeInfo parseDefinition(const QString &xml)
{
    SubtypeInfo info;
    auto tag = [&xml](const char *name) {
        const auto m = QRegularExpression(QStringLiteral("<%1>([^<]*)</%1>").arg(QLatin1String(name))).match(xml);
        return m.hasMatch() ? m.captured(1).trimmed() : QString();
    };
    info.editorTracking = tag("EditorTrackingEnabled").compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
    info.creatorField = tag("CreatorFieldName");
    info.createdAtField = tag("CreatedAtFieldName");
    info.editorField = tag("EditorFieldName");
    info.editedAtField = tag("EditedAtFieldName");
    info.trackingUtc = tag("IsTimeInUTC").compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
    const QRegularExpressionMatch f =
        QRegularExpression(QStringLiteral("<SubtypeFieldName>([^<]+)</SubtypeFieldName>")).match(xml);
    if (!f.hasMatch())
        return info;
    info.field = f.captured(1).trimmed();
    const QRegularExpression sub(QStringLiteral("<Subtype[ >][\\s\\S]*?</Subtype>"));
    const QRegularExpression name(QStringLiteral("<SubtypeName>([^<]*)</SubtypeName>"));
    const QRegularExpression code(QStringLiteral("<SubtypeCode>(-?\\d+)</SubtypeCode>"));
    const QRegularExpression fieldInfo(QStringLiteral("<SubtypeFieldInfo[ >][\\s\\S]*?</SubtypeFieldInfo>"));
    const QRegularExpression fname(QStringLiteral("<FieldName>([^<]+)</FieldName>"));
    const QRegularExpression dname(QStringLiteral("<DomainName>([^<]*)</DomainName>"));
    const QRegularExpression dval(QStringLiteral("<DefaultValue[^>]*>([^<]*)</DefaultValue>"));
    for (auto it = sub.globalMatch(xml); it.hasNext();) {
        const QString block = it.next().captured(0);
        const auto n = name.match(block), c = code.match(block);
        if (!n.hasMatch() || !c.hasMatch())
            continue;
        const qint64 cd = c.captured(1).toLongLong();
        info.names.insert(cd, n.captured(1).trimmed());
        for (auto fi = fieldInfo.globalMatch(block); fi.hasNext();) {
            const QString fb = fi.next().captured(0);
            const auto fn = fname.match(fb);
            if (!fn.hasMatch())
                continue;
            const QString field = fn.captured(1).trimmed();
            if (const auto dn = dname.match(fb); dn.hasMatch() && !dn.captured(1).trimmed().isEmpty())
                info.domains[cd].insert(field, dn.captured(1).trimmed());
            if (const auto dv = dval.match(fb); dv.hasMatch())
                info.defaults[cd].insert(field, dv.captured(1));
        }
    }
    if (const auto d = QRegularExpression(QStringLiteral("<DefaultSubtypeCode>(-?\\d+)</DefaultSubtypeCode>")).match(xml);
        d.hasMatch())
        info.defaultCode = d.captured(1).toLongLong();
    return info;
}
} // namespace

QString SubtypeInfo::domainFor(qint64 code, const QString &fieldName) const
{
    const auto it = domains.constFind(code);
    if (it == domains.cend())
        return {};
    for (auto f = it->cbegin(); f != it->cend(); ++f)
        if (f.key().compare(fieldName, Qt::CaseInsensitive) == 0)
            return f.value();
    return {};
}

QVariantMap SubtypeInfo::defaultsFor(qint64 code) const
{
    QVariantMap out;
    const auto it = defaults.constFind(code);
    if (it != defaults.cend())
        for (auto f = it->cbegin(); f != it->cend(); ++f)
            out.insert(f.key(), f.value());
    return out;
}


static SubtypeInfo readSubtypesUncached(const QString &source, const QString &layerName);

SubtypeInfo readSubtypes(const QString &source, const QString &layerName)
{
    // Read once per feature class: the Create Features pane asks on every rebuild.
    static QHash<QString, SubtypeInfo> cache;
    const QString key = source + QLatin1Char('|') + layerName;
    auto it = cache.constFind(key);
    if (it != cache.cend())
        return *it;
    const SubtypeInfo info = readSubtypesUncached(source, layerName);
    cache.insert(key, info);
    return info;
}

static SubtypeInfo readSubtypesUncached(const QString &source, const QString &layerName)
{
    if (source.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive)) {
        // Enterprise geodatabase: sde.gdb_items, matched on the physical table name.
        const int t = source.indexOf(QLatin1String(" tables="));
        if (t < 0)
            return {};
        QString table = source.mid(t + 8).section(QLatin1Char(' '), 0, 0).toLower();
        if (table.endsWith(QLatin1String("_evw")))
            table.chop(4);
        if (!QRegularExpression(QStringLiteral("^[a-z0-9_]+\\.[a-z0-9_]+$")).match(table).hasMatch())
            return {};
        GDALDatasetUniquePtr ds(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
        if (!ds)
            return {};
        const QByteArray sql = QStringLiteral("SELECT definition FROM sde.gdb_items WHERE lower(physicalname) = '%1' "
                                              "OR lower(physicalname) LIKE '%.%1'").arg(table).toUtf8();
        CPLPushErrorHandler(CPLQuietErrorHandler); // not a geodatabase: no sde schema
        OGRLayer *res = ds->ExecuteSQL(sql.constData(), nullptr, nullptr);
        CPLPopErrorHandler();
        SubtypeInfo info;
        if (res) {
            if (OGRFeatureUniquePtr f{res->GetNextFeature()})
                info = parseDefinition(QString::fromUtf8(f->GetFieldAsString(0)));
            ds->ReleaseResultSet(res);
        }
        return info;
    }
    if (!source.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        return {};
    // File Geodatabase: the GDB_Items system table (listed only with LIST_ALL_TABLES).
    const char *opts[] = {"LIST_ALL_TABLES=YES", nullptr};
    GDALDatasetUniquePtr ds(GDALDataset::Open(source.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, opts));
    OGRLayer *items = ds ? ds->GetLayerByName("GDB_Items") : nullptr;
    if (!items)
        return {};
    const int nameIdx = items->GetLayerDefn()->GetFieldIndex("Name");
    const int defIdx = items->GetLayerDefn()->GetFieldIndex("Definition");
    if (nameIdx < 0 || defIdx < 0)
        return {};
    for (auto &f : *items) {
        const QString name = QString::fromUtf8(f->GetFieldAsString(nameIdx));
        if (name.compare(layerName, Qt::CaseInsensitive) == 0 || name.endsWith(QLatin1Char('.') + layerName, Qt::CaseInsensitive))
            return parseDefinition(QString::fromUtf8(f->GetFieldAsString(defIdx)));
    }
    return {};
}

} // namespace cartova
