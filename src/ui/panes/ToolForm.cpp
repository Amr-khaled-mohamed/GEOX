#include "ui/panes/ToolForm.h"
#include <QJsonDocument>
#include "ui/dialogs/EnvironmentsDialog.h"

#include "core/Crs.h"
#include "data/AttributeSource.h"
#include "data/RasterLayer.h"
#include "data/VectorLayer.h"
#include "gdb/GdbManager.h"
#include "gp/NativeTools.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include "map/MapDocument.h"
#include "ui/Theme.h"
#include "ui/dialogs/CrsPickerDialog.h"

#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStandardPaths>
#include <QSet>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {

const QSet<QString> kLayerInputs{QStringLiteral("GPFeatureLayer"), QStringLiteral("GPFeatureRecordSetLayer"),
                                 QStringLiteral("GPTableView"),    QStringLiteral("GPLayer"),
                                 QStringLiteral("GPRasterLayer"),  QStringLiteral("GPSAGeoData"),
                                 QStringLiteral("DEFeatureClass"), QStringLiteral("DETable"),
                                 QStringLiteral("DERasterDataset"), QStringLiteral("GPMosaicLayer"),
                                 QStringLiteral("GPRecordSet"),    QStringLiteral("DEDatasetType"),
                                 QStringLiteral("GPTableViewDomain")};
const QSet<QString> kOutputs{QStringLiteral("DEFeatureClass"), QStringLiteral("DETable"), QStringLiteral("DERasterDataset"),
                             QStringLiteral("DEFile"),         QStringLiteral("DETextFile"), QStringLiteral("DEFeatureDataset"),
                             QStringLiteral("GPSAGeoData"),    QStringLiteral("DEWorkspace"), QStringLiteral("DEFolder"),
                             QStringLiteral("GPFeatureLayer"), QStringLiteral("GPTableView"), QStringLiteral("GPRasterLayer")};
const QSet<QString> kRasterTypes{QStringLiteral("GPRasterLayer"), QStringLiteral("DERasterDataset"),
                                 QStringLiteral("GPSAGeoData"), QStringLiteral("GPMosaicLayer")};

bool anyIn(const QString &type, const QStringList &types, const QSet<QString> &set)
{
    if (set.contains(type))
        return true;
    for (const QString &t : types)
        if (set.contains(t))
            return true;
    return false;
}

// GDAL field type -> ArcGIS field types it satisfies.
QStringList proTypesOf(const QString &gdal)
{
    const QString g = gdal.toLower();
    if (g.startsWith(QLatin1String("integer64")))
        return {QStringLiteral("BigInteger"), QStringLiteral("Long"), QStringLiteral("Double"), QStringLiteral("OID")};
    if (g.startsWith(QLatin1String("integer")))
        return {QStringLiteral("Long"), QStringLiteral("Short"), QStringLiteral("Integer"), QStringLiteral("OID")};
    if (g.startsWith(QLatin1String("real")))
        return {QStringLiteral("Double"), QStringLiteral("Float"), QStringLiteral("Single")};
    if (g.startsWith(QLatin1String("string")))
        return {QStringLiteral("Text"), QStringLiteral("String"), QStringLiteral("GUID"), QStringLiteral("GlobalID")};
    if (g.startsWith(QLatin1String("date")) || g.startsWith(QLatin1String("time")))
        return {QStringLiteral("Date"), QStringLiteral("DateOnly"), QStringLiteral("TimeOnly"), QStringLiteral("TimestampOffset")};
    return {gdal};
}

QString safeName(QString s)
{
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_]")), QStringLiteral("_"));
    if (s.isEmpty() || !s.at(0).isLetter())
        s.prepend(QLatin1Char('o'));
    return s.left(60);
}

// ArcGIS path of a Cartova map layer (empty for sources the tools cannot read by path, e.g. PostGIS strings).
QString arcPathOf(const MapLayer &l)
{
    const QString src = l.catalogSource();
    if (src.startsWith(QLatin1String("PG:"), Qt::CaseInsensitive) || src.contains(QLatin1String("://")))
        return {};
    const QString layer = l.catalogLayer();
    if (src.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive))
        return QDir::toNativeSeparators(src + QLatin1Char('/') + layer);
    if (src.endsWith(QLatin1String(".gpkg"), Qt::CaseInsensitive))
        return QDir::toNativeSeparators(src) + QStringLiteral("\\main.") + layer;
    return QDir::toNativeSeparators(src);
}

} // namespace

QPair<QString, QString> ToolForm::splitDatasetPath(const QString &path)
{
    const QString p = QDir::fromNativeSeparators(path.trimmed());
    for (const QString ext : {QStringLiteral(".gdb/"), QStringLiteral(".gpkg/"), QStringLiteral(".sde/")}) {
        const int i = p.indexOf(ext, 0, Qt::CaseInsensitive);
        if (i >= 0) {
            const QString src = p.left(i + ext.size() - 1);
            QString layer = p.mid(i + ext.size()).section(QLatin1Char('/'), -1);
            if (layer.startsWith(QLatin1String("main."), Qt::CaseInsensitive))
                layer = layer.mid(5);
            return {src, layer};
        }
    }
    return {p, QString()};
}

