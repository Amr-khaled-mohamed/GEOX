#include "symbology/Cim.h"

#include <QFont>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QLineF>
#include <QPainter>
#include <QPainterPathStroker>
#include <QRandomGenerator>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace cartova::cim {

namespace {
constexpr double kPi = 3.14159265358979323846;

QString typeOf(const QJsonObject &o) { return o.value(QLatin1String("type")).toString(); }
bool enabled(const QJsonObject &layer) { return layer.value(QLatin1String("enable")).toBool(true); }
QJsonArray layersOf(const QJsonObject &sym) { return sym.value(QLatin1String("symbolLayers")).toArray(); }

// --- colours ---------------------------------------------------------------
QColor fromLab(double L, double a, double b, int alpha)
{
    auto finv = [](double t) { return t > 6.0 / 29 ? t * t * t : 3 * (6.0 / 29) * (6.0 / 29) * (t - 4.0 / 29); };
    const double fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
    const double X = 0.95047 * finv(fx), Y = finv(fy), Z = 1.08883 * finv(fz);
    auto gamma = [](double c) { return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055; };
    const double r = gamma(3.2406 * X - 1.5372 * Y - 0.4986 * Z), g = gamma(-0.9689 * X + 1.8758 * Y + 0.0415 * Z),
                 bb = gamma(0.0557 * X - 0.2040 * Y + 1.0570 * Z);
    auto c8 = [](double v) { return std::clamp(int(std::round(v * 255)), 0, 255); };
    return QColor(c8(r), c8(g), c8(bb), alpha);
}

// --- geometry helpers -------------------------------------------------------
QVector<QPolygonF> subpaths(const QPainterPath &path)
{
    QVector<QPolygonF> out;
    for (const QPolygonF &poly : path.toSubpathPolygons())
        if (poly.size() >= 2)
            out.append(poly);
    return out;
}

double polyLength(const QPolygonF &poly)
{
    double s = 0;
    for (int i = 1; i < poly.size(); ++i)
        s += QLineF(poly[i - 1], poly[i]).length();
    return s;
}

// Point and direction (degrees, Qt screen angle) at distance d along the polyline.
bool pointAlong(const QPolygonF &poly, double d, QPointF *pt, double *angle)
{
    for (int i = 1; i < poly.size(); ++i) {
        const QLineF seg(poly[i - 1], poly[i]);
        const double len = seg.length();
        if (d <= len || i == poly.size() - 1) {
            const double t = len > 0 ? std::clamp(d / len, 0.0, 1.0) : 0;
            *pt = seg.pointAt(t);
            *angle = -seg.angle(); // Qt: counter-clockwise degrees; screen rotation is clockwise
            return true;
        }
        d -= len;
    }
    return false;
}

QPolygonF offsetPolyline(const QPolygonF &poly, double d)
{
    if (std::abs(d) < 1e-9 || poly.size() < 2)
        return poly;
    QPolygonF out;
    for (int i = 0; i < poly.size(); ++i) {
        QPointF n(0, 0);
        auto normal = [](const QPointF &a, const QPointF &b) {
            const QPointF v = b - a;
            const double l = std::hypot(v.x(), v.y());
            return l > 0 ? QPointF(-v.y() / l, v.x() / l) : QPointF();
        };
        if (i > 0)
            n += normal(poly[i - 1], poly[i]);
        if (i + 1 < poly.size())
            n += normal(poly[i], poly[i + 1]);
        const double l = std::hypot(n.x(), n.y());
        if (l > 0)
            n /= l;
        // Keep the offset distance at corners (miter, limited).
        double scale = 1;
        if (i > 0 && i + 1 < poly.size()) {
            const QPointF n1 = normal(poly[i - 1], poly[i]);
            const double cosHalf = n.x() * n1.x() + n.y() * n1.y();
            scale = cosHalf > 0.25 ? 1 / cosHalf : 4;
        }
        out << poly[i] - n * d * scale; // positive offset: to the right of the direction (Pro)
    }
    return out;
}

// Esri JSON geometry (frame coordinates) -> path. Curves: "b" cubic Bézier, "c" arc through a
// point, "a" elliptic arc (circular approximation).
void addCurveSequence(QPainterPath &path, const QJsonArray &seq, bool close)
{
    bool started = false;
    QPointF last;
    for (const QJsonValue &v : seq) {
        if (v.isArray()) {
            const QJsonArray a = v.toArray();
            const QPointF pt(a.at(0).toDouble(), a.at(1).toDouble());
            if (!started)
                path.moveTo(pt);
            else
                path.lineTo(pt);
            started = true;
            last = pt;
            continue;
        }
        const QJsonObject o = v.toObject();
        if (o.contains(QLatin1String("b"))) {
            const QJsonArray b = o.value(QLatin1String("b")).toArray();
            auto P = [&](int i) { return QPointF(b.at(i).toArray().at(0).toDouble(), b.at(i).toArray().at(1).toDouble()); };
            path.cubicTo(P(1), P(2), P(0));
            last = P(0);
        } else if (o.contains(QLatin1String("c"))) {
            const QJsonArray c = o.value(QLatin1String("c")).toArray();
            const QPointF end(c.at(0).toArray().at(0).toDouble(), c.at(0).toArray().at(1).toDouble());
            const QPointF mid(c.at(1).toArray().at(0).toDouble(), c.at(1).toArray().at(1).toDouble());
            // Circle through last, mid, end.
            const QPointF a = last, b = mid, cc = end;
            const double d = 2 * (a.x() * (b.y() - cc.y()) + b.x() * (cc.y() - a.y()) + cc.x() * (a.y() - b.y()));
            if (std::abs(d) < 1e-12) {
                path.lineTo(end);
            } else {
                auto sq = [](const QPointF &p) { return p.x() * p.x() + p.y() * p.y(); };
                const QPointF o2((sq(a) * (b.y() - cc.y()) + sq(b) * (cc.y() - a.y()) + sq(cc) * (a.y() - b.y())) / d,
                                 (sq(a) * (cc.x() - b.x()) + sq(b) * (a.x() - cc.x()) + sq(cc) * (b.x() - a.x())) / d);
                const double r = std::hypot(a.x() - o2.x(), a.y() - o2.y());
                auto ang = [&](const QPointF &p) { return std::atan2(p.y() - o2.y(), p.x() - o2.x()); };
                auto norm = [](double x) { while (x < 0) x += 2 * kPi; while (x >= 2 * kPi) x -= 2 * kPi; return x; };
                const double a0 = ang(a), tb = norm(ang(b) - a0), tc = norm(ang(cc) - a0);
                const double sweep = tb < tc ? tc : -(2 * kPi - tc);
                const int n = std::max(8, int(std::abs(sweep) / (kPi / 36)));
                for (int i = 1; i <= n; ++i) {
                    const double t = a0 + sweep * i / n;
                    path.lineTo(o2 + QPointF(std::cos(t), std::sin(t)) * r);
                }
            }
            last = end;
        } else if (o.contains(QLatin1String("a"))) {
            const QJsonArray a = o.value(QLatin1String("a")).toArray();
            const QPointF end(a.at(0).toArray().at(0).toDouble(), a.at(0).toArray().at(1).toDouble());
            const QPointF ctr(a.at(1).toArray().at(0).toDouble(), a.at(1).toArray().at(1).toDouble());
            const bool minor = a.at(2).toInt() == 1, ccw = a.at(3).toInt() == 1;
            const double r = std::hypot(last.x() - ctr.x(), last.y() - ctr.y());
            double a0 = std::atan2(last.y() - ctr.y(), last.x() - ctr.x()), a1 = std::atan2(end.y() - ctr.y(), end.x() - ctr.x());
            double sweep = a1 - a0;
            if (ccw && sweep <= 0)
                sweep += 2 * kPi;
            if (!ccw && sweep >= 0)
                sweep -= 2 * kPi;
            if (end == last)
                sweep = ccw ? 2 * kPi : -2 * kPi;
            Q_UNUSED(minor);
            const int n = std::max(8, int(std::abs(sweep) / (kPi / 36)));
            for (int i = 1; i <= n; ++i) {
                const double t = a0 + sweep * i / n;
                path.lineTo(ctr + QPointF(std::cos(t), std::sin(t)) * r);
            }
            last = end;
        }
    }
    if (close && started)
        path.closeSubpath();
}

QPainterPath geometryPath(const QJsonObject &g, bool *isPoint, QPointF *point)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    *isPoint = false;
    if (g.contains(QLatin1String("x"))) {
        *isPoint = true;
        *point = QPointF(g.value(QLatin1String("x")).toDouble(), g.value(QLatin1String("y")).toDouble());
        return path;
    }
    for (const char *key : {"rings", "curveRings"})
        for (const QJsonValue &ring : g.value(QLatin1String(key)).toArray())
            addCurveSequence(path, ring.toArray(), true);
    for (const char *key : {"paths", "curvePaths"})
        for (const QJsonValue &pp : g.value(QLatin1String(key)).toArray())
            addCurveSequence(path, pp.toArray(), false);
    if (g.contains(QLatin1String("xmin"))) // envelope
        path.addRect(QRectF(QPointF(g.value("xmin").toDouble(), g.value("ymin").toDouble()),
                            QPointF(g.value("xmax").toDouble(), g.value("ymax").toDouble())));
    return path;
}

