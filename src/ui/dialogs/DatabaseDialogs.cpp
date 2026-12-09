#include "ui/dialogs/DatabaseDialogs.h"

#include "db/Credentials.h"
#include "db/Enterprise.h"
#include "data/GdalEnv.h"

#include <QRegularExpression>
#include <gdal_priv.h>
#include <gdal_utils.h>
#include <ogrsf_frmts.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSet>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QApplication>
#include <QTabWidget>
#include <QToolButton>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

namespace cartova {

namespace dbconnections {

QList<PgConnectionInfo> load()
{
    QList<PgConnectionInfo> out;
    QSettings s;
    const int n = s.beginReadArray("db/connections");
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        PgConnectionInfo c;
        c.name = s.value("name").toString();
        c.host = s.value("host").toString();
        c.port = s.value("port", 5432).toInt();
        c.database = s.value("database").toString();
        c.user = s.value("user").toString();
        c.sslMode = s.value("ssl", "prefer").toString();
        out << c;
    }
    s.endArray();
    return out;
}

void save(const QList<PgConnectionInfo> &list)
{
    QSettings s;
    s.beginWriteArray("db/connections", list.size());
    for (int i = 0; i < list.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue("name", list[i].name);
        s.setValue("host", list[i].host);
        s.setValue("port", list[i].port);
        s.setValue("database", list[i].database);
        s.setValue("user", list[i].user);
        s.setValue("ssl", list[i].sslMode);
    }
    s.endArray();
}

std::unique_ptr<PgConnection> connect(const PgConnectionInfo &info, QString *error)
{
    QString user, password;
    credentials::load(info.name, &user, &password);
    auto c = PgConnection::open(info, password, error);
    if (c)
        gdal::registerPassword(sourcePrefix(info), password); // memory only; added when GDAL opens a layer
    return c;
}

QString sourcePrefix(const PgConnectionInfo &info)
{
    return QStringLiteral("PG:host=%1 port=%2 dbname=%3 user=%4 sslmode=%5")
        .arg(info.host)
        .arg(info.port)
        .arg(info.database, info.user, info.sslMode);
}

QString gdalSource(const PgConnectionInfo &info, const QString &schema, const QString &table)
{
    // No password here: the source string is stored in project files (see gdal::openName).
    return sourcePrefix(info) + QStringLiteral(" tables=%1.%2").arg(schema, table);
}

QStringList importDataset(const PgConnectionInfo &info, const QString &dataset, bool *ok)
{
    QStringList log;
    *ok = false;
    if (enterprise::isReadOnlyDatabase(info.database)) {
        log << QObject::tr("%1 is read-only in GEOX; nothing was imported.").arg(info.database);
        return log;
    }
    QString err;
    auto db = connect(info, &err); // also provides the password to GDAL (PGPASSWORD)
    if (!db) {
        log << QObject::tr("Cannot connect: %1").arg(err);
        return log;
    }
    const QString path = gdal::normalizeDatasetPath(dataset);
    GDALDatasetUniquePtr src(GDALDataset::Open(path.toUtf8().constData(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!src) {
        log << QObject::tr("Cannot read %1: %2").arg(path, gdal::lastErrorMessage());
        return log;
    }
    QStringList layers;
    for (OGRLayer *l : src->GetLayers())
        layers << QString::fromUtf8(l->GetName());
    const QByteArray dst = gdal::openName(sourcePrefix(info));
    int imported = 0;
    for (const QString &name : layers) {
        // Table names: lower case, letters/digits/underscore (what PostgreSQL and the trigger expect).
        QString table = name.toLower();
        table.replace(QRegularExpression(QStringLiteral("[^a-z0-9_]")), QStringLiteral("_"));
        if (table.isEmpty() || table.at(0).isDigit())
            table.prepend(QLatin1Char('t'));
        table = table.left(60);
        if (!db->scalar(QStringLiteral("SELECT 1 FROM pg_tables WHERE schemaname = 'data' AND tablename = $1"), {table}).isEmpty()) {
            log << QObject::tr("%1: skipped, data.%2 already exists").arg(name, table);
            continue;
        }
        QList<QByteArray> args{"-f", "PostgreSQL", "-nln", "data." + table.toUtf8(), "-lco", "GEOMETRY_NAME=geom",
                               "-lco", "FID=gid", "-lco", "SPATIAL_INDEX=GIST", "-lco", "LAUNDER=YES",
                               "-nlt", "PROMOTE_TO_MULTI", "-gt", "65536", name.toUtf8()};
        std::vector<char *> argv;
        for (QByteArray &a : args)
            argv.push_back(a.data());
        argv.push_back(nullptr);
        GDALVectorTranslateOptions *opts = GDALVectorTranslateOptionsNew(argv.data(), nullptr);
        GDALDatasetH srcH = GDALDataset::ToHandle(src.get());
        int usage = 0;
        CPLErrorReset();
        GDALDatasetH out = GDALVectorTranslate(dst.constData(), nullptr, 1, &srcH, opts, &usage);
        GDALVectorTranslateOptionsFree(opts);
        if (!out) {
            log << QObject::tr("%1: FAILED %2").arg(name, gdal::lastErrorMessage());
            continue;
        }
        GDALClose(out);
        const QString count = db->scalar(QStringLiteral("SELECT count(*) FROM data.%1").arg(table));
        const QString e = enterprise::enableEditing(*db, QStringLiteral("data"), table);
        log << (e.isEmpty() ? QObject::tr("%1 → data.%2 (%3 features), multi-user editing enabled").arg(name, table, count)
                            : QObject::tr("%1 → data.%2 (%3 features); %4").arg(name, table, count, e));
        ++imported;
    }
    log << QObject::tr("Imported %1 of %2 layer(s).").arg(imported).arg(layers.size());
    *ok = imported > 0;
    return log;
}

} // namespace dbconnections

DatabaseConnectionDialog::DatabaseConnectionDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Database Connection"));
    resize(520, 0);
    auto *outer = new QVBoxLayout(this);
    auto *tabs = new QTabWidget(this);
    outer->addWidget(tabs);

    // --- Connection Properties ------------------------------------------------
    auto *page = new QWidget(tabs);
    auto *v = new QVBoxLayout(page);
    v->setSpacing(4);
    auto label = [page](const QString &t) { return new QLabel(t, page); };
    m_platform = new QComboBox(page);
    m_platform->addItem(QStringLiteral("PostgreSQL"));
    m_host = new QLineEdit(page);
    m_host->setPlaceholderText(tr("Server name or IP address, e.g. 192.168.1.20"));
    m_auth = new QComboBox(page);
    m_auth->addItems({tr("Database authentication"), tr("Operating system authentication")});
    m_user = new QLineEdit(page);
    m_password = new QLineEdit(page);
    m_password->setEchoMode(QLineEdit::Password);
    m_remember = new QCheckBox(tr("Save User/Password"), page);
    m_remember->setChecked(true);
    m_remember->setToolTip(tr("Stored in Windows Credential Manager, never in project or connection files"));
    m_db = new QComboBox(page);
    m_db->setEditable(true);
    m_name = new QLineEdit(page);
    v->addWidget(label(tr("Database Platform:")));
    v->addWidget(m_platform);
    v->addWidget(label(tr("Instance:")));
    v->addWidget(m_host);
    v->addWidget(label(tr("Authentication Type:")));
    v->addWidget(m_auth);
    auto *userBox = new QWidget(page);
    auto *uv = new QVBoxLayout(userBox);
    uv->setContentsMargins(16, 0, 0, 0);
    uv->setSpacing(4);
    uv->addWidget(new QLabel(tr("User Name:"), userBox));
    uv->addWidget(m_user);
    uv->addWidget(new QLabel(tr("Password:"), userBox));
    uv->addWidget(m_password);
    uv->addWidget(m_remember);
    v->addWidget(userBox);
    v->addWidget(label(tr("Database:")));
    v->addWidget(m_db);
    v->addWidget(label(tr("Connection File Name:")));
    v->addWidget(m_name);

    auto *moreBtn = new QToolButton(page);
    moreBtn->setText(tr("Additional Properties"));
    moreBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    moreBtn->setArrowType(Qt::RightArrow);
    moreBtn->setAutoRaise(true);
    moreBtn->setCheckable(true);
    v->addWidget(moreBtn);
    m_more = new QWidget(page);
    auto *mf = new QFormLayout(m_more);
    mf->setContentsMargins(16, 0, 0, 0);
    m_port = new QSpinBox(m_more);
    m_port->setRange(1, 65535);
    m_port->setValue(5432);
    m_ssl = new QComboBox(m_more);
    m_ssl->addItems({"prefer", "require", "verify-full", "disable"});
    mf->addRow(tr("Port"), m_port);
    mf->addRow(tr("SSL mode"), m_ssl);
    m_more->setVisible(false);
    v->addWidget(m_more);
    v->addStretch(1);
    tabs->addTab(page, tr("Connection Properties"));

    // --- Geodatabase Connection Properties --------------------------------------
    auto *gdbPage = new QWidget(tabs);
    auto *gv = new QVBoxLayout(gdbPage);
    m_gdbInfo = new QLabel(tr("Validate the connection to see the geodatabase properties."), gdbPage);
    m_gdbInfo->setWordWrap(true);
    m_gdbInfo->setTextFormat(Qt::RichText);
    m_gdbInfo->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    gv->addWidget(m_gdbInfo, 1);
    tabs->addTab(gdbPage, tr("Geodatabase Connection Properties"));

    // --- Buttons: Validate ... OK Cancel ----------------------------------------
    auto *row = new QHBoxLayout;
    auto *validateBtn = new QPushButton(tr("Validate"), this);
    m_ok = new QPushButton(tr("OK"), this);
    auto *cancel = new QPushButton(tr("Cancel"), this);
    m_ok->setEnabled(false);
    m_ok->setDefault(true);
    row->addWidget(validateBtn);
    row->addStretch(1);
    row->addWidget(m_ok);
    row->addWidget(cancel);
    outer->addLayout(row);

    connect(moreBtn, &QToolButton::toggled, this, [this, moreBtn](bool on) {
        moreBtn->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_more->setVisible(on);
    });
    connect(m_auth, &QComboBox::currentIndexChanged, this, [this](int i) {
        // OS authentication (SSPI): the Windows login is used, no password is entered or stored.
        m_password->setEnabled(i == 0);
        m_remember->setEnabled(i == 0);
        m_user->setEnabled(i == 0);
        if (i == 1)
            m_user->setText(qEnvironmentVariable("USERNAME"));
        invalidate();
    });
    for (QLineEdit *e : {m_host, m_user, m_password})
        connect(e, &QLineEdit::textEdited, this, &DatabaseConnectionDialog::invalidate);
    connect(m_password, &QLineEdit::editingFinished, this, &DatabaseConnectionDialog::loadDatabases);
    connect(m_host, &QLineEdit::editingFinished, this, &DatabaseConnectionDialog::loadDatabases);
    connect(m_db, &QComboBox::currentTextChanged, this, &DatabaseConnectionDialog::invalidate);
    connect(m_port, &QSpinBox::valueChanged, this, &DatabaseConnectionDialog::invalidate);
    connect(m_ssl, &QComboBox::currentIndexChanged, this, &DatabaseConnectionDialog::invalidate);
    connect(m_name, &QLineEdit::textEdited, this, [this] { m_nameEdited = true; });
    connect(validateBtn, &QPushButton::clicked, this, &DatabaseConnectionDialog::validate);
    connect(m_ok, &QPushButton::clicked, this, [this] {
        if (saveConnection())
            accept();
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    updateName();
}

QString DatabaseConnectionDialog::password() const { return m_auth->currentIndex() == 0 ? m_password->text() : QString(); }

PgConnectionInfo DatabaseConnectionDialog::info() const
{
    PgConnectionInfo c;
    c.name = m_name->text().trimmed();
    c.host = m_host->text().trimmed();
    c.port = m_port->value();
    c.database = m_db->currentText().trimmed();
    c.user = m_user->text().trimmed();
    c.sslMode = m_ssl->currentText();
    return c;
}

void DatabaseConnectionDialog::invalidate()
{
    m_ok->setEnabled(false);
    updateName();
}

void DatabaseConnectionDialog::updateName()
{
    // Pro: PostgreSQL-<instance>-<database>(<user>)
    if (!m_nameEdited && m_host->text().trimmed().isEmpty())
        m_name->clear();
    else if (!m_nameEdited)
        m_name->setText(QStringLiteral("PostgreSQL-%1-%2(%3)")
                            .arg(m_host->text().trimmed(), m_db->currentText().trimmed(), m_user->text().trimmed()));
}

// Pro fills the Database list once the instance and credentials are entered.
void DatabaseConnectionDialog::loadDatabases()
{
    if (m_host->text().trimmed().isEmpty() || m_user->text().trimmed().isEmpty())
        return;
    PgConnectionInfo probe = info();
    QString err;
    std::unique_ptr<PgConnection> c;
    for (const QString &db : {QStringLiteral("postgres"), probe.database}) {
        if (db.isEmpty())
            continue;
        probe.database = db;
        if ((c = PgConnection::open(probe, password(), &err)))
            break;
    }
    if (!c)
        return;
    const QString current = m_db->currentText();
    const QSignalBlocker block(m_db);
    m_db->clear();
    for (const QVariantList &r : c->query(QStringLiteral(
             "SELECT datname FROM pg_database WHERE datallowconn AND NOT datistemplate "
             "AND has_database_privilege(datname, 'CONNECT') ORDER BY 1")))
        m_db->addItem(r.value(0).toString());
    m_db->setCurrentText(current.isEmpty() && m_db->count() ? m_db->itemText(0) : current);
    updateName();
}

void DatabaseConnectionDialog::validate()
{
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto c = PgConnection::open(info(), password(), &err);
    QApplication::restoreOverrideCursor();
    if (!c) {
        m_ok->setEnabled(false);
        QMessageBox::warning(this, tr("Validate"), tr("Could not connect.\n\n%1").arg(err));
        return;
    }
    const QString gis = c->postgisVersion();
    const QString kind = enterprise::geodatabaseKind(*c);
    QString text = tr("<b>Server:</b> PostgreSQL %1<br><b>PostGIS:</b> %2<br>")
                       .arg(c->serverVersion().toHtmlEscaped(), gis.isEmpty() ? tr("not installed in this database") : gis);
    if (kind == QLatin1String("esri")) {
        text += tr("<b>Geodatabase:</b> Esri enterprise geodatabase (release %1)<br>"
                   "<b>Version:</b> sde.DEFAULT (Transactional)<br><br>"
                   "GEOX shows its feature datasets and feature classes and draws them on the map. "
                   "Editing Esri geodatabase tables from outside ArcGIS is not done, to protect versioning, "
                   "archiving and ObjectIDs: import the data into a GEOX Enterprise database to edit it with several users.")
                    .arg(c->scalar(QStringLiteral("SELECT major || '.' || minor || '.' || bugfix FROM sde.sde_version")).toHtmlEscaped());
    } else if (kind == QLatin1String("cartova")) {
        text += tr("<b>Geodatabase:</b> GEOX Enterprise<br><b>Multi-user editing:</b> yes (edit tracking, conflict "
                   "detection, live updates, audit history)");
    } else {
        text += tr("<b>Geodatabase:</b> none (plain PostgreSQL%1)").arg(gis.isEmpty() ? QString() : QStringLiteral(" / PostGIS"));
    }
    m_gdbInfo->setText(text);
    m_ok->setEnabled(true);
    m_ok->setFocus();
}

bool DatabaseConnectionDialog::saveConnection()
{
    const PgConnectionInfo c = info();
    if (c.name.isEmpty() || c.user.isEmpty() || c.host.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Enter the instance, user name and connection file name."));
        return false;
    }
    if (m_auth->currentIndex() == 0 && m_remember->isChecked())
        credentials::save(c.name, c.user, m_password->text());
    else
        credentials::remove(c.name);
    QList<PgConnectionInfo> list = dbconnections::load();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const PgConnectionInfo &x) { return x.name == c.name; }), list.end());
    list << c;
    dbconnections::save(list);
    if (!m_remember->isChecked() && m_auth->currentIndex() == 0)
        gdal::registerPassword(dbconnections::sourcePrefix(c), m_password->text()); // this session only
    return true;
}

