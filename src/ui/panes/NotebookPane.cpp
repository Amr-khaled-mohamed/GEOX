#include "ui/panes/NotebookPane.h"

#include "ui/Theme.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QSyntaxHighlighter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {

// The kernel: one Python process, cells executed in the same globals. GEOX writes one JSON line per
// cell; the answer comes back as one line starting with the record separator + "GEOX".
const char *kDriver = R"PY(
import sys, json, io, ast, traceback
class _Geox:
    """GEOX helpers available in every notebook cell."""
    layers = []
    project_folder = ''
    default_gdb = ''
    def add_to_map(self, path):
        """Adds a dataset (shapefile, gdb feature class, raster...) to the GEOX map."""
        _emit({'add': str(path)})
    def __repr__(self):
        return '<GEOX: %d layer(s) in the map>' % len(self.layers)
geox = _Geox()
_g = {'__name__': '__main__', 'geox': geox}
def _emit(o):
    sys.__stdout__.write('\x1eGEOX' + json.dumps(o) + '\n')
    sys.__stdout__.flush()
_emit({'ready': sys.version.split()[0], 'exe': sys.executable})
for _line in sys.stdin:
    try:
        _msg = json.loads(_line)
    except Exception:
        continue
    _ctx = _msg.get('ctx', {})
    geox.layers = _ctx.get('layers', [])
    geox.project_folder = _ctx.get('projectFolder', '')
    geox.default_gdb = _ctx.get('defaultGdb', '')
    _out = io.StringIO()
    sys.stdout = _out
    sys.stderr = _out
    _ok = True
    try:
        _tree = ast.parse(_msg.get('code', ''), '<cell>', 'exec')
        _last = None
        if _tree.body and isinstance(_tree.body[-1], ast.Expr):
            _last = ast.Expression(_tree.body.pop().value)
        exec(compile(_tree, '<cell>', 'exec'), _g)
        if _last is not None:
            _v = eval(compile(_last, '<cell>', 'eval'), _g)
            if _v is not None:
                print(repr(_v))
    except SystemExit:
        pass
    except BaseException:
        _ok = False
        traceback.print_exc()
    finally:
        sys.stdout = sys.__stdout__
        sys.stderr = sys.__stderr__
    _emit({'id': _msg.get('id'), 'ok': _ok, 'out': _out.getvalue()})
)PY";

class PythonHighlighter : public QSyntaxHighlighter {
public:
    explicit PythonHighlighter(QTextDocument *d) : QSyntaxHighlighter(d)
    {
        const bool dark = Theme::mode() == Theme::Mode::Dark;
        m_kw.setForeground(dark ? QColor(86, 156, 214) : QColor(0, 0, 200));
        m_kw.setFontWeight(QFont::Bold);
        m_str.setForeground(dark ? QColor(206, 145, 120) : QColor(163, 21, 21));
        m_com.setForeground(dark ? QColor(106, 153, 85) : QColor(0, 128, 0));
        m_num.setForeground(dark ? QColor(181, 206, 168) : QColor(9, 134, 88));
        m_fn.setForeground(dark ? QColor(220, 220, 170) : QColor(121, 94, 38));
    }

protected:
    void highlightBlock(const QString &text) override
    {
        static const QRegularExpression kw(QStringLiteral(
            "\\b(and|as|assert|async|await|break|class|continue|def|del|elif|else|except|False|finally|for|from|global|if|"
            "import|in|is|lambda|None|nonlocal|not|or|pass|raise|return|True|try|while|with|yield|print|self)\\b"));
        static const QRegularExpression num(QStringLiteral("\\b\\d+(\\.\\d+)?\\b"));
        static const QRegularExpression fn(QStringLiteral("\\b([A-Za-z_]\\w*)(?=\\()"));
        static const QRegularExpression str(QStringLiteral("(\"[^\"]*\"|'[^']*')"));
        static const QRegularExpression com(QStringLiteral("#[^\\n]*"));
        for (const auto &[re, fmt] : {std::pair{&fn, &m_fn}, std::pair{&kw, &m_kw}, std::pair{&num, &m_num}, std::pair{&str, &m_str}}) {
            auto it = re->globalMatch(text);
            while (it.hasNext()) {
                const auto m = it.next();
                setFormat(int(m.capturedStart()), int(m.capturedLength()), *fmt);
            }
        }
        // A # outside a string starts a comment.
        auto it = com.globalMatch(text);
        while (it.hasNext()) {
            const auto m = it.next();
            const QString before = text.left(m.capturedStart());
            if (before.count(QLatin1Char('"')) % 2 == 0 && before.count(QLatin1Char('\'')) % 2 == 0) {
                setFormat(int(m.capturedStart()), int(text.size() - m.capturedStart()), m_com);
                break;
            }
        }
    }

private:
    QTextCharFormat m_kw, m_str, m_com, m_num, m_fn;
};

