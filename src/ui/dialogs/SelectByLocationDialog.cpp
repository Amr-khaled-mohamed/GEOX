#include "ui/dialogs/SelectByLocationDialog.h"

#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>

#include <ogr_geometry.h>

#include <memory>

namespace cartova {

namespace {
enum Relation { Intersect, WithinDistance, Within, Contains, Touches, Crosses };

// Feature geometry (map coordinates) -> OGR, for the GEOS predicates.
std::unique_ptr<OGRGeometry> ogrOf(const VectorLayer &l, int i)
{
    const QVector<QPointF> pts = l.points(i);
    if (!pts.isEmpty()) {
        auto mp = std::make_unique<OGRMultiPoint>();
        for (const QPointF &p : pts)
            mp->addGeometry(std::make_unique<OGRPoint>(p.x(), p.y()));
        return mp;
    }
    const auto parts = l.parts(i);
    if (l.isPolygon(i)) {
        std::vector<OGRGeometry *> polys;
        for (const auto &part : parts) {
            auto *ring = new OGRLinearRing();
            for (const QPointF &p : part)
                ring->addPoint(p.x(), p.y());
            ring->closeRings();
            auto *poly = new OGRPolygon();
            poly->addRingDirectly(ring);
            polys.push_back(poly);
        }
        if (polys.size() == 1)
            return std::unique_ptr<OGRGeometry>(polys.front());
        int valid = 0;
        return std::unique_ptr<OGRGeometry>(OGRGeometryFactory::organizePolygons(polys.data(), int(polys.size()), &valid, nullptr));
    }
    auto ml = std::make_unique<OGRMultiLineString>();
    for (const auto &part : parts) {
        auto ls = std::make_unique<OGRLineString>();
        for (const QPointF &p : part)
            ls->addPoint(p.x(), p.y());
        ml->addGeometry(std::move(ls));
    }
    return ml;
}
} // namespace

SelectByLocationDialog::SelectByLocationDialog(MapDocument *doc, int layerIndex, QWidget *parent)
    : QDialog(parent), m_doc(doc)
{
    setWindowTitle(tr("Select By Location"));
    resize(480, 260);
    auto *form = new QFormLayout(this);
    m_input = new QComboBox(this);
    m_selecting = new QComboBox(this);
    for (int i = 0; i < doc->count(); ++i)
        if (std::dynamic_pointer_cast<VectorLayer>(doc->at(i))) {
            m_input->addItem(Theme::icon("layers"), doc->at(i)->name, i);
            m_selecting->addItem(Theme::icon("layers"), doc->at(i)->name, i);
        }
    if (const int k = m_input->findData(layerIndex); k >= 0)
        m_input->setCurrentIndex(k);
    if (m_selecting->count() > 1)
        m_selecting->setCurrentIndex(m_input->currentIndex() == 0 ? 1 : 0);
    m_relation = new QComboBox(this);
    m_relation->addItem(tr("Intersect"), Intersect);
    m_relation->addItem(tr("Within a distance"), WithinDistance);
    m_relation->addItem(tr("Within (completely)"), Within);
    m_relation->addItem(tr("Contain"), Contains);
    m_relation->addItem(tr("Boundary touches"), Touches);
    m_relation->addItem(tr("Crossed by the outline of"), Crosses);
    m_distance = new QDoubleSpinBox(this);
    m_distance->setRange(0, 1e9);
    m_distance->setDecimals(3);
    m_distance->setValue(10);
    m_distance->setSuffix(tr(" map units"));
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("New selection"), int(VectorLayer::SelectionMode::New));
    m_mode->addItem(tr("Add to current selection"), int(VectorLayer::SelectionMode::Add));
    m_mode->addItem(tr("Remove from current selection"), int(VectorLayer::SelectionMode::Remove));
    m_mode->addItem(tr("Select subset from current selection"), int(VectorLayer::SelectionMode::Intersect));
    form->addRow(tr("Input Features"), m_input);
    form->addRow(tr("Relationship"), m_relation);
    form->addRow(tr("Selecting Features"), m_selecting);
    form->addRow(tr("Search Distance"), m_distance);
    form->addRow(tr("Selection Type"), m_mode);
    m_status = new QLabel(tr("If the selecting layer has a selection, only the selected features are used."), this);
    m_status->setWordWrap(true);
    form->addRow(m_status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
    form->addRow(buttons);
    auto syncDistance = [this] { m_distance->setEnabled(m_relation->currentData().toInt() == WithinDistance); };
    connect(m_relation, &QComboBox::currentIndexChanged, this, syncDistance);
    syncDistance();
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &SelectByLocationDialog::apply);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        apply();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void SelectByLocationDialog::apply()
{
    auto input = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(m_input->currentData().toInt()));
    auto selecting = std::dynamic_pointer_cast<VectorLayer>(m_doc->at(m_selecting->currentData().toInt()));
    if (!input || !selecting)
        return;
    const int rel = m_relation->currentData().toInt();
    const double dist = rel == WithinDistance ? m_distance->value() : 0.0;

    // Selecting geometries: the selection of that layer, or every feature.
    QVector<int> selIdx = selecting->selectedIndexes();
    if (selIdx.isEmpty())
        for (int i = 0; i < selecting->featureCount(); ++i)
            if (!selecting->isDeleted(i))
                selIdx.append(i);
    struct Sel {
        std::unique_ptr<OGRGeometry> geom;
        QRectF box;
    };
    std::vector<Sel> sels;
    for (int i : selIdx) {
        QRectF b = selecting->featureExtent(i).adjusted(-dist, -dist, dist, dist);
        sels.push_back({ogrOf(*selecting, i), b});
    }

    QVector<int> hits;
    for (int i = 0; i < input->featureCount(); ++i) {
        if (input->isDeleted(i))
            continue;
        const QRectF fb = input->featureExtent(i);
        std::unique_ptr<OGRGeometry> g;
        for (const Sel &s : sels) {
            // Bounding-box prefilter, then the exact GEOS predicate.
            if (fb.right() < s.box.left() || fb.left() > s.box.right() || fb.bottom() < s.box.top() || fb.top() > s.box.bottom())
                continue;
            if (input == selecting && &s - &sels[0] >= 0 && selIdx.value(int(&s - &sels[0])) == i)
                continue; // a feature never selects itself
            if (!g)
                g = ogrOf(*input, i);
            bool ok = false;
            switch (rel) {
            case Intersect: ok = g->Intersects(s.geom.get()); break;
            case WithinDistance: ok = g->Distance(s.geom.get()) <= dist; break;
            case Within: ok = g->Within(s.geom.get()); break;
            case Contains: ok = g->Contains(s.geom.get()); break;
            case Touches: ok = g->Touches(s.geom.get()); break;
            case Crosses: ok = g->Crosses(s.geom.get()); break;
            }
            if (ok) {
                hits.append(i);
                break;
            }
        }
    }
    input->select(hits, static_cast<VectorLayer::SelectionMode>(m_mode->currentData().toInt()));
    m_doc->notifySelectionChanged(input.get());
    m_status->setText(tr("%L1 feature(s) selected in %2.").arg(input->selectedCount()).arg(input->name));
}

} // namespace cartova
