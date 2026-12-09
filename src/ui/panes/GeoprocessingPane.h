#pragma once

#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QDoubleSpinBox;
class QFormLayout;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace cartova {

class MapDocument;
class ToolForm;

// Geoprocessing pane (Analysis ▸ Tools), modelled on Pro's: search the toolbox, open a tool,
// fill its parameters, Run. Tools run on a worker thread with progress, Cancel and messages.
class GeoprocessingPane : public QWidget {
    Q_OBJECT
public:
    enum class Tool { DefineProjection, Project, ProjectRaster, ExportFeatures, CheckGeometry, Buffer, Clip, Intersect, Union, Erase, Dissolve, CheckRoadNetwork };

    explicit GeoprocessingPane(MapDocument *doc, QWidget *parent = nullptr);

    // Open a tool, optionally pre-filled with a map layer (from Contents' context menu).
    void openTool(Tool tool, int layerIndex = -1);
    // Open a GEOX tool by its name (Buffer_analysis). Returns false when the tool is not found.
    bool openToolByName(const QString &name);
    ToolForm *toolForm() const { return m_toolForm; }
    // Where tool outputs go by default (the project's geodatabase).
    void setDefaultGdbProvider(std::function<QString()> f) { m_defaultGdb = std::move(f); }

protected:
    void showEvent(QShowEvent *event) override;

Q_SIGNALS:
    void addOutputToMap(const QString &path, const QString &layerName);
    void toolFinished(bool ok, const QString &label, double seconds);
    void sourceRedefined(const QString &path); // Define Projection changed a source: reload its layers
    void featuresFlagged(const QString &source, const QString &layer, const QVector<qint64> &fids); // Check Geometry

private:
    void showList();
    void populateTree();
    void filterTree(const QString &text);
    void refreshInputs();
    void browseInput();
    void browseOutput();
    void pickCrs();
    void run();
    QString inputSource() const;
    QString inputLayer() const;

    MapDocument *m_doc;
    Tool m_tool = Tool::Project;
    QString m_crsId;
    std::shared_ptr<std::atomic_bool> m_cancel;
    bool m_running = false;

    QStackedWidget *m_stack;
    QLineEdit *m_search;
    QListWidget *m_tools;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_treeHint = nullptr;
    class EmptyState *m_noResults = nullptr;
    bool m_treeBuilt = false;
    ToolForm *m_toolForm = nullptr;
    std::function<QString()> m_defaultGdb;

    QLabel *m_toolTitle;
    QLabel *m_toolHelp;
    QComboBox *m_input;
    QWidget *m_outputRow;
    QLineEdit *m_output;
    QWidget *m_crsRow;
    QLineEdit *m_crs;
    QWidget *m_resampleRow;
    QWidget *m_input2Row;
    QComboBox *m_input2;
    QWidget *m_distanceRow;
    QDoubleSpinBox *m_distance;
    QWidget *m_fieldRow;
    QComboBox *m_field;
    void refreshFields();
    QFormLayout *m_params = nullptr;
    QComboBox *m_resample;
    QCheckBox *m_addToMap;
    QPushButton *m_run;
    QPushButton *m_cancelButton;
    QProgressBar *m_progress;
    QPlainTextEdit *m_messages;
};

} // namespace cartova