// --- strokes ---------------------------------------------------------------
QVector<double> dashTemplate(const QJsonArray &effects)
{
    for (const QJsonValue &e : effects) {
        const QJsonObject o = e.toObject();
        if (typeOf(o) == QLatin1String("CIMGeometricEffectDashes")) {
            QVector<double> t;
            for (const QJsonValue &v : o.value(QLatin1String("dashTemplate")).toArray())
                t << v.toDouble();
            return t;
        }
    }
    return {};
}

double offsetOf(const QJsonArray &effects)
{
    double d = 0;
    for (const QJsonValue &e : effects) {
        const QJsonObject o = e.toObject();
        if (typeOf(o) == QLatin1String("CIMGeometricEffectOffset"))
            d += o.value(QLatin1String("offset")).toDouble();
    }
    return d;
}

void strokeLayer(QPainter &p, const QJsonObject &layer, const QVector<QPolygonF> &lines, double pxPerPt, bool closed)
{
    const QColor c = color(layer.value(QLatin1String("color")));
    if (c.alpha() == 0)
        return;
    const double w = layer.value(QLatin1String("width")).toDouble(1) * pxPerPt;
    QPen pen(c, std::max(w, 0.0));
    if (w <= 0.01)
        pen.setCosmetic(true), pen.setWidthF(1);
    const QString cap = layer.value(QLatin1String("capStyle")).toString();
    pen.setCapStyle(cap == QLatin1String("Butt") ? Qt::FlatCap : cap == QLatin1String("Square") ? Qt::SquareCap : Qt::RoundCap);
    const QString join = layer.value(QLatin1String("joinStyle")).toString();
    pen.setJoinStyle(join == QLatin1String("Miter") ? Qt::MiterJoin : join == QLatin1String("Bevel") ? Qt::BevelJoin : Qt::RoundJoin);
    const QJsonArray effects = layer.value(QLatin1String("effects")).toArray();
    const QVector<double> dashes = dashTemplate(effects);
    if (!dashes.isEmpty() && pen.widthF() > 0) {
        QVector<qreal> pattern;
        for (double d : dashes)
            pattern << std::max(0.01, d * pxPerPt / pen.widthF());
        if (pattern.size() % 2)
            pattern << pattern.last();
        pen.setDashPattern(pattern);
    }
    const double off = offsetOf(effects) * pxPerPt;
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    for (const QPolygonF &l : lines) {
        const QPolygonF o = offsetPolyline(l, off);
        if (closed)
            p.drawPolygon(o);
        else
            p.drawPolyline(o);
    }
}

