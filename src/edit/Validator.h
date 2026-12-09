#pragma once

#include "data/AttributeSource.h"
#include "data/Subtypes.h"

#include <QStringList>

#include <QString>
#include <QVariant>

namespace cartova {

// Attribute validation before an edit is accepted (CR2 §7): field type, text length, NULL, coded
// value domains, range domains. Returns an empty string when the value is valid, else a message
// that names the field and the rule. `value` is the value to store (a code for coded domains).
QString validateValue(const FieldInfo &field, const DomainInfo *domain, const QVariant &value);

// Convenience: validates against the field's domain looked up in `src` (if any).
QString validateValue(AttributeSource &src, const FieldInfo &field, const QVariant &value);

// Validates the changed values of one row. With subtypes, the domain of each field is the one the
// row's subtype assigns (ArcGIS subtype field info), falling back to the field's own domain. The
// subtype is taken from `changed` when it is being edited, else from `current` (field -> value).
QStringList validateRow(AttributeSource &src, const SubtypeInfo &subtypes, const QVariantMap &current,
                        const QVariantMap &changed);

// Domain name in effect for `field` on a row of subtype `code` (or the field's own domain).
QString effectiveDomain(const SubtypeInfo &subtypes, const QVariant &code, const FieldInfo &field);

} // namespace cartova