QFont codeFont()
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), f.family()});
    f.setPointSizeF(10);
    return f;
}

} // namespace

// One cell: [n]  code editor  [Run]   with its output below.
class NotebookCell : public QFrame {
public:
    explicit NotebookCell(NotebookPane *pane) : QFrame(pane)
    {
        setObjectName("NotebookCell");
        setFrameShape(QFrame::StyledPanel);
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(6, 6, 6, 6);
        v->setSpacing(4);
        auto *row = new QHBoxLayout;
        prompt = new QLabel(QStringLiteral("[ ]:"), this);
        prompt->setFont(codeFont());
        prompt->setAlignment(Qt::AlignTop | Qt::AlignRight);
        prompt->setMinimumWidth(44);
        prompt->setStyleSheet(QStringLiteral("color:#3366aa"));
        code = new QPlainTextEdit(this);
        code->setFont(codeFont());
        code->setTabStopDistance(QFontMetricsF(codeFont()).horizontalAdvance(QLatin1Char(' ')) * 4);
        code->setLineWrapMode(QPlainTextEdit::NoWrap);
        code->setPlaceholderText(QObject::tr("Python code — Shift+Enter runs the cell"));
        code->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        new PythonHighlighter(code->document());
        run = new QToolButton(this);
        run->setIcon(Theme::icon("play"));
        run->setToolTip(QObject::tr("Run this cell (Shift+Enter)"));
        run->setAutoRaise(true);
        remove = new QToolButton(this);
        remove->setIcon(Theme::icon("trash-2"));
        remove->setToolTip(QObject::tr("Delete this cell"));
        remove->setAutoRaise(true);
        auto *btns = new QVBoxLayout;
        btns->addWidget(run);
        btns->addWidget(remove);
        btns->addStretch();
        row->addWidget(prompt);
        row->addWidget(code, 1);
        row->addLayout(btns);
        v->addLayout(row);
        output = new QPlainTextEdit(this);
        output->setReadOnly(true);
        output->setFont(codeFont());
        output->setFrameShape(QFrame::NoFrame);
        output->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        output->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        output->setStyleSheet(QStringLiteral("QPlainTextEdit{background:transparent}"));
        output->hide();
        auto *outRow = new QHBoxLayout;
        outRow->addSpacing(50);
        outRow->addWidget(output, 1);
        v->addLayout(outRow);
        QObject::connect(code->document(), &QTextDocument::contentsChanged, this, [this] { fit(); });
        fit();
    }
    void fit()
    {
        const int lines = std::max(2, code->document()->blockCount());
        code->setFixedHeight(std::min(600, lines * code->fontMetrics().lineSpacing() + 14));
        if (output->isVisible()) {
            const int ol = std::max(1, output->document()->lineCount());
            output->setFixedHeight(std::min(400, ol * output->fontMetrics().lineSpacing() + 10));
        }
    }
    void setOutput(const QString &text, bool error)
    {
        output->setPlainText(text.endsWith(QLatin1Char('\n')) ? text.chopped(1) : text);
        output->setStyleSheet(error ? QStringLiteral("QPlainTextEdit{background:#fde8e8;color:#9b1c1c}")
                                    : QStringLiteral("QPlainTextEdit{background:transparent}"));
        output->setVisible(!text.isEmpty());
        fit();
    }
    QLabel *prompt;
    QPlainTextEdit *code;
    QPlainTextEdit *output;
    QToolButton *run, *remove;
    int id = 0;
    bool error = false;
};

