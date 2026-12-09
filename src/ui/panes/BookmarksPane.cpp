#include "ui/panes/BookmarksPane.h"

#include "core/Crs.h"
#include "ui/EmptyState.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QComboBox>
#include <QRegularExpression>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kIdRole = Qt::UserRole + 1;
QString extentText(const QRectF &e)
{
    return QStringLiteral("%1, %2 — %3, %4").arg(e.left(), 0, 'f', 4).arg(e.top(), 0, 'f', 4).arg(e.right(), 0, 'f', 4).arg(e.bottom(), 0, 'f', 4);
}
QString lastDir()
{
    return QSettings().value(QStringLiteral("bookmarks/lastDir"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
}
} // namespace

BookmarksPane::BookmarksPane(BookmarkStore *store, std::function<MapView3()> currentView,
                             std::function<void(const Bookmark &)> navigate, QWidget *parent)
    : QWidget(parent), m_store(store), m_view(std::move(currentView)), m_navigate(std::move(navigate))
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 6, 8, 6);
    v->setSpacing(6);
    // Toolbar: New, Import, Export, Refresh (Pro's Bookmarks pane commands).
    auto *bar = new QHBoxLayout;
    bar->setSpacing(2);
    auto button = [this, bar](const QString &icon, const QString &tip, auto fn) {
        auto *b = new QToolButton(this);
        b->setIcon(Theme::constructIcon(icon));
        b->setIconSize(QSize(22, 22));
        b->setAutoRaise(true);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, fn);
        bar->addWidget(b);
        m_buttons.append({b, icon});
        return b;
    };
    button(QStringLiteral("c-bookmark-add"), tr("New Bookmark: save the current map view"), [this] { createBookmark(); });
    button(QStringLiteral("c-import"), tr("Import Bookmarks (.geobookmarks)"), [this] { importBookmarks(); });
    button(QStringLiteral("c-export"), tr("Export Bookmarks: share them with other GEOX users"), [this] { exportBookmarks(selectedIds()); });
    button(QStringLiteral("c-refresh"), tr("Refresh"), [this] { refresh(); });
    bar->addStretch(1);
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("PaneHint"));
    bar->addWidget(m_count);
    v->addLayout(bar);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search bookmarks"));
    m_search->setClearButtonEnabled(true);
    v->addWidget(m_search);

    m_body = new QStackedWidget(this);
    m_tree = new QTreeWidget(m_body);
    m_tree->setHeaderHidden(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setIconSize(QSize(20, 20));
    m_body->addWidget(m_tree);
    m_empty = new EmptyState(QStringLiteral("illus-empty-projects.svg"), tr("No bookmarks yet."),
                             tr("Go to a place on the map and save it as a bookmark, or import bookmarks a colleague sent you."), m_body);
    m_empty->setIllustrationWidth(150);
    connect(m_empty->addAction(tr("New Bookmark"), true), &QPushButton::clicked, this, [this] { createBookmark(); });
    connect(m_empty->addAction(tr("Import"), false), &QPushButton::clicked, this, [this] { importBookmarks(); });
    m_body->addWidget(m_empty);
    v->addWidget(m_body, 1);
    auto *hint = new QLabel(tr("Click a bookmark to go there. Right-click for Rename, Update, Delete, Export and Properties."), this);
    hint->setObjectName(QStringLiteral("PaneHint"));
    hint->setWordWrap(true);
    hint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    v->addWidget(hint);

    connect(m_store, &BookmarkStore::changed, this, &BookmarksPane::refresh);
    connect(m_search, &QLineEdit::textChanged, this, &BookmarksPane::refresh);
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it) {
        if (const Bookmark *b = m_store->find(it->data(0, kIdRole).toString()); b && QApplication::keyboardModifiers() == Qt::NoModifier)
            m_navigate(*b);
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
        if (const Bookmark *b = m_store->find(it->data(0, kIdRole).toString()))
            m_navigate(*b);
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &BookmarksPane::showMenu);
    refresh();
}

void BookmarksPane::refreshTheme()
{
    for (const auto &[b, icon] : std::as_const(m_buttons))
        b->setIcon(Theme::constructIcon(icon));
    m_empty->refreshTheme();
    refresh();
}

