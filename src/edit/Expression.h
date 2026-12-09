#pragma once

#include <QString>
#include <QVariant>
#include <QVariantMap>

namespace cartova {

// Calculate Field expressions (Pro-style field references, Python-like operators):
//   !FIELD!          value of a field of the row (case-insensitive name)
//   "text" / 'text'  string literals
//   12.5             numbers
//   + - * / ( )      arithmetic; + concatenates when either side is text
//   upper lower title trim len left right mid replace concat coalesce str number
//   round abs floor ceil int now today      e.g.  upper(!NAME!) + " " + round(!LEN!, 1)
//   = != <> < <= > >=  and  or  not  null   comparisons and logic (a comparison with NULL is false)
//   iif(condition, if true, if false)  isnull(x)
//                                    e.g.  iif(!LANES! >= 2 and !TYPE! = "Primary", "Major", "Minor")
// Text that is not a valid expression is taken as a literal value (e.g.  Main Street).
// A NULL operand gives NULL. `numericTarget` converts the result to a number (error if it is not).
QVariant evaluateExpression(const QString &expr, const QVariantMap &row, bool numericTarget, QString *error);

} // namespace cartova
