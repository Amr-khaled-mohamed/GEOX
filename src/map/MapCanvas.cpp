#define _USE_MATH_DEFINES
#include "map/MapCanvas.h"
#include "map/TileLayer.h"
#include <functional>
#include <QPainterPath>

#include "core/Crs.h"
#include "edit/Sketch.h"
#include "edit/Snapping.h"
#include "edit/Tracer.h"
#include "edit/VertexEditor.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QContextMenuEvent>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QtMath>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QWheelEvent>
#include <array>
#include <cmath>

namespace cartova {

namespace {
constexpr double kMinUpp = 1e-9;
constexpr double kWheelStep = 1.25;
} // namespace

MapCanvas::MapCanvas(QWidget *parent) : QWidget(parent), m_historyTimer(new QTimer(this))
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setLayoutDirection(Qt::LeftToRight); // the map is always LTR, even in an RTL UI
    setAttribute(Qt::WA_OpaquePaintEvent);
    // Basemap tiles arrive in the background: redraw (at most every 120 ms, not while dragging).
    auto *tileTimer = new QTimer(this);
    tileTimer->setSingleShot(true);
    tileTimer->setInterval(120);
    connect(tileTimer, &QTimer::timeout, this, [this, tileTimer] {
        if (m_panning) {
            tileTimer->start();
            return;
        }
        refresh();
    });
    connect(TileFetcher::instance(), &TileFetcher::tileReady, this, [tileTimer] {
        if (!tileTimer->isActive())
            tileTimer->start();
    });
    setMinimumSize(200, 150);
    setCursor(Qt::OpenHandCursor);

    m_historyTimer->setSingleShot(true);
    m_historyTimer->setInterval(350);
    connect(m_historyTimer, &QTimer::timeout, this, &MapCanvas::commitHistory);
}

QRectF MapCanvas::extent() const
{
    const double hw = width() * m_upp / 2.0;
    const double hh = height() * m_upp / 2.0;
    return {QPointF(m_center.x() - hw, m_center.y() - hh), QPointF(m_center.x() + hw, m_center.y() + hh)};
}

void MapCanvas::setExtent(const QRectF &e, bool recordHistory)
{
    if (!e.isValid() || width() <= 0 || height() <= 0)
        return;
    m_center = e.center();
    m_upp = clampUpp(std::max(e.width() / width(), e.height() / height()));
    m_initialised = true;
    viewChanged();
    if (recordHistory) {
        m_userNavigated = true;
        commitHistory();
    }
}

double MapCanvas::metersPerPixelFactor() const
{
    // scale = ground metres per screen metre; screen metres per pixel = 0.0254 / dpi
    const double dpi = logicalDpiX() > 0 ? logicalDpiX() : 96.0;
    return m_metersPerUnit * dpi / 0.0254;
}

void MapCanvas::setCrs(const QString &crsId, const QRectF &newExtent)
{
    m_crsId = crsId;
    m_geographic = crs::isGeographic(crsId);
    m_metersPerUnit = crs::metersPerUnit(crsId);
    m_history.clear();
    m_historyIndex = -1;
    m_userNavigated = true;
    if (newExtent.isValid())
        setExtent(newExtent);
    else
        refresh();
    Q_EMIT historyChanged();
}

double MapCanvas::scaleDenominator() const { return m_upp * metersPerPixelFactor(); }

void MapCanvas::setScaleDenominator(double denominator)
{
    if (denominator <= 0)
        return;
    m_upp = clampUpp(denominator / metersPerPixelFactor());
    m_userNavigated = true;
    viewChanged();
    scheduleHistory();
}

double MapCanvas::clampUpp(double upp) const
{
    // Never zoom out further than ~4 Earth circumferences across the view.
    const double worldUnits = 4.0 * 40075016.0 / m_metersPerUnit;
    const double maxUpp = width() > 0 ? worldUnits / width() : 1e6;
    return std::clamp(upp, kMinUpp, maxUpp);
}

void MapCanvas::zoomBy(double factor) { zoomBy(factor, QPointF(width() / 2.0, height() / 2.0)); }

void MapCanvas::zoomBy(double factor, const QPointF &screen)
{
    if (factor <= 0)
        return;
    const QPointF anchor = toMap(screen);
    const double newUpp = clampUpp(m_upp / factor);
    // Keep the map point under the cursor fixed.
    m_center = QPointF(anchor.x() - (screen.x() - width() / 2.0) * newUpp,
                       anchor.y() + (screen.y() - height() / 2.0) * newUpp);
    m_upp = newUpp;
    m_userNavigated = true;
    viewChanged();
    scheduleHistory();
}

void MapCanvas::panPixels(double dx, double dy)
{
    m_center += QPointF(-dx * m_upp, dy * m_upp);
    m_userNavigated = true;
    viewChanged();
    scheduleHistory();
}

void MapCanvas::previousExtent()
{
    if (!canGoPrevious())
        return;
    m_historyTimer->stop();
    setExtent(m_history[--m_historyIndex], false);
    Q_EMIT historyChanged();
}

void MapCanvas::nextExtent()
{
    if (!canGoNext())
        return;
    m_historyTimer->stop();
    setExtent(m_history[++m_historyIndex], false);
    Q_EMIT historyChanged();
}

QPointF MapCanvas::toMap(const QPointF &s) const
{
    return {m_center.x() + (s.x() - width() / 2.0) * m_upp, m_center.y() - (s.y() - height() / 2.0) * m_upp};
}

QPointF MapCanvas::toScreen(const QPointF &m) const
{
    return {width() / 2.0 + (m.x() - m_center.x()) / m_upp, height() / 2.0 - (m.y() - m_center.y()) / m_upp};
}

void MapCanvas::viewChanged()
{
    update();
    Q_EMIT extentChanged(extent());
    Q_EMIT scaleChanged(scaleDenominator());
}

void MapCanvas::scheduleHistory() { m_historyTimer->start(); }

void MapCanvas::commitHistory()
{
    const QRectF e = extent();
    if (m_historyIndex >= 0 && m_history[m_historyIndex] == e)
        return;
    m_history.resize(m_historyIndex + 1); // drop the "next" branch
    m_history.append(e);
    if (m_history.size() > 100)
        m_history.removeFirst();
    m_historyIndex = m_history.size() - 1;
    Q_EMIT historyChanged();
}

void MapCanvas::resizeEvent(QResizeEvent *)
{
    // Until the user navigates, keep the start extent fitted while the window settles its size.
    if (!m_userNavigated && width() > 0 && height() > 0) {
        const QRectF start = m_startExtent;
        setExtent(start, false);
        m_history.clear();
        m_historyIndex = -1;
        commitHistory();
        return;
    }
    m_upp = clampUpp(m_upp);
    viewChanged();
}

void MapCanvas::setDocument(MapDocument *doc)
{
    m_doc = doc;
    connect(doc, &MapDocument::layersChanged, this, &MapCanvas::refresh);
    connect(doc, &MapDocument::appearanceChanged, this, &MapCanvas::refresh);
    refresh();
}

void MapCanvas::refresh()
{
    m_cacheValid = false;
    update();
}

