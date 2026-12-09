#include "ui/dialogs/GdbDialogs.h"

#include "core/Crs.h"
#include "data/AttributeSource.h"
#include "data/GdalEnv.h"
#include "gdb/GdbManager.h"
#include "ui/dialogs/CrsPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <gdal_priv.h>
#include <ogrsf_frmts.h>

namespace cartova {

namespace {
const QStringList kTypes{"String", "Short", "Integer", "Integer64", "Float", "Double", "Date"};

QStringList domainNames(const QString &gdb)
{
    QStringList out;
    GDALDatasetUniquePtr ds(GDALDataset::Open(gdb.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (ds)
        for (const std::string &n : ds->GetFieldDomainNames())
            out << QString::fromStdString(n);
    return out;
}

QComboBox *typeCombo(QWidget *parent, const QString &current)
{
    auto *c = new QComboBox(parent);
    c->addItems(kTypes);
    c->setCurrentText(current);
    return c;
}
} // namespace

// ---------------------------------------------------------------------------------------------
NewFeatureClassDialog::NewFeatureClassDialog(const QString &gdbPath, const QString &featureDataset, const QString &defaultCrs,
                                             QWidget *parent)
    : QDialog(parent), m_gdb(gdbPath), m_crs(defaultCrs)
{
    const bool newDs = featureDataset == QLatin1String("?");
    setWindowTitle(newDs ? tr("New Feature Dataset") : tr("New Feature Class"));
    resize(560, 520);
    auto *v = new QVBoxLayout(this);
    auto *f = new QFormLayout;
    m_dataset = new QComboBox(this);
    m_dataset->addItem(tr("<geodatabase root>"), QString());
    for (const gdb::ItemInfo &it : gdb::contents(gdbPath))
        if (it.kind == QLatin1String("FeatureDataset"))
            m_dataset->addItem(it.name, it.name);
    m_dataset->addItem(tr("New feature dataset..."), QStringLiteral("?"));
    m_newDataset = new QLineEdit(this);
    m_newDataset->setPlaceholderText(tr("e.g. Transportation"));
    m_name = new QLineEdit(this);
    m_alias = new QLineEdit(this);
    m_geometry = new QComboBox(this);
    m_geometry->addItems({"Polygon", "Polyline", "Point", "Multipoint"});
    m_crsLabel = new QLabel(this);
    m_crsLabel->setWordWrap(true);
    auto *crsBtn = new QPushButton(tr("Coordinate System..."), this);
    f->addRow(tr("Feature dataset"), m_dataset);
    f->addRow(tr("New dataset name"), m_newDataset);
    f->addRow(tr("Name"), m_name);
    f->addRow(tr("Alias"), m_alias);
    f->addRow(tr("Geometry type"), m_geometry);
    auto *crsRow = new QHBoxLayout;
    crsRow->addWidget(m_crsLabel, 1);
    crsRow->addWidget(crsBtn);
    f->addRow(tr("Coordinate system"), crsRow);
    v->addLayout(f);
    v->addWidget(new QLabel(tr("Fields (OBJECTID and SHAPE are added automatically):"), this));
    m_fields = new QTableWidget(0, 4, this);
    m_fields->setHorizontalHeaderLabels({tr("Name"), tr("Alias"), tr("Type"), tr("Length")});
    m_fields->horizontalHeader()->setStretchLastSection(true);
    v->addWidget(m_fields, 1);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add Field"), this);
    auto *del = new QPushButton(tr("Remove Field"), this);
    row->addWidget(add);
    row->addWidget(del);
    row->addStretch();
    v->addLayout(row);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Create"));
    v->addWidget(bb);
    connect(add, &QPushButton::clicked, this, [this] {
        const int r = m_fields->rowCount();
        m_fields->insertRow(r);
        m_fields->setItem(r, 0, new QTableWidgetItem(QStringLiteral("FIELD%1").arg(r + 1)));
        m_fields->setItem(r, 1, new QTableWidgetItem);
        m_fields->setCellWidget(r, 2, typeCombo(m_fields, "String"));
        m_fields->setItem(r, 3, new QTableWidgetItem(QStringLiteral("50")));
    });
    connect(del, &QPushButton::clicked, this, [this] { m_fields->removeRow(m_fields->currentRow()); });
    connect(crsBtn, &QPushButton::clicked, this, &NewFeatureClassDialog::pickCrs);
    connect(m_dataset, &QComboBox::currentIndexChanged, this, &NewFeatureClassDialog::datasetChanged);
    connect(bb, &QDialogButtonBox::accepted, this, [this] {
        if (create())
            accept();
    });
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    const int i = m_dataset->findData(newDs ? QStringLiteral("?") : featureDataset);
    m_dataset->setCurrentIndex(i >= 0 ? i : 0);
    datasetChanged();
}

void NewFeatureClassDialog::datasetChanged()
{
    const QString ds = m_dataset->currentData().toString();
    m_newDataset->setEnabled(ds == QLatin1String("?"));
    // A feature dataset has one spatial reference: classes in it take it (Pro behaviour).
    if (!ds.isEmpty() && ds != QLatin1String("?")) {
        GDALDatasetUniquePtr g(GDALDataset::Open(m_gdb.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
        for (const gdb::ItemInfo &it : gdb::contents(m_gdb))
            if (it.dataset == ds && it.kind == QLatin1String("FeatureClass") && g)
                if (OGRLayer *l = g->GetLayerByName(it.name.toUtf8().constData()); l && l->GetSpatialRef()) {
                    m_crs = gdal::crsIdFromSrs(l->GetSpatialRef());
                    break;
                }
    }
    m_crsLabel->setText(m_crs.isEmpty() ? tr("(choose one)") : crs::displayName(m_crs));
}

void NewFeatureClassDialog::pickCrs()
{
    CrsPickerDialog d(m_crs, {}, QRectF(), this);
    if (d.exec() == QDialog::Accepted && !d.selectedId().isEmpty()) {
        m_crs = d.selectedId();
        m_crsLabel->setText(crs::displayName(m_crs));
    }
}

bool NewFeatureClassDialog::create()
{
    QString ds = m_dataset->currentData().toString();
    if (ds == QLatin1String("?")) {
        ds = m_newDataset->text().trimmed();
        if (ds.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), tr("Enter the name of the new feature dataset."));
            return false;
        }
    }
    if (m_crs.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Choose a coordinate system."));
        return false;
    }
    QVector<gdb::FieldSpec> fields;
    for (int r = 0; r < m_fields->rowCount(); ++r) {
        gdb::FieldSpec f;
        f.name = m_fields->item(r, 0)->text().trimmed();
        f.alias = m_fields->item(r, 1) ? m_fields->item(r, 1)->text().trimmed() : QString();
        f.type = qobject_cast<QComboBox *>(m_fields->cellWidget(r, 2))->currentText();
        f.width = m_fields->item(r, 3) ? m_fields->item(r, 3)->text().toInt() : 0;
        if (f.type == QLatin1String("Double"))
            f.type = QStringLiteral("Real");
        fields << f;
    }
    const QString e = gdb::createFeatureClass(m_gdb, m_name->text().trimmed(), m_geometry->currentText(), m_crs, ds, fields,
                                              m_alias->text().trimmed());
    if (!e.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), e);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
FieldsDialog::FieldsDialog(const QString &gdbPath, const QString &layer, QWidget *parent)
    : QDialog(parent), m_gdb(gdbPath), m_layer(layer)
{
    setWindowTitle(tr("Fields — %1").arg(layer));
    resize(820, 480);
    auto *v = new QVBoxLayout(this);
    m_table = new QTableWidget(0, 7, this);
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Alias"), tr("Type"), tr("Length"), tr("Allow NULL"), tr("Default"), tr("Domain")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    v->addWidget(m_table, 1);
    auto *note = new QLabel(tr("Changes are applied together, after a verified backup of the geodatabase. The type of a "
                               "field with data cannot be changed (no silent data conversion)."), this);
    note->setWordWrap(true);
    note->setObjectName("PaneHint");
    v->addWidget(note);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add Field"), this);
    auto *del = new QPushButton(tr("Delete Field"), this);
    row->addWidget(add);
    row->addWidget(del);
    row->addStretch();
    v->addLayout(row);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, this);
    v->addWidget(bb);
    m_domains = domainNames(gdbPath);
    connect(add, &QPushButton::clicked, this, [this] {
        const int r = m_table->rowCount();
        m_table->insertRow(r);
        m_table->setItem(r, 0, new QTableWidgetItem(QStringLiteral("NEW_FIELD")));
        m_table->item(r, 0)->setData(Qt::UserRole, QString()); // new: no original name
        m_table->setItem(r, 1, new QTableWidgetItem);
        m_table->setCellWidget(r, 2, typeCombo(m_table, "String"));
        m_table->setItem(r, 3, new QTableWidgetItem(QStringLiteral("50")));
        auto *nul = new QTableWidgetItem;
        nul->setCheckState(Qt::Checked);
        m_table->setItem(r, 4, nul);
        m_table->setItem(r, 5, new QTableWidgetItem);
        auto *dom = new QComboBox(m_table);
        dom->addItem(QString());
        dom->addItems(m_domains);
        m_table->setCellWidget(r, 6, dom);
    });
    connect(del, &QPushButton::clicked, this, [this] {
        const int r = m_table->currentRow();
        if (r < 0)
            return;
        const QString orig = m_table->item(r, 0)->data(Qt::UserRole).toString();
        if (!orig.isEmpty())
            m_deleted << orig;
        m_table->removeRow(r);
    });
    connect(bb->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this] {
        if (apply())
            load();
    });
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    load();
}

void FieldsDialog::load()
{
    m_table->setRowCount(0);
    m_deleted.clear();
    QString err;
    auto src = AttributeSource::open(m_gdb, m_layer, &err);
    if (!src)
        return;
    for (const FieldInfo &f : src->fields()) {
        const int r = m_table->rowCount();
        m_table->insertRow(r);
        auto *name = new QTableWidgetItem(f.name);
        name->setData(Qt::UserRole, f.name);
        m_table->setItem(r, 0, name);
        m_table->setItem(r, 1, new QTableWidgetItem(f.alias));
        QString t = f.typeName.section(QLatin1Char(' '), 0, 0);
        if (t == QLatin1String("Real"))
            t = QStringLiteral("Double");
        if (t == QLatin1String("DateTime"))
            t = QStringLiteral("Date");
        m_table->setCellWidget(r, 2, typeCombo(m_table, t));
        m_table->setItem(r, 3, new QTableWidgetItem(QString::number(f.width)));
        auto *nul = new QTableWidgetItem;
        nul->setCheckState(f.nullable ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, 4, nul);
        m_table->setItem(r, 5, new QTableWidgetItem);
        auto *dom = new QComboBox(m_table);
        dom->addItem(QString());
        dom->addItems(m_domains);
        dom->setCurrentText(f.domain);
        m_table->setCellWidget(r, 6, dom);
        // Remember the loaded state to detect changes.
        name->setData(Qt::UserRole + 1, QStringList{f.alias, t, QString::number(f.width), f.nullable ? "1" : "0", f.domain});
    }
}

bool FieldsDialog::apply()
{
    struct Change {
        QString original;
        gdb::FieldSpec spec;
    };
    QVector<Change> adds, alters;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        gdb::FieldSpec s;
        s.name = m_table->item(r, 0)->text().trimmed();
        s.alias = m_table->item(r, 1)->text().trimmed();
        s.type = qobject_cast<QComboBox *>(m_table->cellWidget(r, 2))->currentText();
        if (s.type == QLatin1String("Double"))
            s.type = QStringLiteral("Real");
        s.width = m_table->item(r, 3)->text().toInt();
        s.nullable = m_table->item(r, 4)->checkState() == Qt::Checked;
        s.defaultValue = m_table->item(r, 5)->text().trimmed();
        s.domain = qobject_cast<QComboBox *>(m_table->cellWidget(r, 6))->currentText();
        const QString orig = m_table->item(r, 0)->data(Qt::UserRole).toString();
        if (orig.isEmpty()) {
            adds << Change{orig, s};
            continue;
        }
        const QStringList was = m_table->item(r, 0)->data(Qt::UserRole + 1).toStringList();
        QString typeNow = s.type == QLatin1String("Real") ? QStringLiteral("Double") : s.type;
        const QStringList now{s.alias, typeNow, QString::number(s.width), s.nullable ? "1" : "0", s.domain};
        if (s.name != orig || now != was || !s.defaultValue.isEmpty())
            alters << Change{orig, s};
    }
    if (adds.isEmpty() && alters.isEmpty() && m_deleted.isEmpty())
        return false;
    QString summary = tr("%1 new, %2 changed, %3 deleted field(s).").arg(adds.size()).arg(alters.size()).arg(m_deleted.size());
    if (!m_deleted.isEmpty())
        summary += tr("\nDeleted fields lose their values: %1").arg(m_deleted.join(QStringLiteral(", ")));
    if (QMessageBox::question(this, windowTitle(), summary + tr("\n\nA verified backup is made first. Apply?")) != QMessageBox::Yes)
        return false;
    QString e;
    const QString backup = gdb::backupBeforeChange(m_gdb, &e);
    if (backup.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Nothing changed: the backup failed.\n%1").arg(e));
        return false;
    }
    QStringList errors;
    for (const QString &d : std::as_const(m_deleted))
        if (const QString x = gdb::deleteField(m_gdb, m_layer, d); !x.isEmpty())
            errors << x;
    for (const Change &c : std::as_const(alters))
        if (const QString x = gdb::alterField(m_gdb, m_layer, c.original, c.spec); !x.isEmpty())
            errors << x;
    for (const Change &c : std::as_const(adds))
        if (const QString x = gdb::addField(m_gdb, m_layer, c.spec); !x.isEmpty())
            errors << x;
    if (errors.isEmpty())
        QMessageBox::information(this, windowTitle(), tr("Fields updated. Backup: %1").arg(QDir::toNativeSeparators(backup)));
    else
        QMessageBox::warning(this, windowTitle(), errors.join('\n') + tr("\n\nBackup: %1").arg(QDir::toNativeSeparators(backup)));
    return true;
}

