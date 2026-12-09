#pragma once

#include "review/ReviewStore.h"

#include <QDialog>
#include <QRectF>
#include <QWidget>
#include <functional>
#include <memory>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;
class QCheckBox;
class QTableWidget;

namespace cartova {

class MapDocument;
class VectorLayer;

// Reviewer Results pane (bottom dock) with the Error Inspector: run the rules, browse the results of
// any run, zoom to and select each error (Previous / Next), set statuses through the workflow,
// compare two runs and export a report. Results are stored per project (ReviewStore).
class ReviewerPane : public QWidget {
    Q_OBJECT
public:
    ReviewerPane(MapDocument *doc, std::function<QString()> storePath, QWidget *parent = nullptr);

    void runRules();
    // Runs only the enabled rules accepted by `filter` (all when empty), on the features inside
    // `extent` (map CRS; empty = whole layers). Used by Validate Topology / Validate Current Extent.
    void runRulesFiltered(const std::function<bool(const review::Rule &)> &filter, const QRectF &extent, const QString &title);
    void manageRules();
    // Fix menu for the selected result (Pro's Error Inspector fixes): shown at `globalPos`.
    void showFixMenu(const QPoint &globalPos);
    void next(int step); // +1 next, -1 previous
    void exportReport();
    void compareRuns();

Q_SIGNALS:
    void zoomTo(const QRectF &extent);
    void message(const QString &text);
    // A fix chosen for a result: "repair", "explode", "delete", "subtract", "create_feature", "planarize",
    // "merge_largest", "merge_lines", "keep_overlap", "merge_features", "extend", "trim", "snap".
    void fixRequested(const review::Finding &finding, const QString &action);

private:
    review::ReviewStore *store();
    void reloadRuns(qint64 select = -1);
    void showResults();
    void inspect();
    void setStatus(const QString &status);
    std::shared_ptr<VectorLayer> layerFor(const review::Finding &f) const;
    const review::Result *currentResult() const;

    MapDocument *m_doc;
    std::function<QString()> m_storePath;
    std::unique_ptr<review::ReviewStore> m_store;
    QComboBox *m_runs;
    QComboBox *m_statusFilter;
    QTableWidget *m_table;
    QLabel *m_detail;
    QVector<review::Result> m_results;
};

// Rule Manager: the project's reviewer rules (add / edit / remove / recommended set per layer).
class ReviewerRulesDialog : public QDialog {
    Q_OBJECT
public:
    ReviewerRulesDialog(MapDocument *doc, const QVector<review::Rule> &rules, QWidget *parent = nullptr);
    QVector<review::Rule> rules() const { return m_rules; }

private:
    void refreshList();
    void loadEditor();
    void storeEditor();
    void addRecommended();

    MapDocument *m_doc;
    QVector<review::Rule> m_rules;
    int m_current = -1;
    bool m_loading = false;
    QTableWidget *m_list;
    QLineEdit *m_name;
    QComboBox *m_type, *m_layer, *m_other, *m_field;
    QLineEdit *m_where;
    QDoubleSpinBox *m_value;
    QLabel *m_valueLabel;
    QSpinBox *m_severity;
    QCheckBox *m_enabled;
};

} // namespace cartova