ToolForm::ToolForm(MapDocument *doc, std::function<QString()> defaultGdb, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_defaultGdb(std::move(defaultGdb))
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    auto *head = new QHBoxLayout;
    auto *back = new QToolButton(this);
    back->setIcon(Theme::icon("arrow-left"));
    back->setAutoRaise(true);
    back->setToolTip(tr("Back to the toolboxes"));
    connect(back, &QToolButton::clicked, this, &ToolForm::backRequested);
    head->addWidget(back);
    m_title = new QLabel(this);
    m_title->setObjectName("PaneSection");
    m_title->setWordWrap(true);
    head->addWidget(m_title, 1);
    auto *copy = new QToolButton(this);
    copy->setIcon(Theme::icon("copy"));
    copy->setAutoRaise(true);
    copy->setToolTip(tr("Copy Command"));
    connect(copy, &QToolButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(pythonCommand());
        m_status->setText(tr("Command copied."));
    });
    head->addWidget(copy);
    v->addLayout(head);
    m_desc = new QLabel(this);
    m_desc->setObjectName("PaneHint");
    m_desc->setWordWrap(true);
    v->addWidget(m_desc);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_paramsHost = new QWidget(scroll);
    m_paramsLayout = new QVBoxLayout(m_paramsHost);
    m_paramsLayout->setContentsMargins(0, 4, 4, 4);
    scroll->setWidget(m_paramsHost);
    v->addWidget(scroll, 1);

    m_envButton = new QPushButton(Theme::constructIcon(QStringLiteral("c-properties")), tr("Environments..."), this);
    m_envButton->setToolTip(tr("Environment settings of this tool (output coordinate system, processing extent, "
                               "field properties, ...). Without changes the global Analysis ▸ Environments apply."));
    connect(m_envButton, &QPushButton::clicked, this, [this] {
        EnvironmentsDialog dlg(m_toolEnv.value_or(gp::Environment::global()), tr("Environments — %1").arg(m_tool.label), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        const gp::Environment e = dlg.environment();
        if (e == gp::Environment::global())
            m_toolEnv.reset();
        else
            m_toolEnv = e;
        m_envButton->setText(m_toolEnv ? tr("Environments (%1 changed)...").arg(m_toolEnv->describe().size()) : tr("Environments..."));
    });
    {
        auto *eh = new QHBoxLayout;
        eh->addWidget(m_envButton);
        eh->addStretch(1);
        v->addLayout(eh);
    }
    m_overwrite = new QCheckBox(tr("Overwrite existing outputs"), this);
    m_addToMap = new QCheckBox(tr("Add outputs to the map"), this);
    m_addToMap->setChecked(true);
    v->addWidget(m_overwrite);
    v->addWidget(m_addToMap);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setVisible(false);
    v->addWidget(m_progress);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    v->addWidget(m_status);
    m_messages = new QPlainTextEdit(this);
    m_messages->setReadOnly(true);
    m_messages->setMaximumHeight(150);
    m_messages->setVisible(false);
    v->addWidget(m_messages);
    auto *bh = new QHBoxLayout;
    bh->addStretch(1);
    m_cancel = new QPushButton(tr("Cancel"), this);
    m_cancel->setEnabled(false);
    m_run = new QPushButton(Theme::icon("play"), tr("Run"), this);
    m_run->setDefault(true);
    bh->addWidget(m_cancel);
    bh->addWidget(m_run);
    v->addLayout(bh);
    m_clock = new QTimer(this);
    m_clock->setInterval(1000);
    auto started = std::make_shared<qint64>(0);
    connect(m_clock, &QTimer::timeout, this, [this, started] {
        if (*started == 0)
            *started = QDateTime::currentSecsSinceEpoch();
        m_status->setText(tr("Running %1… %2 s").arg(m_tool.label).arg(QDateTime::currentSecsSinceEpoch() - *started));
    });
    connect(m_run, &QPushButton::clicked, this, &ToolForm::run);
    connect(m_cancel, &QPushButton::clicked, this, [this] {
        if (m_nativeCancel)
            m_nativeCancel->store(true);
        appendMessage(1, tr("Cancelled by the user."));
    });
    connect(m_doc, &MapDocument::layersChanged, this, &ToolForm::refreshLayers);
}

