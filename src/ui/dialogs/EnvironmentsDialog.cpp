#include "ui/dialogs/EnvironmentsDialog.h"

#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
std::function<QPair<QRectF, QString>()> &mapProvider()
{
    static std::function<QPair<QRectF, QString>()> p;
    return p;
}
} // namespace

void EnvironmentsDialog::setMapProvider(std::function<QPair<QRectF, QString>()> provider) { mapProvider() = std::move(provider); }

EnvironmentsDialog::EnvironmentsDialog(const gp::Environment &env, const QString &title, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(title);
    setMinimumSize(620, 660);
    auto *outer = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Environment settings are additional settings that every geoprocessing tool honours when it "
                                "reads its inputs and writes its outputs."),
                             this);
    intro->setObjectName("PaneHint");
    intro->setWordWrap(true);
    outer->addWidget(intro);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *host = new QWidget(scroll);
    auto *v = new QVBoxLayout(host);
    v->setContentsMargins(0, 0, 16, 0);
    scroll->setWidget(host);
    outer->addWidget(scroll, 1);

    auto group = [&](const QString &name) {
        auto *g = new QGroupBox(name, host);
        auto *f = new QFormLayout(g);
        f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        v->addWidget(g);
        return f;
    };
    auto folderRow = [&](QLineEdit *&edit) {
        auto *w = new QWidget(host);
        auto *h = new QHBoxLayout(w);
        h->setContentsMargins(0, 0, 0, 0);
        edit = new QLineEdit(w);
        edit->setPlaceholderText(tr("Project default geodatabase"));
        auto *b = new QToolButton(w);
        b->setIcon(Theme::icon("folder-open"));
        b->setToolTip(tr("Browse for a folder or geodatabase (.gdb)"));
        QLineEdit *e = edit;
        connect(b, &QToolButton::clicked, this, [this, e] {
            const QString d = QFileDialog::getExistingDirectory(this, tr("Workspace"), e->text());
            if (!d.isEmpty())
                e->setText(QDir::toNativeSeparators(d));
        });
        h->addWidget(edit, 1);
        h->addWidget(b);
        return w;
    };

    // Workspace
    auto *ws = group(tr("Workspace"));
    ws->addRow(tr("Current Workspace"), folderRow(m_workspace));
    ws->addRow(tr("Scratch Workspace"), folderRow(m_scratch));

    // Output Coordinates
    auto *oc = group(tr("Output Coordinates"));
    m_outCs = new QComboBox(host);
    m_outCs->setEditable(true);
    m_outCs->addItem(tr("Same As Input"), QString());
    const auto map = mapProvider() ? mapProvider()() : QPair<QRectF, QString>();
    if (!map.second.isEmpty())
        m_outCs->addItem(tr("Current Map (%1)").arg(map.second.left(40)), map.second);
    for (const auto &[id, name] : QList<QPair<QString, QString>>{{"EPSG:4326", "WGS 1984"},
                                                                  {"EPSG:3857", "WGS 1984 Web Mercator (auxiliary sphere)"},
                                                                  {"EPSG:3395", "WGS 1984 World Mercator"}})
        m_outCs->addItem(QStringLiteral("%1 (%2)").arg(name, id), id);
    m_outCs->setToolTip(tr("Outputs are projected to this coordinate system. Type any EPSG code (EPSG:xxxx) or a WKT. "
                           "Project and Define Projection use their own parameter instead."));
    oc->addRow(tr("Output Coordinate System"), m_outCs);

    // Processing Extent
    auto *pe = group(tr("Processing Extent"));
    m_extentMode = new QComboBox(host);
    m_extentMode->addItem(tr("Default (all features)"), QStringLiteral("DEFAULT"));
    m_extentMode->addItem(tr("Current Display"), QStringLiteral("DISPLAY"));
    m_extentMode->addItem(tr("As Specified Below"), QStringLiteral("CUSTOM"));
    pe->addRow(tr("Extent"), m_extentMode);
    auto spin = [&] {
        auto *s = new QDoubleSpinBox(host);
        s->setRange(-1e12, 1e12);
        s->setDecimals(6);
        return s;
    };
    m_left = spin();
    m_bottom = spin();
    m_right = spin();
    m_top = spin();
    auto *box = new QWidget(host);
    m_extentBox = box;
    auto *bg = new QGridLayout(box);
    bg->setContentsMargins(0, 0, 0, 0);
    bg->addWidget(new QLabel(tr("Top"), box), 0, 1, Qt::AlignCenter);
    bg->addWidget(m_top, 1, 1);
    bg->addWidget(new QLabel(tr("Left"), box), 2, 0);
    bg->addWidget(m_left, 3, 0);
    bg->addWidget(new QLabel(tr("Right"), box), 2, 2);
    bg->addWidget(m_right, 3, 2);
    bg->addWidget(m_bottom, 4, 1);
    bg->addWidget(new QLabel(tr("Bottom"), box), 5, 1, Qt::AlignCenter);
    pe->addRow(box);
    m_extentCrsLabel = new QLabel(host);
    m_extentCrsLabel->setObjectName("PaneHint");
    m_extentCrsLabel->setWordWrap(true);
    pe->addRow(m_extentCrsLabel);
    connect(m_extentMode, &QComboBox::currentIndexChanged, this, [this, map] {
        if (m_extentMode->currentData().toString() == QLatin1String("DISPLAY") && !map.first.isNull()) {
            m_left->setValue(map.first.left());
            m_bottom->setValue(map.first.top());
            m_right->setValue(map.first.right());
            m_top->setValue(map.first.bottom());
            m_extentCrs = map.second;
        }
        updateExtentEnabled();
    });

    // XY Resolution and Tolerance
    auto *xy = group(tr("XY Resolution and Tolerance"));
    m_xyRes = new QLineEdit(host);
    m_xyRes->setPlaceholderText(tr("Default (e.g. 0.0001 Meters)"));
    m_xyTol = new QLineEdit(host);
    m_xyTol->setPlaceholderText(tr("Default (e.g. 0.001 Meters)"));
    xy->addRow(tr("XY Resolution"), m_xyRes);
    xy->addRow(tr("XY Tolerance"), m_xyTol);
    auto *xyHint = new QLabel(tr("Stored with new File Geodatabase feature classes. Esri recommends the defaults."), host);
    xyHint->setObjectName("PaneHint");
    xyHint->setWordWrap(true);
    xy->addRow(xyHint);

    // Z / M
    auto *zm = group(tr("Z and M Values"));
    auto flag = [&] {
        auto *c = new QComboBox(host);
        c->addItems({QStringLiteral("Same As Input"), QStringLiteral("Enabled"), QStringLiteral("Disabled")});
        return c;
    };
    m_z = flag();
    m_m = flag();
    zm->addRow(tr("Output has Z"), m_z);
    zm->addRow(tr("Output has M"), m_m);

    // Fields
    auto *fl = group(tr("Fields"));
    m_transferProps = new QCheckBox(tr("Transfer Geodatabase Field Properties"), host);
    m_transferProps->setToolTip(tr("Domains, aliases and default values travel with the fields into a geodatabase or "
                                   "GeoPackage output. (Subtypes and attribute rules cannot be written without ArcGIS.)"));
    m_transferDesc = new QCheckBox(tr("Transfer Field Domain Descriptions"), host);
    m_transferDesc->setToolTip(tr("Outputs that cannot hold domains (shapefile, CSV, Excel, GeoJSON) get a d_<field> "
                                  "column with the description of each coded value."));
    m_preserveGid = new QCheckBox(tr("Preserve Global IDs"), host);
    m_preserveGid->setToolTip(tr("Keep the GlobalID values of the input. Off: the output gets new GlobalIDs."));
    m_attachments = new QCheckBox(tr("Maintain Attachments"), host);
    m_attachments->setToolTip(tr("Not available yet in GEOX: attachments are not copied (a warning is shown when the "
                                 "input has them)."));
    for (QCheckBox *c : {m_transferProps, m_transferDesc, m_preserveGid, m_attachments})
        fl->addRow(c);
    v->addStretch(1);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    bb->button(QDialogButtonBox::Reset)->setText(tr("Reset To Defaults"));
    connect(bb->button(QDialogButtonBox::Reset), &QPushButton::clicked, this, [this] { load(gp::Environment()); });
    outer->addWidget(bb);
    load(env);
}