// --- markers ---------------------------------------------------------------
void drawMarkerLayer(QPainter &p, const QJsonObject &layer, const QPointF &pos, double pxPerPt, double rotationDeg);

void drawVectorMarker(QPainter &p, const QJsonObject &layer, const QPointF &pos, double pxPerPt, double rotationDeg)
{
    const double size = layer.value(QLatin1String("size")).toDouble(6);
    const QJsonObject fr = layer.value(QLatin1String("frame")).toObject();
    QRectF frame(QPointF(fr.value("xmin").toDouble(), fr.value("ymin").toDouble()), QPointF(fr.value("xmax").toDouble(), fr.value("ymax").toDouble()));
    const QJsonArray graphics = layer.value(QLatin1String("markerGraphics")).toArray();
    if (frame.height() <= 0 && frame.width() <= 0) {
        // No frame: the extent of the graphics.
        QRectF ext;
        for (const QJsonValue &g : graphics) {
            bool pt;
            QPointF ptv;
            const QPainterPath gp = geometryPath(g.toObject().value(QLatin1String("geometry")).toObject(), &pt, &ptv);
            ext = ext.united(pt ? QRectF(ptv, QSizeF(0, 0)) : gp.boundingRect());
        }
        frame = ext.isNull() ? QRectF(-1, -1, 2, 2) : ext;
    }
    const bool byX = layer.value(QLatin1String("dominantSizeAxis3D")).toString() == QLatin1String("X");
    const double frameSize = byX ? frame.width() : frame.height();
    const double k = frameSize > 0 ? size * pxPerPt / frameSize : pxPerPt; // frame unit -> px
    const QJsonObject anchor = layer.value(QLatin1String("anchorPoint")).toObject();
    QPointF anchorFrame = frame.center();
    if (layer.value(QLatin1String("anchorPointUnits")).toString() == QLatin1String("Absolute"))
        anchorFrame += QPointF(anchor.value("x").toDouble(), anchor.value("y").toDouble()) * (pxPerPt / k);
    else
        anchorFrame += QPointF(anchor.value("x").toDouble() * frame.width(), anchor.value("y").toDouble() * frame.height());
    const double rot = rotationDeg + layer.value(QLatin1String("rotation")).toDouble();
    const QPointF offset(layer.value(QLatin1String("offsetX")).toDouble() * pxPerPt, -layer.value(QLatin1String("offsetY")).toDouble() * pxPerPt);
    QTransform t;
    t.translate(pos.x(), pos.y());
    t.rotate(-rot);
    t.translate(offset.x(), offset.y());
    t.scale(k, -k);
    t.translate(-anchorFrame.x(), -anchorFrame.y());
    const bool proportional = layer.value(QLatin1String("scaleSymbolsProportionally")).toBool(true);
    const double innerPxPerPt = proportional && frameSize > 0 ? pxPerPt * size / frameSize : pxPerPt;
    for (const QJsonValue &gv : graphics) {
        const QJsonObject g = gv.toObject();
        const QJsonObject sym = g.value(QLatin1String("symbol")).toObject();
        bool isPt = false;
        QPointF ptv;
        const QPainterPath gp = geometryPath(g.value(QLatin1String("geometry")).toObject(), &isPt, &ptv);
        switch (kindOf(sym)) {
        case Kind::Polygon:
            drawPolygon(p, sym, t.map(gp), innerPxPerPt);
            break;
        case Kind::Line:
            drawLine(p, sym, t.map(gp), innerPxPerPt);
            break;
        case Kind::Point:
            drawPoint(p, sym, t.map(isPt ? ptv : gp.boundingRect().center()), innerPxPerPt, rot);
            break;
        case Kind::Text: {
            const QString text = g.value(QLatin1String("textString")).toString();
            if (!text.isEmpty() && isPt) {
                QFont f(sym.value(QLatin1String("fontFamilyName")).toString(QStringLiteral("Arial")));
                f.setPixelSize(std::max(1, int(sym.value(QLatin1String("height")).toDouble(8) * innerPxPerPt)));
                p.setFont(f);
                p.setPen(primaryColor(sym));
                p.drawText(t.map(ptv), text);
            }
            break;
        }
        default:
            break;
        }
    }
}