bool ToolForm::openTool(const gp::ToolInfo &tool, QString *error)
{
    m_toolEnv.reset();
    if (m_envButton)
        m_envButton->setText(tr("Environments..."));
    QString err;
    QVector<gp::Param> ps;
    if (const gp::native::ToolDef *d = gp::native::find(tool.callName()))
        ps = d->params;
    else
        err = tr("Unknown tool %1").arg(tool.callName());
    if (ps.isEmpty() && !err.isEmpty()) {
        if (error)
            *error = err;
        return false;
    }
    m_tool = tool;
    m_editors.clear();
    while (QLayoutItem *it = m_paramsLayout->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    m_title->setText(tool.label);
    m_title->setToolTip(QStringLiteral("%1 (%2) · %3").arg(tool.label, tool.toolboxTitle, tool.callName()));
    m_desc->setText(tool.description.left(400));
    m_desc->setToolTip(tool.description);
    m_messages->clear();
    m_messages->setVisible(false);
    m_status->clear();

    // Display order, with categories as collapsible groups after the main parameters.
    QVector<gp::Param> sorted = ps;
    std::stable_sort(sorted.begin(), sorted.end(), [](const gp::Param &a, const gp::Param &b) {
        if (a.category.isEmpty() != b.category.isEmpty())
            return a.category.isEmpty();
        return a.order < b.order;
    });
    // Editors are kept in argument order, widgets are added in display order.
    m_editors.resize(ps.size());
    for (int i = 0; i < ps.size(); ++i)
        m_editors[i].p = ps[i];
    QHash<QString, QWidget *> groups;
    for (const gp::Param &p : std::as_const(sorted)) {
        Editor *e = nullptr;
        for (Editor &x : m_editors)
            if (x.p.name == p.name)
                e = &x;
        if (!e || e->p.derived)
            continue;
        QWidget *w = buildEditor(*e);
        // Fields shrink with the pane (browse buttons stay visible in a narrow dock).
        for (QWidget *c : w->findChildren<QWidget *>())
            if (qobject_cast<QComboBox *>(c) || qobject_cast<QLineEdit *>(c) || qobject_cast<QListWidget *>(c))
                if (!qobject_cast<QComboBox *>(c->parentWidget())) {
                    c->setMinimumWidth(60);
                    c->setSizePolicy(QSizePolicy::Ignored, c->sizePolicy().verticalPolicy());
                }
        if (!p.category.isEmpty()) {
            QWidget *&g = groups[p.category];
            if (!g) {
                auto *toggle = new QToolButton(m_paramsHost);
                toggle->setText(p.category);
                toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                toggle->setArrowType(Qt::RightArrow);
                toggle->setCheckable(true);
                toggle->setAutoRaise(true);
                m_paramsLayout->addWidget(toggle);
                g = new QWidget(m_paramsHost);
                auto *gl = new QVBoxLayout(g);
                gl->setContentsMargins(12, 0, 0, 0);
                g->setVisible(false);
                m_paramsLayout->addWidget(g);
                QWidget *box = g;
                connect(toggle, &QToolButton::toggled, this, [toggle, box](bool on) {
                    box->setVisible(on);
                    toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
                });
            }
            g->layout()->addWidget(w);
        } else {
            m_paramsLayout->addWidget(w);
        }
    }
    m_paramsLayout->addStretch(1);
    refreshLayers();
    return true;
}

QWidget *ToolForm::buildEditor(Editor &e)
{
    const gp::Param &p = e.p;
    auto *row = new QWidget(m_paramsHost);
    auto *rv = new QVBoxLayout(row);
    rv->setContentsMargins(0, 4, 0, 4);
    rv->setSpacing(2);
    auto *label = new QLabel((p.required ? QStringLiteral("<span style='color:#c62828'>*</span> ") : QString()) + p.label.toHtmlEscaped(), row);
    label->setToolTip(p.description);
    label->setTextFormat(Qt::RichText);
    rv->addWidget(label);
    e.row = row;
    const QString t = p.type;
    const QString name = p.name;

    auto pathRow = [&](QWidget *field, const std::function<void()> &browse, const QString &icon) {
        auto *h = new QHBoxLayout;
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(field, 1);
        auto *b = new QToolButton(row);
        b->setIcon(Theme::icon(icon));
        b->setToolTip(tr("Browse"));
        connect(b, &QToolButton::clicked, this, browse);
        h->addWidget(b);
        rv->addLayout(h);
    };

    // Boolean
    if (t == QLatin1String("GPBoolean")) {
        auto *c = new QCheckBox(p.label, row);
        c->setToolTip(p.description);
        c->setChecked(p.defaultValue.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0 ||
                      (!p.boolTrue.isEmpty() && p.defaultValue == p.boolTrue));
        delete label;
        rv->addWidget(c);
        e.kind = QStringLiteral("bool");
        e.value = [c, p] {
            if (!p.boolTrue.isEmpty() && !p.boolFalse.isEmpty())
                return QVariant(c->isChecked() ? p.boolTrue : p.boolFalse);
            return QVariant(c->isChecked());
        };
        e.set = [c, p](const QString &v) {
            c->setChecked(v.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0 || v == p.boolTrue);
        };
        return row;
    }
    // Coded values (single / multiple)
    if (!p.codes.isEmpty()) {
        if (p.multi) {
            auto *list = new QListWidget(row);
            list->setMaximumHeight(130);
            const QStringList defs = p.defaultValue.split(QLatin1Char(';'), Qt::SkipEmptyParts);
            for (const auto &[value, text] : p.codes) {
                auto *it = new QListWidgetItem(text, list);
                it->setData(Qt::UserRole, value);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(defs.contains(value) ? Qt::Checked : Qt::Unchecked);
            }
            rv->addWidget(list);
            e.kind = QStringLiteral("list");
            e.value = [list] {
                QStringList out;
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->checkState() == Qt::Checked)
                        out << list->item(i)->data(Qt::UserRole).toString();
                return QVariant(out);
            };
            e.set = [list](const QString &v) {
                const QStringList vals = v.split(QLatin1Char(';'));
                for (int i = 0; i < list->count(); ++i)
                    list->item(i)->setCheckState(vals.contains(list->item(i)->data(Qt::UserRole).toString()) ? Qt::Checked : Qt::Unchecked);
            };
            return row;
        }
        auto *combo = new QComboBox(row);
        if (!p.required)
            combo->addItem(QString(), QString());
        for (const auto &[value, text] : p.codes)
            combo->addItem(text, value);
        const int di = combo->findData(p.defaultValue);
        if (di >= 0)
            combo->setCurrentIndex(di);
        rv->addWidget(combo);
        e.value = [combo] { return combo->currentData(); };
        e.set = [combo](const QString &v) {
            const int i = combo->findData(v, Qt::UserRole, Qt::MatchFixedString);
            if (i >= 0)
                combo->setCurrentIndex(i);
        };
        return row;
    }
    // Fields of an input (single / multiple)
    if (t == QLatin1String("Field") || (p.multi && p.types.value(0) == QLatin1String("Field")) ||
        (t == QLatin1String("GPComposite") && p.types.contains(QLatin1String("Field")) && !p.depends.isEmpty())) {
        const bool linear = p.types.contains(QLatin1String("GPLinearUnit")) || p.types.contains(QLatin1String("GPDouble")) ||
                            p.types.contains(QLatin1String("GPLong"));
        if (p.multi) {
            auto *list = new QListWidget(row);
            list->setMaximumHeight(150);
            rv->addWidget(list);
            e.kind = QStringLiteral("list");
            e.value = [list] {
                QStringList out;
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->checkState() == Qt::Checked)
                        out << list->item(i)->text();
                return QVariant(out);
            };
            e.set = [list](const QString &v) {
                const QStringList vals = v.split(QLatin1Char(';'));
                for (int i = 0; i < list->count(); ++i)
                    list->item(i)->setCheckState(vals.contains(list->item(i)->text(), Qt::CaseInsensitive) ? Qt::Checked : Qt::Unchecked);
            };
            e.refresh = [this, list, p] {
                QStringList checked;
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->checkState() == Qt::Checked)
                        checked << list->item(i)->text();
                list->clear();
                for (const Editor &x : std::as_const(m_editors))
                    if (p.depends.contains(x.p.name) && x.value)
                        for (const QString &f : fieldsOf(x.value().toString(), p.fieldTypes)) {
                            auto *it = new QListWidgetItem(f, list);
                            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                            it->setCheckState(checked.contains(f) ? Qt::Checked : Qt::Unchecked);
                        }
            };
            return row;
        }
        auto *combo = new QComboBox(row);
        combo->setEditable(true);
        if (linear) {
            combo->setToolTip(tr("Type a value (e.g. 10 Meters) or choose a field."));
            combo->lineEdit()->setPlaceholderText(tr("e.g. 10 Meters, or a field"));
        }
        if (!p.defaultValue.isEmpty())
            combo->setEditText(p.defaultValue);
        rv->addWidget(combo);
        e.value = [combo] { return QVariant(combo->currentText().trimmed()); };
        e.set = [combo](const QString &v) { combo->setEditText(v); };
        e.refresh = [this, combo, p] {
            const QString cur = combo->currentText();
            combo->clear();
            if (!p.required)
                combo->addItem(QString());
            for (const Editor &x : std::as_const(m_editors))
                if (p.depends.contains(x.p.name) && x.value)
                    combo->addItems(fieldsOf(x.value().toString(), p.fieldTypes));
            combo->setEditText(cur);
        };
        return row;
    }
    // Linear / areal units: value + unit
    if (t == QLatin1String("GPLinearUnit") || t == QLatin1String("GPArealUnit")) {
        auto *h = new QHBoxLayout;
        auto *num = new QLineEdit(row);
        auto *unit = new QComboBox(row);
        QStringList units = p.units;
        if (units.isEmpty())
            units = t == QLatin1String("GPLinearUnit")
                        ? QStringList{QStringLiteral("Meters"), QStringLiteral("Kilometers"), QStringLiteral("Feet"),
                                      QStringLiteral("Miles"), QStringLiteral("NauticalMiles"), QStringLiteral("Yards"),
                                      QStringLiteral("Centimeters"), QStringLiteral("DecimalDegrees"), QStringLiteral("Unknown")}
                        : QStringList{QStringLiteral("SquareMeters"), QStringLiteral("SquareKilometers"), QStringLiteral("Hectares"),
                                      QStringLiteral("Acres"), QStringLiteral("SquareFeet"), QStringLiteral("SquareMiles"),
                                      QStringLiteral("Unknown")};
        unit->addItems(units);
        const QStringList dv = p.defaultValue.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (!dv.isEmpty())
            num->setText(dv.value(0));
        if (dv.size() > 1)
            unit->setCurrentText(dv.value(1));
        h->addWidget(num, 1);
        h->addWidget(unit);
        rv->addLayout(h);
        e.value = [num, unit] {
            return num->text().trimmed().isEmpty() ? QVariant(QString()) : QVariant(num->text().trimmed() + QLatin1Char(' ') + unit->currentText());
        };
        e.set = [num, unit](const QString &v) {
            num->setText(v.section(QLatin1Char(' '), 0, 0));
            if (!v.section(QLatin1Char(' '), 1).isEmpty())
                unit->setCurrentText(v.section(QLatin1Char(' '), 1));
        };
        return row;
    }
    // Coordinate system
    if (t == QLatin1String("GPSpatialReference") || t == QLatin1String("GPCoordinateSystem")) {
        auto *edit = new QLineEdit(p.defaultValue, row);
        edit->setPlaceholderText(tr("EPSG code, e.g. EPSG:4326"));
        pathRow(edit, [this, edit] {
            CrsPickerDialog dlg(edit->text().isEmpty() ? m_doc->crs() : edit->text(), {}, QRectF(), this);
            if (dlg.exec() == QDialog::Accepted)
                edit->setText(dlg.selectedId());
        }, "globe");
        e.kind = QStringLiteral("sr");
        e.value = [edit] { return QVariant(edit->text().trimmed()); };
        e.set = [edit](const QString &v) { edit->setText(v); };
        return row;
    }
    // Multiple datasets (Merge, Append, ...)
    if (p.multi && anyIn(QString(), p.types, kLayerInputs)) {
        auto *list = new QListWidget(row);
        list->setMaximumHeight(150);
        rv->addWidget(list);
        auto *add = new QPushButton(Theme::icon("folder-open"), tr("Add dataset…"), row);
        rv->addWidget(add, 0, Qt::AlignLeft);
        connect(add, &QPushButton::clicked, this, [this, list] {
            for (const QString &f : QFileDialog::getOpenFileNames(this, tr("Add datasets"), QString(),
                                                                   tr("GIS data (*.shp *.gpkg *.tif *.tiff *.img *.csv *.dbf);;All files (*)"))) {
                auto *it = new QListWidgetItem(QDir::toNativeSeparators(f), list);
                it->setData(Qt::UserRole, QDir::toNativeSeparators(f));
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(Qt::Checked);
            }
        });
        e.kind = QStringLiteral("list");
        e.value = [list] {
            QStringList out;
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->checkState() == Qt::Checked)
                    out << list->item(i)->data(Qt::UserRole).toString();
            return QVariant(out);
        };
        e.set = [list](const QString &v) {
            for (const QString &s : v.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
                auto *it = new QListWidgetItem(s, list);
                it->setData(Qt::UserRole, s);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(Qt::Checked);
            }
        };
        const bool raster = anyIn(QString(), p.types, kRasterTypes);
        e.refresh = [this, list, raster] {
            QSet<QString> checked;
            QStringList extra;
            for (int i = 0; i < list->count(); ++i) {
                if (list->item(i)->checkState() == Qt::Checked)
                    checked.insert(list->item(i)->data(Qt::UserRole).toString());
                if (!list->item(i)->data(Qt::UserRole + 1).toBool())
                    extra << list->item(i)->data(Qt::UserRole).toString();
            }
            list->clear();
            for (const MapLayerPtr &l : m_doc->layers()) {
                const bool isRaster = dynamic_cast<RasterLayer *>(l.get()) != nullptr;
                const QString path = arcPathOf(*l);
                if (path.isEmpty() || isRaster != raster)
                    continue;
                auto *it = new QListWidgetItem(l->name, list);
                it->setData(Qt::UserRole, path);
                it->setData(Qt::UserRole + 1, true);
                it->setToolTip(path);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(checked.contains(path) ? Qt::Checked : Qt::Unchecked);
            }
            for (const QString &x : std::as_const(extra)) {
                auto *it = new QListWidgetItem(x, list);
                it->setData(Qt::UserRole, x);
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(checked.contains(x) ? Qt::Checked : Qt::Unchecked);
            }
        };
        return row;
    }
    // Outputs
    if (p.output && anyIn(t, p.types, kOutputs)) {
        auto *edit = new QLineEdit(row);
        const bool folder = t == QLatin1String("DEFolder") || t == QLatin1String("DEWorkspace");
        pathRow(edit, [this, edit, folder, t] {
            QString f = folder ? QFileDialog::getExistingDirectory(this, tr("Output location"), edit->text())
                               : QFileDialog::getSaveFileName(this, tr("Output"), edit->text(),
                                                              t == QLatin1String("DERasterDataset") ? tr("Raster (*.tif);;All files (*)")
                                                                                                   : tr("Shapefile (*.shp);;All files (*)"));
            if (!f.isEmpty())
                edit->setText(QDir::toNativeSeparators(f));
        }, "save");
        e.value = [edit] { return QVariant(edit->text().trimmed()); };
        e.set = [edit](const QString &v) { edit->setText(v); };
        e.refresh = [this, edit, p] {
            if (edit->property("userEdited").toBool())
                return;
            edit->setText(defaultOutput(p));
        };
        connect(edit, &QLineEdit::textEdited, edit, [edit] { edit->setProperty("userEdited", true); });
        return row;
    }
    // Input datasets / layers
    if (!p.output && anyIn(t, p.types, kLayerInputs)) {
        auto *combo = new QComboBox(row);
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        combo->setMinimumContentsLength(8);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        const bool raster = anyIn(t, p.types, kRasterTypes) && !p.types.contains(QLatin1String("GPFeatureLayer")) &&
                            t != QLatin1String("GPFeatureLayer");
        pathRow(combo, [this, combo, raster] {
            const QString f = QFileDialog::getOpenFileName(this, tr("Input dataset"), QString(),
                                                           raster ? tr("Raster (*.tif *.tiff *.img *.jp2 *.ecw *.sid);;All files (*)")
                                                                  : tr("GIS data (*.shp *.gpkg *.csv *.dbf *.kml *.geojson);;All files (*)"));
            if (!f.isEmpty())
                combo->setEditText(QDir::toNativeSeparators(f));
        }, "folder-open");
        e.value = [combo] {
            const int i = combo->findText(combo->currentText());
            return i >= 0 && !combo->itemData(i).toString().isEmpty() ? combo->itemData(i) : QVariant(combo->currentText().trimmed());
        };
        e.set = [combo](const QString &v) {
            const int i = combo->findData(v, Qt::UserRole, Qt::MatchFixedString);
            if (i >= 0)
                combo->setCurrentIndex(i);
            else
                combo->setEditText(v);
        };
        e.refresh = [this, combo, raster, p] {
            const QString cur = combo->currentText();
            QSignalBlocker block(combo);
            combo->clear();
            if (!p.required)
                combo->addItem(QString(), QString());
            for (const MapLayerPtr &l : m_doc->layers()) {
                const bool isRaster = dynamic_cast<RasterLayer *>(l.get()) != nullptr;
                const QString path = arcPathOf(*l);
                if (path.isEmpty())
                    continue;
                if (raster != isRaster && !(p.type == QLatin1String("GPLayer") || p.types.contains(QLatin1String("GPRasterLayer"))))
                    continue;
                if (auto *vl = dynamic_cast<VectorLayer *>(l.get()); vl && !p.geometryTypes.isEmpty()) {
                    const auto k = vl->geometryKind();
                    const QString g = k == VectorLayer::GeometryKind::Point     ? QStringLiteral("Point")
                                      : k == VectorLayer::GeometryKind::Line    ? QStringLiteral("Polyline")
                                      : k == VectorLayer::GeometryKind::Polygon ? QStringLiteral("Polygon")
                                                                                : QString();
                    if (!g.isEmpty() && !p.geometryTypes.contains(g) && !(g == QLatin1String("Point") && p.geometryTypes.contains(QLatin1String("Multipoint"))))
                        continue;
                }
                combo->addItem(Theme::icon(isRaster ? "image" : "layers"), l->name, path);
                combo->setItemData(combo->count() - 1, path, Qt::ToolTipRole);
            }
            const int i = combo->findText(cur);
            if (i >= 0)
                combo->setCurrentIndex(i);
            else if (!cur.isEmpty())
                combo->setEditText(cur);
            else if (p.required && combo->count() > 0)
                combo->setCurrentIndex(0);
        };
        connect(combo, &QComboBox::currentTextChanged, this, [this, name] { refreshDependents(name); });
        return row;
    }
    // Workspaces / folders / files (inputs)
    if (t == QLatin1String("DEWorkspace") || t == QLatin1String("DEFolder") || t == QLatin1String("DEFile") ||
        t == QLatin1String("DETextFile") || t == QLatin1String("DEFeatureDataset")) {
        auto *edit = new QLineEdit(p.defaultValue, row);
        const bool folder = t != QLatin1String("DEFile") && t != QLatin1String("DETextFile");
        const QStringList exts = p.fileTypes;
        pathRow(edit, [this, edit, folder, exts] {
            QString f;
            if (folder) {
                f = QFileDialog::getExistingDirectory(this, tr("Choose a folder or geodatabase"), edit->text());
            } else {
                QStringList pats;
                for (const QString &x : exts)
                    pats << QStringLiteral("*.") + x.toLower();
                f = QFileDialog::getOpenFileName(this, tr("Choose a file"), edit->text(),
                                                 pats.isEmpty() ? tr("All files (*)") : tr("Files (%1);;All files (*)").arg(pats.join(QLatin1Char(' '))));
            }
            if (!f.isEmpty())
                edit->setText(QDir::toNativeSeparators(f));
        }, "folder-open");
        if (t == QLatin1String("DEWorkspace") && p.defaultValue.isEmpty())
            e.refresh = [this, edit] {
                if (edit->text().isEmpty())
                    edit->setText(QDir::toNativeSeparators(m_defaultGdb ? m_defaultGdb() : QString()));
            };
        e.value = [edit] { return QVariant(edit->text().trimmed()); };
        e.set = [edit](const QString &v) { edit->setText(v); };
        return row;
    }
    // Raster Calculator (Pro): the map's rasters, operator buttons and the expression. Layer names are
    // written "name" and replaced by the layer's path when the tool runs.
    if (t == QLatin1String("GPRasterCalculatorExpression")) {
        auto *rasters = new QListWidget(row);
        rasters->setMaximumHeight(110);
        rasters->setToolTip(tr("Double-click a raster to add it to the expression"));
        auto *expr = new QPlainTextEdit(p.defaultValue, row);
        expr->setMaximumHeight(90);
        expr->setPlaceholderText(tr("e.g. Con(\"slope\" > 30, 1, 0)   or   (\"b4\" - \"b3\") / (\"b4\" + \"b3\")"));
        auto insert = [expr](const QString &s) {
            expr->insertPlainText(s);
            expr->setFocus();
        };
        connect(rasters, &QListWidget::itemDoubleClicked, expr,
                [insert](QListWidgetItem *it) { insert(QLatin1Char('"') + it->text() + QLatin1Char('"')); });
        auto *ops = new QWidget(row);
        auto *grid = new QGridLayout(ops);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(2);
        const QStringList keys{QStringLiteral("+"), QStringLiteral("-"), QStringLiteral("*"), QStringLiteral("/"), QStringLiteral("**"),
                               QStringLiteral("("), QStringLiteral(")"), QStringLiteral("=="), QStringLiteral("!="), QStringLiteral(">"),
                               QStringLiteral(">="), QStringLiteral("<"), QStringLiteral("<="), QStringLiteral("&"), QStringLiteral("|"),
                               QStringLiteral("~"), QStringLiteral("Con("), QStringLiteral("SetNull("), QStringLiteral("IsNull("),
                               QStringLiteral("Abs("), QStringLiteral("Sqrt("), QStringLiteral("Float("), QStringLiteral("Int("), QStringLiteral(",")};
        for (int i = 0; i < keys.size(); ++i) {
            auto *b = new QToolButton(ops);
            b->setText(keys[i]);
            b->setAutoRaise(false);
            b->setMinimumSize(30, 24);
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            const QString k = keys[i];
            const bool word = k.front().isLetter();
            connect(b, &QToolButton::clicked, expr, [insert, k, word] { insert(word || k == QLatin1String("(") || k == QLatin1String(")") ? k : QLatin1Char(' ') + k + QLatin1Char(' ')); });
            grid->addWidget(b, i / 6, i % 6);
        }
        rv->addWidget(new QLabel(tr("Rasters"), row));
        rv->addWidget(rasters);
        rv->addWidget(ops);
        rv->addWidget(expr);
        e.refresh = [this, rasters] {
            rasters->clear();
            for (const MapLayerPtr &l : m_doc->layers())
                if (dynamic_cast<RasterLayer *>(l.get()) && !arcPathOf(*l).isEmpty()) {
                    auto *it = new QListWidgetItem(Theme::icon("image"), l->name, rasters);
                    it->setData(Qt::UserRole, arcPathOf(*l));
                    it->setToolTip(arcPathOf(*l));
                }
        };
        e.value = [this, expr] {
            QString s = expr->toPlainText().trimmed();
            for (const MapLayerPtr &l : m_doc->layers())
                if (dynamic_cast<RasterLayer *>(l.get()))
                    if (const QString path = arcPathOf(*l); !path.isEmpty())
                        s.replace(QLatin1Char('"') + l->name + QLatin1Char('"'), QLatin1Char('"') + path + QLatin1Char('"'));
            return QVariant(s);
        };
        e.set = [expr](const QString &v) { expr->setPlainText(v); };
        return row;
    }
    // Everything else: text (numbers, SQL, value tables, extents, ...)
    auto *edit = new QLineEdit(p.defaultValue, row);
    if (t == QLatin1String("GPLong") || t == QLatin1String("GPDouble")) {
        if (p.hasRange)
            edit->setPlaceholderText(tr("%1 to %2").arg(p.rangeMin).arg(p.rangeMax));
    } else if (t == QLatin1String("GPValueTable")) {
        edit->setPlaceholderText(tr("Rows separated by ;  columns by spaces"));
    } else if (t == QLatin1String("GPSQLExpression")) {
        edit->setPlaceholderText(tr("e.g. TYPE = 'Road'"));
    } else if (t == QLatin1String("GPExtent")) {
        edit->setPlaceholderText(tr("xmin ymin xmax ymax, or DEFAULT"));
    }
    if (p.multi)
        e.kind = QStringLiteral("str"); // "a;b;c" is accepted for multivalues
    rv->addWidget(edit);
    e.value = [edit] { return QVariant(edit->text().trimmed()); };
    e.set = [edit](const QString &v) { edit->setText(v); };
    return row;
}