void EnvironmentsDialog::load(const gp::Environment &e)
{
    m_workspace->setText(QDir::toNativeSeparators(e.workspace));
    m_scratch->setText(QDir::toNativeSeparators(e.scratchWorkspace));
    const int ci = m_outCs->findData(e.outputCoordinateSystem);
    if (ci >= 0)
        m_outCs->setCurrentIndex(ci);
    else
        m_outCs->setEditText(e.outputCoordinateSystem);
    m_extentCrs = e.extentCrs;
    const QRectF r = e.extentRect();
    m_extentMode->blockSignals(true);
    m_extentMode->setCurrentIndex(r.isNull() ? 0 : 2);
    m_extentMode->blockSignals(false);
    m_left->setValue(r.left());
    m_bottom->setValue(r.top());
    m_right->setValue(r.right());
    m_top->setValue(r.bottom());
    m_xyRes->setText(e.xyResolution);
    m_xyTol->setText(e.xyTolerance);
    m_z->setCurrentText(e.outputZFlag);
    m_m->setCurrentText(e.outputMFlag);
    m_transferProps->setChecked(e.transferGdbFieldProperties);
    m_transferDesc->setChecked(e.transferDomainDescriptions);
    m_preserveGid->setChecked(e.preserveGlobalIds);
    m_attachments->setChecked(e.maintainAttachments);
    updateExtentEnabled();
}

