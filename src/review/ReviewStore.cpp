#include "review/ReviewStore.h"
#include "core/SafeOverwrite.h"

#include "data/GdalEnv.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QPageSize>
#include <QPdfWriter>
#include <QSet>
#include <QSettings>
#include <QTextDocument>

#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogrsf_frmts.h>

namespace cartova::review {

namespace {
QString tr(const char *s) { return QCoreApplication::translate("ReviewStore", s); }

void addField(OGRLayer *l, const char *name, OGRFieldType t)
{
    OGRFieldDefn d(name, t);
    l->CreateField(&d);
}

QString str(OGRFeature *f, const char *field) { return QString::fromUtf8(f->GetFieldAsString(field)); }

Result toResult(OGRFeature *f)
{
    Result r;
    r.id = f->GetFID();
    r.runId = f->GetFieldAsInteger64("run_id");
    r.finding.ruleId = str(f, "rule_id");
    r.finding.ruleName = str(f, "rule_name");
    r.finding.ruleType = str(f, "rule_type");
    r.finding.ruleVersion = qMax(1, f->GetFieldAsInteger("rule_version"));
    r.assignee = str(f, "assigned_to");
    r.finding.severity = f->GetFieldAsInteger("severity");
    r.finding.layerName = str(f, "layer_name");
    r.finding.source = str(f, "source");
    r.finding.sourceLayer = str(f, "source_layer");
    r.finding.fid = f->GetFieldAsInteger64("feature_id");
    r.finding.description = str(f, "description");
    r.finding.wkt = str(f, "wkt");
    r.finding.key = str(f, "rkey");
    r.status = str(f, "status");
    r.note = str(f, "note");
    r.history = str(f, "history");
    r.updatedBy = str(f, "updated_by");
    r.updated = QDateTime::fromString(str(f, "updated"), Qt::ISODate);
    return r;
}
} // namespace

QString currentUser()
{
    const QString u = qEnvironmentVariable("USERNAME");
    return u.isEmpty() ? qEnvironmentVariable("USER") : u;
}

QStringList statuses()
{
    return {"Open", "Reviewed", "Assigned", "In Correction", "Ready for Recheck", "Resolved", "Rejected", "Exception", "Verified"};
}

QString checkTransition(const QString &from, const QString &to, const QString &user, const QString &lastUser, int severity,
                        const QString &note, const QString &assignee)
{
    if (!statuses().contains(to))
        return tr("Unknown status %1.").arg(to);
    if (from == to && to != QLatin1String("Assigned"))
        return {};
    static const QHash<QString, QStringList> allowed{
        {"Open", {"Reviewed", "Assigned", "Resolved", "Rejected", "Exception"}},
        {"Reviewed", {"Assigned", "Resolved", "Rejected", "Exception"}},
        {"Assigned", {"Assigned", "In Correction", "Resolved", "Rejected", "Exception"}},
        {"In Correction", {"Assigned", "Ready for Recheck"}},
        {"Ready for Recheck", {"In Correction", "Resolved"}},
        {"Resolved", {"Verified"}},
        {"Rejected", {"Verified"}},
        {"Exception", {"Verified"}},
        {"Verified", {}},
    };
    const bool reopen = to == QLatin1String("Open");
    if (!reopen && !allowed.value(from).contains(to))
        return tr("%1 → %2 is not allowed. Workflow: Open → Reviewed → Assigned → In Correction → Ready for Recheck → "
                  "Resolved → Verified; Rejected / Exception → Verified; Reopen from any status.").arg(from, to);
    if (reopen && note.trimmed().isEmpty())
        return tr("Reopening needs a reason.");
    if (to == QLatin1String("Assigned") && assignee.trimmed().isEmpty())
        return tr("Assigned needs the user who will correct the error.");
    if (severity <= 1 && (to == QLatin1String("Exception") || to == QLatin1String("Rejected")) && note.trimmed().isEmpty())
        return tr("Critical error (severity 1): %1 needs a documented reason.").arg(to);
    if (to == QLatin1String("Verified") && user == lastUser && !QSettings().value("reviewer/allowSelfVerify", false).toBool())
        return tr("Verification must be done by another user than the one who set %1 (%2).").arg(from, lastUser);
    return {};
}

ReviewStore::~ReviewStore()
{
    if (m_ds)
        GDALClose(m_ds);
}

std::unique_ptr<ReviewStore> ReviewStore::open(const QString &path, QString *error)
{
    std::unique_ptr<ReviewStore> s(new ReviewStore);
    s->m_path = path;
    const bool exists = QFileInfo::exists(path);
    if (exists) {
        s->m_ds = GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_UPDATE);
    } else {
        GDALDriver *drv = GetGDALDriverManager()->GetDriverByName("GPKG");
        s->m_ds = drv ? drv->Create(path.toUtf8().constData(), 0, 0, 0, GDT_Unknown, nullptr) : nullptr;
    }
    if (!s->m_ds) {
        *error = tr("Cannot open the reviewer store %1: %2").arg(path, gdal::lastErrorMessage());
        return nullptr;
    }
    GDALDataset *ds = s->m_ds;
    if (!ds->GetLayerByName("rules")) {
        OGRLayer *l = ds->CreateLayer("rules", nullptr, wkbNone, nullptr);
        addField(l, "definition", OFTString);
    }
    if (!ds->GetLayerByName("runs")) {
        OGRLayer *l = ds->CreateLayer("runs", nullptr, wkbNone, nullptr);
        addField(l, "started", OFTString);
        addField(l, "finished", OFTString);
        addField(l, "run_by", OFTString);
        addField(l, "rule_count", OFTInteger);
        addField(l, "result_count", OFTInteger);
    }
    if (!ds->GetLayerByName("results")) {
        OGRLayer *l = ds->CreateLayer("results", nullptr, wkbNone, nullptr);
        addField(l, "run_id", OFTInteger64);
        for (const char *f : {"rule_id", "rule_name", "rule_type"})
            addField(l, f, OFTString);
        addField(l, "severity", OFTInteger);
        for (const char *f : {"layer_name", "source", "source_layer"})
            addField(l, f, OFTString);
        addField(l, "feature_id", OFTInteger64);
        for (const char *f : {"description", "wkt", "rkey", "status", "note", "history", "updated_by", "updated"})
            addField(l, f, OFTString);
    }
    // Stores made by earlier versions get the newer columns.
    OGRLayer *res = ds->GetLayerByName("results");
    if (res->GetLayerDefn()->GetFieldIndex("assigned_to") < 0)
        addField(res, "assigned_to", OFTString);
    if (res->GetLayerDefn()->GetFieldIndex("rule_version") < 0)
        addField(res, "rule_version", OFTInteger);
    return s;
}