void BookmarksPane::refresh()
{
    const QStringList keep = selectedIds();
    m_tree->clear();
    const QString filter = m_search->text().trimmed();
    QMap<QString, QTreeWidgetItem *> maps;
    int shown = 0;
    for (const Bookmark &b : m_store->all()) {
        if (!filter.isEmpty() && !b.name.contains(filter, Qt::CaseInsensitive))
            continue;
        QTreeWidgetItem *&mapNode = maps[b.mapName];
        if (!mapNode) {
            mapNode = new QTreeWidgetItem(m_tree, {b.mapName});
            mapNode->setIcon(0, Theme::constructIcon(QStringLiteral("c-basemap")));
            mapNode->setFlags(Qt::ItemIsEnabled);
            QFont f = mapNode->font(0);
            f.setBold(true);
            mapNode->setFont(0, f);
        }
        auto *it = new QTreeWidgetItem(mapNode, {b.name});
        it->setIcon(0, Theme::constructIcon(b.source == QLatin1String("imported") ? QStringLiteral("c-bookmark-imported") : QStringLiteral("c-bookmark")));
        it->setData(0, kIdRole, b.id);
        it->setToolTip(0, tr("%1\nScale 1:%L2 · %3%4")
                              .arg(b.name)
                              .arg(qRound64(b.scale))
                              .arg(crs::displayName(b.crs).left(60),
                                   b.source == QLatin1String("imported") ? tr("\nImported from %1").arg(b.sourceInfo.value("file").toString()) : QString()));
        if (keep.contains(b.id))
            it->setSelected(true);
        ++shown;
    }
    m_tree->expandAll();
    m_count->setText(m_store->all().isEmpty() ? QString() : tr("%n bookmark(s)", nullptr, int(m_store->all().size())));
    m_body->setCurrentWidget(m_store->all().isEmpty() ? static_cast<QWidget *>(m_empty) : m_tree);
    if (!m_store->all().isEmpty() && shown == 0)
        m_count->setText(tr("No match"));
}

QStringList BookmarksPane::selectedIds() const
{
    QStringList ids;
    for (QTreeWidgetItem *it : m_tree->selectedItems())
        if (!it->data(0, kIdRole).toString().isEmpty())
            ids << it->data(0, kIdRole).toString();
    return ids;
}

void BookmarksPane::createBookmark()
{
    const MapView3 v = m_view();
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New Bookmark"), tr("Name:"), QLineEdit::Normal,
                                               m_store->uniqueName(tr("Bookmark %1").arg(m_store->forMap(v.mapName).size() + 1), v.mapName), &ok);
    if (!ok)
        return;
    if (const QString err = m_store->create(name, v.mapName, v.projectName, v.crs, v.extent, v.scale, v.rotation); !err.isEmpty()) {
        QMessageBox::warning(this, tr("New Bookmark"), err);
        return;
    }
    Q_EMIT message(tr("Bookmark \"%1\" saved.").arg(name.trimmed()), true);
}

void BookmarksPane::rename(const QString &id)
{
    const Bookmark *b = m_store->find(id);
    if (!b)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename Bookmark"), tr("Name:"), QLineEdit::Normal, b->name, &ok);
    if (!ok || name.trimmed() == b->name)
        return;
    if (const QString err = m_store->rename(id, name); !err.isEmpty())
        QMessageBox::warning(this, tr("Rename Bookmark"), err);
    else
        Q_EMIT message(tr("Bookmark renamed to \"%1\".").arg(name.trimmed()), true);
}

void BookmarksPane::update(const QString &id)
{
    const Bookmark *b = m_store->find(id);
    if (!b)
        return;
    const QString name = b->name;
    if (QMessageBox::question(this, tr("Update Bookmark"), tr("Replace the view of \"%1\" with the current map view?").arg(name)) != QMessageBox::Yes)
        return;
    const MapView3 v = m_view();
    if (const QString err = m_store->update(id, v.crs, v.extent, v.scale, v.rotation); !err.isEmpty())
        QMessageBox::warning(this, tr("Update Bookmark"), err);
    else
        Q_EMIT message(tr("Bookmark \"%1\" updated to the current view.").arg(name), true);
}