QStringList ToolForm::fieldsOf(const QString &datasetPath, const QStringList &proTypes) const
{
    if (datasetPath.isEmpty())
        return {};
    const auto [src, layer] = splitDatasetPath(datasetPath);
    QString err;
    auto a = AttributeSource::open(src, layer, &err);
    QStringList out;
    if (!a)
        return out;
    for (const FieldInfo &f : a->fields()) {
        bool ok = proTypes.isEmpty();
        for (const QString &pt : proTypesOf(f.typeName))
            ok = ok || proTypes.contains(pt, Qt::CaseInsensitive);
        if (ok)
            out << f.name;
    }
    return out;
}

void ToolForm::refreshDependents(const QString &changedParam)
{
    for (Editor &e : m_editors)
        if (e.refresh && (e.p.depends.contains(changedParam) || e.p.output))
            e.refresh();
}

void ToolForm::refreshLayers()
{
    for (Editor &e : m_editors)
        if (e.refresh && e.p.depends.isEmpty() && !e.p.output)
            e.refresh();
    for (Editor &e : m_editors)
        if (e.refresh && (!e.p.depends.isEmpty() || e.p.output))
            e.refresh();
}

QString ToolForm::defaultOutput(const gp::Param &p) const
{
    // Like Pro: <project geodatabase>\<input>_<Tool>.
    QString input;
    for (const Editor &e : m_editors)
        if (!e.p.output && e.value && anyIn(e.p.type, e.p.types, kLayerInputs)) {
            const QVariant v = e.value();
            input = (v.typeId() == QMetaType::QStringList ? v.toStringList().value(0) : v.toString());
            if (!input.isEmpty())
                break;
        }
    const QString base = safeName((input.isEmpty() ? QStringLiteral("out") : splitDatasetPath(input).second.isEmpty()
                                                                                 ? QFileInfo(input).completeBaseName()
                                                                                 : splitDatasetPath(input).second) +
                                  QLatin1Char('_') + m_tool.name);
    QString gdbPath = m_defaultGdb ? m_defaultGdb() : QString();
    // Current Workspace environment (Pro): the default location of outputs.
    if (const QString ws = m_toolEnv.value_or(gp::Environment::global()).workspace; !ws.isEmpty() && QFileInfo::exists(ws))
        gdbPath = ws;
    if (gdbPath.isEmpty() || !QFileInfo::exists(gdbPath)) {
        // No project geodatabase yet (unsaved project): Documents\Cartova\Default.gdb, like Pro's Default.gdb.
        gdbPath = QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QStringLiteral("/GEOX/Default.gdb"));
        if (!QFileInfo::exists(gdbPath)) {
            QDir().mkpath(QFileInfo(gdbPath).absolutePath());
            gdb::createFileGdb(gdbPath);
        }
    }
    const QString t = p.type;
    if (t == QLatin1String("DEFolder") || t == QLatin1String("DEWorkspace"))
        return gdbPath.isEmpty() ? QString() : QDir::toNativeSeparators(QFileInfo(gdbPath).absolutePath());
    if (t == QLatin1String("DEFile") || t == QLatin1String("DETextFile"))
        return {};
    // Rasters are written as GeoTIFF next to the project geodatabase (GDAL cannot write rasters into a .gdb).
    if (t == QLatin1String("DERasterDataset") || p.types.contains(QLatin1String("DERasterDataset")))
        return QDir::toNativeSeparators(QFileInfo(gdbPath).absolutePath() + QLatin1Char('/') + base + QStringLiteral(".tif"));
    if (t == QLatin1String("DETable") && QFileInfo(gdbPath).exists())
        return QDir::toNativeSeparators(gdbPath + QLatin1Char('/') + base);
    if (!gdbPath.isEmpty())
        return QDir::toNativeSeparators(gdbPath + QLatin1Char('/') + base);
    return {};
}