QVector<Rule> ReviewStore::rules()
{
    QVector<Rule> out;
    OGRLayer *l = m_ds->GetLayerByName("rules");
    l->ResetReading();
    for (auto &f : *l)
        out.append(Rule::fromJson(QJsonDocument::fromJson(f->GetFieldAsString("definition")).object()));
    return out;
}

QString ReviewStore::saveRules(const QVector<Rule> &input)
{
    // Versions: a rule whose definition changed (anything but the version itself) gets version + 1.
    QHash<QString, Rule> old;
    for (const Rule &r : this->rules())
        old.insert(r.id, r);
    auto body = [](Rule r) {
        r.version = 0;
        return QJsonDocument(r.toJson()).toJson(QJsonDocument::Compact);
    };
    QVector<Rule> rules = input;
    for (Rule &r : rules)
        if (const auto it = old.constFind(r.id); it != old.cend())
            r.version = body(r) == body(*it) ? it->version : it->version + 1;
    OGRLayer *l = m_ds->GetLayerByName("rules");
    m_ds->StartTransaction();
    QList<GIntBig> ids;
    l->ResetReading();
    for (auto &f : *l)
        ids << f->GetFID();
    for (GIntBig id : ids)
        l->DeleteFeature(id);
    for (const Rule &r : rules) {
        OGRFeatureUniquePtr f(OGRFeature::CreateFeature(l->GetLayerDefn()));
        f->SetField("definition", QJsonDocument(r.toJson()).toJson(QJsonDocument::Compact).constData());
        if (l->CreateFeature(f.get()) != OGRERR_NONE) {
            m_ds->RollbackTransaction();
            return tr("Cannot save the rules: %1").arg(gdal::lastErrorMessage());
        }
    }
    m_ds->CommitTransaction();
    return {};
}

