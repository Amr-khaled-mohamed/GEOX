#pragma once

#include <QJsonArray>
#include <QPointer>
#include <QProcess>
#include <QWidget>
#include <functional>

class QLabel;
class QPlainTextEdit;
class QScrollArea;
class QVBoxLayout;

namespace cartova {

class NotebookCell;

// Notebook (Pro: Insert ▸ New Notebook): Python cells that run one after another in the same
// interpreter, so variables stay between cells. GEOX uses ArcGIS Pro's Python when Pro is
// installed (arcpy is available) or any Python on this computer. Saved as .ipynb (Jupyter), so the
// same notebook opens in ArcGIS Pro and Jupyter.
//
// In a cell:  geox.layers            the map's layers: [{"name", "source", "layer"}]
//             geox.add_to_map(path)  adds a dataset (shapefile, .gdb/feature class, raster) to the map
//             geox.project_folder    the project's home folder;  geox.default_gdb
class NotebookPane : public QWidget {
    Q_OBJECT
public:
    explicit NotebookPane(QWidget *parent = nullptr);
    ~NotebookPane() override;

    // Context handed to each run (map layers, project folders).
    struct Context {
        QJsonArray layers;
        QString projectFolder, defaultGdb;
    };
    void setContextProvider(std::function<Context()> f) { m_context = std::move(f); }

    void newNotebook();
    bool openNotebook(const QString &path);
    bool saveNotebook(const QString &path);
    QString filePath() const { return m_path; }
    static QString findPython(QString *description = nullptr);

    // Tests: runs the code of all cells and waits; returns the outputs.
    QStringList runAllAndWait(int timeoutMs = 60000);
    void setCells(const QStringList &codes);

Q_SIGNALS:
    void addToMapRequested(const QString &path);
    void titleChanged(const QString &title);

private:
    NotebookCell *addCell(const QString &code = {}, int at = -1);
    void runCell(NotebookCell *cell, bool advance);
    void runNext();
    void startKernel();
    void restartKernel();
    void readKernel();
    void updateTitle();
    void saveAs();
    void open();

    QScrollArea *m_scroll;
    QWidget *m_cellsHost;
    QVBoxLayout *m_cells;
    QLabel *m_status;
    QList<NotebookCell *> m_cellList;
    QProcess *m_kernel = nullptr;
    QByteArray m_buffer;
    QList<QPointer<NotebookCell>> m_queue;
    QPointer<NotebookCell> m_running;
    int m_counter = 0;
    QString m_path;
    QString m_driver;
    std::function<Context()> m_context;
};

} // namespace cartova