QVector<gp::ToolArg> ToolForm::arguments() const
{
    QVector<gp::ToolArg> out;
    for (const Editor &e : m_editors) {
        if (e.p.derived || !e.value)
            continue;
        out.append({e.p.name, e.value(), e.kind});
    }
    return out;
}

QString ToolForm::pythonCommand() const
{
    QStringList args;
    for (const auto &a : arguments()) {
        QString v;
        if (a.value.typeId() == QMetaType::QStringList)
            v = QStringLiteral("\"%1\"").arg(a.value.toStringList().join(QLatin1Char(';')));
        else if (a.value.typeId() == QMetaType::Bool)
            v = a.value.toBool() ? QStringLiteral("True") : QStringLiteral("False");
        else if (a.value.toString().isEmpty())
            continue;
        else
            v = QStringLiteral("r\"%1\"").arg(a.value.toString());
        args << QStringLiteral("%1=%2").arg(a.name, v);
    }
    return QStringLiteral("%1(%2)").arg(m_tool.callName(), args.join(QStringLiteral(", ")));
}

bool ToolForm::setValue(const QString &param, const QString &value)
{
    for (Editor &e : m_editors)
        if (e.p.name.compare(param, Qt::CaseInsensitive) == 0 && e.set) {
            e.set(value);
            refreshDependents(e.p.name);
            return true;
        }
    return false;
}