qint64 ReviewStore::addRun(const QVector<Finding> &findings, const QDateTime &started, int ruleCount, const QString &user,
                           QString *error)
{
    // Accepted exceptions of earlier runs carry over.
    QHash<QString, QPair<qint64, QString>> exceptions; // key -> (run, history)
    OGRLayer *res = m_ds->GetLayerByName("results");
    res->SetAttributeFilter("status = 'Exception' OR (status = 'Verified' AND history LIKE '%→ Exception%')");
    for (auto &f : *res) {
        const QString key = str(f.get(), "rkey");
        const qint64 run = f->GetFieldAsInteger64("run_id");
        if (!exceptions.contains(key) || exceptions[key].first < run)
            exceptions[key] = {run, str(f.get(), "history")};
    }
    res->SetAttributeFilter(nullptr);

    m_ds->StartTransaction();
    OGRLayer *runs = m_ds->GetLayerByName("runs");
    OGRFeatureUniquePtr r(OGRFeature::CreateFeature(runs->GetLayerDefn()));
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    r->SetField("started", started.toString(Qt::ISODate).toUtf8().constData());
    r->SetField("finished", now.toUtf8().constData());
    r->SetField("run_by", user.toUtf8().constData());
    r->SetField("rule_count", ruleCount);
    r->SetField("result_count", int(findings.size()));
    if (runs->CreateFeature(r.get()) != OGRERR_NONE) {
        m_ds->RollbackTransaction();
        *error = gdal::lastErrorMessage();
        return -1;
    }
    const qint64 runId = r->GetFID();
    for (const Finding &f : findings) {
        OGRFeatureUniquePtr o(OGRFeature::CreateFeature(res->GetLayerDefn()));
        o->SetField("run_id", GIntBig(runId));
        o->SetField("rule_id", f.ruleId.toUtf8().constData());
        o->SetField("rule_name", f.ruleName.toUtf8().constData());
        o->SetField("rule_type", f.ruleType.toUtf8().constData());
        o->SetField("rule_version", f.ruleVersion);
        o->SetField("severity", f.severity);
        o->SetField("layer_name", f.layerName.toUtf8().constData());
        o->SetField("source", f.source.toUtf8().constData());
        o->SetField("source_layer", f.sourceLayer.toUtf8().constData());
        o->SetField("feature_id", GIntBig(f.fid));
        o->SetField("description", f.description.toUtf8().constData());
        o->SetField("wkt", f.wkt.toUtf8().constData());
        o->SetField("rkey", f.key.toUtf8().constData());
        QString status = QStringLiteral("Open");
        QString history = QStringLiteral("%1 %2 created by run %3").arg(now, user).arg(runId);
        if (const auto it = exceptions.constFind(f.key); it != exceptions.cend()) {
            status = QStringLiteral("Exception");
            history += QStringLiteral("\n%1 %2 Exception carried over from run %3").arg(now, user).arg(it->first);
        }
        o->SetField("status", status.toUtf8().constData());
        o->SetField("history", history.toUtf8().constData());
        o->SetField("updated_by", user.toUtf8().constData());
        o->SetField("updated", now.toUtf8().constData());
        if (res->CreateFeature(o.get()) != OGRERR_NONE) {
            m_ds->RollbackTransaction();
            *error = gdal::lastErrorMessage();
            return -1;
        }
    }
    m_ds->CommitTransaction();
    return runId;
}

QVector<RunInfo> ReviewStore::runs()
{
    QVector<RunInfo> out;
    OGRLayer *l = m_ds->GetLayerByName("runs");
    l->ResetReading();
    for (auto &f : *l) {
        RunInfo r;
        r.id = f->GetFID();
        r.started = QDateTime::fromString(str(f.get(), "started"), Qt::ISODate);
        r.finished = QDateTime::fromString(str(f.get(), "finished"), Qt::ISODate);
        r.user = str(f.get(), "run_by");
        r.rules = f->GetFieldAsInteger("rule_count");
        r.results = f->GetFieldAsInteger("result_count");
        out.append(r);
    }
    return out;
}