void BookmarksPane::remove(const QStringList &ids)
{
    if (ids.isEmpty())
        return;
    QStringList names;
    for (const QString &id : ids)
        if (const Bookmark *b = m_store->find(id))
            names << b->name;
    if (QMessageBox::question(this, tr("Delete Bookmarks"),
                              tr("Delete %n bookmark(s)?\n%1", nullptr, int(names.size())).arg(names.join(QStringLiteral(", ")))) != QMessageBox::Yes)
        return;
    for (const QString &id : ids)
        m_store->remove(id);
    Q_EMIT message(tr("%n bookmark(s) deleted.", nullptr, int(names.size())), true);
}

void BookmarksPane::properties(const QString &id)
{
    const Bookmark *b = m_store->find(id);
    if (!b)
        return;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Bookmark Properties"));
    dlg.setMinimumWidth(480);
    auto *f = new QFormLayout(&dlg);
    auto row = [&](const QString &label, const QString &value) {
        auto *l = new QLabel(value, &dlg);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setWordWrap(true);
        f->addRow(label, l);
    };
    row(tr("Name"), b->name);
    row(tr("Unique ID"), b->id);
    row(tr("Project"), b->projectName);
    row(tr("Map"), b->mapName);
    row(tr("Coordinate system"), crs::displayName(b->crs).left(120));
    row(tr("Extent"), extentText(b->extent));
    row(tr("Scale"), b->scale > 0 ? QStringLiteral("1:%L1").arg(qRound64(b->scale)) : tr("unknown"));
    row(tr("Rotation"), tr("%1° (GEOX maps are north-up)").arg(b->rotation));
    row(tr("Created"), QLocale().toString(b->created.toLocalTime(), QLocale::ShortFormat));
    row(tr("Last modified"), QLocale().toString(b->modified.toLocalTime(), QLocale::ShortFormat));
    row(tr("Source"), b->source == QLatin1String("imported")
                          ? tr("Imported from %1 (original project \"%2\", map \"%3\")")
                                .arg(b->sourceInfo.value("file").toString(), b->sourceInfo.value("originalProject").toString(),
                                     b->sourceInfo.value("originalMap").toString())
                          : tr("Created locally"));
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    f->addRow(bb);
    dlg.exec();
}