NotebookPane::NotebookPane(QWidget *parent) : QWidget(parent)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(4, 4, 4, 4);
    v->setSpacing(4);
    auto *bar = new QHBoxLayout;
    auto tool = [this, bar](const char *icon, const QString &tip, auto fn) {
        auto *b = new QToolButton(this);
        b->setIcon(Theme::icon(QString::fromLatin1(icon)));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, fn);
        bar->addWidget(b);
        return b;
    };
    tool("file-plus", tr("New Notebook"), [this] { newNotebook(); });
    tool("folder-open", tr("Open Notebook (.ipynb)"), [this] { open(); });
    tool("save", tr("Save Notebook (Ctrl+S)"), [this] {
        if (m_path.isEmpty())
            saveAs();
        else
            saveNotebook(m_path);
    });
    bar->addSpacing(8);
    tool("square-plus", tr("Insert a cell below"), [this] { addCell({}, -1)->code->setFocus(); });
    tool("play", tr("Run the selected cell (Shift+Enter)"), [this] {
        for (NotebookCell *c : std::as_const(m_cellList))
            if (c->code->hasFocus())
                return runCell(c, true);
        if (!m_cellList.isEmpty())
            runCell(m_cellList.first(), true);
    });
    tool("list-checks", tr("Run All"), [this] {
        for (NotebookCell *c : std::as_const(m_cellList))
            runCell(c, false);
    });
    tool("refresh-cw", tr("Restart the Python kernel (clears the variables)"), [this] { restartKernel(); });
    bar->addStretch(1);
    m_status = new QLabel(this);
    m_status->setObjectName("PaneHint");
    bar->addWidget(m_status);
    v->addLayout(bar);
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_cellsHost = new QWidget(m_scroll);
    m_cells = new QVBoxLayout(m_cellsHost);
    m_cells->setContentsMargins(2, 2, 2, 2);
    m_cells->setSpacing(6);
    m_cells->addStretch(1);
    m_scroll->setWidget(m_cellsHost);
    v->addWidget(m_scroll, 1);
    newNotebook();
}

NotebookPane::~NotebookPane()
{
    if (m_kernel) {
        m_kernel->disconnect(this);
        m_kernel->kill();
        m_kernel->waitForFinished(2000);
    }
}

QString NotebookPane::findPython(QString *description)
{
    // 1. The interpreter chosen by the user. 2. ArcGIS Pro's (arcpy). 3. Python on this computer.
    QStringList candidates;
    const QString chosen = QSettings().value("notebook/python").toString();
    if (!chosen.isEmpty())
        candidates << chosen;
    for (const QString &root : {qEnvironmentVariable("ProgramFiles"), QStringLiteral("C:/Program Files")}) {
        if (!root.isEmpty())
            candidates << QDir(root).filePath(QStringLiteral("ArcGIS/Pro/bin/Python/envs/arcgispro-py3/python.exe"));
    }
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    if (!local.isEmpty())
        candidates << QDir(local).filePath(QStringLiteral("ESRI/conda/envs/arcgispro-py3-clone/python.exe"));
    for (const QString &c : std::as_const(candidates))
        if (QFileInfo(c).isExecutable()) {
            if (description)
                *description = c.contains(QLatin1String("ArcGIS"), Qt::CaseInsensitive) || c.contains(QLatin1String("arcgispro"), Qt::CaseInsensitive)
                                   ? tr("ArcGIS Pro Python (arcpy)")
                                   : QDir::toNativeSeparators(c);
            return c;
        }
    for (const QString &name : {QStringLiteral("python"), QStringLiteral("python3"), QStringLiteral("py")}) {
        const QString p = QStandardPaths::findExecutable(name);
        // The Microsoft Store stub opens the Store instead of running Python.
        if (!p.isEmpty() && !p.contains(QLatin1String("WindowsApps"), Qt::CaseInsensitive)) {
            if (description)
                *description = QDir::toNativeSeparators(p);
            return p;
        }
    }
    return {};
}