void MapCanvas::renderCache()
{
    const qreal dpr = devicePixelRatioF();
    m_cache = QImage(size() * dpr, QImage::Format_ARGB32_Premultiplied);
    m_cache.setDevicePixelRatio(dpr);
    m_cache.fill(Theme::tokens().mapBg);

    QPainter p(&m_cache);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_geographic)
        drawGraticule(p); // lon/lat grid only makes sense in a geographic map

    if (m_doc) {
        RenderContext ctx;
        ctx.extent = extent();
        ctx.unitsPerPixel = m_upp;
        ctx.sizePx = size();
        ctx.worldToScreen = QTransform(1.0 / m_upp, 0, 0, -1.0 / m_upp, width() / 2.0 - m_center.x() / m_upp,
                                       height() / 2.0 + m_center.y() / m_upp);
        // Bottom of the drawing order first.
        const auto &layers = m_doc->layers();
        for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
            if (!(*it)->drawn() || (*it)->opacity <= 0.0)
                continue;
            p.setOpacity((*it)->opacity);
            (*it)->render(p, ctx);
            p.setOpacity(1.0);
        }
        // Labels last, top layer first, so the most important labels win space.
        QVector<QRectF> taken;
        for (const MapLayerPtr &l : layers)
            if (auto *vl = dynamic_cast<VectorLayer *>(l.get()))
                vl->renderLabels(p, ctx, taken, scaleDenominator());
    }
    // Data credits (required by basemap providers), bottom-right.
    if (m_doc) {
        QStringList credits;
        for (const MapLayerPtr &l : m_doc->layers())
            if (l->drawn() && !l->attribution.isEmpty() && !credits.contains(l->attribution))
                credits << l->attribution;
        if (!credits.isEmpty()) {
            QFont f = font();
            f.setPointSizeF(7.5);
            p.setFont(f);
            const QString text = credits.join(QStringLiteral(" | "));
            const QFontMetricsF fm(f);
            const double w = std::min<double>(fm.horizontalAdvance(text) + 10, width() - 10);
            const QRectF box(width() - w - 4, height() - fm.height() - 6, w, fm.height() + 4);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 170));
            p.drawRect(box);
            p.setPen(QColor(40, 40, 40));
            p.drawText(box.adjusted(5, 0, -5, 0), Qt::AlignVCenter | Qt::AlignRight,
                       fm.elidedText(text, Qt::ElideLeft, box.width() - 10));
        }
    }
    m_cacheCenter = m_center;
    m_cacheUpp = m_upp;
    m_cacheValid = true;
}

void MapCanvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const bool sameScale = m_cacheValid && m_cacheUpp == m_upp && m_cache.size() == size() * devicePixelRatioF();
    if (m_panning && sameScale) {
        // While dragging, slide the last frame instead of re-rendering every layer.
        p.fillRect(rect(), Theme::tokens().mapBg);
        const QPointF offset((m_cacheCenter.x() - m_center.x()) / m_upp, (m_center.y() - m_cacheCenter.y()) / m_upp);
        p.drawImage(offset, m_cache);
        return;
    }
    if (!sameScale || m_cacheCenter != m_center)
        renderCache();
    p.drawImage(QPointF(0, 0), m_cache);

    if (m_tool == Tool::Sketch && m_sketch)
        m_sketch->paint(p, worldToScreen(), Theme::mode() == Theme::Mode::Dark ? QColor(QStringLiteral("#7FB2E5")) : QColor(QStringLiteral("#0B4373")));
    if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        if (m_hasArcThrough) {
            p.setPen(QPen(QColor(QStringLiteral("#54A207")), 2.2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(worldToScreen().map(m_arcThrough), 4, 4);
        }
        // Live preview of the arc the next click makes (dashed).
        const QVector<QPointF> arc = arcPreview();
        if (!arc.isEmpty() && !m_sketch->vertices().isEmpty()) {
            QPolygonF poly{worldToScreen().map(m_sketch->vertices().last())};
            for (const QPointF &q : arc)
                poly << worldToScreen().map(q);
            p.setPen(QPen(QColor(QStringLiteral("#54A207")), 1.8, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawPolyline(poly);
        }
        p.restore();
    }
    // Active direction / distance constraint: dashed guide from the last vertex.
    if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive() && !m_sketch->vertices().isEmpty() &&
        (m_hasDirection || m_hasDistance)) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(QStringLiteral("#54A207")), 1.6, Qt::DashLine));
        const QPointF a = worldToScreen().map(m_sketch->vertices().last());
        if (m_hasDirection) {
            const double len = std::hypot(width(), height());
            p.drawLine(a, a + QPointF(std::cos(m_direction), -std::sin(m_direction)) * len);
        }
        if (m_hasDistance) {
            const double r = m_distance / m_upp;
            p.drawEllipse(a, r, r);
        }
        p.restore();
    }
    if (m_tool == Tool::Sketch && m_tracer)
        m_tracer->paint(p, worldToScreen());
    if (m_tool == Tool::Vertices && m_vertexEditor)
        m_vertexEditor->paint(p, worldToScreen());
    if (m_overlay)
        m_overlay(p, worldToScreen());
    if (m_hasSnap) {
        SnapEngine::Result r;
        r.snapped = true;
        r.point = m_snapPoint;
        r.mode = static_cast<SnapEngine::Mode>(m_snapMode);
        SnapEngine::paintMarker(p, worldToScreen().map(m_snapPoint), r);
    }
    if (m_moving) {
        // Live preview: a ghost of the selection follows the pointer, plus the offset line.
        const QPointF d = toMap(m_moveCurrent) - toMap(m_moveStart);
        paintSelectionGhost(p, [d](const QPointF &q) { return q + d; });
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Theme::tokens().accent, 1.5, Qt::DashLine));
        p.drawLine(m_moveStart, m_moveCurrent);
    }
    if (m_tool == Tool::RotateFeatures) {
        // Rotate handle (Pro-like, simple): a circle around the selection with a grip and an arrow.
        bool hasSel = false;
        const QRectF b = selectionBoundsMap(&hasSel);
        if (hasSel) {
            const QPointF cMap = m_rotating ? m_rotCenter : b.center();
            const QPointF c = worldToScreen().map(cMap);
            const QRectF sb = worldToScreen().mapRect(b);
            const double r = std::max(70.0, std::hypot(sb.width(), sb.height()) / 2 + 18);
            const double ang = m_rotating ? m_rotAngle : 0.0;
            if (m_rotating) {
                const double cs = std::cos(ang), sn = std::sin(ang);
                paintSelectionGhost(p, [cMap, cs, sn](const QPointF &q) {
                    const QPointF dd = q - cMap;
                    return cMap + QPointF(dd.x() * cs - dd.y() * sn, dd.x() * sn + dd.y() * cs);
                });
            }
            p.save();
            p.setRenderHint(QPainter::Antialiasing);
            const QColor green(QStringLiteral("#54A207")), dark(Theme::mode() == Theme::Mode::Dark ? QStringLiteral("#E6E6E6") : QStringLiteral("#042E50"));
            p.setPen(QPen(QColor(255, 255, 255, 200), 5));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(c, r, r);
            p.setPen(QPen(green, 2.2, Qt::DashLine));
            p.drawEllipse(c, r, r);
            // centre cross
            p.setPen(QPen(dark, 1.6));
            p.drawLine(c - QPointF(7, 0), c + QPointF(7, 0));
            p.drawLine(c - QPointF(0, 7), c + QPointF(0, 7));
            // grip at the current angle (screen y down) with a curved arrow
            const double ga = -ang + M_PI / 4 * -1; // grip starts at the upper right
            const QPointF g = c + QPointF(std::cos(ga), std::sin(ga)) * r;
            QPainterPath arrow;
            const double a0 = (ga) * 180 / M_PI, span = -34;
            QRectF arcBox(c.x() - r, c.y() - r, 2 * r, 2 * r);
            arrow.arcMoveTo(arcBox, -a0);
            arrow.arcTo(arcBox, -a0, span);
            p.setPen(QPen(green, 3.2, Qt::SolidLine, Qt::RoundCap));
            p.drawPath(arrow);
            const QPointF tip = arrow.currentPosition();
            const double ta = std::atan2(tip.y() - c.y(), tip.x() - c.x()) - M_PI / 2;
            QPolygonF head;
            head << tip + QPointF(std::cos(ta), std::sin(ta)) * 9 << tip + QPointF(std::cos(ta + 2.4), std::sin(ta + 2.4)) * 7
                 << tip + QPointF(std::cos(ta - 2.4), std::sin(ta - 2.4)) * 7;
            p.setPen(Qt::NoPen);
            p.setBrush(green);
            p.drawPolygon(head);
            p.setPen(QPen(dark, 1.4));
            p.setBrush(QColor(Qt::white));
            p.drawEllipse(g, 7, 7);
            p.setBrush(green);
            p.setPen(Qt::NoPen);
            p.drawEllipse(g, 3.5, 3.5);
            if (m_rotating) { // angle pill
                const QString t = QStringLiteral("%1°").arg(ang * 180 / M_PI, 0, 'f', 1);
                QFont f = font();
                f.setBold(true);
                p.setFont(f);
                const QRectF box(c.x() - 34, c.y() - r - 34, 68, 24);
                p.setBrush(QColor(Theme::mode() == Theme::Mode::Dark ? QStringLiteral("#3A3A3A") : QStringLiteral("#042E50")));
                p.drawRoundedRect(box, 12, 12);
                p.setPen(Qt::white);
                p.drawText(box, Qt::AlignCenter, t);
            }
            p.restore();
        }
    }
    if (m_rubber) {
        const QColor accent = Theme::tokens().accent;
        QColor fill = accent;
        fill.setAlpha(40);
        p.setPen(QPen(accent, 1.2, Qt::DashLine));
        p.setBrush(fill);
        p.drawRect(QRectF(m_rubberStart, m_rubberEnd).normalized());
    }
    if (m_flashTicks > 0 && (m_flashTicks % 2) == 0) {
        const QColor c(0, 255, 255);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(255, 0, 255), 4));
        QColor fill = c;
        fill.setAlpha(150);
        for (const QVector<QPointF> &part : std::as_const(m_flashParts)) {
            QPolygonF poly;
            for (const QPointF &pt : part)
                poly << toScreen(pt);
            if (m_flashPolygon) {
                p.setBrush(fill);
                p.drawPolygon(poly);
            } else {
                p.drawPolyline(poly);
            }
        }
        p.setBrush(QColor(255, 0, 255));
        for (const QPointF &pt : std::as_const(m_flashPoints))
            p.drawEllipse(toScreen(pt), 8, 8);
        p.restore();
    }
    if (m_tool == Tool::Select && !m_selPts.isEmpty()) {
        const QColor accent = Theme::tokens().accent;
        QPolygonF poly;
        for (const QPointF &pt : std::as_const(m_selPts))
            poly << toScreen(pt);
        const bool line = m_selShape == SelectShape::Line || m_selShape == SelectShape::Trace;
        if (!line && m_hasPointer && m_selShape == SelectShape::Polygon)
            poly << toScreen(m_pointer);
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(m_selShape == SelectShape::Trace ? QColor(255, 140, 0) : accent, line ? 2.0 : 1.2,
                      line ? Qt::SolidLine : Qt::DashLine));
        if (line) {
            if (m_selShape == SelectShape::Line && m_hasPointer)
                poly << toScreen(m_pointer);
            p.drawPolyline(poly);
        } else {
            QColor fill = accent;
            fill.setAlpha(40);
            p.setBrush(fill);
            p.drawPolygon(poly);
        }
        p.restore();
    }
}