void BookmarksPane::showMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    const QString id = it ? it->data(0, kIdRole).toString() : QString();
    QMenu menu(this);
    if (!id.isEmpty()) {
        if (!it->isSelected()) {
            m_tree->clearSelection();
            it->setSelected(true);
        }
        const QStringList ids = selectedIds();
        menu.addAction(Theme::constructIcon(QStringLiteral("c-goto-xy")), tr("Zoom To"), this, [this, id] {
            if (const Bookmark *b = m_store->find(id))
                m_navigate(*b);
        });
        if (ids.size() == 1) {
            menu.addAction(Theme::constructIcon(QStringLiteral("c-rename")), tr("Rename..."), this, [this, id] { rename(id); });
            menu.addAction(Theme::constructIcon(QStringLiteral("c-refresh")), tr("Update to Current View"), this, [this, id] { update(id); });
        }
        menu.addAction(Theme::constructIcon(QStringLiteral("c-delete")), tr("Delete"), this, [this, ids] { remove(ids); });
        menu.addSeparator();
        menu.addAction(Theme::constructIcon(QStringLiteral("c-export")),
                       ids.size() > 1 ? tr("Export %1 Selected Bookmarks...").arg(ids.size()) : tr("Export Selected Bookmark..."), this,
                       [this, ids] { exportBookmarks(ids); });
        if (ids.size() == 1)
            menu.addAction(Theme::constructIcon(QStringLiteral("c-properties")), tr("Properties"), this, [this, id] { properties(id); });
    } else {
        menu.addAction(Theme::constructIcon(QStringLiteral("c-bookmark-add")), tr("New Bookmark"), this, [this] { createBookmark(); });
        menu.addAction(Theme::constructIcon(QStringLiteral("c-import")), tr("Import Bookmarks..."), this, [this] { importBookmarks(); });
        if (!m_store->all().isEmpty())
            menu.addAction(Theme::constructIcon(QStringLiteral("c-export")), tr("Export All Bookmarks..."), this, [this] { exportBookmarks({}); });
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void BookmarksPane::exportBookmarks(const QStringList &ids)
{
    if (m_store->all().isEmpty()) {
        QMessageBox::information(this, tr("Export Bookmarks"), tr("There are no bookmarks to export yet."));
        return;
    }
    const MapView3 v = m_view();
    QString base = v.projectName.isEmpty() ? QStringLiteral("GEOX") : v.projectName;
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_ -]")), QStringLiteral("_"));
    ExportBookmarksDialog dlg(m_store->all(), ids, QDir(lastDir()).filePath(base + QStringLiteral("_bookmarks.geobookmarks")), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QVector<Bookmark> chosen = dlg.chosen();
    QString file = dlg.file();
    if (!file.endsWith(QLatin1String(".geobookmarks"), Qt::CaseInsensitive))
        file += QStringLiteral(".geobookmarks");
    if (QFileInfo::exists(file) &&
        QMessageBox::question(this, tr("Export Bookmarks"), tr("%1 exists. Replace it?").arg(QDir::toNativeSeparators(file))) != QMessageBox::Yes)
        return;
    if (const QString err = bookmarkio::exportFile(file, chosen, QStringLiteral(CARTOVA_VERSION)); !err.isEmpty()) {
        QMessageBox::critical(this, tr("Export Bookmarks"), err);
        Q_EMIT message(tr("Export failed."), false);
        return;
    }
    QSettings().setValue(QStringLiteral("bookmarks/lastDir"), QFileInfo(file).absolutePath());
    Q_EMIT message(tr("%n bookmark(s) exported to %1", nullptr, int(chosen.size())).arg(QDir::toNativeSeparators(file)), true);
}

void BookmarksPane::importBookmarks(const QString &givenFile)
{
    QString file = givenFile;
    if (file.isEmpty())
        file = QFileDialog::getOpenFileName(this, tr("Import Bookmarks"), lastDir(), tr("GEOX Bookmarks (*.geobookmarks);;All files (*)"));
    if (file.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("bookmarks/lastDir"), QFileInfo(file).absolutePath());
    const bookmarkio::ReadResult r = bookmarkio::readFile(file);
    if (!r.error.isEmpty()) {
        QString text = r.error;
        if (!r.problems.isEmpty())
            text += QStringLiteral("\n\n") + r.problems.mid(0, 10).join(QLatin1Char('\n'));
        QMessageBox::warning(this, tr("Import Bookmarks"), text);
        Q_EMIT message(tr("Import failed: %1").arg(r.error), false);
        return;
    }
    const MapView3 v = m_view();
    QStringList maps{v.mapName};
    for (const Bookmark &b : m_store->all())
        if (!maps.contains(b.mapName))
            maps << b.mapName;
    ImportBookmarksDialog dlg(r, *m_store, maps, file, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const auto rep = bookmarkio::importInto(*m_store, dlg.chosen(), dlg.destinationMap(), v.projectName, file);
    QStringList parts{tr("%n imported", nullptr, rep.imported)};
    if (rep.renamed)
        parts << tr("%n renamed", nullptr, rep.renamed);
    if (rep.replaced)
        parts << tr("%n replaced", nullptr, rep.replaced);
    if (rep.skipped)
        parts << tr("%n skipped", nullptr, rep.skipped);
    Q_EMIT message(tr("Bookmarks: %1.").arg(parts.join(QStringLiteral(", "))), true);
}

// ---------------------------------------------------------------------------

ExportBookmarksDialog::ExportBookmarksDialog(const QVector<Bookmark> &all, const QStringList &preselected, const QString &suggestedFile,
                                             QWidget *parent)
    : QDialog(parent), m_all(all)
{
    setWindowTitle(tr("Export Bookmarks"));
    setMinimumSize(460, 440);
    auto *v = new QVBoxLayout(this);
    auto *head = new QHBoxLayout;
    head->addWidget(new QLabel(tr("Bookmarks to export:"), this), 1);
    auto *allB = new QPushButton(tr("All"), this);
    auto *noneB = new QPushButton(tr("None"), this);
    allB->setAutoDefault(false);
    noneB->setAutoDefault(false);
    head->addWidget(allB);
    head->addWidget(noneB);
    v->addLayout(head);
    m_list = new QTreeWidget(this);
    m_list->setHeaderLabels({tr("Bookmark"), tr("Map")});
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int i = 0; i < all.size(); ++i) {
        auto *it = new QTreeWidgetItem(m_list, {all[i].name, all[i].mapName});
        it->setIcon(0, Theme::constructIcon(QStringLiteral("c-bookmark")));
        it->setData(0, kIdRole, i);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(0, preselected.isEmpty() || preselected.contains(all[i].id) ? Qt::Checked : Qt::Unchecked);
    }
    v->addWidget(m_list, 1);
    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName(QStringLiteral("PaneHint"));
    v->addWidget(m_countLabel);
    auto *fh = new QHBoxLayout;
    m_file = new QLineEdit(QDir::toNativeSeparators(suggestedFile), this);
    auto *browse = new QToolButton(this);
    browse->setIcon(Theme::constructIcon(QStringLiteral("c-open")));
    fh->addWidget(new QLabel(tr("Save as"), this));
    fh->addWidget(m_file, 1);
    fh->addWidget(browse);
    v->addLayout(fh);
    auto *note = new QLabel(tr("The file holds the places only (extent, coordinate system, scale), not your layers or data. "
                               "Other GEOX users import it with Import Bookmarks."), this);
    note->setObjectName(QStringLiteral("PaneHint"));
    note->setWordWrap(true);
    v->addWidget(note);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = bb->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Export"));
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString f = QFileDialog::getSaveFileName(this, tr("Export Bookmarks"), m_file->text(), tr("GEOX Bookmarks (*.geobookmarks)"));
        if (!f.isEmpty())
            m_file->setText(QDir::toNativeSeparators(f));
    });
    connect(allB, &QPushButton::clicked, this, [this] {
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            m_list->topLevelItem(i)->setCheckState(0, Qt::Checked);
    });
    connect(noneB, &QPushButton::clicked, this, [this] {
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            m_list->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
    });
    connect(m_list, &QTreeWidget::itemChanged, this, &ExportBookmarksDialog::updateCount);
    connect(m_file, &QLineEdit::textChanged, this, &ExportBookmarksDialog::updateCount);
    updateCount();
}