DatabaseBrowserDialog::DatabaseBrowserDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Add Database Data"));
    resize(640, 480);
    auto *v = new QVBoxLayout(this);
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("Connection"), this));
    m_conn = new QComboBox(this);
    row->addWidget(m_conn, 1);
    auto *newBtn = new QPushButton(tr("New Connection…"), this);
    auto *setupBtn = new QPushButton(tr("Create Enterprise…"), this);
    row->addWidget(newBtn);
    row->addWidget(setupBtn);
    v->addLayout(row);
    m_tables = new QTreeWidget(this);
    m_tables->setHeaderLabels({tr("Table"), tr("Geometry"), tr("SRID"), tr("Multi-user editing")});
    m_tables->setRootIsDecorated(false);
    m_tables->setColumnWidth(0, 260);
    v->addWidget(m_tables, 1);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    v->addWidget(m_status);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Add to Map"));
    auto *refreshBtn = bb->addButton(tr("Refresh"), QDialogButtonBox::ActionRole);
    auto *enableBtn = bb->addButton(tr("Enable Editing"), QDialogButtonBox::ActionRole);
    enableBtn->setToolTip(tr("Add revision / editor-tracking columns and the audit + live-update trigger (administrators)"));
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(refreshBtn, &QPushButton::clicked, this, &DatabaseBrowserDialog::refreshTables);
    connect(enableBtn, &QPushButton::clicked, this, &DatabaseBrowserDialog::enableEditing);
    connect(m_conn, &QComboBox::currentIndexChanged, this, &DatabaseBrowserDialog::refreshTables);
    connect(newBtn, &QPushButton::clicked, this, [this] {
        DatabaseConnectionDialog d(this);
        if (d.exec() == QDialog::Accepted) {
            reloadConnections();
            m_conn->setCurrentText(d.info().name);
        }
    });
    connect(setupBtn, &QPushButton::clicked, this, [this] {
        EnterpriseSetupDialog d(this);
        d.exec();
        reloadConnections();
    });
    reloadConnections();
}

