#include "edit/Expression.h"

#include <QDate>
#include <QDateTime>
#include <QObject>

#include <cmath>
#include <QVector>

#include <optional>

namespace cartova {

namespace {
struct Token {
    enum Kind { Number, String, Field, Op, LParen, RParen, Func, Comma } kind;
    QString text;
    double number = 0;
};

std::optional<QVector<Token>> tokenize(const QString &e)
{
    QVector<Token> out;
    int i = 0;
    while (i < e.size()) {
        const QChar c = e[i];
        if (c.isSpace()) {
            ++i;
        } else if (c == '!' && i + 1 < e.size() && e[i + 1] == '=') {
            out.append({Token::Op, QStringLiteral("!=")});
            i += 2;
        } else if (c == '<' || c == '>' || c == '=') {
            QString op(c);
            int len = 1;
            if (i + 1 < e.size() && (e[i + 1] == '=' || (c == '<' && e[i + 1] == '>'))) {
                op += e[i + 1];
                len = 2;
            }
            if (op == QLatin1String("=="))
                op = QStringLiteral("=");
            if (op == QLatin1String("<>"))
                op = QStringLiteral("!=");
            out.append({Token::Op, op});
            i += len;
        } else if (c == '!') {
            const int j = e.indexOf('!', i + 1);
            if (j < 0)
                return std::nullopt;
            out.append({Token::Field, e.mid(i + 1, j - i - 1).trimmed()});
            i = j + 1;
        } else if (c == '"' || c == '\'') {
            const int j = e.indexOf(c, i + 1);
            if (j < 0)
                return std::nullopt;
            out.append({Token::String, e.mid(i + 1, j - i - 1)});
            i = j + 1;
        } else if (c.isDigit() || (c == '.' && i + 1 < e.size() && e[i + 1].isDigit())) {
            int j = i;
            while (j < e.size() && (e[j].isDigit() || e[j] == '.' || e[j] == 'e' || e[j] == 'E' ||
                                    ((e[j] == '-' || e[j] == '+') && j > i && (e[j - 1] == 'e' || e[j - 1] == 'E'))))
                ++j;
            bool ok = false;
            const double v = e.mid(i, j - i).toDouble(&ok);
            if (!ok)
                return std::nullopt;
            Token t{Token::Number, e.mid(i, j - i)};
            t.number = v;
            out.append(t);
            i = j;
        } else if (QStringLiteral("+-*/").contains(c)) {
            out.append({Token::Op, QString(c)});
            ++i;
        } else if (c == '(') {
            out.append({Token::LParen, QString(c)});
            ++i;
        } else if (c == ')') {
            out.append({Token::RParen, QString(c)});
            ++i;
        } else if (c == ',') {
            out.append({Token::Comma, QString(c)});
            ++i;
        } else if (c.isLetter() || c == '_') {
            // A function name must be followed by "(" — any other bare word makes the text a literal.
            int j = i;
            while (j < e.size() && (e[j].isLetterOrNumber() || e[j] == '_'))
                ++j;
            const QString word = e.mid(i, j - i).toLower();
            if (word == QLatin1String("and") || word == QLatin1String("or") || word == QLatin1String("not")) {
                out.append({Token::Op, word});
                i = j;
                continue;
            }
            if (word == QLatin1String("null")) {
                out.append({Token::Func, QStringLiteral("$null")});
                i = j;
                continue;
            }
            int k = j;
            while (k < e.size() && e[k].isSpace())
                ++k;
            if (k >= e.size() || e[k] != '(')
                return std::nullopt;
            out.append({Token::Func, e.mid(i, j - i).toLower()});
            i = j;
        } else {
            return std::nullopt; // not an expression
        }
    }
    return out;
}

class Parser {
public:
    Parser(const QVector<Token> &t, const QVariantMap &row) : m_t(t), m_row(row) {}
    QString error;
    bool atEnd() const { return m_i >= m_t.size(); }