void ToolForm::appendMessage(int severity, const QString &text)
{
    m_messages->setVisible(true);
    const QString prefix = severity == 2 ? QStringLiteral("✖ ") : severity == 1 ? QStringLiteral("⚠ ") : QString();
    m_messages->appendPlainText(prefix + text);
}

void ToolForm::run()
{
    if (m_running)
        return;
    QStringList missing;
    for (const Editor &e : std::as_const(m_editors)) {
        if (!e.p.required || e.p.derived || !e.value)
            continue;
        const QVariant v = e.value();
        if ((v.typeId() == QMetaType::QStringList && v.toStringList().isEmpty()) ||
            (v.typeId() != QMetaType::Bool && v.typeId() != QMetaType::QStringList && v.toString().isEmpty()))
            missing << e.p.label;
    }
    if (!missing.isEmpty()) {
        QMessageBox::warning(this, m_tool.label, tr("Fill in the required parameters:\n• %1").arg(missing.join(QStringLiteral("\n• "))));
        return;
    }
    // Tools that change their input (Add Field, Calculate Field, Delete Features, Append...): Pro
    // marks them with a derived output that depends on an input. Confirm, and back up a geodatabase.
    m_inPlaceSources.clear();
    QStringList changed;
    for (const Editor &d : std::as_const(m_editors)) {
        if (!d.p.derived)
            continue;
        for (const QString &dep : d.p.depends)
            for (const Editor &in : std::as_const(m_editors))
                if (in.p.name == dep && in.value && anyIn(in.p.type, in.p.types, kLayerInputs)) {
                    const QString path = in.value().toString();
                    if (!path.isEmpty() && !changed.contains(path))
                        changed << path;
                }
    }
    if (!changed.isEmpty()) {
        const auto a = QMessageBox::warning(this, m_tool.label,
                                            tr("%1 changes this data itself:\n%2\n\nA verified backup of each File Geodatabase "
                                               "is made first. Continue?")
                                                .arg(m_tool.label, changed.join(QLatin1Char('\n'))),
                                            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (a != QMessageBox::Yes)
            return;
        QSet<QString> done;
        for (const QString &c : std::as_const(changed)) {
            const QString src = splitDatasetPath(c).first;
            m_inPlaceSources << src;
            if (!src.endsWith(QLatin1String(".gdb"), Qt::CaseInsensitive) || done.contains(src))
                continue;
            done.insert(src);
            QString e;
            const QString bk = gdb::backupBeforeChange(src, &e);
            if (bk.isEmpty()) {
                QMessageBox::critical(this, m_tool.label, tr("The backup of %1 could not be verified; the tool was not run.\n%2").arg(src, e));
                return;
            }
            appendMessage(0, tr("Verified backup: %1").arg(QDir::toNativeSeparators(bk)));
        }
    }
    if (m_overwrite->isChecked() &&
        QMessageBox::question(this, m_tool.label,
                              tr("\"Overwrite existing outputs\" is on: an output that already exists will be replaced.\n\n"
                                 "A copy of what is replaced is kept first in a GEOX_overwrite_backups folder next to it "
                                 "(a verified backup for a File Geodatabase). Continue?"),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    m_messages->clear();
    appendMessage(0, pythonCommand());
    {
        // GEOX tool: runs on a worker thread (GDAL / GEOS).
        const gp::native::ToolDef *d = gp::native::find(m_tool.callName());
        if (!d)
            return;
        m_nativeCancel = std::make_shared<std::atomic_bool>(false);
        auto cancel = m_nativeCancel;
        auto args = arguments();
        if (m_toolEnv)
            args.append({QStringLiteral("__environment"),
                         QString::fromUtf8(QJsonDocument(m_toolEnv->toJson()).toJson(QJsonDocument::Compact)), QStringLiteral("str")});
        const bool overwrite = m_overwrite->isChecked();
        auto *watcher = new QFutureWatcher<gp::ToolResult>(this);
        connect(watcher, &QFutureWatcher<gp::ToolResult>::finished, this, [this, watcher] {
            const gp::ToolResult r = watcher->result();
            watcher->deleteLater();
            onFinished(r);
        });
        watcher->setFuture(QtConcurrent::run([d, args, overwrite, cancel] { return gp::native::execute(*d, args, overwrite, *cancel); }));
        m_running = true;
        m_run->setEnabled(false);
        m_cancel->setEnabled(true);
        m_progress->setVisible(true);
        m_clock->start();
        return;
    }
}

void ToolForm::onFinished(const gp::ToolResult &r)
{
    m_running = false;
    m_clock->stop();
    m_run->setEnabled(true);
    m_cancel->setEnabled(false);
    m_progress->setVisible(false);
    for (const auto &[sev, text] : r.messages)
        appendMessage(sev, text);
    m_status->setText(r.ok ? tr("✔ %1 completed in %2 s.").arg(m_tool.label).arg(r.seconds)
                           : tr("✖ %1 failed. See the messages.").arg(m_tool.label));
    Q_EMIT toolFinished(r.ok, m_tool.label, r.seconds);
    if (!r.ok)
        return;
    for (const QString &src : std::as_const(m_inPlaceSources))
        Q_EMIT sourceChanged(src);
    if (!m_addToMap->isChecked())
        return;
    // Outputs that are datasets: add them to the map (Pro adds tool outputs to the active map).
    QSet<QString> inputs;
    for (const Editor &e : std::as_const(m_editors))
        if (!e.p.output && e.value)
            inputs.insert(e.value().toString().toLower());
    for (const QString &o : r.outputs) {
        if (o.isEmpty() || inputs.contains(o.toLower()))
            continue;
        const auto [src, layer] = splitDatasetPath(o);
        if (!layer.isEmpty() && QFileInfo::exists(src))
            Q_EMIT addOutputToMap(src, layer);
        else if (QFileInfo(src).isFile())
            Q_EMIT addOutputToMap(src, QString());
    }
}

} // namespace cartova
