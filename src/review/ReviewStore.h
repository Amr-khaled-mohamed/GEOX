#pragma once

#include "review/Reviewer.h"

#include <QDateTime>
#include <QString>
#include <QVector>

class GDALDataset;

namespace cartova::review {

// Status workflow (CR2 §8):
//   Open (new) → Reviewed → Assigned → In Correction → Ready for Recheck → Resolved → Verified
//   Open / Reviewed / Assigned → Rejected (not an error) or Exception (waived) → Verified
//   Ready for Recheck → In Correction (fix not accepted); any status → Open (Reopened).
// Rules:
//   - Verified must be set by another user than the one who set the previous status (separation
//     of duties), unless reviewer/allowSelfVerify is set.
//   - Assigned needs the user who will correct it.
//   - Critical errors (severity 1) are closed as Exception or Rejected only with a written reason.
//   - Reopening needs a reason.
// Every change is appended to the result's history (time, user, from → to, note).
QStringList statuses();
QString checkTransition(const QString &from, const QString &to, const QString &user, const QString &lastUser,
                        int severity = 3, const QString &note = {}, const QString &assignee = {});

struct Result {
    qint64 id = -1;
    qint64 runId = -1;
    Finding finding;
    QString status = QStringLiteral("Open");
    QString assignee; // correction user (Assigned / In Correction)
    QString note;
    QString history;  // one line per change
    QString updatedBy;
    QDateTime updated;
};

struct RunInfo {
    qint64 id = -1;
    QDateTime started, finished;
    QString user;
    int rules = 0, results = 0;
};

struct Comparison {
    int newCount = 0, fixedCount = 0, remainingCount = 0;
    QStringList newKeys, fixedKeys;
};

// Per-project results store: a GeoPackage next to the project (<project>.reviewer.gpkg) with the
// tables rules, runs and results. Nothing is written to the reviewed data.
class ReviewStore {
public:
    ~ReviewStore();
    static std::unique_ptr<ReviewStore> open(const QString &path, QString *error);
    QString path() const { return m_path; }

    QVector<Rule> rules();
    QString saveRules(const QVector<Rule> &rules);

    // Rules are saved with a version: a rule whose definition changed gets version + 1. Results already marked Exception in an earlier run keep that status
    // (an accepted exception is not reported again as open).
    qint64 addRun(const QVector<Finding> &findings, const QDateTime &started, int ruleCount, const QString &user,
                  QString *error);
    QVector<RunInfo> runs();
    QVector<Result> results(qint64 runId);
    QString setStatus(const QList<qint64> &resultIds, const QString &status, const QString &note, const QString &user,
                      const QString &assignee = {});
    Comparison compare(qint64 olderRun, qint64 newerRun);

    // Report of one run: .xlsx / .csv / .ods (table) or .pdf (summary + table).
    QString exportReport(qint64 runId, const QString &file);

private:
    ReviewStore() = default;
    QString m_path;
    GDALDataset *m_ds = nullptr;
};

QString currentUser();

} // namespace cartova::review
