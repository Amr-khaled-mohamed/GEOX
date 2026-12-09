#include "gdb/GdbManager.h"
#include "data/Subtypes.h"

#include "data/GdalEnv.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QObject>
#include <QRegularExpression>

#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogr_spatialref.h>
#include <ogrsf_frmts.h>

namespace cartova::gdb {

namespace {
using QObject_ = QObject;
QString tr(const char *s) { return QObject::tr(s); }

GDALDatasetUniquePtr openUpdate(const QString &path, QString *err)
{
    if (isLocked(path)) {
        *err = tr("The geodatabase is being edited by another program (write lock). Close it there first.");
        return nullptr;
    }
    GDALDatasetUniquePtr ds(GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    if (!ds)
        *err = tr("Cannot open %1 for changes: %2").arg(path, gdal::lastErrorMessage());
    return ds;
}

bool validName(const QString &n)
{
    // File Geodatabase names: letter first, letters/digits/underscore, max 160.
    return QRegularExpression(QStringLiteral("^[A-Za-z][A-Za-z0-9_]{0,159}$")).match(n).hasMatch();
}

OGRFieldType fieldType(const QString &t, OGRFieldSubType *sub)
{
    *sub = OFSTNone;
    const QString l = t.toLower();
    if (l == QLatin1String("integer") || l == QLatin1String("long"))
        return OFTInteger;
    if (l == QLatin1String("short")) {
        *sub = OFSTInt16;
        return OFTInteger;
    }
    if (l == QLatin1String("integer64") || l == QLatin1String("biginteger"))
        return OFTInteger64;
    if (l == QLatin1String("real") || l == QLatin1String("double"))
        return OFTReal;
    if (l == QLatin1String("float")) {
        *sub = OFSTFloat32;
        return OFTReal;
    }
    if (l == QLatin1String("date") || l == QLatin1String("datetime"))
        return OFTDateTime;
    return OFTString;
}

void fillDefn(OGRFieldDefn &d, const FieldSpec &f)
{
    OGRFieldSubType sub;
    d.SetName(f.name.toUtf8().constData());
    d.SetType(fieldType(f.type, &sub));
    d.SetSubType(sub);
    if (f.width > 0)
        d.SetWidth(f.width);
    if (f.precision > 0)
        d.SetPrecision(f.precision);
    d.SetNullable(f.nullable);
    if (!f.defaultValue.isEmpty())
        d.SetDefault(f.defaultValue.toUtf8().constData());
    if (!f.domain.isEmpty())
        d.SetDomainName(f.domain.toUtf8().constData());
    if (!f.alias.isEmpty())
        d.SetAlternativeName(f.alias.toUtf8().constData());
}

OGRwkbGeometryType geomType(const QString &g)
{
    const QString l = g.toLower();
    if (l == QLatin1String("point"))
        return wkbPoint;
    if (l == QLatin1String("multipoint"))
        return wkbMultiPoint;
    if (l.startsWith(QLatin1String("line")) || l == QLatin1String("polyline"))
        return wkbMultiLineString;
    if (l == QLatin1String("polygon"))
        return wkbMultiPolygon;
    return wkbUnknown;
}

OGRLayer *findLayer(GDALDataset *ds, const QString &name)
{
    return ds ? ds->GetLayerByName(name.toUtf8().constData()) : nullptr;
}
} // namespace

bool isLocked(const QString &gdbPath, QStringList *lockFiles)
{
    // ArcGIS writes *.ed.lock (edit) and *.wr.lock (write) files inside the .gdb while editing;
    // *.sr.lock (shared schema read) only means someone has it open for reading.
    bool locked = false;
    const QStringList files = QDir(gdbPath).entryList({QStringLiteral("*.lock")}, QDir::Files);
    for (const QString &f : files) {
        if (lockFiles)
            *lockFiles << f;
        if (f.contains(QLatin1String(".ed.lock")) || f.contains(QLatin1String(".wr.lock")))
            locked = true;
    }
    return locked;
}

QString createFileGdb(const QString &path)
{
    if (!path.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        return tr("A File Geodatabase name must end with .gdb");
    if (QFileInfo::exists(path))
        return tr("%1 already exists.").arg(QDir::toNativeSeparators(path));
    GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("OpenFileGDB");
    if (!drv)
        return tr("The OpenFileGDB driver is not available.");
    GDALDatasetUniquePtr ds(drv->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!ds)
        return tr("Cannot create %1: %2").arg(path, gdal::lastErrorMessage());
    return {};
}

QVector<ItemInfo> contents(const QString &gdbPath, QString *error)
{
    QVector<ItemInfo> out;
    const char *opts[] = {"LIST_ALL_TABLES=YES", nullptr};
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdbPath.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY, nullptr, opts));
    if (!ds) {
        if (error)
            *error = gdal::lastErrorMessage();
        return out;
    }
    // Owning feature dataset of each item, from the catalogue paths ("\Dataset\Class").
    QHash<QString, QString> datasetOf;
    QStringList datasets;
    if (OGRLayer *items = ds->GetLayerByName("GDB_Items")) {
        const int pathIdx = items->GetLayerDefn()->GetFieldIndex("Path");
        const int defIdx = items->GetLayerDefn()->GetFieldIndex("Definition");
        for (auto &f : *items) {
            const QString path = pathIdx >= 0 ? QString::fromUtf8(f->GetFieldAsString(pathIdx)) : QString();
            const QString def = defIdx >= 0 ? QString::fromUtf8(f->GetFieldAsString(defIdx)) : QString();
            const QStringList parts = path.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
            if (def.contains(QLatin1String("DEFeatureDataset")) && parts.size() == 1)
                datasets << parts.first();
            else if (parts.size() == 2)
                datasetOf.insert(parts.last().toLower(), parts.first());
        }
    }
    for (const QString &d : std::as_const(datasets)) {
        ItemInfo it;
        it.name = d;
        it.kind = QStringLiteral("FeatureDataset");
        out << it;
    }
    for (OGRLayer *l : ds->GetLayers()) {
        const QString name = QString::fromUtf8(l->GetName());
        if (name.startsWith(QLatin1String("GDB_"), Qt::CaseInsensitive))
            continue; // system tables
        ItemInfo it;
        it.name = name;
        it.dataset = datasetOf.value(name.toLower());
        const OGRwkbGeometryType g = l->GetGeomType();
        it.kind = g == wkbNone ? QStringLiteral("Table") : QStringLiteral("FeatureClass");
        it.geometry = g == wkbNone ? QString() : QString::fromUtf8(OGRGeometryTypeToName(g));
        if (const OGRSpatialReference *srs = l->GetSpatialRef())
            it.crs = QString::fromUtf8(srs->GetName());
        it.count = l->GetFeatureCount(FALSE);
        out << it;
    }
    return out;
}

QString createFeatureClass(const QString &gdbPath, const QString &name, const QString &geometryType, const QString &crsId,
                           const QString &featureDataset, const QVector<FieldSpec> &fields, const QString &alias)
{
    if (!validName(name))
        return tr("Invalid name \"%1\": start with a letter; letters, digits and _ only.").arg(name);
    if (!featureDataset.isEmpty() && !validName(featureDataset))
        return tr("Invalid feature dataset name \"%1\".").arg(featureDataset);
    const OGRwkbGeometryType gt = geomType(geometryType);
    if (gt == wkbUnknown)
        return tr("Choose a geometry type (Point, Multipoint, Polyline, Polygon).");
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    if (findLayer(ds.get(), name))
        return tr("%1 already exists in this geodatabase.").arg(name);
    OGRSpatialReference srs;
    if (srs.SetFromUserInput(crsId.toUtf8().constData()) != OGRERR_NONE)
        return tr("Invalid coordinate system %1.").arg(crsId);
    srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    // A feature dataset has one spatial reference: classes placed in it must use the same one.
    if (!featureDataset.isEmpty())
        for (const ItemInfo &it : contents(gdbPath))
            if (it.dataset.compare(featureDataset, Qt::CaseInsensitive) == 0 && it.kind == QLatin1String("FeatureClass"))
                if (OGRLayer *other = findLayer(ds.get(), it.name); other && other->GetSpatialRef() &&
                                                                     !other->GetSpatialRef()->IsSame(&srs))
                    return tr("Feature dataset %1 uses %2; a class inside it must use the same coordinate system.")
                        .arg(featureDataset, QString::fromUtf8(other->GetSpatialRef()->GetName()));
    QList<QByteArray> opts;
    if (!featureDataset.isEmpty())
        opts << "FEATURE_DATASET=" + featureDataset.toUtf8();
    if (!alias.isEmpty())
        opts << "LAYER_ALIAS=" + alias.toUtf8();
    if (gt == wkbMultiPolygon || gt == wkbMultiLineString)
        opts << "CREATE_SHAPE_AREA_AND_LENGTH_FIELDS=YES"; // as ArcGIS does
    std::vector<const char *> o;
    for (const QByteArray &b : opts)
        o.push_back(b.constData());
    o.push_back(nullptr);
    OGRLayer *lyr = ds->CreateLayer(name.toUtf8().constData(), &srs, gt, const_cast<char **>(o.data()));
    if (!lyr)
        return tr("Cannot create %1: %2").arg(name, gdal::lastErrorMessage());
    for (const FieldSpec &f : fields) {
        OGRFieldDefn d("", OFTString);
        fillDefn(d, f);
        if (lyr->CreateField(&d) != OGRERR_NONE)
            return tr("Created %1, but field %2 failed: %3").arg(name, f.name, gdal::lastErrorMessage());
    }
    return {};
}

QString createTable(const QString &gdbPath, const QString &name, const QVector<FieldSpec> &fields)
{
    if (!validName(name))
        return tr("Invalid name \"%1\".").arg(name);
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    if (findLayer(ds.get(), name))
        return tr("%1 already exists in this geodatabase.").arg(name);
    OGRLayer *lyr = ds->CreateLayer(name.toUtf8().constData(), nullptr, wkbNone, nullptr);
    if (!lyr)
        return tr("Cannot create %1: %2").arg(name, gdal::lastErrorMessage());
    for (const FieldSpec &f : fields) {
        OGRFieldDefn d("", OFTString);
        fillDefn(d, f);
        if (lyr->CreateField(&d) != OGRERR_NONE)
            return tr("Created %1, but field %2 failed: %3").arg(name, f.name, gdal::lastErrorMessage());
    }
    return {};
}

QString addField(const QString &gdbPath, const QString &layer, const FieldSpec &field)
{
    if (!validName(field.name))
        return tr("Invalid field name \"%1\".").arg(field.name);
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    OGRLayer *lyr = findLayer(ds.get(), layer);
    if (!lyr)
        return tr("%1 not found.").arg(layer);
    if (lyr->GetLayerDefn()->GetFieldIndex(field.name.toUtf8().constData()) >= 0)
        return tr("Field %1 already exists.").arg(field.name);
    if (!field.nullable && field.defaultValue.isEmpty() && lyr->GetFeatureCount() > 0)
        return tr("A NOT NULL field added to a table with records needs a default value.");
    OGRFieldDefn d("", OFTString);
    fillDefn(d, field);
    if (lyr->CreateField(&d) != OGRERR_NONE)
        return tr("Cannot add %1: %2").arg(field.name, gdal::lastErrorMessage());
    return {};
}

QString alterField(const QString &gdbPath, const QString &layer, const QString &field, const FieldSpec &to)
{
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    OGRLayer *lyr = findLayer(ds.get(), layer);
    if (!lyr)
        return tr("%1 not found.").arg(layer);
    const int idx = lyr->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (idx < 0)
        return tr("Field %1 not found.").arg(field);
    const OGRFieldDefn *cur = lyr->GetLayerDefn()->GetFieldDefn(idx);
    OGRFieldDefn d(cur);
    int flags = ALTER_ALTERNATIVE_NAME_FLAG | ALTER_DEFAULT_FLAG | ALTER_DOMAIN_FLAG | ALTER_NULLABLE_FLAG;
    if (!to.name.isEmpty() && to.name != field) {
        if (!validName(to.name))
            return tr("Invalid field name \"%1\".").arg(to.name);
        d.SetName(to.name.toUtf8().constData());
        flags |= ALTER_NAME_FLAG;
    }
    OGRFieldSubType sub;
    const OGRFieldType newType = fieldType(to.type, &sub);
    if (newType != cur->GetType()) {
        // Never lose data silently: a type change is only allowed on an empty table.
        if (lyr->GetFeatureCount() > 0)
            return tr("Changing the type of %1 would convert existing values; not done. Add a new field and "
                      "calculate it instead.").arg(field);
        d.SetType(newType);
        d.SetSubType(sub);
        flags |= ALTER_TYPE_FLAG;
    }
    if (!to.nullable && cur->IsNullable() && lyr->GetFeatureCount() > 0) {
        // Refuse when NULLs exist.
        lyr->SetAttributeFilter(QStringLiteral("\"%1\" IS NULL").arg(field).toUtf8().constData());
        const GIntBig nulls = lyr->GetFeatureCount();
        lyr->SetAttributeFilter(nullptr);
        if (nulls > 0)
            return tr("%1 has %2 empty value(s); fill them before making the field required.").arg(field).arg(nulls);
    }
    d.SetNullable(to.nullable);
    d.SetAlternativeName(to.alias.toUtf8().constData());
    d.SetDefault(to.defaultValue.isEmpty() ? nullptr : to.defaultValue.toUtf8().constData());
    d.SetDomainName(to.domain.toUtf8().constData());
    if (lyr->AlterFieldDefn(idx, &d, flags) != OGRERR_NONE)
        return tr("Cannot change %1: %2").arg(field, gdal::lastErrorMessage());
    return {};
}

QString deleteField(const QString &gdbPath, const QString &layer, const QString &field)
{
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    OGRLayer *lyr = findLayer(ds.get(), layer);
    if (!lyr)
        return tr("%1 not found.").arg(layer);
    const int idx = lyr->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (idx < 0)
        return tr("Field %1 not found.").arg(field);
    if (lyr->DeleteField(idx) != OGRERR_NONE)
        return tr("Cannot delete %1: %2").arg(field, gdal::lastErrorMessage());
    return {};
}

QString renameLayer(const QString &gdbPath, const QString &layer, const QString &newName)
{
    if (!validName(newName))
        return tr("Invalid name \"%1\".").arg(newName);
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    OGRLayer *lyr = findLayer(ds.get(), layer);
    if (!lyr)
        return tr("%1 not found.").arg(layer);
    if (findLayer(ds.get(), newName))
        return tr("%1 already exists.").arg(newName);
    if (!lyr->TestCapability(OLCRename))
        return tr("Renaming is not supported for this data source.");
    if (lyr->Rename(newName.toUtf8().constData()) != OGRERR_NONE)
        return tr("Cannot rename %1: %2").arg(layer, gdal::lastErrorMessage());
    return {};
}

QString deleteLayer(const QString &gdbPath, const QString &layer)
{
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    for (int i = 0; i < ds->GetLayerCount(); ++i)
        if (QString::fromUtf8(ds->GetLayer(i)->GetName()).compare(layer, Qt::CaseInsensitive) == 0) {
            if (ds->DeleteLayer(i) != OGRERR_NONE)
                return tr("Cannot delete %1: %2").arg(layer, gdal::lastErrorMessage());
            return {};
        }
    return tr("%1 not found.").arg(layer);
}

QString createCodedDomain(const QString &gdbPath, const QString &name, const QString &description, const QString &fieldType_,
                          const QVector<QPair<QString, QString>> &codes)
{
    if (!validName(name))
        return tr("Invalid domain name \"%1\".").arg(name);
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    if (ds->GetFieldDomain(name.toStdString()))
        return tr("Domain %1 already exists.").arg(name);
    OGRFieldSubType sub;
    const OGRFieldType t = fieldType(fieldType_, &sub);
    std::vector<OGRCodedValue> values;
    std::vector<QByteArray> keep;
    for (const auto &c : codes) {
        keep.push_back(c.first.toUtf8());
        keep.push_back(c.second.toUtf8());
    }
    for (size_t i = 0; i < keep.size(); i += 2) {
        OGRCodedValue v;
        v.pszCode = CPLStrdup(keep[i].constData());
        v.pszValue = CPLStrdup(keep[i + 1].constData());
        values.push_back(v);
    }
    auto dom = std::make_unique<OGRCodedFieldDomain>(name.toStdString(), description.toStdString(), t, sub, std::move(values));
    std::string reason;
    if (!ds->AddFieldDomain(std::move(dom), reason))
        return tr("Cannot create domain %1: %2").arg(name, QString::fromStdString(reason));
    return {};
}

QString createRangeDomain(const QString &gdbPath, const QString &name, const QString &description, const QString &fieldType_,
                          double minValue, double maxValue)
{
    if (!validName(name))
        return tr("Invalid domain name \"%1\".").arg(name);
    if (minValue > maxValue)
        return tr("The minimum is greater than the maximum.");
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    if (ds->GetFieldDomain(name.toStdString()))
        return tr("Domain %1 already exists.").arg(name);
    OGRFieldSubType sub;
    const OGRFieldType t = fieldType(fieldType_, &sub);
    OGRField mn, mx;
    if (t == OFTInteger) {
        mn.Integer = int(minValue);
        mx.Integer = int(maxValue);
    } else if (t == OFTInteger64) {
        mn.Integer64 = GIntBig(minValue);
        mx.Integer64 = GIntBig(maxValue);
    } else {
        mn.Real = minValue;
        mx.Real = maxValue;
    }
    auto dom = std::make_unique<OGRRangeFieldDomain>(name.toStdString(), description.toStdString(), t, sub, mn, true, mx, true);
    std::string reason;
    if (!ds->AddFieldDomain(std::move(dom), reason))
        return tr("Cannot create domain %1: %2").arg(name, QString::fromStdString(reason));
    return {};
}

QString deleteDomain(const QString &gdbPath, const QString &name)
{
    QString err;
    GDALDatasetUniquePtr ds = openUpdate(gdbPath, &err);
    if (!ds)
        return err;
    std::string reason;
    if (!ds->DeleteFieldDomain(name.toStdString(), reason))
        return tr("Cannot delete domain %1: %2").arg(name, QString::fromStdString(reason));
    return {};
}

namespace {
bool copyGdbFolder(const QString &from, const QString &to, QStringList *log)
{
    if (!QDir().mkpath(to)) {
        log->append(tr("Cannot create %1.").arg(QDir::toNativeSeparators(to)));
        return false;
    }
    QDirIterator it(from, QDir::Files);
    int n = 0;
    qint64 bytes = 0;
    while (it.hasNext()) {
        const QString f = it.next();
        if (f.endsWith(QLatin1String(".lock")))
            continue;
        if (!QFile::copy(f, QDir(to).filePath(QFileInfo(f).fileName()))) {
            log->append(tr("Copy failed: %1").arg(QDir::toNativeSeparators(f)));
            return false;
        }
        ++n;
        bytes += QFileInfo(f).size();
    }
    log->append(tr("Copied %1 files (%2 MB).").arg(n).arg(QString::number(bytes / 1048576.0, 'f', 1)));
    return true;
}

// Compares two item lists; logs every difference.
bool sameItems(const QVector<ItemInfo> &a, const QVector<ItemInfo> &b, QStringList *log)
{
    QHash<QString, qint64> have;
    for (const ItemInfo &i : b)
        have.insert(i.kind + QLatin1Char(':') + i.name, i.count);
    int bad = 0;
    for (const ItemInfo &i : a) {
        const QString key = i.kind + QLatin1Char(':') + i.name;
        if (!have.contains(key)) {
            log->append(tr("MISSING  %1 %2").arg(i.kind, i.name));
            ++bad;
        } else if (have.value(key) != i.count) {
            log->append(tr("MISMATCH %1: %2 records, expected %3").arg(i.name).arg(have.value(key)).arg(i.count));
            ++bad;
        }
    }
    if (a.size() != b.size()) {
        log->append(tr("Item count differs: %1 expected, %2 found.").arg(a.size()).arg(b.size()));
        ++bad;
    }
    return bad == 0;
}

QVector<ItemInfo> manifestItems(const QString &manifest, QJsonObject *header)
{
    QVector<ItemInfo> out;
    QFile f(manifest);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (header)
        *header = o;
    for (const QJsonValue &v : o.value("items").toArray()) {
        const QJsonObject i = v.toObject();
        ItemInfo it;
        it.name = i.value("name").toString();
        it.dataset = i.value("dataset").toString();
        it.kind = i.value("kind").toString();
        it.geometry = i.value("geometry").toString();
        it.count = qint64(i.value("count").toDouble(-1));
        out.append(it);
    }
    return out;
}

void writeLog(const QString &file, const QStringList &log)
{
    QFile f(file);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << "== " << QDateTime::currentDateTime().toString(Qt::ISODate) << " ==\n";
        for (const QString &l : log)
            ts << l << "\n";
    }
}
} // namespace