QVector<Result> ReviewStore::results(qint64 runId)
{
    QVector<Result> out;
    OGRLayer *l = m_ds->GetLayerByName("results");
    l->SetAttributeFilter(QStringLiteral("run_id = %1").arg(runId).toUtf8().constData());
    for (auto &f : *l)
        out.append(toResult(f.get()));
    l->SetAttributeFilter(nullptr);
    return out;
}

QString ReviewStore::setStatus(const QList<qint64> &resultIds, const QString &status, const QString &note, const QString &user,
                               const QString &assignee)
{
    OGRLayer *l = m_ds->GetLayerByName("results");
    QStringList problems;
    m_ds->StartTransaction();
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    for (qint64 id : resultIds) {
        OGRFeatureUniquePtr f(l->GetFeature(id));
        if (!f)
            continue;
        const Result r = toResult(f.get());
        if (const QString e = checkTransition(r.status, status, user, r.updatedBy, r.finding.severity, note, assignee); !e.isEmpty()) {
            problems << QStringLiteral("#%1: %2").arg(id).arg(e);
            continue;
        }
        if (r.status == status && note.isEmpty() && assignee.isEmpty())
            continue;
        const bool reopen = status == QLatin1String("Open") && r.status != QLatin1String("Open");
        QString h = r.history + (reopen ? QStringLiteral("\n%1 %2 %3 → Open (Reopened)").arg(now, user, r.status)
                                        : QStringLiteral("\n%1 %2 %3 → %4").arg(now, user, r.status, status));
        if (!assignee.isEmpty())
            h += QStringLiteral(" · assigned to %1").arg(assignee);
        if (!note.isEmpty())
            h += QStringLiteral(" (%1)").arg(note);
        if (!assignee.isEmpty())
            f->SetField("assigned_to", assignee.toUtf8().constData());
        else if (reopen)
            f->SetField("assigned_to", "");
        f->SetField("status", status.toUtf8().constData());
        if (!note.isEmpty())
            f->SetField("note", note.toUtf8().constData());
        f->SetField("history", h.toUtf8().constData());
        f->SetField("updated_by", user.toUtf8().constData());
        f->SetField("updated", now.toUtf8().constData());
        l->SetFeature(f.get());
    }
    m_ds->CommitTransaction();
    return problems.join(QLatin1Char('\n'));
}

Comparison ReviewStore::compare(qint64 olderRun, qint64 newerRun)
{
    QSet<QString> a, b;
    for (const Result &r : results(olderRun))
        a.insert(r.finding.key);
    for (const Result &r : results(newerRun))
        b.insert(r.finding.key);
    Comparison c;
    for (const QString &k : b) {
        if (a.contains(k)) {
            ++c.remainingCount;
        } else {
            c.newKeys << k;
            ++c.newCount;
        }
    }
    for (const QString &k : a)
        if (!b.contains(k)) {
            c.fixedKeys << k;
            ++c.fixedCount;
        }
    return c;
}