    // expr := or;  or := and (OR and)*;  and := not (AND not)*;  not := NOT not | cmp;
    // cmp := additive [(= != < <= > >=) additive]
    QVariant expr()
    {
        QVariant left = logicAnd();
        while (error.isEmpty() && isOp("or")) {
            ++m_i;
            const QVariant right = logicAnd();
            left = truthy(left) || truthy(right);
        }
        return left;
    }

private:
    bool isOp(const char *op) const { return !atEnd() && m_t[m_i].kind == Token::Op && m_t[m_i].text == QLatin1String(op); }
    static bool truthy(const QVariant &v)
    {
        if (v.isNull())
            return false;
        if (v.typeId() == QMetaType::Bool)
            return v.toBool();
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (ok)
            return d != 0;
        return !v.toString().isEmpty();
    }
    QVariant logicAnd()
    {
        QVariant left = logicNot();
        while (error.isEmpty() && isOp("and")) {
            ++m_i;
            const QVariant right = logicNot();
            left = truthy(left) && truthy(right);
        }
        return left;
    }
    QVariant logicNot()
    {
        if (isOp("not")) {
            ++m_i;
            return !truthy(logicNot());
        }
        return comparison();
    }
    QVariant comparison()
    {
        const QVariant left = additive();
        static const QStringList ops{"=", "!=", "<", "<=", ">", ">="};
        if (!error.isEmpty() || atEnd() || m_t[m_i].kind != Token::Op || !ops.contains(m_t[m_i].text))
            return left;
        const QString op = m_t[m_i++].text;
        const QVariant right = additive();
        if (left.isNull() || right.isNull()) // SQL-like: comparing with NULL is never true, except NULL = NULL
            return op == QLatin1String("=") ? QVariant(left.isNull() && right.isNull())
                                            : op == QLatin1String("!=") ? QVariant(left.isNull() != right.isNull()) : QVariant(false);
        bool okA = false, okB = false;
        const double x = left.toDouble(&okA), y = right.toDouble(&okB);
        int c = 0;
        if (okA && okB)
            c = x < y ? -1 : x > y ? 1 : 0;
        else
            c = QString::compare(left.toString(), right.toString(), Qt::CaseSensitive);
        if (op == QLatin1String("=")) return c == 0;
        if (op == QLatin1String("!=")) return c != 0;
        if (op == QLatin1String("<")) return c < 0;
        if (op == QLatin1String("<=")) return c <= 0;
        if (op == QLatin1String(">")) return c > 0;
        return c >= 0;
    }
    QVariant additive()
    {
        QVariant left = term();
        while (error.isEmpty() && !atEnd() && m_t[m_i].kind == Token::Op && (m_t[m_i].text == "+" || m_t[m_i].text == "-")) {
            const QString op = m_t[m_i++].text;
            const QVariant right = term();
            left = binary(left, op, right);
        }
        return left;
    }

