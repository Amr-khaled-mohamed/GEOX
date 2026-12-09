#include "ui/panes/ReviewerPane.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QThread>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

#include <ogr_geometry.h>

namespace cartova {

using namespace review;

namespace {
QList<std::shared_ptr<VectorLayer>> vectorLayers(MapDocument *doc)
{
    QList<std::shared_ptr<VectorLayer>> out;
    for (const MapLayerPtr &l : doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l))
            out << vl;
    return out;
}
std::shared_ptr<VectorLayer> byName(MapDocument *doc, const QString &name)
{
    for (const auto &vl : vectorLayers(doc))
        if (vl->name == name)
            return vl;
    // A working copy is named "<layer> (edit)".
    for (const auto &vl : vectorLayers(doc))
        if (vl->name == name + QObject::tr(" (edit)"))
            return vl;
    return {};
}
} // namespace

// ============================================================================
// Results pane
// ============================================================================
ReviewerPane::ReviewerPane(MapDocument *doc, std::function<QString()> storePath, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_storePath(std::move(storePath))
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *bar = new QWidget(this);
    bar->setObjectName("MapBottomBar");
    bar->setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(4, 2, 4, 2);
    auto button = [&](const char *icon, const QString &text, const QString &tip) {
        auto *b = new QToolButton(bar);
        b->setIcon(Theme::icon(icon));
        b->setText(text);
        b->setToolTip(tip);
        b->setToolButtonStyle(text.isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        b->setAutoRaise(true);
        h->addWidget(b);
        return b;
    };
    QToolButton *run = button("play", tr("Run"), tr("Run the enabled reviewer rules"));
    QToolButton *rules = button("list-checks", tr("Rules"), tr("Rule Manager"));
    h->addSpacing(8);
    m_runs = new QComboBox(bar);
    m_runs->setMinimumWidth(240);
    m_runs->setToolTip(tr("Reviewer run"));
    h->addWidget(m_runs);
    m_statusFilter = new QComboBox(bar);
    m_statusFilter->addItem(tr("All statuses"));
    m_statusFilter->addItems(statuses());
    h->addWidget(m_statusFilter);
    h->addSpacing(8);
    QToolButton *prev = button("arrow-left", QString(), tr("Previous error (zoom and select)"));
    QToolButton *nxt = button("arrow-right", QString(), tr("Next error (zoom and select)"));
    QToolButton *status = button("check", tr("Set Status"),
                                 tr("Workflow: Reviewed → Assigned → In Correction → Ready for Recheck → Resolved → Verified; "
                                    "Rejected, Exception (Waived), Reopen"));
    status->setPopupMode(QToolButton::InstantPopup);
    auto *sm = new QMenu(status);
    for (const QString &s : {QStringLiteral("Reviewed"), QStringLiteral("Assigned"), QStringLiteral("In Correction"),
                             QStringLiteral("Ready for Recheck"), QStringLiteral("Resolved")})
        sm->addAction(s == QLatin1String("Assigned") ? tr("Assign To...") : tr(s.toUtf8().constData()), this, [this, s] { setStatus(s); });
    sm->addSeparator();
    sm->addAction(tr("Rejected (not an error)"), this, [this] { setStatus(QStringLiteral("Rejected")); });
    sm->addAction(tr("Exception / Waived"), this, [this] { setStatus(QStringLiteral("Exception")); });
    sm->addAction(tr("Verified"), this, [this] { setStatus(QStringLiteral("Verified")); });
    sm->addSeparator();
    sm->addAction(tr("Reopen"), this, [this] { setStatus(QStringLiteral("Open")); });
    status->setMenu(sm);
    QToolButton *compare = button("columns-2", tr("Compare"), tr("Compare two runs: new, fixed and remaining errors"));
    QToolButton *report = button("file-output", tr("Report"), tr("Export the run as Excel / CSV / PDF"));
    QToolButton *fix = button("c-repair", tr("Fix"), tr("Fix the selected error (Subtract, Create Feature, Merge, Extend, Trim, Snap, Repair, Explode, Split, Delete)"));
    h->addStretch();
    v->addWidget(bar);

    auto *split = new QSplitter(Qt::Horizontal, this);
    m_table = new QTableWidget(0, 10, split);
    m_table->setHorizontalHeaderLabels({tr("#"), tr("Severity"), tr("Rule"), tr("Check"), tr("Layer"), tr("ObjectID"),
                                        tr("Description"), tr("Status"), tr("Assigned to"), tr("Updated by")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->verticalHeader()->hide();
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSortingEnabled(true);
    m_table->verticalHeader()->setDefaultSectionSize(22);
    m_detail = new QLabel(split);
    m_detail->setObjectName("PaneHint");
    m_detail->setWordWrap(true);
    m_detail->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_detail->setMargin(6);
    m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    split->setStretchFactor(0, 4);
    split->setStretchFactor(1, 1);
    v->addWidget(split, 1);

    connect(run, &QToolButton::clicked, this, &ReviewerPane::runRules);
    connect(rules, &QToolButton::clicked, this, &ReviewerPane::manageRules);
    connect(prev, &QToolButton::clicked, this, [this] { next(-1); });
    connect(nxt, &QToolButton::clicked, this, [this] { next(1); });
    connect(compare, &QToolButton::clicked, this, &ReviewerPane::compareRuns);
    connect(report, &QToolButton::clicked, this, &ReviewerPane::exportReport);
    connect(fix, &QToolButton::clicked, this, [this, fix] { showFixMenu(fix->mapToGlobal(QPoint(0, fix->height()))); });
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table, &QTableWidget::customContextMenuRequested, this,
            [this](const QPoint &p) { showFixMenu(m_table->viewport()->mapToGlobal(p)); });
    connect(m_runs, &QComboBox::currentIndexChanged, this, &ReviewerPane::showResults);
    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, &ReviewerPane::showResults);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ReviewerPane::inspect);
}