QString ReviewStore::exportReport(qint64 runId, const QString &file)
{
    const QString ext = QFileInfo(file).suffix().toLower();
    const QVector<Result> rs = results(runId);
    if (ext == QLatin1String("pdf")) {
        QMap<QString, int> byRule, byStatus;
        QMap<int, int> bySeverity;
        for (const Result &r : rs) {
            byRule[r.finding.ruleName]++;
            byStatus[r.status]++;
            bySeverity[r.finding.severity]++;
        }
        RunInfo info;
        for (const RunInfo &ri : runs())
            if (ri.id == runId)
                info = ri;
        auto esc = [](const QString &s) { return s.toHtmlEscaped(); };
        QString html = QStringLiteral("<h2>GEOX Data Reviewer report</h2><p>Run %1 · %2 · by %3 · %4 rules · %5 results</p>")
                           .arg(runId)
                           .arg(info.finished.toString(QStringLiteral("yyyy-MM-dd HH:mm")), esc(info.user))
                           .arg(info.rules)
                           .arg(rs.size());
        auto table = [&](const QString &title, const QList<QPair<QString, int>> &rows) {
            html += QStringLiteral("<h3>%1</h3><table border='1' cellspacing='0' cellpadding='3'>").arg(title);
            for (const auto &[k, v] : rows)
                html += QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>").arg(esc(k)).arg(v);
            html += QStringLiteral("</table>");
        };
        QList<QPair<QString, int>> rows;
        for (auto it = byRule.cbegin(); it != byRule.cend(); ++it)
            rows.append({it.key(), it.value()});
        table(tr("By rule"), rows);
        rows.clear();
        for (auto it = byStatus.cbegin(); it != byStatus.cend(); ++it)
            rows.append({it.key(), it.value()});
        table(tr("By status"), rows);
        rows.clear();
        for (auto it = bySeverity.cbegin(); it != bySeverity.cend(); ++it)
            rows.append({tr("Severity %1").arg(it.key()), it.value()});
        table(tr("By severity"), rows);
        html += QStringLiteral("<h3>%1</h3><table border='1' cellspacing='0' cellpadding='2' style='font-size:8pt'>"
                               "<tr><th>#</th><th>Rule</th><th>Sev.</th><th>Layer</th><th>ObjectID</th><th>Description</th><th>Status</th><th>Assigned to</th></tr>")
                    .arg(tr("Results"));
        int n = 0;
        for (const Result &r : rs) {
            if (++n > 5000) {
                html += QStringLiteral("<tr><td colspan='7'>… %1</td></tr>").arg(tr("see the Excel export for all rows"));
                break;
            }
            html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td><td>%5</td><td>%6</td><td>%7</td><td>%8</td></tr>")
                        .arg(r.id)
                        .arg(esc(r.finding.ruleName) + QStringLiteral(" v%1").arg(r.finding.ruleVersion))
                        .arg(r.finding.severity)
                        .arg(esc(r.finding.layerName))
                        .arg(r.finding.fid >= 0 ? QString::number(r.finding.fid) : QString())
                        .arg(esc(r.finding.description), esc(r.status), esc(r.assignee));
        }
        html += QStringLiteral("</table>");
        if (QString keepErr; !safety::keepCopyBeforeOverwrite(file, nullptr, &keepErr))
            return keepErr;
        QPdfWriter pdf(file);
        pdf.setPageSize(QPageSize(QPageSize::A4));
        pdf.setTitle(QStringLiteral("GEOX Data Reviewer report"));
        QTextDocument doc;
        doc.setHtml(html);
        doc.print(&pdf);
        return QFileInfo::exists(file) ? QString() : tr("The PDF could not be written.");
    }
    const char *driver = ext == QLatin1String("xlsx") ? "XLSX" : ext == QLatin1String("ods") ? "ODS" : ext == QLatin1String("csv") ? "CSV" : nullptr;
    if (!driver)
        return tr("Use .xlsx, .ods, .csv or .pdf.");
    QList<QByteArray> args{"-f", driver, "-sql",
                           QStringLiteral("SELECT fid AS result_id, run_id, rule_name, rule_version, rule_type, severity, layer_name, "
                                          "source_layer, feature_id, description, status, assigned_to, note, updated_by, updated, history "
                                          "FROM results WHERE run_id = %1 ORDER BY severity, rule_name, feature_id")
                               .arg(runId)
                               .toUtf8(),
                           "-nln", "Reviewer Results"};
    std::vector<char *> argv;
    for (QByteArray &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    GDALVectorTranslateOptions *o = GDALVectorTranslateOptionsNew(argv.data(), nullptr);
    GDALDatasetH src = GDALDataset::ToHandle(m_ds);
    int usage = 0;
    if (QString keepErr; !safety::keepCopyBeforeOverwrite(file, nullptr, &keepErr)) {
        GDALVectorTranslateOptionsFree(o);
        return keepErr;
    }
    QFile::remove(file);
    GDALDatasetH out = GDALVectorTranslate(file.toUtf8().constData(), nullptr, 1, &src, o, &usage);
    GDALVectorTranslateOptionsFree(o);
    if (!out)
        return tr("Export failed: %1").arg(gdal::lastErrorMessage());
    GDALClose(out);
    return {};
}

} // namespace cartova::review
