#pragma once

#include "gp/ToolTypes.h"
#include "gp/NativeTools.h"
#include "gp/Environments.h"

#include <optional>

#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTextBrowser;
class QTimer;
class QVBoxLayout;

namespace cartova {

class MapDocument;

// The dialog of one GEOX geoprocessing tool inside the Geoprocessing pane, built from the tool
// definition (parameters, choices, defaults, categories); the tool runs on a worker thread.
class ToolForm : public QWidget {
    Q_OBJECT
public:
    ToolForm(MapDocument *doc, std::function<QString()> defaultGdb, QWidget *parent = nullptr);

    bool openTool(const gp::ToolInfo &tool, QString *error = nullptr);
    const gp::ToolInfo &tool() const { return m_tool; }

    // Values passed to the tool (tests / Copy Command).
    QVector<gp::ToolArg> arguments() const;
    QString pythonCommand() const;
    // Fills a parameter by name (tests, Contents ▸ open with a layer).
    bool setValue(const QString &param, const QString &value);

    // Splits an ArcGIS path (C:\data\a.gdb\Roads, C:\x\b.shp, c.gpkg\main.Parcels) for GDAL.
    static QPair<QString, QString> splitDatasetPath(const QString &path);

Q_SIGNALS:
    void backRequested();
    void addOutputToMap(const QString &path, const QString &layerName);
    void sourceChanged(const QString &path); // an "in place" tool changed this dataset: reload it
    void toolFinished(bool ok, const QString &label, double seconds);

private:
    struct Editor {
        gp::Param p;
        QWidget *row = nullptr;
        std::function<QVariant()> value;
        std::function<void(const QString &)> set;
        std::function<void()> refresh; // reload choices (fields of an input, map layers)
        QString kind = QStringLiteral("str");
    };
    QWidget *buildEditor(Editor &e);
    void refreshDependents(const QString &changedParam);
    void refreshLayers();
    QStringList fieldsOf(const QString &datasetPath, const QStringList &proTypes) const;
    void run();
    void onFinished(const gp::ToolResult &r);
    QString defaultOutput(const gp::Param &p) const;
    void appendMessage(int severity, const QString &text);

    MapDocument *m_doc;
    std::function<QString()> m_defaultGdb;
    gp::ToolInfo m_tool;
    QVector<Editor> m_editors;
    QLabel *m_title;
    QLabel *m_desc;
    QLabel *m_status;
    QWidget *m_paramsHost;
    QVBoxLayout *m_paramsLayout;
    QCheckBox *m_overwrite;
    QCheckBox *m_addToMap;
    QPushButton *m_run;
    QPushButton *m_cancel;
    QProgressBar *m_progress;
    QPlainTextEdit *m_messages;
    QTimer *m_clock;
    bool m_running = false;
    std::shared_ptr<std::atomic_bool> m_nativeCancel;
    QStringList m_inPlaceSources;
    std::optional<gp::Environment> m_toolEnv; // this tool's Environments (else the global ones)
    QPushButton *m_envButton = nullptr;
};

} // namespace cartova