review::ReviewStore *ReviewerPane::store()
{
    const QString p = m_storePath();
    if (!m_store || m_store->path() != p) {
        QString err;
        m_store = ReviewStore::open(p, &err);
        if (!m_store)
            QMessageBox::warning(this, tr("Data Reviewer"), err);
        reloadRuns();
    }
    return m_store.get();
}

void ReviewerPane::reloadRuns(qint64 select)
{
    if (!m_store)
        return;
    const QSignalBlocker b(m_runs);
    m_runs->clear();
    const QVector<RunInfo> runs = m_store->runs();
    for (int i = runs.size() - 1; i >= 0; --i)
        m_runs->addItem(tr("Run %1 · %2 · %3 results").arg(runs[i].id).arg(runs[i].finished.toString(QStringLiteral("yyyy-MM-dd HH:mm"))).arg(runs[i].results),
                        runs[i].id);
    if (select >= 0)
        m_runs->setCurrentIndex(m_runs->findData(select));
    showResults();
}

void ReviewerPane::showResults()
{
    m_table->setSortingEnabled(false);
    m_table->setRowCount(0);
    m_results.clear();
    if (!m_store || m_runs->currentIndex() < 0) {
        m_detail->setText(tr("No reviewer run yet. Define rules (Rules), then Run."));
        return;
    }
    const QString filter = m_statusFilter->currentIndex() > 0 ? m_statusFilter->currentText() : QString();
    for (const Result &r : m_store->results(m_runs->currentData().toLongLong()))
        if (filter.isEmpty() || r.status == filter)
            m_results.append(r);
    m_table->setRowCount(m_results.size());
    for (int i = 0; i < m_results.size(); ++i) {
        const Result &r = m_results[i];
        auto set = [&](int c, const QVariant &v) {
            auto *it = new QTableWidgetItem;
            it->setData(Qt::DisplayRole, v);
            it->setData(Qt::UserRole, i);
            m_table->setItem(i, c, it);
        };
        set(0, r.id);
        set(1, r.finding.severity);
        set(2, r.finding.ruleName);
        set(3, r.finding.ruleType);
        set(4, r.finding.layerName);
        set(5, r.finding.fid >= 0 ? QVariant(r.finding.fid) : QVariant(QString()));
        set(6, r.finding.description);
        set(7, r.status);
        set(8, r.assignee);
        set(9, r.updatedBy);
    }
    m_table->setSortingEnabled(true);
    m_table->resizeColumnsToContents();
    m_detail->setText(tr("%1 result(s). Select a row (or use Previous / Next) to zoom to the error.").arg(m_results.size()));
}

std::shared_ptr<VectorLayer> ReviewerPane::layerFor(const Finding &f) const
{
    for (const auto &vl : vectorLayers(m_doc))
        if ((vl->source == f.source && (vl->subLayer == f.sourceLayer || f.sourceLayer.isEmpty())) ||
            (vl->catalogSource() == f.source && vl->catalogLayer() == f.sourceLayer))
            return vl;
    return byName(m_doc, f.layerName);
}