void DatabaseBrowserDialog::reloadConnections()
{
    const QString current = m_conn->currentText();
    const QSignalBlocker block(m_conn);
    m_conn->clear();
    for (const PgConnectionInfo &c : dbconnections::load())
        m_conn->addItem(QStringLiteral("%1   (%2@%3/%4)").arg(c.name, c.user, c.host, c.database), c.name);
    const int i = m_conn->findData(current);
    m_conn->setCurrentIndex(i >= 0 ? i : m_conn->count() - 1);
    refreshTables();
}

static PgConnectionInfo connectionNamed(const QString &name)
{
    for (const PgConnectionInfo &c : dbconnections::load())
        if (c.name == name)
            return c;
    return {};
}

void DatabaseBrowserDialog::refreshTables()
{
    m_tables->clear();
    if (m_conn->count() == 0) {
        m_status->setText(tr("No database connections yet. Use New Connection, or Create Enterprise to set up a server."));
        return;
    }
    QString err;
    const PgConnectionInfo info = connectionNamed(m_conn->currentData().toString());
    auto c = dbconnections::connect(info, &err);
    if (!c) {
        m_status->setText(tr("Cannot connect: %1").arg(err));
        return;
    }
    const auto tracked = c->query(QStringLiteral(
        "SELECT n.nspname || '.' || t.relname FROM pg_trigger g JOIN pg_class t ON t.oid = g.tgrelid "
        "JOIN pg_namespace n ON n.oid = t.relnamespace WHERE g.tgname = 'cartova_track'"));
    QSet<QString> editable;
    for (const QVariantList &r : tracked)
        editable << r.value(0).toString();
    const QList<PgTableInfo> tables = c->spatialTables();
    for (const PgTableInfo &t : tables) {
        const QString full = t.schema + QLatin1Char('.') + t.table;
        auto *it = new QTreeWidgetItem(m_tables, {full, t.geometryType, QString::number(t.srid),
                                                  editable.contains(full) ? tr("Yes") : tr("No")});
        it->setCheckState(0, Qt::Unchecked);
        it->setData(0, Qt::UserRole, t.schema);
        it->setData(0, Qt::UserRole + 1, t.table);
    }
    m_status->setText(tr("PostgreSQL %1 · PostGIS %2 · %3 spatial table(s)")
                          .arg(c->serverVersion(), c->postgisVersion().isEmpty() ? tr("not enabled") : c->postgisVersion())
                          .arg(tables.size()));
}

