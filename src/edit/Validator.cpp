#include "edit/Validator.h"

#include <QDateTime>
#include <QObject>

namespace cartova {

QString validateValue(const FieldInfo &field, const DomainInfo *domain, const QVariant &value)
{
    const QString name = field.displayName();
    const bool empty = value.isNull() || value.toString().isEmpty();
    if (empty)
        return field.nullable ? QString() : QObject::tr("%1 is required (NULL not allowed).").arg(name);
    const QString text = value.toString().trimmed();
    const QString t = field.typeName.toLower();
    double number = 0;
    if (t.startsWith(QLatin1String("integer"))) {
        bool ok = false;
        const qlonglong v = text.toLongLong(&ok);
        if (!ok)
            return QObject::tr("%1 must be a whole number (\"%2\").").arg(name, text);
        if (t.contains(QLatin1String("int16")) && (v < -32768 || v > 32767))
            return QObject::tr("%1 is a short integer (-32768..32767).").arg(name);
        if (t == QLatin1String("integer") && (v < INT_MIN || v > INT_MAX))
            return QObject::tr("%1 is out of the integer range.").arg(name);
        number = double(v);
    } else if (t.startsWith(QLatin1String("real"))) {
        bool ok = false;
        number = text.toDouble(&ok);
        if (!ok)
            return QObject::tr("%1 must be a number (\"%2\").").arg(name, text);
    } else if (t.startsWith(QLatin1String("date"))) {
        const QDateTime dt = QDateTime::fromString(text, Qt::ISODate);
        if (!dt.isValid() && !QDate::fromString(text, Qt::ISODate).isValid() &&
            !QDateTime::fromString(text, QStringLiteral("yyyy/MM/dd HH:mm:ss")).isValid())
            return QObject::tr("%1 must be a date (YYYY-MM-DD).").arg(name);
    } else if (t.startsWith(QLatin1String("string")) && field.width > 0 && text.size() > field.width) {
        return QObject::tr("%1 allows %2 characters; the value has %3.").arg(name).arg(field.width).arg(text.size());
    }
    if (domain && !domain->name.isEmpty()) {
        if (domain->type.contains(QLatin1String("Coded"), Qt::CaseInsensitive)) {
            for (const auto &c : domain->codes)
                if (c.first == text || (field.numeric && c.first.toDouble() == text.toDouble()))
                    return {};
            return QObject::tr("%1: %2 is not a valid code of domain %3.")
                .arg(name, text.isEmpty() ? QObject::tr("a blank value (spaces)") : QStringLiteral("\"%1\"").arg(text), domain->name);
        }
        if (domain->type.contains(QLatin1String("Range"), Qt::CaseInsensitive)) {
            bool okMin = false, okMax = false;
            const double mn = domain->minValue.toDouble(&okMin), mx = domain->maxValue.toDouble(&okMax);
            if ((okMin && number < mn) || (okMax && number > mx))
                return QObject::tr("%1 must be between %2 and %3 (domain %4).").arg(name, domain->minValue, domain->maxValue, domain->name);
        }
    }
    return {};
}

QString validateValue(AttributeSource &src, const FieldInfo &field, const QVariant &value)
{
    if (field.domain.isEmpty())
        return validateValue(field, nullptr, value);
    const DomainInfo d = src.domain(field.domain);
    return validateValue(field, &d, value);
}

QString effectiveDomain(const SubtypeInfo &subtypes, const QVariant &code, const FieldInfo &field)
{
    if (subtypes.isValid() && !code.isNull()) {
        bool ok = false;
        const qint64 c = code.toLongLong(&ok);
        if (ok)
            if (const QString d = subtypes.domainFor(c, field.name); !d.isEmpty())
                return d;
    }
    return field.domain;
}

QStringList validateRow(AttributeSource &src, const SubtypeInfo &subtypes, const QVariantMap &current,
                        const QVariantMap &changed)
{
    QStringList problems;
    QVariant code;
    if (subtypes.isValid()) {
        for (auto it = changed.cbegin(); it != changed.cend(); ++it)
            if (it.key().compare(subtypes.field, Qt::CaseInsensitive) == 0)
                code = it.value();
        if (code.isNull())
            for (auto it = current.cbegin(); it != current.cend(); ++it)
                if (it.key().compare(subtypes.field, Qt::CaseInsensitive) == 0)
                    code = it.value();
    }
    for (auto c = changed.cbegin(); c != changed.cend(); ++c) {
        for (const FieldInfo &f : src.fields()) {
            if (f.name != c.key())
                continue;
            if (subtypes.isValid() && f.name.compare(subtypes.field, Qt::CaseInsensitive) == 0) {
                // The subtype field accepts only subtype codes.
                if (!c.value().isNull() && !c.value().toString().isEmpty() &&
                    !subtypes.names.contains(c.value().toLongLong()))
                    problems << QObject::tr("%1: %2 is not a subtype code.").arg(f.displayName(), c.value().toString());
                else if (const QString e = validateValue(f, nullptr, c.value()); !e.isEmpty())
                    problems << e;
                continue;
            }
            const QString dn = effectiveDomain(subtypes, code, f);
            if (dn.isEmpty()) {
                if (const QString e = validateValue(f, nullptr, c.value()); !e.isEmpty())
                    problems << e;
            } else {
                const DomainInfo d = src.domain(dn);
                if (const QString e = validateValue(f, d.name.isEmpty() ? nullptr : &d, c.value()); !e.isEmpty())
                    problems << e;
            }
        }
    }
    return problems;
}

} // namespace cartova