    QVariant term()
    {
        QVariant left = factor();
        while (error.isEmpty() && !atEnd() && m_t[m_i].kind == Token::Op && (m_t[m_i].text == "*" || m_t[m_i].text == "/")) {
            const QString op = m_t[m_i++].text;
            const QVariant right = factor();
            left = binary(left, op, right);
        }
        return left;
    }
    QVariant factor()
    {
        if (atEnd()) {
            error = QObject::tr("The expression ends too early.");
            return {};
        }
        const Token &t = m_t[m_i++];
        switch (t.kind) {
        case Token::Number:
            return t.number;
        case Token::String:
            return t.text;
        case Token::Field: {
            for (auto it = m_row.cbegin(); it != m_row.cend(); ++it)
                if (it.key().compare(t.text, Qt::CaseInsensitive) == 0)
                    return it.value().isNull() ? QVariant() : it.value();
            error = QObject::tr("Unknown field !%1!.").arg(t.text);
            return {};
        }
        case Token::Op:
            if (t.text == "-") {
                const QVariant v = factor();
                if (v.isNull())
                    return {};
                bool ok = false;
                const double d = v.toDouble(&ok);
                if (!ok)
                    error = QObject::tr("Cannot negate \"%1\".").arg(v.toString());
                return -d;
            }
            break;
        case Token::LParen: {
            const QVariant v = expr();
            if (atEnd() || m_t[m_i].kind != Token::RParen) {
                error = QObject::tr("Missing \")\".");
                return {};
            }
            ++m_i;
            return v;
        }
        case Token::Func:
            if (t.text == QLatin1String("$null"))
                return {};
            return call(t.text);
        case Token::RParen:
        case Token::Comma:
            break;
        }
        error = QObject::tr("Unexpected \"%1\".").arg(t.text);
        return {};
    }
    // name( arg, arg, ... )
    QVariant call(const QString &name)
    {
        if (atEnd() || m_t[m_i].kind != Token::LParen) {
            error = QObject::tr("\"(\" expected after %1.").arg(name);
            return {};
        }
        ++m_i;
        QVariantList args;
        if (!atEnd() && m_t[m_i].kind == Token::RParen) {
            ++m_i;
        } else {
            for (;;) {
                args << expr();
                if (!error.isEmpty())
                    return {};
                if (!atEnd() && m_t[m_i].kind == Token::Comma) {
                    ++m_i;
                    continue;
                }
                if (!atEnd() && m_t[m_i].kind == Token::RParen) {
                    ++m_i;
                    break;
                }
                error = QObject::tr("\")\" expected in %1(...).").arg(name);
                return {};
            }
        }
        auto need = [&](int n) {
            if (args.size() < n)
                error = QObject::tr("%1 needs %2 argument(s).").arg(name).arg(n);
            return args.size() >= n;
        };
        auto num = [&](int i, bool *ok) { return args.value(i).toDouble(ok); };
        auto anyNull = [&](int n) {
            for (int i = 0; i < n && i < args.size(); ++i)
                if (args[i].isNull())
                    return true;
            return false;
        };
        if (name == QLatin1String("$null"))
            return {};
        if (name == QLatin1String("iif") || name == QLatin1String("if")) { // iif(condition, value if true, value if false)
            if (!need(2))
                return {};
            return truthy(args[0]) ? args[1] : args.value(2);
        }
        if (name == QLatin1String("isnull")) {
            if (!need(1))
                return {};
            return args[0].isNull() || args[0].toString().isEmpty();
        }
        if (name == QLatin1String("coalesce")) { // first non-NULL argument
            for (const QVariant &a : args)
                if (!a.isNull() && !a.toString().isEmpty())
                    return a;
            return {};
        }
        if (name == QLatin1String("concat")) {
            QString s;
            for (const QVariant &a : args)
                if (!a.isNull())
                    s += a.typeId() == QMetaType::Double && a.toDouble() == double(qint64(a.toDouble()))
                             ? QString::number(qint64(a.toDouble()))
                             : a.toString();
            return s;
        }
        if (name == QLatin1String("now"))
            return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (name == QLatin1String("today"))
            return QDate::currentDate().toString(Qt::ISODate);
        if (!need(1) || anyNull(1))
            return {};
        const QString s = args[0].toString();
        if (name == QLatin1String("upper")) return s.toUpper();
        if (name == QLatin1String("lower")) return s.toLower();
        if (name == QLatin1String("trim")) return s.trimmed();
        if (name == QLatin1String("len")) return double(s.size());
        if (name == QLatin1String("str") || name == QLatin1String("text")) return s;
        if (name == QLatin1String("title")) {
            QString t = s.toLower();
            bool start = true;
            for (QChar &ch : t) {
                if (start && ch.isLetter())
                    ch = ch.toUpper();
                start = !ch.isLetterOrNumber();
            }
            return t;
        }
        bool ok = false;
        if (name == QLatin1String("left") || name == QLatin1String("right")) {
            if (!need(2))
                return {};
            const int n = int(num(1, &ok));
            return name == QLatin1String("left") ? s.left(n) : s.right(n);
        }
        if (name == QLatin1String("mid")) { // mid(text, start (1-based), length)
            if (!need(2))
                return {};
            const int start = int(num(1, &ok)) - 1;
            return args.size() > 2 ? s.mid(start, int(num(2, &ok))) : s.mid(start);
        }
        if (name == QLatin1String("replace")) {
            if (!need(3))
                return {};
            return QString(s).replace(args[1].toString(), args[2].toString());
        }
        const double x = num(0, &ok);
        if (name == QLatin1String("number") || name == QLatin1String("num")) {
            if (!ok)
                error = QObject::tr("\"%1\" is not a number.").arg(s);
            return ok ? QVariant(x) : QVariant();
        }
        if (!ok) {
            error = QObject::tr("%1 needs a number (\"%2\").").arg(name, s);
            return {};
        }
        if (name == QLatin1String("abs")) return std::abs(x);
        if (name == QLatin1String("floor")) return std::floor(x);
        if (name == QLatin1String("ceil")) return std::ceil(x);
        if (name == QLatin1String("int")) return std::trunc(x);
        if (name == QLatin1String("round")) {
            const int d = args.size() > 1 ? int(args[1].toDouble()) : 0;
            const double f = std::pow(10.0, d);
            return std::round(x * f) / f;
        }
        error = QObject::tr("Unknown function %1(). Available: iif, isnull, upper, lower, title, trim, len, left, right, mid, "
                            "replace, concat, coalesce, str, number, round, abs, floor, ceil, int, now, today.").arg(name);
        return {};
    }