void MapCanvas::flash(const QVector<QVector<QPointF>> &parts, const QVector<QPointF> &points, bool polygon)
{
    m_flashParts = parts;
    m_flashPoints = points;
    m_flashPolygon = polygon;
    m_flashTicks = 6; // three blinks
    if (!m_flashTimer) {
        m_flashTimer = new QTimer(this);
        m_flashTimer->setInterval(180);
        connect(m_flashTimer, &QTimer::timeout, this, [this] {
            if (--m_flashTicks <= 0)
                m_flashTimer->stop();
            update();
        });
    }
    m_flashTimer->start();
    update();
}

void MapCanvas::setSelectShape(SelectShape shape)
{
    cancelSelectShape();
    m_selShape = shape;
}

void MapCanvas::cancelSelectShape()
{
    if (m_selTracing && m_tracer)
        m_tracer->cancel();
    m_selTracing = false;
    m_selDrag = false;
    m_selPts.clear();
    update();
}

void MapCanvas::finishSelectShape(Qt::KeyboardModifiers mods)
{
    QVector<QPointF> pts = m_selPts;
    const SelectShape shape = m_selShape;
    cancelSelectShape();
    const bool area = shape != SelectShape::Line && shape != SelectShape::Trace;
    // Drop repeated points (a double-click adds the last vertex twice).
    QVector<QPointF> clean;
    for (const QPointF &q : pts)
        if (clean.isEmpty() || QLineF(toScreen(clean.last()), toScreen(q)).length() > 0.5)
            clean << q;
    if (clean.size() < (area ? 3 : 2))
        return;
    if (area && clean.first() != clean.last())
        clean << clean.first();
    Q_EMIT selectShapeRequested(clean, area, mods);
}

void MapCanvas::setTool(Tool tool)
{
    if (tool == m_tool)
        return;
    if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive() && !m_sketch->vertices().isEmpty())
        m_sketch->cancel(); // leaving the sketch tool drops an unfinished sketch
    m_tool = tool;
    cancelSelectShape();
    m_rubber = false;
    m_moving = false;
    m_rotating = false;
    setCursor(tool == Tool::Explore    ? Qt::OpenHandCursor
              : tool == Tool::Identify ? Qt::WhatsThisCursor
              : tool == Tool::MoveFeatures ? Qt::SizeAllCursor
              : tool == Tool::RotateFeatures ? Qt::PointingHandCursor
                                           : Qt::CrossCursor);
    Q_EMIT toolChanged(tool);
    update();
}

void MapCanvas::setSketch(Sketch *sketch)
{
    m_sketch = sketch;
    connect(sketch, &Sketch::changed, this, qOverload<>(&QWidget::update));
    auto reset = [this] { m_hasArcThrough = m_hasDirection = m_hasDistance = false; }; // per sketch
    connect(sketch, &Sketch::finished, this, reset);
    connect(sketch, &Sketch::cancelled, this, reset);
}

void MapCanvas::setSnapEngine(SnapEngine *snap) { m_snap = snap; }

QPointF MapCanvas::snapped(const QPointF &screen)
{
    const QPointF raw = toMap(screen);
    const bool editTool = m_tool == Tool::Sketch || m_tool == Tool::Vertices || m_tool == Tool::MoveFeatures ||
                          m_tool == Tool::PickPoint;
    m_hasSnap = false;
    if (!editTool || !m_snap || m_snapSuspended)
        return raw;
    // Perpendicular / Parallel are measured from the last vertex of the sketch (Pro).
    QPointF anchor;
    const bool hasAnchor = m_tool == Tool::Sketch && m_sketch && m_sketch->isActive() && !m_sketch->vertices().isEmpty();
    if (hasAnchor)
        anchor = m_sketch->vertices().last();
    const SnapEngine::Result r = m_snap->snap(raw, m_upp, hasAnchor ? &anchor : nullptr);
    if (!r.snapped)
        return raw;
    m_hasSnap = true;
    m_snapPoint = r.point;
    m_snapMode = r.mode;
    m_snapLabel = r.label();
    return r.point;
}