void drawCharacterMarker(QPainter &p, const QJsonObject &layer, const QPointF &pos, double pxPerPt, double rotationDeg)
{
    const int code = layer.value(QLatin1String("characterIndex")).toInt();
    const double size = layer.value(QLatin1String("size")).toDouble(10) * pxPerPt;
    if (size < 0.5)
        return;
    QFont f(layer.value(QLatin1String("fontFamilyName")).toString(QStringLiteral("ESRI Default Marker")));
    f.setPixelSize(std::max(1, int(std::round(size))));
    const QString style = layer.value(QLatin1String("fontStyleName")).toString();
    if (style.contains(QLatin1String("Bold"), Qt::CaseInsensitive))
        f.setBold(true);
    if (style.contains(QLatin1String("Italic"), Qt::CaseInsensitive))
        f.setItalic(true);
    QPainterPath glyph;
    glyph.addText(0, 0, f, QString(QChar(char16_t(code))));
    const QRectF bb = glyph.boundingRect();
    const double rot = rotationDeg + layer.value(QLatin1String("rotation")).toDouble();
    QTransform t;
    t.translate(pos.x(), pos.y());
    t.rotate(-rot);
    t.translate(layer.value(QLatin1String("offsetX")).toDouble() * pxPerPt, -layer.value(QLatin1String("offsetY")).toDouble() * pxPerPt);
    t.scale(layer.value(QLatin1String("scaleX")).toDouble(1), 1);
    t.translate(-bb.center().x(), -bb.center().y());
    const QPainterPath placed = t.map(glyph);
    const QJsonObject sym = layer.value(QLatin1String("symbol")).toObject();
    if (!sym.isEmpty()) {
        drawPolygon(p, sym, placed, pxPerPt);
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::black);
        p.drawPath(placed);
    }
}

QImage dataImage(const QString &url)
{
    const int comma = url.indexOf(QLatin1Char(','));
    if (!url.startsWith(QLatin1String("data:")) || comma < 0)
        return {};
    return QImage::fromData(QByteArray::fromBase64(url.mid(comma + 1).toLatin1()));
}

