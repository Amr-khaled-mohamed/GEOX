#include "data/AttributeSource.h"

#include "data/GdalEnv.h"

#include <QDateTime>
#include <QObject>
#include <QSet>

#include <gdal_priv.h>
#include <ogr_feature.h>
#include <ogrsf_frmts.h>

namespace cartova {

std::shared_ptr<AttributeSource> AttributeSource::open(const QString &source, const QString &layerName, QString *error)
{
    CPLErrorReset();
    auto *ds = GDALDataset::Open(gdal::openName(source).constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY);
    if (!ds) {
        if (error)
            *error = QObject::tr("Cannot open %1: %2").arg(source, gdal::lastErrorMessage());
        return {};
    }
    OGRLayer *lyr = layerName.isEmpty() ? ds->GetLayer(0) : ds->GetLayerByName(layerName.toUtf8().constData());
    if (!lyr) {
        GDALClose(ds);
        if (error)
            *error = QObject::tr("Layer %1 not found").arg(layerName);
        return {};
    }
    std::shared_ptr<AttributeSource> s(new AttributeSource());
    s->m_ds = ds;
    s->m_layer = lyr;
    s->m_fidColumn = QString::fromUtf8(lyr->GetFIDColumn());
    if (s->m_fidColumn.isEmpty())
        s->m_fidColumn = QStringLiteral("FID");
    s->m_randomRead = lyr->TestCapability(OLCRandomRead) != 0 &&
                      QString::fromUtf8(ds->GetDriverName()) != QLatin1String("CSV");

    OGRFeatureDefn *defn = lyr->GetLayerDefn();
    for (int i = 0; i < defn->GetFieldCount(); ++i) {
        const OGRFieldDefn *fd = defn->GetFieldDefn(i);
        FieldInfo f;
        f.name = QString::fromUtf8(fd->GetNameRef());
        f.alias = QString::fromUtf8(fd->GetAlternativeNameRef());
        f.typeName = QString::fromUtf8(OGRFieldDefn::GetFieldTypeName(fd->GetType()));
        if (fd->GetSubType() != OFSTNone)
            f.typeName += QStringLiteral(" (%1)").arg(QString::fromUtf8(OGRFieldDefn::GetFieldSubTypeName(fd->GetSubType())));
        f.width = fd->GetWidth();
        f.precision = fd->GetPrecision();
        f.nullable = fd->IsNullable();
        const OGRFieldType t = fd->GetType();
        f.numeric = t == OFTInteger || t == OFTInteger64 || t == OFTReal;
        f.domain = QString::fromUtf8(fd->GetDomainName().c_str());
        s->m_fields.append(f);
    }
    // File Geodatabase subtype field (exposed by the OpenFileGDB driver as layer metadata).
    if (const char *st = lyr->GetMetadataItem("SUBTYPE_FIELD"))
        s->m_subtypeField = QString::fromUtf8(st);
    return s;
}

AttributeSource::~AttributeSource()
{
    if (m_ds)
        GDALClose(m_ds);
}

QVariant AttributeSource::valueOf(void *feature, int i) const
{
    auto *f = static_cast<OGRFeature *>(feature);
    if (!f->IsFieldSetAndNotNull(i))
        return QVariant();
    switch (f->GetFieldDefnRef(i)->GetType()) {
    case OFTInteger: return f->GetFieldAsInteger(i);
    case OFTInteger64: return static_cast<qlonglong>(f->GetFieldAsInteger64(i));
    case OFTReal: return f->GetFieldAsDouble(i);
    case OFTDate:
    case OFTDateTime:
    case OFTTime: {
        int y, mo, d, h, mi, tz;
        float s;
        if (f->GetFieldAsDateTime(i, &y, &mo, &d, &h, &mi, &s, &tz))
            return QDateTime(QDate(y, mo, d), QTime(h, mi, static_cast<int>(s)));
        return QString::fromUtf8(f->GetFieldAsString(i));
    }
    default: return QString::fromUtf8(f->GetFieldAsString(i));
    }
}

QVariantList AttributeSource::row(qint64 fid)
{
    if (!m_randomRead) {
        if (m_cache.isEmpty()) {
            m_layer->ResetReading();
            for (OGRFeatureUniquePtr f(m_layer->GetNextFeature()); f; f.reset(m_layer->GetNextFeature())) {
                QVariantList vals;
                for (int i = 0; i < m_fields.size(); ++i)
                    vals << valueOf(f.get(), i);
                m_cache.insert(f->GetFID(), vals);
            }
        }
        return m_cache.value(fid);
    }
    OGRFeatureUniquePtr f(m_layer->GetFeature(fid));
    QVariantList vals;
    if (!f)
        return vals;
    for (int i = 0; i < m_fields.size(); ++i)
        vals << valueOf(f.get(), i);
    return vals;
}

QVector<QVariant> AttributeSource::column(const QString &field, const QVector<qint64> &fids)
{
    const int idx = m_layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    QVector<QVariant> out(fids.size());
    if (idx < 0)
        return out;
    QHash<qint64, int> pos;
    pos.reserve(fids.size());
    for (int i = 0; i < fids.size(); ++i)
        pos.insert(fids[i], i);
    m_layer->SetAttributeFilter(nullptr);
    m_layer->ResetReading();
    for (OGRFeatureUniquePtr f(m_layer->GetNextFeature()); f; f.reset(m_layer->GetNextFeature())) {
        auto it = pos.constFind(f->GetFID());
        if (it != pos.constEnd())
            out[it.value()] = valueOf(f.get(), idx);
    }
    return out;
}

QVector<qint64> AttributeSource::query(const QString &where, QString *error)
{
    QVector<qint64> out;
    CPLErrorReset();
    if (m_layer->SetAttributeFilter(where.trimmed().isEmpty() ? nullptr : where.toUtf8().constData()) != OGRERR_NONE) {
        if (error)
            *error = QObject::tr("Invalid expression: %1").arg(gdal::lastErrorMessage());
        m_layer->SetAttributeFilter(nullptr);
        return out;
    }
    m_layer->ResetReading();
    for (OGRFeatureUniquePtr f(m_layer->GetNextFeature()); f; f.reset(m_layer->GetNextFeature()))
        out.append(f->GetFID());
    m_layer->SetAttributeFilter(nullptr);
    return out;
}

QStringList AttributeSource::distinctValues(const QString &field, int max)
{
    QStringList out;
    const int idx = m_layer->GetLayerDefn()->GetFieldIndex(field.toUtf8().constData());
    if (idx < 0)
        return out;
    QSet<QString> seen;
    m_layer->ResetReading();
    for (OGRFeatureUniquePtr f(m_layer->GetNextFeature()); f && seen.size() < max; f.reset(m_layer->GetNextFeature())) {
        if (!f->IsFieldSetAndNotNull(idx))
            continue;
        seen.insert(QString::fromUtf8(f->GetFieldAsString(idx)));
    }
    out = QStringList(seen.begin(), seen.end());
    out.sort(Qt::CaseInsensitive);
    return out;
}

QStringList AttributeSource::domainNames() const
{
    QStringList out;
    for (const std::string &n : m_ds->GetFieldDomainNames())
        out << QString::fromStdString(n);
    // Domains used by fields but not listed (some drivers only expose them per field).
    for (const FieldInfo &f : m_fields)
        if (!f.domain.isEmpty() && !out.contains(f.domain))
            out << f.domain;
    out.sort(Qt::CaseInsensitive);
    return out;
}

DomainInfo AttributeSource::domain(const QString &name) const
{
    DomainInfo d;
    d.name = name;
    const OGRFieldDomain *fd = m_ds->GetFieldDomain(name.toUtf8().constData());
    if (!fd)
        return d;
    d.description = QString::fromUtf8(fd->GetDescription().c_str());
    d.fieldType = QString::fromUtf8(OGRFieldDefn::GetFieldTypeName(fd->GetFieldType()));
    switch (fd->GetDomainType()) {
    case OFDT_CODED: {
        d.type = QObject::tr("Coded Values");
        const auto *cd = static_cast<const OGRCodedFieldDomain *>(fd);
        for (const OGRCodedValue *cv = cd->GetEnumeration(); cv && cv->pszCode; ++cv)
            d.codes.append({QString::fromUtf8(cv->pszCode), QString::fromUtf8(cv->pszValue ? cv->pszValue : "")});
        break;
    }
    case OFDT_RANGE: {
        d.type = QObject::tr("Range");
        const auto *rd = static_cast<const OGRRangeFieldDomain *>(fd);
        bool incl = false;
        const OGRField &mn = rd->GetMin(incl);
        const OGRField &mx = rd->GetMax(incl);
        if (fd->GetFieldType() == OFTReal) {
            d.minValue = QString::number(mn.Real);
            d.maxValue = QString::number(mx.Real);
        } else {
            d.minValue = QString::number(mn.Integer);
            d.maxValue = QString::number(mx.Integer);
        }
        break;
    }
    case OFDT_GLOB:
        d.type = QObject::tr("Glob");
        d.minValue = QString::fromUtf8(static_cast<const OGRGlobFieldDomain *>(fd)->GetGlob().c_str());
        break;
    }
    return d;
}

QString AttributeSource::describe(const QString &domainName, const QVariant &code)
{
    if (code.isNull() || !code.isValid())
        return {};
    auto it = m_domainCache.find(domainName);
    if (it == m_domainCache.end()) {
        QHash<QString, QString> map;
        for (const auto &c : domain(domainName).codes)
            map.insert(c.first, c.second);
        it = m_domainCache.insert(domainName, map);
    }
    const QString key = code.toString();
    return it->value(key, key);
}

} // namespace cartova