    QVariant binary(const QVariant &a, const QString &op, const QVariant &b)
    {
        if (a.isNull() || b.isNull())
            return {};
        const bool text = a.typeId() == QMetaType::QString || b.typeId() == QMetaType::QString;
        if (op == "+" && text) {
            auto str = [](const QVariant &v) {
                if (v.typeId() == QMetaType::Double && v.toDouble() == double(qint64(v.toDouble())))
                    return QString::number(qint64(v.toDouble()));
                return v.toString();
            };
            return str(a) + str(b); // text on either side: concatenation (Python str + str)
        }
        bool okA = false, okB = false;
        const double x = a.toDouble(&okA), y = b.toDouble(&okB);
        if (!okA || !okB) {
            error = QObject::tr("\"%1\" %2 \"%3\" needs numbers.").arg(a.toString(), op, b.toString());
            return {};
        }
        if (op == "+")
            return x + y;
        if (op == "-")
            return x - y;
        if (op == "*")
            return x * y;
        if (y == 0) {
            error = QObject::tr("Division by zero.");
            return {};
        }
        return x / y;
    }

    const QVector<Token> &m_t;
    const QVariantMap &m_row;
    int m_i = 0;
};
} // namespace

QVariant evaluateExpression(const QString &expr, const QVariantMap &row, bool numericTarget, QString *error)
{
    if (error)
        error->clear();
    const QString e = expr.trimmed();
    if (e.isEmpty())
        return {};
    QVariant result;
    const auto tokens = tokenize(e);
    if (!tokens || tokens->isEmpty()) {
        result = e; // a literal value
    } else {
        Parser p(*tokens, row);
        result = p.expr();
        if (p.error.isEmpty() && !p.atEnd())
            p.error = QObject::tr("Unexpected text after the expression.");
        if (!p.error.isEmpty()) {
            if (error)
                *error = p.error;
            return {};
        }
    }
    if (result.typeId() == QMetaType::Bool)
        result = result.toBool() ? 1.0 : 0.0;
    if (numericTarget && !result.isNull()) {
        bool ok = false;
        const double d = result.toDouble(&ok);
        if (!ok) {
            if (error)
                *error = QObject::tr("\"%1\" is not a number.").arg(result.toString());
            return {};
        }
        return d;
    }
    if (!result.isNull() && result.typeId() == QMetaType::Double) {
        const double d = result.toDouble();
        if (d == double(qint64(d)))
            return QString::number(qint64(d)); // 3 not 3.0 in a text field
        return QString::number(d, 'g', 15);
    }
    return result;
}

} // namespace cartova