void MapCanvas::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_C && !event->isAutoRepeat() && m_tempPan) {
        m_tempPan = false;
        m_panning = false;
        m_tool = m_tempPanTool;
        setCursor(m_tool == Tool::Identify ? Qt::WhatsThisCursor
                  : m_tool == Tool::MoveFeatures ? Qt::SizeAllCursor
                                                 : Qt::CrossCursor);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_snapSuspended = false;
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void MapCanvas::setVertexEditor(VertexEditor *editor)
{
    m_vertexEditor = editor;
    connect(editor, &VertexEditor::changed, this, qOverload<>(&QWidget::update));
}

QTransform MapCanvas::worldToScreen() const
{
    return QTransform(1.0 / m_upp, 0, 0, -1.0 / m_upp, width() / 2.0 - m_center.x() / m_upp,
                      height() / 2.0 + m_center.y() / m_upp);
}

void MapCanvas::drawGraticule(QPainter &p)
{
    const ThemeTokens &t = Theme::tokens();
    const QRectF e = extent();

    // Pick a "nice" step so that lines are ~90+ px apart.
    static constexpr std::array<double, 22> kSteps{
        90, 45, 30, 20, 15, 10, 5, 2, 1, 0.5, 0.25, 0.1, 0.05, 0.02, 0.01,
        0.005, 0.002, 0.001, 0.0005, 0.0002, 0.0001, 0.00005};
    // Smallest step that is still >= 90 px on screen (the largest step when zoomed far out).
    double step = kSteps.front();
    for (double s : kSteps) {
        if (s / m_upp < 90.0)
            break;
        step = s;
    }

    // World outline (valid lon/lat domain).
    const QRectF world(toScreen(QPointF(-180, 90)), toScreen(QPointF(180, -90)));
    QPen worldPen(t.mapGridLabel, 1.0);
    p.setPen(worldPen);
    p.drawRect(world);

    QPen gridPen(t.mapGrid, 1.0);
    p.setPen(gridPen);
    const double x0 = std::max(-180.0, std::floor(e.left() / step) * step);
    const double x1 = std::min(180.0, e.right());
    const double y0 = std::max(-90.0, std::floor(e.top() / step) * step);
    const double y1 = std::min(90.0, e.bottom());

    QFont f = font();
    f.setPointSizeF(7.5);
    p.setFont(f);
    const int decimals = step >= 1 ? 0 : static_cast<int>(std::ceil(-std::log10(step)));

    for (double x = x0; x <= x1 + 1e-12; x += step) {
        const double sx = toScreen(QPointF(x, 0)).x();
        p.setPen(gridPen);
        p.drawLine(QPointF(sx, std::max(0.0, world.top())), QPointF(sx, std::min<double>(height(), world.bottom())));
        p.setPen(t.mapGridLabel);
        const QString label = QStringLiteral("%1°%2").arg(std::abs(x), 0, 'f', decimals)
                                  .arg(x > 0 ? "E" : (x < 0 ? "W" : ""));
        p.drawText(QPointF(sx + 3, std::max(12.0, world.top() + 12)), label);
    }
    for (double y = y0; y <= y1 + 1e-12; y += step) {
        const double sy = toScreen(QPointF(0, y)).y();
        p.setPen(gridPen);
        p.drawLine(QPointF(std::max(0.0, world.left()), sy), QPointF(std::min<double>(width(), world.right()), sy));
        p.setPen(t.mapGridLabel);
        const QString label = QStringLiteral("%1°%2").arg(std::abs(y), 0, 'f', decimals)
                                  .arg(y > 0 ? "N" : (y < 0 ? "S" : ""));
        p.drawText(QPointF(std::max(4.0, world.left() + 4), sy - 3), label);
    }
}

void MapCanvas::mousePressEvent(QMouseEvent *event)
{
    const bool pan = event->button() == Qt::MiddleButton ||
                     (event->button() == Qt::LeftButton && m_tool == Tool::Explore);
    if (pan) {
        m_panning = true;
        m_lastMouse = event->position();
        setCursor(Qt::ClosedHandCursor);
    } else if (event->button() == Qt::LeftButton && m_tool == Tool::Sketch && m_sketch && m_sketch->isActive()) {
        if (m_tracer && m_tracer->isEnabled()) {
            // Trace: first click starts on an edge, second click takes the traced section.
            if (m_tracer->isTracing()) {
                m_sketch->addVertices(m_tracer->path());
                m_tracer->cancel();
                update();
                return;
            }
            if (m_tracer->begin(toMap(event->position()), 8.0 * m_upp)) {
                update();
                return;
            }
        }
        addSketchVertex(snapped(event->position()));
        m_freehandDown = m_sketch->tool() == Sketch::Tool::Freehand;
    } else if (m_tool == Tool::Vertices && m_vertexEditor &&
               (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)) {
        m_vertexEditor->press(toMap(event->position()), 6.0 * m_upp, event->modifiers(), event->button());
    } else if (event->button() == Qt::LeftButton && m_tool == Tool::PickPoint) {
        Q_EMIT pointPicked(snapped(event->position()));
    } else if (event->button() == Qt::LeftButton && m_tool == Tool::MoveFeatures) {
        m_moving = true;
        m_moveStart = m_moveCurrent = event->position();
    } else if (event->button() == Qt::LeftButton && m_tool == Tool::RotateFeatures) {
        bool hasSel = false;
        const QRectF b = selectionBoundsMap(&hasSel);
        if (!hasSel) {
            Q_EMIT statusMessage(tr("Rotate: select features first, then drag around the circle."));
            return;
        }
        m_rotating = true;
        m_rotCenter = b.center();
        const QPointF c = worldToScreen().map(m_rotCenter);
        m_rotStart = std::atan2(-(event->position().y() - c.y()), event->position().x() - c.x());
        m_rotAngle = 0;
    } else if (event->button() == Qt::LeftButton && m_tool == Tool::Select && m_selShape != SelectShape::Rectangle) {
        const QPointF mp = toMap(event->position());
        switch (m_selShape) {
        case SelectShape::Polygon:
        case SelectShape::Line:
            m_selPts << mp;
            break;
        case SelectShape::Lasso:
        case SelectShape::Circle:
            m_selPts = {mp};
            m_selDrag = true;
            m_rubberStart = event->position();
            break;
        case SelectShape::Trace:
            if (m_selTracing) {
                m_selPts = m_tracer->path();
                finishSelectShape(event->modifiers());
            } else if (m_tracer && m_tracer->begin(mp, 8.0 * m_upp)) {
                m_selTracing = true;
                m_selPts = m_tracer->path();
            } else {
                Q_EMIT statusMessage(tr("Trace: click on a line or polygon edge to start."));
            }
            break;
        default: break;
        }
        update();
    } else if (event->button() == Qt::LeftButton) {
        m_rubber = true;
        m_rubberStart = m_rubberEnd = event->position();
    }
}

void MapCanvas::mouseMoveEvent(QMouseEvent *event)
{
    m_pointer = toMap(event->position());
    m_hasPointer = true;
    if (m_tool == Tool::Sketch && (m_segment == Segment::Arc || m_segment == Segment::EndpointArc || m_segment == Segment::TangentArc))
        update(); // arc preview follows the pointer
    if (m_panning) {
        const QPointF d = event->position() - m_lastMouse;
        m_lastMouse = event->position();
        panPixels(d.x(), d.y());
    } else if (m_tool == Tool::Select && m_selShape != SelectShape::Rectangle) {
        const QPointF mp = toMap(event->position());
        if (m_selDrag && m_selShape == SelectShape::Lasso) {
            if (QLineF(toScreen(m_selPts.last()), event->position()).length() > 3)
                m_selPts << mp;
        } else if (m_selDrag && m_selShape == SelectShape::Circle) {
            const QPointF c = toMap(m_rubberStart);
            const double r = QLineF(c, mp).length();
            m_selPts.clear();
            for (int i = 0; i < 72; ++i)
                m_selPts << c + QPointF(r * std::cos(i * M_PI / 36), r * std::sin(i * M_PI / 36));
        } else if (m_selTracing && m_tracer) {
            m_tracer->update(mp);
            m_selPts = m_tracer->path();
        }
        if (!m_selPts.isEmpty())
            update();
    } else if (m_rubber && m_tool == Tool::Select) {
        m_rubberEnd = event->position();
        update();
    } else if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive()) {
        const QPointF mp = snapped(event->position());
        if (m_freehandDown && !m_sketch->vertices().isEmpty()) {
            // Freehand (streaming): a vertex every few pixels while the button is held.
            if (QLineF(worldToScreen().map(m_sketch->vertices().last()), event->position()).length() > 4)
                m_sketch->addVertex(mp);
        }
        m_sketch->setHover(mp);
        if (m_tracer && m_tracer->isTracing())
            m_tracer->update(toMap(event->position()));
        update();
    } else if (m_moving) {
        m_moveCurrent = event->position();
        update();
    } else if (m_rotating) {
        const QPointF c = worldToScreen().map(m_rotCenter);
        double a = std::atan2(-(event->position().y() - c.y()), event->position().x() - c.x()) - m_rotStart;
        while (a > M_PI)
            a -= 2 * M_PI;
        while (a < -M_PI)
            a += 2 * M_PI;
        if (event->modifiers() & Qt::ShiftModifier) // 15-degree steps
            a = std::round(a / (M_PI / 12)) * (M_PI / 12);
        m_rotAngle = a;
        update();
    } else if (m_tool == Tool::Vertices && m_vertexEditor && (event->buttons() & Qt::LeftButton)) {
        m_vertexEditor->move(snapped(event->position()));
    }
    if ((m_tool == Tool::Vertices || m_tool == Tool::MoveFeatures || m_tool == Tool::PickPoint) &&
        !(event->buttons() & Qt::LeftButton)) {
        snapped(event->position());
        update();
    }
    Q_EMIT cursorMoved(toMap(event->position()));
}

void MapCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_panning) {
        m_panning = false;
        setTool(m_tool); // restore the tool cursor
        setCursor(m_tool == Tool::Explore ? Qt::OpenHandCursor
                                          : (m_tool == Tool::Identify ? Qt::WhatsThisCursor : Qt::CrossCursor));
        scheduleHistory();
        update(); // full re-render at the final position
        return;
    }
    if (m_tool == Tool::Vertices && m_vertexEditor) {
        m_vertexEditor->release();
        return;
    }
    if (m_freehandDown && event->button() == Qt::LeftButton) {
        m_freehandDown = false;
        if (m_sketch)
            m_sketch->finish();
        return;
    }
    if (m_rotating && event->button() == Qt::LeftButton) {
        m_rotating = false;
        update();
        if (std::abs(m_rotAngle) > 1e-6)
            Q_EMIT rotateRequested(m_rotAngle * 180.0 / M_PI);
        return;
    }
    if (m_moving && event->button() == Qt::LeftButton) {
        m_moving = false;
        update();
        const QPointF delta = toMap(event->position()) - toMap(m_moveStart);
        if (QLineF(m_moveStart, event->position()).length() > 2)
            Q_EMIT moveRequested(delta);
        return;
    }
    if (m_selDrag && event->button() == Qt::LeftButton) {
        m_selDrag = false;
        // A lasso ends where it started: judge it by the points drawn, a circle by its radius.
        const bool click = m_selShape == SelectShape::Lasso ? m_selPts.size() < 3
                                                            : QLineF(m_rubberStart, event->position()).length() < 4;
        if (click) {
            // A click without dragging selects what is under the pointer, like the rectangle tool.
            cancelSelectShape();
            const QRectF box(event->position() - QPointF(4, 4), QSizeF(8, 8));
            Q_EMIT selectRequested(QRectF(toMap(box.topLeft()), toMap(box.bottomRight())).normalized(), event->modifiers());
            return;
        }
        finishSelectShape(event->modifiers());
        return;
    }
    if (!m_rubber || event->button() != Qt::LeftButton)
        return;
    m_rubber = false;
    update();
    QRectF screen = QRectF(m_rubberStart, event->position()).normalized();
    const bool click = screen.width() < 4 && screen.height() < 4;
    if (click || m_tool == Tool::Identify) {
        // A click selects/identifies what is within a few pixels of the pointer.
        constexpr double kTolerance = 4.0;
        screen = QRectF(event->position() - QPointF(kTolerance, kTolerance), QSizeF(2 * kTolerance, 2 * kTolerance));
    }
    const QRectF mapRect = QRectF(toMap(screen.topLeft()), toMap(screen.bottomRight())).normalized();
    if (m_tool == Tool::Select)
        Q_EMIT selectRequested(mapRect, event->modifiers());
    else if (m_tool == Tool::Identify)
        Q_EMIT identifyRequested(toMap(event->position()), mapRect);
}

void MapCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_tool == Tool::Select &&
        (m_selShape == SelectShape::Polygon || m_selShape == SelectShape::Line) && !m_selPts.isEmpty())
        finishSelectShape(event->modifiers()); // the press already added the final vertex
    else if (event->button() == Qt::LeftButton && m_tool == Tool::Explore)
        zoomBy(2.0, event->position());
    else if (event->button() == Qt::LeftButton && m_tool == Tool::Sketch && m_sketch)
        m_sketch->finish(); // the press already added the final vertex
}

void MapCanvas::contextMenuEvent(QContextMenuEvent *event)
{
    if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive()) {
        showSketchMenu(event->globalPos(), toMap(event->pos())); // Pro's sketch context menu
        return;
    }
    if (m_tool == Tool::Vertices)
        return; // right-click deletes a vertex
    Q_EMIT contextMenuRequested(event->globalPos(), toMap(event->pos()));
}

void MapCanvas::wheelEvent(QWheelEvent *event)
{
    const double steps = event->angleDelta().y() / 120.0;
    if (steps != 0)
        zoomBy(std::pow(kWheelStep, steps), event->position());
    event->accept();
}