bool backupTo(const QString &gdbPath, const QString &targetGdb, QStringList *log)
{
    log->append(tr("Backup of %1 to %2").arg(QDir::toNativeSeparators(gdbPath), QDir::toNativeSeparators(targetGdb)));
    if (QFileInfo::exists(targetGdb)) {
        log->append(tr("The target already exists; a backup never overwrites anything."));
        return false;
    }
    if (isLocked(gdbPath)) {
        log->append(tr("The geodatabase is being edited by another program; a consistent copy cannot be made now."));
        return false;
    }
    QString e1, e2;
    const QVector<ItemInfo> a = contents(gdbPath, &e1);
    if (!copyGdbFolder(gdbPath, targetGdb, log))
        return false;
    // A copy is only a backup once it opens and matches the original.
    const QVector<ItemInfo> b = contents(targetGdb, &e2);
    if (!e2.isEmpty())
        log->append(e2);
    const bool ok = sameItems(a, b, log);
    QJsonArray items;
    for (const ItemInfo &i : a)
        items.append(QJsonObject{{"name", i.name}, {"dataset", i.dataset}, {"kind", i.kind}, {"geometry", i.geometry},
                                 {"count", double(i.count)}});
    const QJsonObject manifest{{"kind", "filegdb"},
                               {"source", QDir::toNativeSeparators(QFileInfo(gdbPath).absoluteFilePath())},
                               {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                               {"createdBy", qEnvironmentVariable("USERNAME")},
                               {"cartovaVersion", QStringLiteral(CARTOVA_VERSION)},
                               {"verified", ok},
                               {"items", items}};
    QFile mf(targetGdb + QStringLiteral(".manifest.json"));
    if (mf.open(QIODevice::WriteOnly | QIODevice::Truncate))
        mf.write(QJsonDocument(manifest).toJson());
    log->append(ok ? tr("Verified: %1 items with the same record counts. Domains, subtypes, attribute rules and "
                        "relationship classes are part of the copied geodatabase.").arg(a.size())
                   : tr("Backup verification FAILED; see the differences above."));
    writeLog(targetGdb + QStringLiteral(".log"), *log);
    return ok;
}

bool restoreTo(const QString &backupGdb, const QString &targetGdb, QStringList *log)
{
    log->append(tr("Restore of %1 to %2").arg(QDir::toNativeSeparators(backupGdb), QDir::toNativeSeparators(targetGdb)));
    if (QFileInfo::exists(targetGdb)) {
        log->append(tr("The target already exists. A restore never overwrites a geodatabase; choose a new name or folder."));
        return false;
    }
    if (!QFileInfo::exists(QDir(backupGdb).filePath(QStringLiteral("gdb")))) {
        log->append(tr("%1 is not a File Geodatabase.").arg(QDir::toNativeSeparators(backupGdb)));
        return false;
    }
    QJsonObject header;
    QVector<ItemInfo> expected = manifestItems(backupGdb + QStringLiteral(".manifest.json"), &header);
    QString e;
    if (expected.isEmpty()) {
        log->append(tr("No manifest: the restore is verified against the backup itself."));
        expected = contents(backupGdb, &e);
    } else {
        log->append(tr("Manifest: backup of %1 made %2.").arg(header.value("source").toString(), header.value("created").toString()));
    }
    if (!copyGdbFolder(backupGdb, targetGdb, log))
        return false;
    const QVector<ItemInfo> now = contents(targetGdb, &e);
    const bool ok = sameItems(expected, now, log);
    log->append(ok ? tr("Restore verified: %1 items with the expected record counts.").arg(expected.size())
                   : tr("Restore verification FAILED; the restored copy was kept for inspection."));
    writeLog(targetGdb + QStringLiteral(".restore.log"), *log);
    return ok;
}

QStringList previewBackup(const QString &backupGdb, QString *error)
{
    QStringList out;
    QJsonObject header;
    QVector<ItemInfo> items = manifestItems(backupGdb + QStringLiteral(".manifest.json"), &header);
    if (!header.isEmpty())
        out << tr("Backup of %1").arg(header.value("source").toString())
            << tr("Made %1 by %2 (GEOX %3), verified: %4")
                   .arg(header.value("created").toString(), header.value("createdBy").toString(),
                        header.value("cartovaVersion").toString(), header.value("verified").toBool() ? tr("yes") : tr("no"));
    else
        out << tr("No manifest (not made by GEOX, or an older backup): contents read from the geodatabase.");
    if (items.isEmpty())
        items = contents(backupGdb, error);
    for (const ItemInfo &i : items)
        out << QStringLiteral("%1  %2%3  %4")
                   .arg(i.kind, i.dataset.isEmpty() ? QString() : i.dataset + QLatin1Char('/'), i.name,
                        i.count >= 0 ? tr("%L1 records").arg(i.count) : QString());
    return out;
}

QString uniqueName(const QString &gdbPath, const QString &name)
{
    QString base = name;
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (base.isEmpty() || !base.at(0).isLetter())
        base.prepend(QLatin1Char('T'));
    QSet<QString> used;
    for (const ItemInfo &i : contents(gdbPath))
        used.insert(i.name.toLower());
    QString n = base;
    for (int k = 1; used.contains(n.toLower()); ++k)
        n = QStringLiteral("%1_%2").arg(base).arg(k);
    return n;
}

bool moveToFeatureDataset(const QString &gdbPath, const QString &layer, const QString &featureDataset, QStringList *log,
                          QString *backup)
{
    const QString where = featureDataset.isEmpty() ? tr("the geodatabase root") : featureDataset;
    log->append(tr("Move %1 to %2").arg(layer, where));
    ItemInfo item;
    bool fdExists = featureDataset.isEmpty();
    for (const ItemInfo &i : contents(gdbPath)) {
        if (i.name.compare(layer, Qt::CaseInsensitive) == 0)
            item = i;
        if (i.kind == QLatin1String("FeatureDataset") && i.name.compare(featureDataset, Qt::CaseInsensitive) == 0)
            fdExists = true;
    }
    if (item.name.isEmpty() || item.kind != QLatin1String("FeatureClass")) {
        log->append(tr("%1 is not a feature class of this geodatabase.").arg(layer));
        return false;
    }
    if (!fdExists) {
        log->append(tr("Feature dataset %1 does not exist.").arg(featureDataset));
        return false;
    }
    if (item.dataset.compare(featureDataset, Qt::CaseInsensitive) == 0) {
        log->append(tr("%1 is already in %2.").arg(layer, where));
        return false;
    }
    if (readSubtypes(gdbPath, item.name).isValid()) {
        log->append(tr("%1 has subtypes. Moving it would lose them (subtypes cannot be written without ArcGIS), so it "
                       "is not moved.").arg(layer));
        return false;
    }
    QString err;
    const QString b = backupBeforeChange(gdbPath, &err);
    if (b.isEmpty()) {
        log->append(tr("Not moved: the backup failed. %1").arg(err));
        return false;
    }
    if (backup)
        *backup = b;
    log->append(tr("Verified backup: %1").arg(QDir::toNativeSeparators(b)));
    const QString tmp = uniqueName(gdbPath, item.name + QStringLiteral("_move"));
    if (!copyLayer(gdbPath, item.name, gdbPath, featureDataset, tmp, log))
        return false;
    if (const QString e = deleteLayer(gdbPath, item.name); !e.isEmpty()) {
        log->append(e);
        deleteLayer(gdbPath, tmp);
        return false;
    }
    if (const QString e = renameLayer(gdbPath, tmp, item.name); !e.isEmpty()) {
        log->append(tr("The class was moved as %1 but could not take its name back: %2").arg(tmp, e));
        return false;
    }
    for (const ItemInfo &i : contents(gdbPath))
        if (i.name.compare(item.name, Qt::CaseInsensitive) == 0 && i.dataset.compare(featureDataset, Qt::CaseInsensitive) == 0 &&
            i.count == item.count) {
            log->append(tr("Moved and verified: %1 is in %2 with %L3 records.").arg(item.name, where).arg(i.count));
            return true;
        }
    log->append(tr("Verification FAILED after the move; restore from the backup %1.").arg(QDir::toNativeSeparators(b)));
    return false;
}

bool copyLayer(const QString &source, const QString &sourceLayer, const QString &targetGdb, const QString &featureDataset,
               const QString &newName, QStringList *log)
{
    log->append(tr("Copy %1 (%2) to %3%4 as %5")
                    .arg(sourceLayer, source.startsWith(QLatin1String("PG:")) ? tr("database") : QDir::toNativeSeparators(source),
                         QDir::toNativeSeparators(targetGdb), featureDataset.isEmpty() ? QString() : QLatin1Char('/') + featureDataset,
                         newName));
    if (!validName(newName)) {
        log->append(tr("Invalid name \"%1\": start with a letter; letters, digits and _ only.").arg(newName));
        return false;
    }
    if (isLocked(targetGdb)) {
        log->append(tr("The target geodatabase is being edited by another program."));
        return false;
    }
    for (const ItemInfo &i : contents(targetGdb))
        if (i.name.compare(newName, Qt::CaseInsensitive) == 0) {
            log->append(tr("%1 already exists in the target; nothing is overwritten.").arg(newName));
            return false;
        }
    GDALDatasetUniquePtr src(GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    OGRLayer *sl = src ? (sourceLayer.isEmpty() ? src->GetLayer(0) : src->GetLayerByName(sourceLayer.toUtf8().constData())) : nullptr;
    if (!sl) {
        log->append(tr("Cannot open the source: %1").arg(gdal::lastErrorMessage()));
        return false;
    }
    const qint64 expected = sl->GetFeatureCount(TRUE);
    const QByteArray layerName = sl->GetName();

    QList<QByteArray> args{"-f", "OpenFileGDB", "-update", "-nln", newName.toUtf8()};
    if (!featureDataset.isEmpty()) {
        args << "-lco" << "FEATURE_DATASET=" + featureDataset.toUtf8();
        // A feature dataset has one coordinate system: project into it (Pro does the same).
        QString err;
        GDALDatasetUniquePtr t = openUpdate(targetGdb, &err);
        for (const ItemInfo &it : contents(targetGdb))
            if (t && it.dataset.compare(featureDataset, Qt::CaseInsensitive) == 0 && it.kind == QLatin1String("FeatureClass"))
                if (OGRLayer *other = findLayer(t.get(), it.name); other && other->GetSpatialRef()) {
                    char *wkt = nullptr;
                    other->GetSpatialRef()->exportToWkt(&wkt);
                    if (sl->GetSpatialRef() && !sl->GetSpatialRef()->IsSame(other->GetSpatialRef())) {
                        args << "-t_srs" << QByteArray(wkt);
                        log->append(tr("Projected to the feature dataset's coordinate system (%1).")
                                        .arg(QString::fromUtf8(other->GetSpatialRef()->GetName())));
                    }
                    CPLFree(wkt);
                    break;
                }
    }
    if (sl->GetGeomType() == wkbPolygon || sl->GetGeomType() == wkbMultiPolygon || sl->GetGeomType() == wkbLineString ||
        sl->GetGeomType() == wkbMultiLineString)
        args << "-nlt" << "PROMOTE_TO_MULTI";
    args << layerName;
    std::vector<char *> argv;
    for (QByteArray &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    GDALVectorTranslateOptions *opts = GDALVectorTranslateOptionsNew(argv.data(), nullptr);
    GDALDatasetH srcH = GDALDataset::ToHandle(src.get());
    int usage = 0;
    CPLErrorReset();
    GDALDatasetH out = GDALVectorTranslate(targetGdb.toUtf8().constData(), nullptr, 1, &srcH, opts, &usage);
    GDALVectorTranslateOptionsFree(opts);
    if (!out) {
        log->append(tr("Copy failed: %1").arg(gdal::lastErrorMessage()));
        return false;
    }
    GDALClose(out);
    qint64 got = -1;
    for (const ItemInfo &i : contents(targetGdb))
        if (i.name.compare(newName, Qt::CaseInsensitive) == 0)
            got = i.count;
    if (got != expected) {
        log->append(tr("Verification FAILED: %1 records copied, %2 expected.").arg(got).arg(expected));
        return false;
    }
    log->append(tr("Copied and verified: %L1 records.").arg(got));
    if (source.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        log->append(tr("Note: field domains are copied with their fields; subtypes and attribute rules of a File "
                       "Geodatabase class are not (see KNOWN_LIMITATIONS)."));
    return true;
}

QString backupBeforeChange(const QString &gdbPath, QString *error)
{
    const QFileInfo fi(gdbPath);
    const QString stem = fi.dir().filePath(fi.completeBaseName() + QStringLiteral("_backup_") +
                                           QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    // Two changes in the same second need two backups (0.19.0): a backup never overwrites, so number them.
    QString target = stem + QStringLiteral(".gdb");
    for (int n = 2; QFileInfo::exists(target); ++n)
        target = stem + QStringLiteral("_%1.gdb").arg(n);
    QStringList log;
    if (!backupTo(gdbPath, target, &log)) {
        *error = log.mid(1).join(QLatin1Char('\n'));
        return {};
    }
    return target;
}

} // namespace cartova::gdb