void NotebookPane::startKernel()
{
    if (m_kernel && m_kernel->state() != QProcess::NotRunning)
        return;
    QString desc;
    const QString python = findPython(&desc);
    if (python.isEmpty()) {
        m_status->setText(tr("No Python found"));
        for (NotebookCell *c : std::as_const(m_queue))
            if (c)
                c->setOutput(tr("No Python interpreter was found. Install ArcGIS Pro or Python (python.org), or set "
                                "notebook/python in the settings."),
                             true);
        m_queue.clear();
        return;
    }
    m_driver = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("notebook_kernel.py"));
    QDir().mkpath(QFileInfo(m_driver).absolutePath());
    QFile f(m_driver);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(kDriver);
    f.close();
    m_kernel = new QProcess(this);
    m_kernel->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    m_kernel->setProcessEnvironment(env);
    connect(m_kernel, &QProcess::readyRead, this, &NotebookPane::readKernel);
    connect(m_kernel, &QProcess::finished, this, [this](int code) {
        if (m_running)
            m_running->setOutput(m_running->output->toPlainText() + tr("\n[The Python kernel stopped (exit code %1).]").arg(code), true);
        m_running = nullptr;
        m_queue.clear();
        m_status->setText(tr("Kernel stopped"));
        m_kernel->deleteLater();
        m_kernel = nullptr;
    });
    m_status->setText(tr("Starting %1...").arg(desc));
    m_kernel->start(python, {QStringLiteral("-u"), QStringLiteral("-X"), QStringLiteral("utf8"), m_driver});
    m_status->setToolTip(QDir::toNativeSeparators(python));
}

void NotebookPane::restartKernel()
{
    if (m_kernel) {
        m_kernel->disconnect(this);
        m_kernel->kill();
        m_kernel->waitForFinished(3000);
        m_kernel->deleteLater();
        m_kernel = nullptr;
    }
    m_queue.clear();
    m_running = nullptr;
    m_counter = 0;
    for (NotebookCell *c : std::as_const(m_cellList))
        c->prompt->setText(QStringLiteral("[ ]:"));
    m_status->setText(tr("Kernel restarted"));
    startKernel();
}