void ReviewerPane::inspect()
{
    const QList<QTableWidgetItem *> sel = m_table->selectedItems();
    if (sel.isEmpty())
        return;
    const int i = sel.first()->data(Qt::UserRole).toInt();
    if (i < 0 || i >= m_results.size())
        return;
    const Result &r = m_results[i];
    // Error Inspector: details + history, zoom to the error, select the feature.
    m_detail->setText(tr("<b>%1</b> · %2<br>%3<br>Layer %4%5<br>Status <b>%6</b>%7<br><br><small>%8</small>")
                          .arg(r.finding.ruleName.toHtmlEscaped() + tr(" (rule v%1)").arg(r.finding.ruleVersion),
                               r.finding.ruleType.toHtmlEscaped() + tr(" · severity %1").arg(r.finding.severity) +
                                   (r.assignee.isEmpty() ? QString() : tr(" · assigned to %1").arg(r.assignee.toHtmlEscaped())),
                               r.finding.description.toHtmlEscaped(), r.finding.layerName.toHtmlEscaped(),
                               r.finding.fid >= 0 ? tr(", ObjectID %1").arg(r.finding.fid) : QString(), r.status,
                               r.note.isEmpty() ? QString() : QStringLiteral(" · ") + r.note.toHtmlEscaped(),
                               r.history.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))));
    QRectF extent;
    if (!r.finding.wkt.isEmpty()) {
        OGRGeometry *g = nullptr;
        const QByteArray w = r.finding.wkt.toUtf8();
        if (OGRGeometryFactory::createFromWkt(w.constData(), nullptr, &g) == OGRERR_NONE && g) {
            OGREnvelope e;
            g->getEnvelope(&e);
            extent = QRectF(QPointF(e.MinX, e.MinY), QPointF(e.MaxX, e.MaxY)).normalized();
            OGRGeometryFactory::destroyGeometry(g);
        }
    }
    if (auto vl = layerFor(r.finding); vl && r.finding.fid >= 0) {
        if (const int fi = vl->indexOfFid(r.finding.fid); fi >= 0) {
            vl->select({fi}, VectorLayer::SelectionMode::New);
            m_doc->notifySelectionChanged(vl.get());
            if (extent.isNull())
                extent = vl->featureExtent(fi);
        }
    }
    if (!extent.isNull()) {
        const double pad = std::max({extent.width(), extent.height(), 5.0}) * 0.6;
        Q_EMIT zoomTo(extent.adjusted(-pad, -pad, pad, pad));
    }
}

const Result *ReviewerPane::currentResult() const
{
    const QList<QTableWidgetItem *> sel = m_table->selectedItems();
    if (sel.isEmpty())
        return nullptr;
    const int i = sel.first()->data(Qt::UserRole).toInt();
    return i >= 0 && i < m_results.size() ? &m_results[i] : nullptr;
}

void ReviewerPane::showFixMenu(const QPoint &globalPos)
{
    const Result *r = currentResult();
    if (!r || !store()) {
        Q_EMIT message(tr("Select an error in Reviewer Results first."));
        return;
    }
    RuleType type = RuleType::InvalidGeometry;
    bool known = false;
    for (const Rule &rule : m_store->rules())
        if (rule.id == r->finding.ruleId) {
            type = rule.type;
            known = true;
        }
    const Finding f = r->finding;
    const bool oneFeature = f.fid >= 0;
    QMenu menu(this);
    auto fix = [&](const QString &text, const QString &action, const QString &tip) {
        QAction *a = menu.addAction(text, this, [this, f, action] { Q_EMIT fixRequested(f, action); });
        a->setToolTip(tip);
    };
    if (known) {
        switch (type) {
        case RuleType::Overlap:
        case RuleType::PolyMustNotOverlapWith:
            if (oneFeature)
                fix(tr("Subtract (remove the overlap from this feature)"), QStringLiteral("subtract"),
                    tr("The overlapping area is removed from the selected feature; the other keeps it."));
            if (oneFeature && type == RuleType::Overlap) {
                fix(tr("Merge (keep the overlap in this feature, remove it from the others)"), QStringLiteral("keep_overlap"), {});
                fix(tr("Merge the two features into one..."), QStringLiteral("merge_features"),
                    tr("Asks first; the feature that comes first in the layer keeps its attributes."));
            }
            break;
        case RuleType::PolyMustBeCoveredByFeatureClassOf:
        case RuleType::PolyMustCoverEachOther:
            if (oneFeature)
                fix(tr("Subtract (remove the uncovered area)"), QStringLiteral("subtract"), {});
            break;
        case RuleType::Gaps:
            fix(tr("Create Feature (fill the gap with a new polygon)"), QStringLiteral("create_feature"), {});
            fix(tr("Merge To Largest (add the gap to the largest neighbour)"), QStringLiteral("merge_largest"), {});
            break;
        case RuleType::Dangles:
            if (oneFeature) {
                fix(tr("Extend (to the next line in its direction)..."), QStringLiteral("extend"), {});
                fix(tr("Trim (cut back to the last crossing)..."), QStringLiteral("trim"), {});
                fix(tr("Snap (move the end onto the nearest line)..."), QStringLiteral("snap"), {});
            }
            break;
        case RuleType::LineMustNotHavePseudoNodes:
            fix(tr("Merge (join the two lines into one)..."), QStringLiteral("merge_lines"),
                tr("Asks first; the first line keeps its attributes."));
            break;
        case RuleType::InvalidGeometry:
        case RuleType::DuplicateVertices:
        case RuleType::LineMustNotSelfOverlap:
        case RuleType::Spike:
            if (oneFeature)
                fix(tr("Repair Geometry"), QStringLiteral("repair"), tr("Removes duplicate vertices and makes the shape valid."));
            break;
        case RuleType::Multipart:
            if (oneFeature)
                fix(tr("Explode (one feature per part)"), QStringLiteral("explode"), {});
            break;
        case RuleType::LineMustNotIntersect:
        case RuleType::LineMustNotIntersectOrTouchInterior:
        case RuleType::LineMustNotOverlap:
        case RuleType::LineMustNotSelfIntersect:
            if (oneFeature)
                fix(tr("Split at intersections (Planarize)"), QStringLiteral("planarize"), {});
            break;
        case RuleType::DuplicateGeometry:
        case RuleType::PointMustBeDisjoint:
        case RuleType::SmallFeature:
        case RuleType::SliverPolygon:
        case RuleType::EmptyGeometry:
            if (oneFeature)
                fix(tr("Delete Feature..."), QStringLiteral("delete"), tr("Asks first; undoable until you save."));
            break;
        default:
            break;
        }
    }
    if (!menu.isEmpty())
        menu.addSeparator();
    menu.addAction(tr("Mark as Exception..."), this, [this] { setStatus(QStringLiteral("Exception")); });
    menu.addAction(tr("Zoom To"), this, &ReviewerPane::inspect);
    menu.exec(globalPos);
}