// ---------------------------------------------------------------------------------------------
DomainsDialog::DomainsDialog(const QString &gdbPath, QWidget *parent) : QDialog(parent), m_gdb(gdbPath)
{
    setWindowTitle(tr("Domains — %1").arg(QFileInfo(gdbPath).fileName()));
    resize(720, 440);
    auto *v = new QVBoxLayout(this);
    m_table = new QTableWidget(0, 4, this);
    m_table->setHorizontalHeaderLabels({tr("Domain"), tr("Type"), tr("Field type"), tr("Values")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    v->addWidget(m_table, 1);
    auto *row = new QHBoxLayout;
    auto *coded = new QPushButton(tr("New Coded Value Domain..."), this);
    auto *range = new QPushButton(tr("New Range Domain..."), this);
    auto *del = new QPushButton(tr("Delete Domain"), this);
    row->addWidget(coded);
    row->addWidget(range);
    row->addStretch();
    row->addWidget(del);
    v->addLayout(row);
    auto *note = new QLabel(tr("Assign a domain to a field in Fields. Split and merge policies, and subtype-specific "
                               "domains, are kept as stored but cannot be edited here (see KNOWN_LIMITATIONS)."), this);
    note->setWordWrap(true);
    note->setObjectName("PaneHint");
    v->addWidget(note);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
    v->addWidget(bb);
    connect(coded, &QPushButton::clicked, this, &DomainsDialog::newCoded);
    connect(range, &QPushButton::clicked, this, &DomainsDialog::newRange);
    connect(del, &QPushButton::clicked, this, &DomainsDialog::remove);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    load();
}

void DomainsDialog::load()
{
    m_table->setRowCount(0);
    GDALDatasetUniquePtr ds(GDALDataset::Open(m_gdb.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds)
        return;
    for (const std::string &n : ds->GetFieldDomainNames()) {
        const OGRFieldDomain *d = ds->GetFieldDomain(n);
        if (!d)
            continue;
        const int r = m_table->rowCount();
        m_table->insertRow(r);
        m_table->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(n)));
        QString type, values;
        if (d->GetDomainType() == OFDT_CODED) {
            type = tr("Coded values");
            const OGRCodedValue *cv = static_cast<const OGRCodedFieldDomain *>(d)->GetEnumeration();
            QStringList pairs;
            for (; cv && cv->pszCode; ++cv)
                pairs << QStringLiteral("%1 = %2").arg(QString::fromUtf8(cv->pszCode), QString::fromUtf8(cv->pszValue ? cv->pszValue : ""));
            values = pairs.join(QStringLiteral("; "));
        } else if (d->GetDomainType() == OFDT_RANGE) {
            type = tr("Range");
            bool inc = false;
            const auto *rd = static_cast<const OGRRangeFieldDomain *>(d);
            const OGRField &mn = rd->GetMin(inc), &mx = rd->GetMax(inc);
            const bool real = d->GetFieldType() == OFTReal;
            values = real ? QStringLiteral("%1 .. %2").arg(mn.Real).arg(mx.Real)
                          : QStringLiteral("%1 .. %2").arg(mn.Integer).arg(mx.Integer);
        } else {
            type = tr("Glob");
        }
        m_table->setItem(r, 1, new QTableWidgetItem(type));
        m_table->setItem(r, 2, new QTableWidgetItem(QString::fromUtf8(OGRFieldDefn::GetFieldTypeName(d->GetFieldType()))));
        m_table->setItem(r, 3, new QTableWidgetItem(values));
    }
}

void DomainsDialog::newCoded()
{
    QDialog d(this);
    d.setWindowTitle(tr("New Coded Value Domain"));
    d.resize(460, 400);
    auto *v = new QVBoxLayout(&d);
    auto *f = new QFormLayout;
    auto *name = new QLineEdit(&d);
    auto *desc = new QLineEdit(&d);
    auto *type = new QComboBox(&d);
    type->addItems({"Short", "Integer", "String", "Double"});
    type->setCurrentText("Integer");
    f->addRow(tr("Name"), name);
    f->addRow(tr("Description"), desc);
    f->addRow(tr("Field type"), type);
    v->addLayout(f);
    auto *codes = new QTableWidget(0, 2, &d);
    codes->setHorizontalHeaderLabels({tr("Code"), tr("Description")});
    codes->horizontalHeader()->setStretchLastSection(true);
    v->addWidget(codes, 1);
    auto *add = new QPushButton(tr("Add Code"), &d);
    v->addWidget(add);
    connect(add, &QPushButton::clicked, &d, [codes] {
        const int r = codes->rowCount();
        codes->insertRow(r);
        codes->setItem(r, 0, new QTableWidgetItem(QString::number(r + 1)));
        codes->setItem(r, 1, new QTableWidgetItem);
    });
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return;
    QVector<QPair<QString, QString>> list;
    for (int r = 0; r < codes->rowCount(); ++r)
        if (!codes->item(r, 0)->text().trimmed().isEmpty())
            list.append({codes->item(r, 0)->text().trimmed(), codes->item(r, 1)->text().trimmed()});
    QString t = type->currentText() == QLatin1String("Double") ? QStringLiteral("Real") : type->currentText();
    if (const QString e = gdb::createCodedDomain(m_gdb, name->text().trimmed(), desc->text().trimmed(), t, list); !e.isEmpty())
        QMessageBox::warning(this, windowTitle(), e);
    load();
}

void DomainsDialog::newRange()
{
    QDialog d(this);
    d.setWindowTitle(tr("New Range Domain"));
    auto *f = new QFormLayout(&d);
    auto *name = new QLineEdit(&d);
    auto *desc = new QLineEdit(&d);
    auto *type = new QComboBox(&d);
    type->addItems({"Double", "Integer", "Short"});
    auto *mn = new QDoubleSpinBox(&d);
    auto *mx = new QDoubleSpinBox(&d);
    for (QDoubleSpinBox *s : {mn, mx}) {
        s->setRange(-1e12, 1e12);
        s->setDecimals(4);
    }
    mx->setValue(100);
    f->addRow(tr("Name"), name);
    f->addRow(tr("Description"), desc);
    f->addRow(tr("Field type"), type);
    f->addRow(tr("Minimum"), mn);
    f->addRow(tr("Maximum"), mx);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    f->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return;
    QString t = type->currentText() == QLatin1String("Double") ? QStringLiteral("Real") : type->currentText();
    if (const QString e = gdb::createRangeDomain(m_gdb, name->text().trimmed(), desc->text().trimmed(), t, mn->value(), mx->value());
        !e.isEmpty())
        QMessageBox::warning(this, windowTitle(), e);
    load();
}

void DomainsDialog::remove()
{
    const int r = m_table->currentRow();
    if (r < 0)
        return;
    const QString n = m_table->item(r, 0)->text();
    if (QMessageBox::warning(this, windowTitle(), tr("Delete domain %1? Fields using it keep their values but lose the "
                                                      "list of valid values.").arg(n),
                             QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (const QString e = gdb::deleteDomain(m_gdb, n); !e.isEmpty())
        QMessageBox::warning(this, windowTitle(), e);
    load();
}

} // namespace cartova