NotebookCell *NotebookPane::addCell(const QString &code, int at)
{
    auto *c = new NotebookCell(this);
    c->code->setPlainText(code);
    if (at < 0 || at > m_cellList.size())
        at = int(m_cellList.size());
    m_cellList.insert(at, c);
    m_cells->insertWidget(at, c);
    connect(c->run, &QToolButton::clicked, this, [this, c] { runCell(c, false); });
    connect(c->remove, &QToolButton::clicked, this, [this, c] {
        if (m_cellList.size() <= 1) {
            c->code->clear();
            c->setOutput({}, false);
            return;
        }
        m_cellList.removeAll(c);
        c->deleteLater();
    });
    // Shift+Enter: run and go to the next cell (a new one at the end), like Jupyter / Pro.
    struct Keys : QObject {
        NotebookPane *pane;
        NotebookCell *cell;
        std::function<void()> run;
        bool eventFilter(QObject *, QEvent *e) override
        {
            if (e->type() == QEvent::KeyPress) {
                auto *k = static_cast<QKeyEvent *>(e);
                if ((k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) && (k->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) {
                    run();
                    return true;
                }
            }
            return false;
        }
    };
    auto *keys = new Keys;
    keys->setParent(c);
    keys->pane = this;
    keys->cell = c;
    keys->run = [this, c] { runCell(c, true); };
    c->code->installEventFilter(keys);
    return c;
}

void NotebookPane::runCell(NotebookCell *cell, bool advance)
{
    if (!cell)
        return;
    if (advance) {
        const int i = int(m_cellList.indexOf(cell));
        NotebookCell *next = i + 1 < m_cellList.size() ? m_cellList[i + 1] : addCell({}, -1);
        next->code->setFocus();
        QTimer::singleShot(0, this, [this, next] { m_scroll->ensureWidgetVisible(next); });
    }
    if (cell->code->toPlainText().trimmed().isEmpty())
        return;
    cell->prompt->setText(QStringLiteral("[*]:"));
    cell->setOutput({}, false);
    m_queue.append(cell);
    startKernel();
    runNext();
}

void NotebookPane::runNext()
{
    if (m_running || m_queue.isEmpty() || !m_kernel || m_kernel->state() != QProcess::Running)
        return;
    NotebookCell *c = m_queue.takeFirst();
    if (!c)
        return runNext();
    m_running = c;
    c->id = ++m_counter;
    QJsonObject ctx;
    if (m_context) {
        const Context k = m_context();
        ctx = QJsonObject{{"layers", k.layers}, {"projectFolder", k.projectFolder}, {"defaultGdb", k.defaultGdb}};
    }
    const QJsonObject msg{{"id", c->id}, {"code", c->code->toPlainText()}, {"ctx", ctx}};
    m_kernel->write(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
    m_status->setText(tr("Running..."));
}

void NotebookPane::readKernel()
{
    m_buffer += m_kernel->readAll();
    int nl;
    while ((nl = int(m_buffer.indexOf('\n'))) >= 0) {
        const QByteArray line = m_buffer.left(nl).trimmed();
        m_buffer.remove(0, nl + 1);
        static const QByteArray tag = QByteArray("\x1eGEOX");
        if (!line.startsWith(tag)) {
            if (m_running && !line.isEmpty()) // output from outside Python's sys.stdout (C libraries)
                m_running->setOutput(m_running->output->toPlainText() + QString::fromUtf8(line) + QLatin1Char('\n'), m_running->error);
            continue;
        }
        const QJsonObject o = QJsonDocument::fromJson(line.mid(tag.size())).object();
        if (o.contains("ready")) {
            QString desc;
            findPython(&desc);
            m_status->setText(tr("Python %1 · %2").arg(o.value("ready").toString(), desc));
            continue;
        }
        if (o.contains("add")) {
            Q_EMIT addToMapRequested(o.value("add").toString());
            continue;
        }
        if (m_running && o.value("id").toInt() == m_running->id) {
            const bool ok = o.value("ok").toBool();
            m_running->error = !ok;
            m_running->prompt->setText(QStringLiteral("[%1]:").arg(m_running->id));
            m_running->setOutput(o.value("out").toString(), !ok);
            m_running = nullptr;
            QString desc;
            findPython(&desc);
            m_status->setText(ok ? tr("Ready · %1").arg(desc) : tr("Error · %1").arg(desc));
            if (!ok)
                m_queue.clear(); // Run All stops at an error, like Jupyter
        }
    }
    runNext();
}

void NotebookPane::newNotebook()
{
    for (NotebookCell *c : std::as_const(m_cellList))
        c->deleteLater();
    m_cellList.clear();
    m_path.clear();
    addCell(QStringLiteral("# GEOX Notebook — Python. Shift+Enter runs a cell.\n"
                           "# geox.layers: the map's layers · geox.add_to_map(path) · geox.default_gdb\n"
                           "import sys\nprint(sys.version)\ngeox.layers"));
    addCell();
    updateTitle();
}

void NotebookPane::setCells(const QStringList &codes)
{
    for (NotebookCell *c : std::as_const(m_cellList))
        c->deleteLater();
    m_cellList.clear();
    for (const QString &c : codes)
        addCell(c);
}

QStringList NotebookPane::runAllAndWait(int timeoutMs)
{
    for (NotebookCell *c : std::as_const(m_cellList))
        runCell(c, false);
    QElapsedTimer t;
    t.start();
    while ((m_running || !m_queue.isEmpty()) && t.elapsed() < timeoutMs && m_kernel)
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    QStringList out;
    for (NotebookCell *c : std::as_const(m_cellList))
        out << c->output->toPlainText();
    return out;
}

bool NotebookPane::saveNotebook(const QString &path)
{
    // Jupyter nbformat 4 (ArcGIS Pro notebooks are the same format).
    QJsonArray cells;
    for (NotebookCell *c : std::as_const(m_cellList)) {
        QJsonArray src;
        const QStringList lines = c->code->toPlainText().split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i)
            src.append(i + 1 < lines.size() ? lines[i] + QLatin1Char('\n') : lines[i]);
        QJsonArray outputs;
        if (!c->output->toPlainText().isEmpty())
            outputs.append(QJsonObject{{"output_type", "stream"}, {"name", c->error ? "stderr" : "stdout"}, {"text", c->output->toPlainText()}});
        cells.append(QJsonObject{{"cell_type", "code"}, {"execution_count", QJsonValue::Null}, {"metadata", QJsonObject()},
                                 {"outputs", outputs}, {"source", src}});
    }
    const QJsonObject nb{{"cells", cells},
                         {"metadata", QJsonObject{{"kernelspec", QJsonObject{{"display_name", "ArcGISPro"}, {"language", "Python"}, {"name", "python3"}}},
                                                  {"language_info", QJsonObject{{"name", "python"}}}}},
                         {"nbformat", 4},
                         {"nbformat_minor", 2}};
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Notebook"), tr("Cannot write %1: %2").arg(path, f.errorString()));
        return false;
    }
    f.write(QJsonDocument(nb).toJson(QJsonDocument::Indented));
    m_path = path;
    updateTitle();
    return true;
}

