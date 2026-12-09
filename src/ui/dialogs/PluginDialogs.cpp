#include "ui/dialogs/PluginDialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace cartova {

PluginManagerDialog::PluginManagerDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Plugin Manager"));
    resize(820, 460);
    auto *v = new QVBoxLayout(this);
    auto *warn = new QLabel(tr("Plugins run programs with your Windows rights. Install and enable only plugins you trust. "
                               "A new plugin is installed disabled."),
                            this);
    warn->setWordWrap(true);
    v->addWidget(warn);
    m_table = new QTableWidget(0, 5, this);
    m_table->setHorizontalHeaderLabels({tr("Enabled"), tr("Name"), tr("Version"), tr("Author"), tr("Status")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    v->addWidget(m_table, 1);
    m_details = new QLabel(this);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(m_details);
    auto *py = new QHBoxLayout;
    m_python = new QLabel(this);
    auto *pyBtn = new QPushButton(tr("Python..."), this);
    py->addWidget(m_python, 1);
    py->addWidget(pyBtn);
    v->addLayout(py);
    auto *row = new QHBoxLayout;
    auto *install = new QPushButton(tr("Install from ZIP..."), this);
    auto *remove = new QPushButton(tr("Uninstall..."), this);
    auto *folder = new QPushButton(tr("Open Plugins Folder"), this);
    auto *close = new QPushButton(tr("Close"), this);
    row->addWidget(install);
    row->addWidget(remove);
    row->addWidget(folder);
    row->addStretch();
    row->addWidget(close);
    v->addLayout(row);
    connect(install, &QPushButton::clicked, this, &PluginManagerDialog::installZip);
    connect(remove, &QPushButton::clicked, this, &PluginManagerDialog::uninstallSelected);
    connect(pyBtn, &QPushButton::clicked, this, &PluginManagerDialog::choosePython);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(folder, &QPushButton::clicked, this, [] {
        QDir().mkpath(PluginManager::root());
        QDesktopServices::openUrl(QUrl::fromLocalFile(PluginManager::root()));
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        const QString id = selectedId();
        for (const PluginInfo &p : m_plugins)
            if (p.id == id)
                m_details->setText(QStringLiteral("<b>%1</b> %2<br>%3<br>%4%5")
                                       .arg(p.name.toHtmlEscaped(), p.version.toHtmlEscaped(), p.description.toHtmlEscaped(),
                                            QDir::toNativeSeparators(p.folder).toHtmlEscaped(),
                                            p.homepage.isEmpty() ? QString() : QStringLiteral("<br>") + p.homepage.toHtmlEscaped()));
    });
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
        if (m_filling || it->column() != 0)
            return;
        const QString id = it->data(Qt::UserRole).toString();
        const bool on = it->checkState() == Qt::Checked;
        if (on && QMessageBox::question(this, tr("Enable Plugin"),
                                        tr("Enable %1?\n\nIts commands can run programs on this computer with your rights.")
                                            .arg(m_table->item(it->row(), 1)->text()),
                                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) {
            m_filling = true;
            it->setCheckState(Qt::Unchecked);
            m_filling = false;
            return;
        }
        PluginManager::setEnabled(id, on);
        Q_EMIT enabledChanged(id, on);
    });
    reload();
}

void PluginManagerDialog::reload()
{
    m_filling = true;
    m_plugins = m_manager.scan();
    m_table->setRowCount(0);
    for (const PluginInfo &p : m_plugins) {
        const int r = m_table->rowCount();
        m_table->insertRow(r);
        auto *en = new QTableWidgetItem;
        en->setFlags(p.error.isEmpty() ? Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable : Qt::ItemIsSelectable);
        en->setCheckState(p.enabled && p.error.isEmpty() ? Qt::Checked : Qt::Unchecked);
        en->setData(Qt::UserRole, p.id);
        m_table->setItem(r, 0, en);
        m_table->setItem(r, 1, new QTableWidgetItem(p.name));
        m_table->setItem(r, 2, new QTableWidgetItem(p.version));
        m_table->setItem(r, 3, new QTableWidgetItem(p.author));
        m_table->setItem(r, 4, new QTableWidgetItem(p.error.isEmpty() ? tr("OK (%n command(s))", nullptr, int(p.commands.size()))
                                                                       : p.error));
    }
    m_table->resizeColumnsToContents();
    m_python->setText(tr("Python for plugin commands: %1").arg(PluginManager::python()));
    m_filling = false;
}

QString PluginManagerDialog::selectedId() const
{
    const QList<QTableWidgetItem *> sel = m_table->selectedItems();
    return sel.isEmpty() ? QString() : m_table->item(sel.first()->row(), 0)->data(Qt::UserRole).toString();
}