void drawPictureMarker(QPainter &p, const QJsonObject &layer, const QPointF &pos, double pxPerPt, double rotationDeg)
{
    const QImage img = dataImage(layer.value(QLatin1String("url")).toString());
    if (img.isNull())
        return;
    const double h = layer.value(QLatin1String("size")).toDouble(10) * pxPerPt;
    const double w = img.height() > 0 ? h * img.width() / img.height() * layer.value(QLatin1String("scaleX")).toDouble(1) : h;
    p.save();
    p.translate(pos);
    p.rotate(-(rotationDeg + layer.value(QLatin1String("rotation")).toDouble()));
    p.translate(layer.value(QLatin1String("offsetX")).toDouble() * pxPerPt, -layer.value(QLatin1String("offsetY")).toDouble() * pxPerPt);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRectF(-w / 2, -h / 2, w, h), img);
    p.restore();
}

void drawMarkerLayer(QPainter &p, const QJsonObject &layer, const QPointF &pos, double pxPerPt, double rotationDeg)
{
    const QString t = typeOf(layer);
    if (t == QLatin1String("CIMVectorMarker"))
        drawVectorMarker(p, layer, pos, pxPerPt, rotationDeg);
    else if (t == QLatin1String("CIMCharacterMarker"))
        drawCharacterMarker(p, layer, pos, pxPerPt, rotationDeg);
    else if (t == QLatin1String("CIMPictureMarker"))
        drawPictureMarker(p, layer, pos, pxPerPt, rotationDeg);
}

bool isMarker(const QJsonObject &layer)
{
    const QString t = typeOf(layer);
    return t == QLatin1String("CIMVectorMarker") || t == QLatin1String("CIMCharacterMarker") || t == QLatin1String("CIMPictureMarker");
}

// Marker positions along lines (marker placements of line and polygon symbols).
void placeOnLines(QPainter &p, const QJsonObject &layer, const QVector<QPolygonF> &lines, double pxPerPt)
{
    const QJsonObject pl = layer.value(QLatin1String("markerPlacement")).toObject();
    const QString t = typeOf(pl);
    const bool angleToLine = pl.value(QLatin1String("angleToLine")).toBool(true);
    const double sideOffset = pl.value(QLatin1String("offset")).toDouble() * pxPerPt;
    auto put = [&](const QPolygonF &line, double d) {
        QPointF pt;
        double ang = 0;
        if (!pointAlong(line, d, &pt, &ang))
            return;
        if (sideOffset != 0) {
            const double r = ang * kPi / 180;
            pt += QPointF(-std::sin(r), std::cos(r)) * sideOffset; // right of the line
        }
        drawMarkerLayer(p, layer, pt, pxPerPt, angleToLine ? -ang : 0);
    };
    for (const QPolygonF &line : lines) {
        const double len = polyLength(line);
        if (len <= 0)
            continue;
        if (t == QLatin1String("CIMMarkerPlacementAtExtremities")) {
            const QString which = pl.value(QLatin1String("extremityPlacement")).toString(QStringLiteral("Both"));
            const double off = pl.value(QLatin1String("offsetAlongLine")).toDouble() * pxPerPt;
            if (which != QLatin1String("JustEnd"))
                put(line, off);
            if (which != QLatin1String("JustBegin")) {
                QPolygonF rev(line.rbegin(), line.rend());
                put(rev, off);
            }
        } else if (t == QLatin1String("CIMMarkerPlacementOnLine")) {
            const QString rel = pl.value(QLatin1String("relativeTo")).toString(QStringLiteral("LineMiddle"));
            const double off = pl.value(QLatin1String("startPointOffset")).toDouble() * pxPerPt;
            const double d = rel == QLatin1String("LineBeginning") ? off : rel == QLatin1String("LineEnd") ? len - off : len / 2 + off;
            put(line, std::clamp(d, 0.0, len));
        } else if (t == QLatin1String("CIMMarkerPlacementAtRatioPositions")) {
            for (const QJsonValue &r : pl.value(QLatin1String("positionArray")).toArray())
                put(line, std::clamp(r.toDouble(), 0.0, 1.0) * len);
        } else if (t == QLatin1String("CIMMarkerPlacementOnVertices")) {
            double d = 0;
            const bool ends = pl.value(QLatin1String("placeOnEndPoints")).toBool(true);
            for (int i = 0; i < line.size(); ++i) {
                if (i > 0)
                    d += QLineF(line[i - 1], line[i]).length();
                if (!ends && (i == 0 || i == line.size() - 1))
                    continue;
                put(line, d);
            }
        } else { // along the line at intervals (AlongLineSameSize / VariableSize / Random...)
            QVector<double> tpl;
            for (const QJsonValue &v : pl.value(QLatin1String("placementTemplate")).toArray())
                tpl << std::max(0.5, v.toDouble() * pxPerPt);
            if (tpl.isEmpty())
                tpl << 10 * pxPerPt;
            const bool halfGap = pl.value(QLatin1String("endings")).toString() == QLatin1String("WithHalfGap");
            double d = halfGap ? tpl[0] / 2 : 0;
            int i = 0, guard = 0;
            while (d <= len + 1e-6 && guard++ < 5000) {
                put(line, d);
                d += tpl[i++ % tpl.size()];
            }
        }
    }
}