QString DatabaseBrowserDialog::connectionName() const { return m_conn->currentData().toString(); }

QStringList DatabaseBrowserDialog::selectedSources() const
{
    QStringList out;
    const PgConnectionInfo info = connectionNamed(m_conn->currentData().toString());
    for (int i = 0; i < m_tables->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *it = m_tables->topLevelItem(i);
        if (it->checkState(0) == Qt::Checked)
            out << dbconnections::gdalSource(info, it->data(0, Qt::UserRole).toString(),
                                             it->data(0, Qt::UserRole + 1).toString());
    }
    return out;
}

void DatabaseBrowserDialog::enableEditing()
{
    QString err;
    auto c = dbconnections::connect(connectionNamed(m_conn->currentData().toString()), &err);
    if (!c) {
        QMessageBox::warning(this, windowTitle(), err);
        return;
    }
    QStringList msgs;
    for (int i = 0; i < m_tables->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *it = m_tables->topLevelItem(i);
        if (it->checkState(0) != Qt::Checked)
            continue;
        const QString e = enterprise::enableEditing(*c, it->data(0, Qt::UserRole).toString(),
                                                    it->data(0, Qt::UserRole + 1).toString());
        msgs << (e.isEmpty() ? tr("%1: editing enabled").arg(it->text(0)) : e);
    }
    if (msgs.isEmpty())
        msgs << tr("Check the tables to enable first.");
    QMessageBox::information(this, tr("Enable Editing"), msgs.join('\n'));
    refreshTables();
}