void ReviewerPane::next(int step)
{
    const int rows = m_table->rowCount();
    if (rows == 0)
        return;
    int cur = m_table->currentRow();
    cur = cur < 0 ? (step > 0 ? 0 : rows - 1) : (cur + step + rows) % rows;
    m_table->selectRow(cur);
    m_table->scrollToItem(m_table->item(cur, 0));
}

void ReviewerPane::setStatus(const QString &status)
{
    if (!store())
        return;
    QList<qint64> ids;
    for (const QModelIndex &idx : m_table->selectionModel()->selectedRows())
        ids << m_results.value(m_table->item(idx.row(), 0)->data(Qt::UserRole).toInt()).id;
    if (ids.isEmpty())
        return;
    QString note, assignee;
    bool ok = false;
    if (status == QLatin1String("Assigned")) {
        assignee = QInputDialog::getText(this, tr("Assign To"), tr("User who will correct the selected error(s):"),
                                         QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok || assignee.isEmpty())
            return;
    }
    if (status == QLatin1String("Exception") || status == QLatin1String("Rejected") || status == QLatin1String("Open") ||
        status == QLatin1String("In Correction")) {
        const QString question = status == QLatin1String("Exception")  ? tr("Why is this acceptable (waived)?")
                                 : status == QLatin1String("Rejected") ? tr("Why is this not an error?")
                                 : status == QLatin1String("Open")     ? tr("Why is it reopened?")
                                                                       : tr("Note (optional):");
        note = QInputDialog::getText(this, tr("Set Status"), question, QLineEdit::Normal, {}, &ok);
        if (!ok)
            return;
    }
    const QString problems = m_store->setStatus(ids, status, note, currentUser(), assignee);
    if (!problems.isEmpty())
        QMessageBox::warning(this, tr("Set Status"), problems);
    const int row = m_table->currentRow();
    showResults();
    if (row >= 0 && row < m_table->rowCount())
        m_table->selectRow(row);
}

void ReviewerPane::runRules() { runRulesFiltered({}, {}, tr("Data Reviewer")); }