bool NotebookPane::openNotebook(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject nb = QJsonDocument::fromJson(f.readAll()).object();
    if (!nb.contains("cells"))
        return false;
    for (NotebookCell *c : std::as_const(m_cellList))
        c->deleteLater();
    m_cellList.clear();
    for (const QJsonValue &v : nb.value("cells").toArray()) {
        const QJsonObject cell = v.toObject();
        QString code;
        const QJsonValue src = cell.value("source");
        if (src.isArray())
            for (const QJsonValue &l : src.toArray())
                code += l.toString();
        else
            code = src.toString();
        if (cell.value("cell_type").toString() == QLatin1String("markdown")) {
            QStringList lines = code.split(QLatin1Char('\n'));
            for (QString &l : lines)
                l.prepend(QStringLiteral("# "));
            code = lines.join(QLatin1Char('\n'));
        }
        addCell(code);
    }
    if (m_cellList.isEmpty())
        addCell();
    m_path = path;
    updateTitle();
    return true;
}

void NotebookPane::saveAs()
{
    const QString start = m_path.isEmpty() ? QDir::home().filePath(QStringLiteral("New Notebook.ipynb")) : m_path;
    QString p = QFileDialog::getSaveFileName(this, tr("Save Notebook"), start, tr("Notebook (*.ipynb)"));
    if (p.isEmpty())
        return;
    if (!p.endsWith(QLatin1String(".ipynb"), Qt::CaseInsensitive))
        p += QLatin1String(".ipynb");
    saveNotebook(p);
}

void NotebookPane::open()
{
    const QString p = QFileDialog::getOpenFileName(this, tr("Open Notebook"), m_path, tr("Notebook (*.ipynb)"));
    if (!p.isEmpty() && !openNotebook(p))
        QMessageBox::warning(this, tr("Notebook"), tr("%1 is not a notebook.").arg(p));
}

void NotebookPane::updateTitle()
{
    Q_EMIT titleChanged(m_path.isEmpty() ? tr("New Notebook") : QFileInfo(m_path).completeBaseName());
}

} // namespace cartova