void EnvironmentsDialog::updateExtentEnabled()
{
    const bool on = m_extentMode->currentIndex() > 0;
    if (m_extentBox)
        m_extentBox->setVisible(on);
    for (QDoubleSpinBox *s : {m_left, m_bottom, m_right, m_top})
        s->setEnabled(m_extentMode->currentData().toString() == QLatin1String("CUSTOM"));
    if (on && m_extentCrs.isEmpty() && mapProvider())
        m_extentCrs = mapProvider()().second;
    m_extentCrsLabel->setText(on ? tr("Coordinates in %1 (the map's coordinate system).").arg(m_extentCrs.left(60)) : QString());
}

gp::Environment EnvironmentsDialog::environment() const
{
    gp::Environment e;
    e.workspace = QDir::fromNativeSeparators(m_workspace->text().trimmed());
    e.scratchWorkspace = QDir::fromNativeSeparators(m_scratch->text().trimmed());
    const int ci = m_outCs->findText(m_outCs->currentText());
    e.outputCoordinateSystem = ci >= 0 ? m_outCs->itemData(ci).toString() : m_outCs->currentText().trimmed();
    if (m_extentMode->currentIndex() > 0 && m_right->value() > m_left->value() && m_top->value() > m_bottom->value()) {
        e.extent = QStringLiteral("%1 %2 %3 %4")
                       .arg(m_left->value(), 0, 'f', 6)
                       .arg(m_bottom->value(), 0, 'f', 6)
                       .arg(m_right->value(), 0, 'f', 6)
                       .arg(m_top->value(), 0, 'f', 6);
        e.extentCrs = m_extentCrs;
    }
    e.xyResolution = m_xyRes->text().trimmed();
    e.xyTolerance = m_xyTol->text().trimmed();
    e.outputZFlag = m_z->currentText();
    e.outputMFlag = m_m->currentText();
    e.transferGdbFieldProperties = m_transferProps->isChecked();
    e.transferDomainDescriptions = m_transferDesc->isChecked();
    e.preserveGlobalIds = m_preserveGid->isChecked();
    e.maintainAttachments = m_attachments->isChecked();
    return e;
}

} // namespace cartova