void PluginManagerDialog::installZip()
{
    const QString zip = QFileDialog::getOpenFileName(this, tr("Install Plugin"), {}, tr("Plugin (*.zip)"));
    if (zip.isEmpty())
        return;
    QString id;
    QString err = PluginManager::installZip(zip, false, &id);
    if (err.contains(tr("already installed")) || err.contains(QLatin1String("already installed"))) {
        if (QMessageBox::question(this, tr("Install Plugin"),
                                  tr("%1\n\nReplace it? The installed copy is moved to the _removed folder first (nothing is "
                                     "deleted), and the new one starts disabled.")
                                      .arg(err),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        err = PluginManager::installZip(zip, true, &id);
    }
    if (!err.isEmpty()) {
        QMessageBox::warning(this, tr("Install Plugin"), err);
        return;
    }
    reload();
    QMessageBox::information(this, tr("Install Plugin"), tr("%1 is installed. Tick Enabled to use it.").arg(id));
}

void PluginManagerDialog::uninstallSelected()
{
    const QString id = selectedId();
    if (id.isEmpty())
        return;
    if (QMessageBox::question(this, tr("Uninstall Plugin"),
                              tr("Uninstall %1?\n\nIts folder is moved to %2 (nothing is deleted). Its buttons go away when "
                                 "GEOX restarts.")
                                  .arg(id, QDir::toNativeSeparators(PluginManager::root() + QStringLiteral("/_removed"))),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QString moved;
    if (const QString err = PluginManager::uninstall(id, &moved); !err.isEmpty())
        QMessageBox::warning(this, tr("Uninstall Plugin"), err);
    else
        Q_EMIT enabledChanged(id, false);
    reload();
}

void PluginManagerDialog::choosePython()
{
    const QString exe = QFileDialog::getOpenFileName(this, tr("Python Program"), {}, tr("Programs (*.exe)"));
    if (exe.isEmpty())
        return;
    PluginManager::setPython(QDir::toNativeSeparators(exe));
    reload();
}

bool askPluginParams(QWidget *parent, const PluginInfo &plugin, const PluginCommand &cmd,
                     const QList<QPair<QString, QString>> &layers, QHash<QString, QString> *vars)
{
    if (cmd.params.isEmpty())
        return true;
    QDialog d(parent);
    d.setWindowTitle(cmd.label);
    auto *form = new QFormLayout(&d);
    if (!cmd.tooltip.isEmpty()) {
        auto *t = new QLabel(cmd.tooltip, &d);
        t->setWordWrap(true);
        form->addRow(t);
    }
    QList<std::function<QString()>> readers;
    for (const PluginParam &p : cmd.params) {
        if (p.type == QLatin1String("bool")) {
            auto *c = new QCheckBox(&d);
            c->setChecked(p.defaultValue == QLatin1String("true") || p.defaultValue == QLatin1String("1"));
            form->addRow(p.label, c);
            readers << [c] { return c->isChecked() ? QStringLiteral("true") : QStringLiteral("false"); };
        } else if (p.type == QLatin1String("int")) {
            auto *s = new QSpinBox(&d);
            s->setRange(-1000000000, 1000000000);
            s->setValue(p.defaultValue.toInt());
            form->addRow(p.label, s);
            readers << [s] { return QString::number(s->value()); };
        } else if (p.type == QLatin1String("double")) {
            auto *s = new QDoubleSpinBox(&d);
            s->setRange(-1e12, 1e12);
            s->setDecimals(6);
            s->setValue(p.defaultValue.toDouble());
            form->addRow(p.label, s);
            readers << [s] { return QString::number(s->value(), 'g', 15); };
        } else if (p.type == QLatin1String("choice") || p.type == QLatin1String("layer")) {
            auto *c = new QComboBox(&d);
            if (p.type == QLatin1String("choice"))
                c->addItems(p.choices);
            else
                for (const auto &[name, key] : layers)
                    c->addItem(name, key);
            if (const int i = c->findText(p.defaultValue); i >= 0)
                c->setCurrentIndex(i);
            form->addRow(p.label, c);
            const bool isLayer = p.type == QLatin1String("layer");
            readers << [c, isLayer] { return isLayer ? c->currentData().toString() : c->currentText(); };
        } else {
            auto *e = new QLineEdit(PluginManager::expand(p.defaultValue, *vars), &d);
            const bool file = p.type.startsWith(QLatin1String("file")) || p.type == QLatin1String("folder");
            if (file) {
                auto *row = new QWidget(&d);
                auto *h = new QHBoxLayout(row);
                h->setContentsMargins(0, 0, 0, 0);
                auto *b = new QToolButton(row);
                b->setText(QStringLiteral("..."));
                h->addWidget(e, 1);
                h->addWidget(b);
                const QString type = p.type, filter = p.filter;
                QObject::connect(b, &QToolButton::clicked, &d, [&d, e, type, filter] {
                    const QString f = type == QLatin1String("folder")      ? QFileDialog::getExistingDirectory(&d, {}, e->text())
                                      : type == QLatin1String("file_save") ? QFileDialog::getSaveFileName(&d, {}, e->text(), filter)
                                                                           : QFileDialog::getOpenFileName(&d, {}, e->text(), filter);
                    if (!f.isEmpty())
                        e->setText(QDir::toNativeSeparators(f));
                });
                form->addRow(p.label, row);
            } else
                form->addRow(p.label, e);
            readers << [e] { return e->text(); };
        }
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Run"));
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return false;
    for (int i = 0; i < cmd.params.size(); ++i)
        vars->insert(QStringLiteral("param:") + cmd.params[i].name, readers[i]());
    Q_UNUSED(plugin);
    return true;
}

} // namespace cartova