void MapCanvas::keyPressEvent(QKeyEvent *event)
{
    const double panX = width() / 4.0;
    const double panY = height() / 4.0;
    if (m_tool == Tool::Select && !m_selPts.isEmpty()) {
        // Select shapes: Esc cancels, Enter finishes, Backspace removes the last vertex.
        if (event->key() == Qt::Key_Escape) {
            cancelSelectShape();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (m_selShape == SelectShape::Trace)
                m_selPts = m_tracer ? m_tracer->path() : m_selPts;
            finishSelectShape(event->modifiers());
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Backspace && (m_selShape == SelectShape::Polygon || m_selShape == SelectShape::Line)) {
            m_selPts.removeLast();
            update();
            event->accept();
            return;
        }
    }
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat() && m_tool != Tool::Explore) {
        m_snapSuspended = true; // hold Space to place a vertex without snapping
        m_hasSnap = false;
        update();
        event->accept();
        return;
    }
    // Pro: hold C to pan with any tool (even mid-sketch); release returns to the tool.
    if (event->key() == Qt::Key_C && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat() && !m_tempPan &&
        m_tool != Tool::Explore) {
        m_tempPan = true;
        m_tempPanTool = m_tool;
        m_tool = Tool::Explore; // direct: setTool() would drop an unfinished sketch
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    if (m_tool == Tool::Vertices && m_vertexEditor && m_vertexEditor->key(event->key())) {
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        Q_EMIT copyFeaturesRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_V && (event->modifiers() & Qt::ControlModifier)) {
        Q_EMIT pasteFeaturesRequested(event->modifiers() & Qt::ShiftModifier);
        event->accept();
        return;
    }
    if (m_tool == Tool::Sketch && m_sketch && m_sketch->isActive()) {
        switch (event->key()) {
        case Qt::Key_F2:
        case Qt::Key_Return:
        case Qt::Key_Enter: m_sketch->finish(); event->accept(); return;
        case Qt::Key_Escape:
            if (m_tracer && m_tracer->isTracing())
                m_tracer->cancel(); // first Esc stops tracing, the next cancels the sketch
            else
                m_sketch->cancel();
            update();
            event->accept();
            return;
        case Qt::Key_Backspace: m_sketch->removeLastVertex(); event->accept(); return;
        default:
            if (sketchKey(event)) {
                event->accept();
                return;
            }
            break;
        }
    }
    switch (event->key()) {
    case Qt::Key_Left: panPixels(panX, 0); break;
    case Qt::Key_Right: panPixels(-panX, 0); break;
    case Qt::Key_Up: panPixels(0, panY); break;
    case Qt::Key_Down: panPixels(0, -panY); break;
    case Qt::Key_Equal:
    case Qt::Key_Plus: zoomBy(2.0); break;
    case Qt::Key_Minus: zoomBy(0.5); break;
    case Qt::Key_Comma: previousExtent(); break;
    case Qt::Key_Period: nextExtent(); break;
    case Qt::Key_Z: if (event->modifiers() == Qt::NoModifier) { zoomBy(2.0); break; } QWidget::keyPressEvent(event); return;
    case Qt::Key_X: if (event->modifiers() == Qt::NoModifier) { zoomBy(0.5); break; } QWidget::keyPressEvent(event); return;
    case Qt::Key_F5: refresh(); break;
    default: QWidget::keyPressEvent(event); return;
    }
    event->accept();
}

void MapCanvas::leaveEvent(QEvent *)
{
    Q_EMIT cursorLeft();
}

} // namespace cartova