void ExportBookmarksDialog::updateCount()
{
    const int n = int(chosen().size());
    m_countLabel->setText(tr("%n of %1 bookmark(s) selected", nullptr, n).arg(m_all.size()));
    m_ok->setEnabled(n > 0 && !m_file->text().trimmed().isEmpty());
}

QVector<Bookmark> ExportBookmarksDialog::chosen() const
{
    QVector<Bookmark> out;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i)
        if (m_list->topLevelItem(i)->checkState(0) == Qt::Checked)
            out << m_all[m_list->topLevelItem(i)->data(0, kIdRole).toInt()];
    return out;
}

QString ExportBookmarksDialog::file() const { return QDir::fromNativeSeparators(m_file->text().trimmed()); }

// ---------------------------------------------------------------------------

ImportBookmarksDialog::ImportBookmarksDialog(const bookmarkio::ReadResult &file, const BookmarkStore &store, const QStringList &maps,
                                             const QString &fileName, QWidget *parent)
    : QDialog(parent), m_file(file), m_store(store)
{
    setWindowTitle(tr("Import Bookmarks"));
    setMinimumSize(780, 460);
    auto *v = new QVBoxLayout(this);
    auto *info = new QLabel(tr("<b>%1</b> — %n bookmark(s)%2", nullptr, int(file.items.size()))
                                .arg(QFileInfo(fileName).fileName(),
                                     file.exportedWith.isEmpty() ? QString() : tr(", exported with %1").arg(file.exportedWith)),
                            this);
    v->addWidget(info);
    if (!file.problems.isEmpty()) {
        auto *warn = new QLabel(tr("⚠ %n note(s) about this file:", nullptr, int(file.problems.size())) + QStringLiteral("\n• ") +
                                    file.problems.mid(0, 6).join(QStringLiteral("\n• ")),
                                this);
        warn->setWordWrap(true);
        warn->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::tokens().warning.name()));
        v->addWidget(warn);
    }
    auto *mh = new QHBoxLayout;
    mh->addWidget(new QLabel(tr("Destination map"), this));
    m_map = new QComboBox(this);
    m_map->addItems(maps);
    mh->addWidget(m_map, 1);
    v->addLayout(mh);
    m_list = new QTreeWidget(this);
    m_list->setHeaderLabels({tr("Bookmark"), tr("Coordinate system"), tr("If the name exists")});
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_list->header()->resizeSection(2, 220);
    for (int i = 0; i < file.items.size(); ++i) {
        const Bookmark &b = file.items[i];
        auto *it = new QTreeWidgetItem(m_list, {b.name, crs::displayName(b.crs).left(40), QString()});
        it->setIcon(0, Theme::constructIcon(QStringLiteral("c-bookmark-imported")));
        it->setData(0, kIdRole, i);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(0, Qt::Checked);
    }
    v->addWidget(m_list, 1);
    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName(QStringLiteral("PaneHint"));
    m_countLabel->setWordWrap(true);
    v->addWidget(m_countLabel);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText(tr("Import"));
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_map, &QComboBox::currentTextChanged, this, &ImportBookmarksDialog::refreshConflicts);
    connect(m_list, &QTreeWidget::itemChanged, this, &ImportBookmarksDialog::refreshConflicts);
    refreshConflicts();
}