void ReviewerPane::runRulesFiltered(const std::function<bool(const Rule &)> &filter, const QRectF &extent, const QString &title)
{
    if (!store())
        return;
    auto usable = [&filter](QVector<Rule> rs) {
        for (Rule &r : rs)
            r.enabled = r.enabled && (!filter || filter(r));
        return rs;
    };
    QVector<Rule> rules = usable(m_store->rules());
    if (std::none_of(rules.begin(), rules.end(), [](const Rule &r) { return r.enabled; })) {
        if (filter)
            QMessageBox::information(this, title, tr("There is no enabled rule of this kind yet. Add one in the Rule Manager "
                                                     "(Check: the \"Topology\" entries)."));
        manageRules();
        rules = usable(m_store->rules());
        if (std::none_of(rules.begin(), rules.end(), [](const Rule &r) { return r.enabled; }))
            return;
    }
    // Review what the map shows: a layer being edited is reviewed through its working copy.
    for (Rule &r : rules) {
        if (auto vl = byName(m_doc, r.layerName)) {
            r.source = vl->source;
            r.sourceLayer = vl->subLayer.isEmpty() ? vl->name : vl->subLayer;
        }
        if (auto ol = byName(m_doc, r.otherName); ol && needsOtherLayer(r.type)) {
            r.otherSource = ol->source;
            r.otherLayer = ol->subLayer.isEmpty() ? ol->name : ol->subLayer;
        }
    }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    auto *progress = new QProgressDialog(tr("Running reviewer rules..."), tr("Cancel"), 0, 0, this);
    progress->setWindowTitle(title);
    progress->setMinimumDuration(0);
    progress->setAttribute(Qt::WA_DeleteOnClose);
    connect(progress, &QProgressDialog::canceled, this, [cancel] { *cancel = true; });
    progress->show();
    const QString mapCrs = m_doc->crs();
    const QDateTime started = QDateTime::currentDateTime();
    QPointer<ReviewerPane> self(this);
    QPointer<QProgressDialog> pd(progress);
    const int ruleCount = int(std::count_if(rules.begin(), rules.end(), [](const Rule &r) { return r.enabled; }));
    QThread *t = QThread::create([self, pd, rules, cancel, mapCrs, started, extent, ruleCount] {
        QStringList log;
        RunOptions o;
        o.mapCrs = mapCrs;
        o.extent = extent;
        o.cancel = cancel.get();
        o.progress = [pd](int i, int n, const QString &text) {
            QMetaObject::invokeMethod(qApp, [pd, i, n, text] {
                if (pd) {
                    pd->setMaximum(n);
                    pd->setValue(i - 1);
                    pd->setLabelText(QObject::tr("Rule %1 of %2: %3").arg(i).arg(n).arg(text));
                }
            });
        };
        const QVector<Finding> findings = review::run(rules, o, &log);
        QMetaObject::invokeMethod(qApp, [self, pd, findings, log, cancel, started, n = ruleCount] {
            if (pd)
                pd->close();
            if (!self || !self->m_store)
                return;
            if (*cancel) {
                Q_EMIT self->message(QObject::tr("Reviewer run cancelled; nothing stored."));
                return;
            }
            QString err;
            const qint64 id = self->m_store->addRun(findings, started, n, currentUser(), &err);
            if (id < 0) {
                QMessageBox::warning(self, QObject::tr("Data Reviewer"), err);
                return;
            }
            self->reloadRuns(id);
            Q_EMIT self->message(QObject::tr("Reviewer run %1: %2 result(s). %3").arg(id).arg(findings.size()).arg(log.join(QStringLiteral(" · "))));
        });
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void ReviewerPane::manageRules()
{
    if (!store())
        return;
    ReviewerRulesDialog d(m_doc, m_store->rules(), this);
    if (d.exec() != QDialog::Accepted)
        return;
    if (const QString e = m_store->saveRules(d.rules()); !e.isEmpty())
        QMessageBox::warning(this, tr("Rules"), e);
}

void ReviewerPane::exportReport()
{
    if (!store() || m_runs->currentIndex() < 0)
        return;
    const QString f = QFileDialog::getSaveFileName(this, tr("Reviewer Report"), tr("Reviewer run %1.xlsx").arg(m_runs->currentData().toLongLong()),
                                                   tr("Excel (*.xlsx);;PDF report (*.pdf);;CSV (*.csv);;OpenDocument (*.ods)"));
    if (f.isEmpty())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QString e = m_store->exportReport(m_runs->currentData().toLongLong(), f);
    QApplication::restoreOverrideCursor();
    if (e.isEmpty())
        Q_EMIT message(tr("Report written: %1").arg(QDir::toNativeSeparators(f)));
    else
        QMessageBox::warning(this, tr("Reviewer Report"), e);
}

void ReviewerPane::compareRuns()
{
    if (!store() || m_runs->count() < 2) {
        QMessageBox::information(this, tr("Compare Runs"), tr("Two runs are needed."));
        return;
    }
    QStringList names;
    for (int i = 0; i < m_runs->count(); ++i)
        names << m_runs->itemText(i);
    bool ok = false;
    const QString older = QInputDialog::getItem(this, tr("Compare Runs"), tr("Compare the selected run with:"), names,
                                                std::min(m_runs->currentIndex() + 1, int(names.size()) - 1), false, &ok);
    if (!ok)
        return;
    const qint64 a = m_runs->itemData(names.indexOf(older)).toLongLong(), b = m_runs->currentData().toLongLong();
    const Comparison c = m_store->compare(std::min(a, b), std::max(a, b));
    QMessageBox box(QMessageBox::Information, tr("Compare Runs"),
                    tr("Run %1 → run %2\n\nNew errors: %3\nFixed (gone): %4\nRemaining: %5")
                        .arg(std::min(a, b)).arg(std::max(a, b)).arg(c.newCount).arg(c.fixedCount).arg(c.remainingCount),
                    QMessageBox::Ok, this);
    box.setDetailedText(tr("New:\n%1\n\nFixed:\n%2").arg(c.newKeys.join(QLatin1Char('\n')), c.fixedKeys.join(QLatin1Char('\n'))));
    box.exec();
}

// ============================================================================
// Rule Manager
// ============================================================================
ReviewerRulesDialog::ReviewerRulesDialog(MapDocument *doc, const QVector<Rule> &rules, QWidget *parent)
    : QDialog(parent), m_doc(doc), m_rules(rules)
{
    setWindowTitle(tr("Reviewer Rules"));
    resize(900, 520);
    auto *h = new QHBoxLayout(this);
    auto *left = new QVBoxLayout;
    m_list = new QTableWidget(0, 4, this);
    m_list->setHorizontalHeaderLabels({tr("Rule"), tr("Check"), tr("Layer"), tr("Severity")});
    m_list->horizontalHeader()->setStretchLastSection(true);
    m_list->verticalHeader()->hide();
    m_list->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    left->addWidget(m_list, 1);
    auto *btns = new QHBoxLayout;
    auto *add = new QPushButton(Theme::icon("square-plus"), tr("Add"), this);
    auto *rec = new QPushButton(Theme::icon("list-checks"), tr("Add Recommended..."), this);
    auto *del = new QPushButton(Theme::icon("trash-2"), tr("Remove"), this);
    rec->setToolTip(tr("Adds the usual checks for a layer: geometry, duplicates, domains, and overlaps/gaps "
                       "(polygons) or dangles (lines)"));
    btns->addWidget(add);
    btns->addWidget(rec);
    btns->addWidget(del);
    btns->addStretch();
    left->addLayout(btns);
    h->addLayout(left, 3);

    auto *form = new QFormLayout;
    m_enabled = new QCheckBox(tr("Enabled"), this);
    m_name = new QLineEdit(this);
    m_type = new QComboBox(this);
    for (RuleGroup g : {RuleGroup::Geometry, RuleGroup::Attributes, RuleGroup::PolygonTopology, RuleGroup::LineTopology,
                        RuleGroup::PointTopology, RuleGroup::DataQuality}) {
        if (m_type->count() > 0)
            m_type->insertSeparator(m_type->count());
        for (RuleType t : allTypes())
            if (groupOf(t) == g)
                m_type->addItem(QStringLiteral("%1 · %2").arg(groupName(g), typeName(t)), int(t));
    }
    m_layer = new QComboBox(this);
    m_other = new QComboBox(this);
    m_field = new QComboBox(this);
    m_where = new QLineEdit(this);
    m_where->setPlaceholderText(QStringLiteral("e.g.  ROAD_CLASS IS NULL AND SUBTYPE_CD = 2"));
    m_where->setToolTip(tr("Attribute Query: the features that match are errors.\n"
                           "Other checks: only the features that match are checked (empty = all)."));
    m_value = new QDoubleSpinBox(this);
    m_value->setRange(0, 1e9);
    m_value->setDecimals(3);
    m_valueLabel = new QLabel(tr("Value:"), this);
    m_severity = new QSpinBox(this);
    m_severity->setRange(1, 5);
    m_severity->setToolTip(tr("1 = highest"));
    for (const auto &vl : vectorLayers(doc)) {
        m_layer->addItem(vl->name);
        m_other->addItem(vl->name);
    }
    form->addRow(m_enabled);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Check:"), m_type);
    form->addRow(tr("Layer:"), m_layer);
    form->addRow(tr("Other layer:"), m_other);
    form->addRow(tr("Field:"), m_field);
    form->addRow(tr("SQL where / filter:"), m_where);
    form->addRow(m_valueLabel, m_value);
    form->addRow(tr("Severity:"), m_severity);
    auto *note = new QLabel(tr("Distances and areas are in the layer's own units (metres for most projected systems). "
                               "The data is only read."), this);
    note->setWordWrap(true);
    note->setObjectName("PaneHint");
    form->addRow(note);
    auto *right = new QVBoxLayout;
    right->addLayout(form);
    right->addStretch();
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    right->addWidget(bb);
    h->addLayout(right, 2);

    connect(bb, &QDialogButtonBox::accepted, this, [this] {
        storeEditor();
        accept();
    });
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QTableWidget::itemSelectionChanged, this, [this] {
        storeEditor();
        m_current = m_list->currentRow();
        loadEditor();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        storeEditor();
        Rule r;
        r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        r.name = tr("New rule");
        r.layerName = m_layer->currentText();
        m_rules.append(r);
        refreshList();
        m_list->selectRow(m_rules.size() - 1);
    });
    connect(rec, &QPushButton::clicked, this, &ReviewerRulesDialog::addRecommended);
    connect(del, &QPushButton::clicked, this, [this] {
        if (m_current < 0 || m_current >= m_rules.size())
            return;
        m_rules.removeAt(m_current);
        m_current = -1;
        refreshList();
    });
    auto changed = [this] {
        if (m_loading)
            return;
        storeEditor();
        loadEditor(); // shows / hides the inputs of the check type
        if (m_current >= 0) {
            m_list->item(m_current, 0)->setText(m_rules[m_current].name);
            m_list->item(m_current, 1)->setText(typeName(m_rules[m_current].type));
            m_list->item(m_current, 2)->setText(m_rules[m_current].layerName);
            m_list->item(m_current, 3)->setText(QString::number(m_rules[m_current].severity));
        }
    };
    connect(m_type, &QComboBox::currentIndexChanged, this, changed);
    connect(m_layer, &QComboBox::currentIndexChanged, this, changed);
    connect(m_name, &QLineEdit::editingFinished, this, changed);
    connect(m_severity, &QSpinBox::valueChanged, this, changed);
    connect(m_enabled, &QCheckBox::toggled, this, changed);
    connect(m_field, &QComboBox::currentIndexChanged, this, [this] { storeEditor(); });
    connect(m_other, &QComboBox::currentIndexChanged, this, [this] { storeEditor(); });
    connect(m_where, &QLineEdit::editingFinished, this, [this] { storeEditor(); });
    connect(m_value, &QDoubleSpinBox::valueChanged, this, [this] { storeEditor(); });
    refreshList();
    if (!m_rules.isEmpty())
        m_list->selectRow(0);
    else
        loadEditor();
}

void ReviewerRulesDialog::refreshList()
{
    const QSignalBlocker b(m_list);
    m_list->setRowCount(m_rules.size());
    for (int i = 0; i < m_rules.size(); ++i) {
        const Rule &r = m_rules[i];
        m_list->setItem(i, 0, new QTableWidgetItem(r.name));
        m_list->setItem(i, 1, new QTableWidgetItem(typeName(r.type)));
        m_list->setItem(i, 2, new QTableWidgetItem(r.layerName));
        m_list->setItem(i, 3, new QTableWidgetItem(QString::number(r.severity)));
        if (!r.enabled)
            for (int c = 0; c < 4; ++c)
                m_list->item(i, c)->setForeground(Qt::gray);
    }
    m_list->resizeColumnsToContents();
    if (m_current >= m_rules.size())
        m_current = -1;
    loadEditor();
}

void ReviewerRulesDialog::loadEditor()
{
    m_loading = true;
    const bool has = m_current >= 0 && m_current < m_rules.size();
    for (QWidget *w : std::initializer_list<QWidget *>{m_enabled, m_name, m_type, m_layer, m_other, m_field, m_where, m_value, m_severity})
        w->setEnabled(has);
    if (has) {
        const Rule &r = m_rules[m_current];
        m_enabled->setChecked(r.enabled);
        m_name->setText(r.name);
        m_type->setCurrentIndex(m_type->findData(int(r.type)));
        m_layer->setCurrentIndex(std::max(0, m_layer->findText(r.layerName)));
        m_other->setCurrentIndex(std::max(0, m_other->findText(r.otherName)));
        m_field->clear();
        if (r.type != RuleType::RequiredField && r.type != RuleType::UniqueValue)
            m_field->addItem(tr("(all fields)"), QString());
        if (auto vl = byName(m_doc, m_layer->currentText())) {
            QString err;
            if (auto src = AttributeSource::open(vl->source, vl->subLayer, &err))
                for (const FieldInfo &f : src->fields())
                    m_field->addItem(f.displayName() == f.name ? f.name : QStringLiteral("%1 (%2)").arg(f.name, f.displayName()), f.name);
        }
        m_field->setCurrentIndex(std::max(0, m_field->findData(r.field)));
        m_where->setText(r.where);
        m_value->setValue(r.value);
        m_severity->setValue(r.severity);
        // Every input stays open; the ones a check does not use say so in their tooltip.
        auto mark = [](QWidget *w, bool used, const QString &why) {
            w->setEnabled(true);
            w->setToolTip(used ? QString() : why);
        };
        mark(m_other, needsOtherLayer(r.type), tr("Used by the rules between two layers (topology \"With / By / Of\" rules, "
                                                  "Within Distance, Must Be Covered By)."));
        mark(m_field, needsField(r.type), tr("Used by Required Field, Domain Check and Unique Value."));
        const QString vlabel = valueLabel(r.type);
        mark(m_value, !vlabel.isEmpty(), tr("This check has no value."));
        m_valueLabel->setText(vlabel.isEmpty() ? tr("Value:") : vlabel);
    }
    m_loading = false;
}

void ReviewerRulesDialog::storeEditor()
{
    if (m_loading || m_current < 0 || m_current >= m_rules.size())
        return;
    Rule &r = m_rules[m_current];
    r.enabled = m_enabled->isChecked();
    r.name = m_name->text().trimmed().isEmpty() ? typeName(RuleType(m_type->currentData().toInt())) : m_name->text().trimmed();
    r.type = RuleType(m_type->currentData().toInt());
    r.layerName = m_layer->currentText();
    if (auto vl = byName(m_doc, r.layerName)) {
        r.source = vl->catalogSource();
        r.sourceLayer = vl->catalogLayer();
    }
    r.otherName = m_other->currentText();
    if (auto ol = byName(m_doc, r.otherName)) {
        r.otherSource = ol->catalogSource();
        r.otherLayer = ol->catalogLayer();
    }
    r.field = m_field->currentData().toString();
    if (r.field.isEmpty() && m_field->currentIndex() >= 0 && !m_field->currentText().startsWith(QLatin1Char('(')))
        r.field = m_field->currentText();
    r.where = m_where->text().trimmed();
    r.value = m_value->value();
    r.severity = m_severity->value();
}

void ReviewerRulesDialog::addRecommended()
{
    storeEditor();
    bool ok = false;
    QStringList names;
    for (const auto &vl : vectorLayers(m_doc))
        names << vl->name;
    if (names.isEmpty())
        return;
    const QString name = QInputDialog::getItem(this, tr("Add Recommended Rules"), tr("Layer:"), names, 0, false, &ok);
    if (!ok)
        return;
    auto vl = byName(m_doc, name);
    if (!vl)
        return;
    QList<QPair<RuleType, double>> set{{RuleType::InvalidGeometry, 0}, {RuleType::EmptyGeometry, 0},
                                       {RuleType::DuplicateGeometry, 0}, {RuleType::DomainCheck, 0}};
    // Topology rules of the layer itself (0.19.0); rules between two layers are added by hand.
    if (vl->geometryKind() == VectorLayer::GeometryKind::Polygon)
        set << qMakePair(RuleType::Overlap, 0.01) << qMakePair(RuleType::Gaps, 0.01) << qMakePair(RuleType::SmallFeature, 0.5)
            << qMakePair(RuleType::DuplicateVertices, 0.0);
    else if (vl->geometryKind() == VectorLayer::GeometryKind::Line)
        set << qMakePair(RuleType::Dangles, 0.01) << qMakePair(RuleType::SmallFeature, 0.2)
            << qMakePair(RuleType::LineMustNotIntersect, 0.001) << qMakePair(RuleType::LineMustNotOverlap, 0.001)
            << qMakePair(RuleType::LineMustNotSelfIntersect, 0.001) << qMakePair(RuleType::LineMustNotHavePseudoNodes, 0.001)
            << qMakePair(RuleType::DuplicateVertices, 0.0);
    else if (vl->geometryKind() == VectorLayer::GeometryKind::Point)
        set << qMakePair(RuleType::PointMustBeDisjoint, 0.001);
    for (const auto &[type, value] : set) {
        Rule r;
        r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        r.type = type;
        r.name = QStringLiteral("%1 · %2").arg(name, typeName(type));
        r.layerName = name;
        r.source = vl->catalogSource();
        r.sourceLayer = vl->catalogLayer();
        r.value = value;
        r.severity = type == RuleType::InvalidGeometry || type == RuleType::EmptyGeometry ? 1
                     : type == RuleType::DomainCheck                                       ? 2
                     : type == RuleType::LineMustNotHavePseudoNodes || type == RuleType::DuplicateVertices ? 4
                                                                                                          : 3;
        m_rules.append(r);
    }
    refreshList();
    m_list->selectRow(m_rules.size() - 1);
}

} // namespace cartova