EnterpriseSetupDialog::EnterpriseSetupDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Create GEOX Enterprise"));
    resize(560, 460);
    auto *v = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Creates the shared database used for multi-user editing: PostGIS, roles "
                                "(Admin / Editor / Viewer), edit tracking, audit history and live update notifications. "
                                "Enter a PostgreSQL administrator login (for example postgres). The password is used once and "
                                "is not stored."),
                             this);
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto *f = new QFormLayout;
    m_host = new QLineEdit(QStringLiteral("localhost"), this);
    m_port = new QSpinBox(this);
    m_port->setRange(1, 65535);
    m_port->setValue(5432);
    m_adminUser = new QLineEdit(QStringLiteral("postgres"), this);
    m_adminPassword = new QLineEdit(this);
    m_adminPassword->setEchoMode(QLineEdit::Password);
    m_db = new QLineEdit(QStringLiteral("cartova"), this);
    f->addRow(tr("Server (host)"), m_host);
    f->addRow(tr("Port"), m_port);
    f->addRow(tr("Administrator user"), m_adminUser);
    f->addRow(tr("Administrator password"), m_adminPassword);
    f->addRow(tr("Database name"), m_db);
    v->addLayout(f);
    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    v->addWidget(m_log, 1);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto *runBtn = bb->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    v->addWidget(bb);
    connect(runBtn, &QPushButton::clicked, this, &EnterpriseSetupDialog::run);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