void ImportBookmarksDialog::refreshConflicts()
{
    int conflicts = 0, chosenCount = 0;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *it = m_list->topLevelItem(i);
        const Bookmark &b = m_file.items[it->data(0, kIdRole).toInt()];
        const bool exists = m_store.nameExists(b.name, destinationMap());
        auto *combo = qobject_cast<QComboBox *>(m_list->itemWidget(it, 2));
        if (exists && !combo) { // a choice only where the name is taken
            combo = new QComboBox(m_list);
            combo->addItem(tr("Import renamed (Name (2))"), int(bookmarkio::Conflict::ImportRenamed));
            combo->addItem(tr("Keep existing"), int(bookmarkio::Conflict::KeepExisting));
            combo->addItem(tr("Replace existing"), int(bookmarkio::Conflict::ReplaceExisting));
            combo->addItem(tr("Skip this bookmark"), int(bookmarkio::Conflict::Skip));
            m_list->setItemWidget(it, 2, combo);
        } else if (!exists && combo) {
            m_list->removeItemWidget(it, 2);
        }
        it->setText(2, exists ? QString() : tr("New — imported as is"));
        it->setToolTip(2, exists ? tr("A bookmark with this name already exists in the destination map.") : tr("New name: imported as is."));
        if (it->checkState(0) == Qt::Checked) {
            ++chosenCount;
            conflicts += exists ? 1 : 0;
        }
    }
    m_countLabel->setText(tr("%1 of %2 selected").arg(chosenCount).arg(m_list->topLevelItemCount()) +
                          (conflicts ? tr(" · %n name(s) already exist — choose what to do for each (nothing is overwritten unless you choose Replace).",
                                          nullptr, conflicts)
                                     : QString()));
}

QVector<bookmarkio::ImportItem> ImportBookmarksDialog::chosen() const
{
    QVector<bookmarkio::ImportItem> out;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *it = m_list->topLevelItem(i);
        if (it->checkState(0) != Qt::Checked)
            continue;
        bookmarkio::ImportItem item;
        item.bookmark = m_file.items[it->data(0, kIdRole).toInt()];
        if (auto *combo = qobject_cast<QComboBox *>(m_list->itemWidget(it, 2)))
            item.onConflict = static_cast<bookmarkio::Conflict>(combo->currentData().toInt());
        out << item;
    }
    return out;
}

QString ImportBookmarksDialog::destinationMap() const { return m_map->currentText(); }

} // namespace cartova