namespace cartova {

// ---------------------------------------------------------------------------
// Sketch constraints and the sketch context menu (ArcGIS Pro)
// ---------------------------------------------------------------------------
QPointF MapCanvas::constrained(const QPointF &p) const
{
    if (!m_sketch || m_sketch->vertices().isEmpty() || (!m_hasDirection && !m_hasDistance))
        return p;
    const QPointF a = m_sketch->vertices().last();
    QPointF v = p - a;
    if (m_hasDirection) {
        const QPointF u(std::cos(m_direction), std::sin(m_direction));
        const double t = v.x() * u.x() + v.y() * u.y();
        v = u * (m_hasDistance ? (t < 0 ? -m_distance : m_distance) : t);
        return a + v;
    }
    const double len = std::hypot(v.x(), v.y());
    if (len <= 0)
        return a + QPointF(m_distance, 0);
    return a + v * (m_distance / len);
}

void MapCanvas::setSegment(Segment s)
{
    m_segment = s;
    m_hasArcThrough = false;
    update();
}

QVector<QPointF> MapCanvas::arcPoints(const QPointF &a, const QPointF &b, const QPointF &c)
{
    // Circle through three points.
    const double d = 2 * (a.x() * (b.y() - c.y()) + b.x() * (c.y() - a.y()) + c.x() * (a.y() - b.y()));
    if (std::abs(d) < 1e-12)
        return {c}; // collinear: a straight segment
    auto sq = [](const QPointF &p) { return p.x() * p.x() + p.y() * p.y(); };
    const QPointF o((sq(a) * (b.y() - c.y()) + sq(b) * (c.y() - a.y()) + sq(c) * (a.y() - b.y())) / d,
                    (sq(a) * (c.x() - b.x()) + sq(b) * (a.x() - c.x()) + sq(c) * (b.x() - a.x())) / d);
    const double r = std::hypot(a.x() - o.x(), a.y() - o.y());
    auto ang = [&](const QPointF &p) { return std::atan2(p.y() - o.y(), p.x() - o.x()); };
    const double twoPi = 6.283185307179586;
    auto norm = [&](double x) { while (x < 0) x += twoPi; while (x >= twoPi) x -= twoPi; return x; };
    const double a0 = ang(a);
    const double ccwToB = norm(ang(b) - a0), ccwToC = norm(ang(c) - a0);
    // Counter-clockwise if the through point comes before the end going counter-clockwise.
    const double sweep = ccwToB < ccwToC ? ccwToC : -(twoPi - ccwToC);
    const int n = std::max(4, int(std::ceil(std::abs(sweep) / (4.0 * 3.141592653589793 / 180.0))));
    QVector<QPointF> out;
    for (int i = 1; i < n; ++i) {
        const double t = a0 + sweep * i / n;
        out.append(o + QPointF(std::cos(t), std::sin(t)) * r);
    }
    out.append(c);
    return out;
}

QVector<QPointF> MapCanvas::tangentArcPoints(const QPointF &a, const QPointF &tangent, const QPointF &c)
{
    const double tl = std::hypot(tangent.x(), tangent.y());
    const QPointF ac = c - a;
    if (tl < 1e-12)
        return {c};
    const QPointF t = tangent / tl, n(-t.y(), t.x());
    const double den = 2 * (n.x() * ac.x() + n.y() * ac.y());
    if (std::abs(den) < 1e-12 * (ac.x() * ac.x() + ac.y() * ac.y() + 1e-30))
        return {c}; // the end is straight ahead: a straight segment
    const double k = (ac.x() * ac.x() + ac.y() * ac.y()) / den;
    const QPointF o = a + n * k; // centre on the normal at `a`
    const double twoPi = 6.283185307179586;
    auto norm = [&](double x) { while (x < 0) x += twoPi; while (x >= twoPi) x -= twoPi; return x; };
    const double a0 = std::atan2(a.y() - o.y(), a.x() - o.x()), a1 = std::atan2(c.y() - o.y(), c.x() - o.x());
    const bool ccw = k > 0; // centre on the left of the tangent: turning left
    const double sweep = ccw ? norm(a1 - a0) : -norm(a0 - a1);
    const double mid = a0 + sweep / 2;
    const double r = std::abs(k);
    return arcPoints(a, o + QPointF(std::cos(mid), std::sin(mid)) * r, c);
}

QVector<QPointF> MapCanvas::arcPreview() const
{
    if (!m_sketch || !m_sketch->isActive() || m_sketch->vertices().isEmpty() || !m_hasPointer)
        return {};
    const QVector<QPointF> &v = m_sketch->vertices();
    switch (m_segment) {
    case Segment::Arc:
        return m_hasArcThrough ? arcPoints(v.last(), m_arcThrough, m_pointer) : QVector<QPointF>();
    case Segment::EndpointArc:
        return m_hasArcThrough ? arcPoints(v.last(), m_pointer, m_arcThrough) : QVector<QPointF>{m_arcThrough};
    case Segment::TangentArc:
        return v.size() >= 2 ? tangentArcPoints(v.last(), v.last() - v[v.size() - 2], m_pointer) : QVector<QPointF>();
    default:
        return {};
    }
}

void MapCanvas::addSketchVertex(const QPointF &p)
{
    const QVector<QPointF> &v = m_sketch->vertices();
    if (m_segment == Segment::EndpointArc && !v.isEmpty() && !m_hasDirection && !m_hasDistance) {
        // Endpoint arc: the first click is the end point, the second sets the curve.
        if (!m_hasArcThrough) {
            m_arcThrough = p;
            m_hasArcThrough = true;
            Q_EMIT statusMessage(tr("Endpoint Arc: move the pointer to bend the arc, then click."));
            update();
            return;
        }
        m_sketch->addVertices(arcPoints(v.last(), p, m_arcThrough));
        m_hasArcThrough = false;
        update();
        return;
    }
    if (m_segment == Segment::TangentArc && !v.isEmpty() && !m_hasDirection && !m_hasDistance) {
        if (v.size() < 2) {
            // No previous segment yet: the first segment is straight (Pro does the same).
            m_sketch->addVertex(p);
            Q_EMIT statusMessage(tr("Tangent Curve: the next click makes an arc tangent to this segment."));
            update();
            return;
        }
        m_sketch->addVertices(tangentArcPoints(v.last(), v.last() - v[v.size() - 2], p));
        update();
        return;
    }
    if (m_segment == Segment::Arc && !v.isEmpty() && !m_hasDirection && !m_hasDistance) {
        // Arc segment: the first click is a point on the arc, the second its end.
        if (!m_hasArcThrough) {
            m_arcThrough = p;
            m_hasArcThrough = true;
            Q_EMIT statusMessage(tr("Arc: click the end point of the arc."));
            update();
            return;
        }
        m_sketch->addVertices(arcPoints(v.last(), m_arcThrough, p));
        m_hasArcThrough = false;
        update();
        return;
    }
    if (m_segment == Segment::RightAngle && v.size() >= 2 && !m_hasDirection) {
        // Right angle: the new segment is perpendicular to the previous one.
        const QPointF d = v.last() - v[v.size() - 2];
        m_direction = std::atan2(d.y(), d.x()) + 1.5707963267948966;
        m_hasDirection = true;
    }
    m_sketch->addVertex(constrained(p));
    m_hasDirection = m_hasDistance = false; // a constraint applies to one segment
    update();
}

bool MapCanvas::sketchKey(QKeyEvent *event)
{
    const Qt::KeyboardModifiers mods = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    const bool hasVertex = !m_sketch->vertices().isEmpty();
    switch (event->key()) {
    case Qt::Key_F6: askAbsolute(); return true;
    case Qt::Key_F3: squareAndFinish(); return true;
    case Qt::Key_F4:
        if (!m_sketch->finishPart())
            Q_EMIT statusMessage(tr("Finish Part: the current part needs more vertices (lines 2, polygons 3)."));
        else
            Q_EMIT statusMessage(tr("Part finished. Draw the next part; F2 finishes the multipart feature."));
        return true;
    case Qt::Key_Delete:
        if (mods == Qt::ControlModifier) { // Ctrl+Delete: delete the sketch
            m_sketch->cancel();
            m_hasDirection = m_hasDistance = false;
            update();
            return true;
        }
        return false;
    case Qt::Key_D:
        if (mods == (Qt::ControlModifier | Qt::ShiftModifier) && hasVertex) {
            askDelta();
            return true;
        }
        if (mods == Qt::NoModifier && hasVertex) {
            askDistance();
            return true;
        }
        return false;
    default: break;
    }
    if (mods != Qt::NoModifier || !hasVertex)
        return false;
    switch (event->key()) {
    case Qt::Key_A: askDirection(); return true;
    case Qt::Key_G: askDirectionDistance(); return true;
    case Qt::Key_F: askDeflection(); return true;
    case Qt::Key_P: constrainToSegment(false); return true;
    case Qt::Key_E: constrainToSegment(true); return true;
    default: return false;
    }
}

void MapCanvas::showSketchMenu(const QPoint &global, const QPointF &map)
{
    Q_UNUSED(map);
    const bool hasVertex = !m_sketch->vertices().isEmpty();
    const bool polygon = m_sketch->type() == Sketch::Type::Polygon;
    QMenu menu(this);
    auto add = [&](const QString &text, const QKeySequence &key, bool enabled, auto fn) {
        QAction *a = menu.addAction(text, this, fn);
        a->setShortcut(key);
        a->setEnabled(enabled);
        return a;
    };
    add(tr("Direction..."), QKeySequence(Qt::Key_A), hasVertex, [this] { askDirection(); });
    add(tr("Distance..."), QKeySequence(Qt::Key_D), hasVertex, [this] { askDistance(); });
    add(tr("Direction/Distance..."), QKeySequence(Qt::Key_G), hasVertex, [this] { askDirectionDistance(); });
    add(tr("Deflection..."), QKeySequence(Qt::Key_F), m_sketch->vertices().size() >= 2, [this] { askDeflection(); });
    menu.addSeparator();
    add(tr("Absolute X,Y..."), QKeySequence(Qt::Key_F6), true, [this] { askAbsolute(); });
    add(tr("Delta X,Y..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D), hasVertex, [this] { askDelta(); });
    menu.addSeparator();
    add(tr("Parallel"), QKeySequence(Qt::Key_P), hasVertex, [this] { constrainToSegment(false); });
    add(tr("Perpendicular"), QKeySequence(Qt::Key_E), hasVertex, [this] { constrainToSegment(true); });
    menu.addSeparator();
    add(tr("Delete Vertex"), QKeySequence(Qt::Key_Backspace), hasVertex, [this] {
        m_sketch->removeLastVertex();
        update();
    });
    add(tr("Finish"), QKeySequence(Qt::Key_F2), m_sketch->canFinish(), [this] { m_sketch->finish(); });
    add(tr("Finish Part"), QKeySequence(Qt::Key_F4), (m_sketch->type() == Sketch::Type::Line || polygon) && m_sketch->canFinish(),
        [this] { m_sketch->finishPart(); update(); });
    add(tr("Square and Finish"), QKeySequence(Qt::Key_F3), polygon && m_sketch->vertices().size() >= 3,
        [this] { squareAndFinish(); });
    add(tr("Delete Sketch"), QKeySequence(Qt::CTRL | Qt::Key_Delete), true, [this] {
        m_sketch->cancel();
        m_hasDirection = m_hasDistance = false;
        update();
    });
    menu.exec(global);
}

namespace {
bool askNumbers(QWidget *parent, const QString &title, const QStringList &labels, QVector<double> *values)
{
    QDialog d(parent);
    d.setWindowTitle(title);
    auto *form = new QFormLayout(&d);
    QVector<QLineEdit *> edits;
    for (int i = 0; i < labels.size(); ++i) {
        auto *e = new QLineEdit(i < values->size() ? QString::number((*values)[i], 'f', 3) : QString(), &d);
        e->setValidator(new QDoubleValidator(&d));
        form->addRow(labels[i], e);
        edits << e;
    }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    form->addRow(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    edits.first()->selectAll();
    if (d.exec() != QDialog::Accepted)
        return false;
    values->resize(labels.size());
    for (int i = 0; i < labels.size(); ++i) {
        bool ok = false;
        (*values)[i] = QLocale().toDouble(edits[i]->text(), &ok);
        if (!ok)
            (*values)[i] = edits[i]->text().toDouble(&ok);
        if (!ok)
            return false;
    }
    return true;
}
double lastSegmentAngle(const QVector<QPointF> &v)
{
    const QPointF d = v.last() - v[v.size() - 2];
    return std::atan2(d.y(), d.x());
}
} // namespace

void MapCanvas::askDirection()
{
    QVector<double> v{m_hasDirection ? qRadiansToDegrees(m_direction) : 0.0};
    if (!askNumbers(this, tr("Direction"), {tr("Direction (degrees, counter-clockwise from east):")}, &v))
        return;
    m_direction = qDegreesToRadians(v[0]);
    m_hasDirection = true;
    update(); // the next click lands on this direction
}

void MapCanvas::askDistance()
{
    QVector<double> v{m_hasDistance ? m_distance : 0.0};
    if (!askNumbers(this, tr("Distance"), {tr("Distance (map units):")}, &v) || v[0] <= 0)
        return;
    m_distance = v[0];
    m_hasDistance = true;
    update();
}

void MapCanvas::askDirectionDistance()
{
    QVector<double> v{0.0, 0.0};
    if (!askNumbers(this, tr("Direction/Distance"), {tr("Direction (degrees):"), tr("Distance:")}, &v) || v[1] <= 0)
        return;
    const QPointF a = m_sketch->vertices().last();
    const double r = qDegreesToRadians(v[0]);
    m_hasDirection = m_hasDistance = false;
    addSketchVertex(a + QPointF(std::cos(r), std::sin(r)) * v[1]);
}

void MapCanvas::askDeflection()
{
    if (m_sketch->vertices().size() < 2)
        return;
    QVector<double> v{90.0, 0.0};
    if (!askNumbers(this, tr("Deflection"), {tr("Deflection angle from the last segment (degrees, + left):"), tr("Distance (0 = click):")}, &v))
        return;
    m_direction = lastSegmentAngle(m_sketch->vertices()) + qDegreesToRadians(v[0]);
    m_hasDirection = true;
    if (v[1] > 0) {
        m_distance = v[1];
        m_hasDistance = true;
        addSketchVertex(m_sketch->vertices().last() + QPointF(std::cos(m_direction), std::sin(m_direction)));
        return;
    }
    update();
}

void MapCanvas::askAbsolute()
{
    QVector<double> v{m_hasSnap ? m_snapPoint.x() : m_center.x(), m_hasSnap ? m_snapPoint.y() : m_center.y()};
    if (!askNumbers(this, tr("Absolute X,Y"), {tr("X:"), tr("Y:")}, &v))
        return;
    m_hasDirection = m_hasDistance = false;
    addSketchVertex(QPointF(v[0], v[1]));
}

void MapCanvas::askDelta()
{
    QVector<double> v{0.0, 0.0};
    if (!askNumbers(this, tr("Delta X,Y"), {tr("Delta X:"), tr("Delta Y:")}, &v))
        return;
    m_hasDirection = m_hasDistance = false;
    addSketchVertex(m_sketch->vertices().last() + QPointF(v[0], v[1]));
}

void MapCanvas::constrainToSegment(bool perpendicular)
{
    if (!m_snap)
        return;
    QLineF seg;
    const QPointF at = toMap(mapFromGlobal(QCursor::pos()));
    if (!m_snap->nearestSegment(at, 10.0 * m_upp, &seg)) {
        Q_EMIT statusMessage(tr("Point at a feature edge, then press %1.").arg(perpendicular ? QStringLiteral("E") : QStringLiteral("P")));
        return;
    }
    m_direction = std::atan2(seg.dy(), seg.dx()) + (perpendicular ? 1.5707963267948966 : 0.0);
    m_hasDirection = true;
    update();
}

void MapCanvas::squareAndFinish()
{
    // Pro F3: add the corner that makes the last two angles 90 degrees, then finish the polygon.
    const QVector<QPointF> v = m_sketch->vertices();
    if (m_sketch->type() != Sketch::Type::Polygon || v.size() < 3)
        return;
    const QPointF last = v.last(), prev = v[v.size() - 2], first = v.first();
    const QPointF d = last - prev;
    const QPointF n(-d.y(), d.x()); // perpendicular to the last segment, through `last`
    const double nn = n.x() * n.x() + n.y() * n.y();
    if (nn <= 0)
        return;
    const double t = ((first - last).x() * n.x() + (first - last).y() * n.y()) / nn;
    const QPointF corner = last + n * t;
    m_hasDirection = m_hasDistance = false;
    if (QLineF(corner, last).length() > 1e-9 && QLineF(corner, first).length() > 1e-9)
        m_sketch->addVertex(corner);
    m_sketch->finish();
}

QRectF MapCanvas::selectionBoundsMap(bool *hasOut) const
{
    QRectF r;
    bool has = false;
    if (hasOut)
        *hasOut = false;
    if (!m_doc)
        return r;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->selectedCount() || !vl->drawn())
            continue;
        const QRectF e = vl->selectionExtent();
        r = has ? QRectF(QPointF(std::min(r.left(), e.left()), std::min(r.top(), e.top())),
                         QPointF(std::max(r.right(), e.right()), std::max(r.bottom(), e.bottom())))
                : e;
        has = true;
    }
    if (hasOut)
        *hasOut = has;
    return r;
}

void MapCanvas::paintSelectionGhost(QPainter &p, const std::function<QPointF(const QPointF &)> &xf) const
{
    if (!m_doc)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QTransform w2s = worldToScreen();
    const QColor line(QStringLiteral("#2A7D0C"));
    QColor fill(123, 196, 14, 60);
    int drawn = 0;
    for (const MapLayerPtr &l : m_doc->layers()) {
        auto vl = std::dynamic_pointer_cast<VectorLayer>(l);
        if (!vl || !vl->selectedCount() || !vl->drawn())
            continue;
        for (int i : vl->selectedIndexes()) {
            if (++drawn > 3000)
                break;
            for (const QPointF &pt : vl->points(i)) {
                p.setPen(QPen(line, 1.6));
                p.setBrush(fill);
                p.drawEllipse(w2s.map(xf(pt)), 5, 5);
            }
            const bool poly = vl->isPolygon(i);
            for (const QVector<QPointF> &part : vl->parts(i)) {
                QPolygonF sp;
                for (const QPointF &pt : part)
                    sp << w2s.map(xf(pt));
                p.setPen(QPen(QColor(255, 255, 255, 200), 4));
                p.setBrush(Qt::NoBrush);
                poly ? p.drawPolygon(sp) : p.drawPolyline(sp);
                p.setPen(QPen(line, 1.8, Qt::DashLine));
                p.setBrush(poly ? QBrush(fill) : QBrush(Qt::NoBrush));
                poly ? p.drawPolygon(sp) : p.drawPolyline(sp);
            }
        }
    }
    p.restore();
}

} // namespace cartova