void placeInPolygon(QPainter &p, const QJsonObject &layer, const QPainterPath &path, double pxPerPt)
{
    const QJsonObject pl = layer.value(QLatin1String("markerPlacement")).toObject();
    const QString t = typeOf(pl);
    if (t == QLatin1String("CIMMarkerPlacementPolygonCenter")) {
        const QRectF b = path.boundingRect();
        QPointF c = b.center();
        if (!path.contains(c)) { // a point inside, near the centre
            for (double f = 0.1; f < 0.5 && !path.contains(c); f += 0.1)
                for (const QPointF &d : {QPointF(f, 0), QPointF(-f, 0), QPointF(0, f), QPointF(0, -f)})
                    if (path.contains(b.center() + QPointF(d.x() * b.width(), d.y() * b.height()))) {
                        c = b.center() + QPointF(d.x() * b.width(), d.y() * b.height());
                        break;
                    }
        }
        drawMarkerLayer(p, layer, c + QPointF(pl.value("offsetX").toDouble() * pxPerPt, -pl.value("offsetY").toDouble() * pxPerPt), pxPerPt, 0);
        return;
    }
    if (t == QLatin1String("CIMMarkerPlacementInsidePolygon")) {
        const double sx = std::max(2.0, pl.value(QLatin1String("stepX")).toDouble(16) * pxPerPt);
        const double sy = std::max(2.0, pl.value(QLatin1String("stepY")).toDouble(16) * pxPerPt);
        const bool random = pl.value(QLatin1String("gridType")).toString().startsWith(QLatin1String("Random"));
        const bool shift = pl.value(QLatin1String("shiftOddRows")).toBool(false);
        const QRectF b = path.boundingRect();
        p.save();
        p.setClipPath(path, Qt::IntersectClip);
        int row = 0, guard = 0;
        QRandomGenerator rng(42);
        for (double y = b.top(); y <= b.bottom() + sy && guard < 20000; y += sy, ++row)
            for (double x = b.left() + (shift && row % 2 ? sx / 2 : 0); x <= b.right() + sx && guard < 20000; x += sx, ++guard) {
                QPointF pt(x, y);
                if (random)
                    pt += QPointF((rng.generateDouble() - 0.5) * sx * 0.6, (rng.generateDouble() - 0.5) * sy * 0.6);
                if (pl.value(QLatin1String("clipping")).toString() != QLatin1String("ClipAtBoundary") && !path.contains(pt))
                    continue;
                drawMarkerLayer(p, layer, pt, pxPerPt, 0);
            }
        p.restore();
        return;
    }
    placeOnLines(p, layer, subpaths(path), pxPerPt); // markers on the outline
}

void hatchFill(QPainter &p, const QJsonObject &layer, const QPainterPath &path, double pxPerPt)
{
    const QJsonObject lineSym = layer.value(QLatin1String("lineSymbol")).toObject();
    const double sep = std::max(1.5, layer.value(QLatin1String("separation")).toDouble(5) * pxPerPt);
    const double rot = layer.value(QLatin1String("rotation")).toDouble();
    const double offX = layer.value(QLatin1String("offsetX")).toDouble() * pxPerPt;
    const QRectF b = path.boundingRect();
    const double r = std::hypot(b.width(), b.height()) / 2 + sep;
    const QPointF c = b.center();
    QTransform t;
    t.translate(c.x(), c.y());
    t.rotate(-rot);
    QPainterPath lines;
    for (double y = -r + std::fmod(offX, sep); y <= r; y += sep) {
        lines.moveTo(t.map(QPointF(-r, y)));
        lines.lineTo(t.map(QPointF(r, y)));
    }
    p.save();
    p.setClipPath(path, Qt::IntersectClip);
    drawLine(p, lineSym, lines, pxPerPt);
    p.restore();
}