void EnterpriseSetupDialog::run()
{
    PgConnectionInfo admin;
    admin.host = m_host->text().trimmed();
    admin.port = m_port->value();
    admin.user = m_adminUser->text().trimmed();
    admin.database = QStringLiteral("postgres");
    // A personal working login for this PC, with a generated password kept in Credential Manager.
    QString testPassword;
    const QString chars = QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789");
    for (int i = 0; i < 24; ++i)
        testPassword += chars.at(QRandomGenerator::system()->bounded(chars.size()));
    const QString login = QStringLiteral("cartova_test");
    const enterprise::SetupResult r =
        enterprise::create(admin, m_adminPassword->text(), m_db->text().trimmed(), login, testPassword);
    m_adminPassword->clear();
    m_log->setPlainText(r.log.join('\n'));
    if (!r.ok)
        return;
    PgConnectionInfo c;
    c.name = QStringLiteral("GEOX Enterprise (%1)").arg(admin.host);
    c.host = admin.host;
    c.port = admin.port;
    c.database = m_db->text().trimmed();
    c.user = login;
    credentials::save(c.name, login, testPassword);
    QList<PgConnectionInfo> list = dbconnections::load();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const PgConnectionInfo &x) { return x.name == c.name; }), list.end());
    list << c;
    dbconnections::save(list);
    m_log->appendPlainText(tr("\nSaved connection \"%1\" (user %2). Done.").arg(c.name, login));
}

} // namespace cartova