void pictureFill(QPainter &p, const QJsonObject &layer, const QPainterPath &path, double pxPerPt)
{
    QImage img = dataImage(layer.value(QLatin1String("url")).toString());
    if (img.isNull())
        return;
    const double h = std::max(2.0, layer.value(QLatin1String("height")).toDouble(16) * pxPerPt);
    img = img.scaledToHeight(int(std::ceil(h)), Qt::SmoothTransformation);
    p.save();
    p.setClipPath(path, Qt::IntersectClip);
    p.fillRect(path.boundingRect(), QBrush(img));
    p.restore();
}
} // namespace

// ---------------------------------------------------------------------------
QColor color(const QJsonValue &v)
{
    const QJsonObject o = v.toObject();
    const QJsonArray a = o.value(QLatin1String("values")).toArray();
    const QString t = typeOf(o);
    auto val = [&](int i, double d = 0) { return a.size() > i ? a.at(i).toDouble() : d; };
    auto alphaAt = [&](int i) { return std::clamp(int(std::round(val(i, 100) * 2.55)), 0, 255); };
    if (t == QLatin1String("CIMRGBColor"))
        return QColor(int(val(0)), int(val(1)), int(val(2)), alphaAt(3));
    if (t == QLatin1String("CIMCMYKColor")) {
        const double c = val(0) / 100, m = val(1) / 100, y = val(2) / 100, k = val(3) / 100;
        return QColor(int(255 * (1 - c) * (1 - k)), int(255 * (1 - m) * (1 - k)), int(255 * (1 - y) * (1 - k)), alphaAt(4));
    }
    if (t == QLatin1String("CIMHSVColor"))
        return QColor::fromHsvF(std::fmod(val(0), 360.0) / 360.0, val(1) / 100, val(2) / 100, val(3, 100) / 100);
    if (t == QLatin1String("CIMHSLColor"))
        return QColor::fromHslF(std::fmod(val(0), 360.0) / 360.0, val(1) / 100, val(2) / 100, val(3, 100) / 100);
    if (t == QLatin1String("CIMGrayColor"))
        return QColor(int(val(0)), int(val(0)), int(val(0)), alphaAt(1));
    if (t == QLatin1String("CIMLABColor"))
        return fromLab(val(0), val(1), val(2), alphaAt(3));
    if (a.size() >= 3)
        return QColor(int(val(0)), int(val(1)), int(val(2)), a.size() > 3 ? alphaAt(3) : 255);
    return QColor(128, 128, 128);
}

Kind kindOf(const QJsonObject &s)
{
    const QString t = typeOf(s);
    if (t == QLatin1String("CIMPointSymbol"))
        return Kind::Point;
    if (t == QLatin1String("CIMLineSymbol"))
        return Kind::Line;
    if (t == QLatin1String("CIMPolygonSymbol"))
        return Kind::Polygon;
    if (t == QLatin1String("CIMTextSymbol"))
        return Kind::Text;
    return Kind::Other;
}

void drawPoint(QPainter &p, const QJsonObject &sym, const QPointF &pos, double pxPerPt, double rotationDeg)
{
    const QJsonArray layers = layersOf(sym);
    const double angle = rotationDeg + sym.value(QLatin1String("angle")).toDouble();
    for (int i = layers.size() - 1; i >= 0; --i) { // first layer is on top
        const QJsonObject l = layers.at(i).toObject();
        if (enabled(l) && isMarker(l))
            drawMarkerLayer(p, l, pos, pxPerPt, angle);
    }
}

void drawLine(QPainter &p, const QJsonObject &sym, const QPainterPath &path, double pxPerPt)
{
    const QJsonArray layers = layersOf(sym);
    const QVector<QPolygonF> lines = subpaths(path);
    for (int i = layers.size() - 1; i >= 0; --i) {
        const QJsonObject l = layers.at(i).toObject();
        if (!enabled(l))
            continue;
        if (typeOf(l) == QLatin1String("CIMSolidStroke"))
            strokeLayer(p, l, lines, pxPerPt, false);
        else if (isMarker(l))
            placeOnLines(p, l, lines, pxPerPt);
    }
}

void drawPolygon(QPainter &p, const QJsonObject &sym, const QPainterPath &path, double pxPerPt)
{
    const QJsonArray layers = layersOf(sym);
    QPainterPath area = path;
    area.setFillRule(Qt::OddEvenFill);
    for (int i = layers.size() - 1; i >= 0; --i) {
        const QJsonObject l = layers.at(i).toObject();
        if (!enabled(l))
            continue;
        const QString t = typeOf(l);
        if (t == QLatin1String("CIMSolidFill")) {
            p.setPen(Qt::NoPen);
            p.setBrush(color(l.value(QLatin1String("color"))));
            p.drawPath(area);
        } else if (t == QLatin1String("CIMGradientFill")) {
            p.setPen(Qt::NoPen);
            p.setBrush(primaryColor(QJsonObject{{"type", "CIMPolygonSymbol"}, {"symbolLayers", QJsonArray{l}}}));
            p.drawPath(area);
        } else if (t == QLatin1String("CIMHatchFill")) {
            hatchFill(p, l, area, pxPerPt);
        } else if (t == QLatin1String("CIMPictureFill")) {
            pictureFill(p, l, area, pxPerPt);
        } else if (t == QLatin1String("CIMSolidStroke")) {
            strokeLayer(p, l, subpaths(area), pxPerPt, true);
        } else if (isMarker(l)) {
            placeInPolygon(p, l, area, pxPerPt);
        }
    }
}

QColor primaryColor(const QJsonObject &sym)
{
    const QJsonArray layers = layersOf(sym);
    for (const char *want : {"CIMSolidFill", "CIMSolidStroke"})
        for (const QJsonValue &v : layers) {
            const QJsonObject l = v.toObject();
            if (enabled(l) && typeOf(l) == QLatin1String(want))
                return color(l.value(QLatin1String("color")));
        }
    for (const QJsonValue &v : layers) {
        const QJsonObject l = v.toObject();
        if (typeOf(l) == QLatin1String("CIMGradientFill")) {
            const QJsonObject ramp = l.value(QLatin1String("colorRamp")).toObject();
            for (const char *k : {"fromColor", "toColor"})
                if (ramp.contains(QLatin1String(k)))
                    return color(ramp.value(QLatin1String(k)));
        }
        if (typeOf(l) == QLatin1String("CIMVectorMarker"))
            for (const QJsonValue &g : l.value(QLatin1String("markerGraphics")).toArray())
                return primaryColor(g.toObject().value(QLatin1String("symbol")).toObject());
        if (typeOf(l) == QLatin1String("CIMCharacterMarker"))
            return primaryColor(l.value(QLatin1String("symbol")).toObject());
        if (typeOf(l) == QLatin1String("CIMHatchFill"))
            return primaryColor(l.value(QLatin1String("lineSymbol")).toObject());
    }
    if (sym.contains(QLatin1String("symbol")))
        return primaryColor(sym.value(QLatin1String("symbol")).toObject());
    return QColor(128, 128, 128);
}

double nominalSize(const QJsonObject &sym)
{
    double s = 0;
    for (const QJsonValue &v : layersOf(sym)) {
        const QJsonObject l = v.toObject();
        if (!enabled(l))
            continue;
        if (isMarker(l))
            s = std::max(s, l.value(QLatin1String("size")).toDouble());
        else if (typeOf(l) == QLatin1String("CIMSolidStroke"))
            s = std::max(s, l.value(QLatin1String("width")).toDouble());
    }
    if (kindOf(sym) == Kind::Text)
        s = sym.value(QLatin1String("height")).toDouble(10);
    return s;
}

QImage preview(const QJsonObject &sym, const QSize &size, qreal dpr)
{
    QImage img(size * dpr, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF r(2, 2, size.width() - 4, size.height() - 4);
    const double basePx = 96.0 / 72.0;
    switch (kindOf(sym)) {
    case Kind::Point: {
        // Pro's gallery: markers drawn at their size, shrunk to fit the cell.
        const double nom = std::max(1.0, nominalSize(sym));
        const double px = std::min(basePx * 3, std::min(r.width(), r.height()) * 0.7 / nom); // enlarged like Pro's gallery
        drawPoint(p, sym, r.center(), px);
        break;
    }
    case Kind::Line: {
        const double nom = std::max(1.0, nominalSize(sym));
        const double px = std::min(basePx, r.height() * 0.45 / nom);
        QPainterPath path;
        path.moveTo(r.left() + 4, r.center().y());
        path.lineTo(r.right() - 4, r.center().y());
        drawLine(p, sym, path, px);
        break;
    }
    case Kind::Polygon: {
        QPainterPath path;
        path.addRoundedRect(r.adjusted(3, 3, -3, -3), 3, 3);
        drawPolygon(p, sym, path, basePx);
        break;
    }
    case Kind::Text: {
        QFont f(sym.value(QLatin1String("fontFamilyName")).toString(QStringLiteral("Arial")));
        f.setPixelSize(std::max(8, int(r.height() * 0.5)));
        p.setFont(f);
        p.setPen(primaryColor(sym));
        p.drawText(r, Qt::AlignCenter, QStringLiteral("AaBb"));
        break;
    }
    default:
        break;
    }
    return img;
}

} // namespace cartova::cim
