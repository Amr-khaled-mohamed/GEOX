#include "ui/dialogs/StartPage.h"

#include "core/ProjectFiles.h"
#include "ui/Theme.h"
#include "ui/EmptyState.h"
#include "ui/Motion.h"
#include <QPainter>
#include <QShowEvent>

#include <QCheckBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace cartova {

namespace {
constexpr int kNavNew = 0, kNavOpen = 1, kNavSave = 2, kNavSaveAs = 3, kNavExit = 4;

QString hex(const QColor &c) { return c.name(QColor::HexRgb); }

QToolButton *templateButton(const QString &icon, const QString &text, const QString &tip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setIcon(Theme::icon(icon, Theme::tokens().accent));
    b->setIconSize(QSize(48, 48));
    b->setText(text);
    b->setToolTip(tip);
    b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    b->setAutoRaise(true);
    b->setFixedSize(132, 104);
    b->setCursor(Qt::PointingHandCursor);
    b->setObjectName(QStringLiteral("startTemplate"));
    return b;
}
} // namespace

StartPage::StartPage(bool inApp, Page page, QWidget *parent) : QDialog(parent), m_inApp(inApp)
{
    setObjectName(QStringLiteral("startPage"));
    setWindowTitle(QStringLiteral("GEOX"));
    resize(1180, 720);
    const ThemeTokens &t = Theme::tokens();
    const bool dark = Theme::mode() == Theme::Mode::Dark;
    const QString titleColor = dark ? QStringLiteral("#FFFFFF") : QStringLiteral("#042E50");
    setStyleSheet(QStringLiteral(
                      "#startPage { background: %1; }"
                      "#startLeft { background: %2; }"
                      "#startNav { background: transparent; border: none; color: %9; font-size: 10pt; font-weight: 600; outline: 0; }"
                      "#startNav::item { padding: 10px 20px; border: none; border-left: 3px solid transparent; }"
                      "#startNav::item:selected { background: %10; color: %3; border-left: 3px solid #54A207; }"
                      "#startNav::item:hover:!selected { background: %10; color: %3; }"
                      "#startTitle { color: %3; font-size: 24pt; font-weight: 900; font-style: italic; }"
                      "#startHeading { color: %3; font-size: 11.5pt; font-weight: 700; }"
                      "#startCard { background: %4; border: 1px solid %5; border-radius: 14px; }"
                      "#startTemplate { color: %6; font-size: 9pt; font-weight: 600; border: 1px solid transparent; border-radius: 12px; padding: 8px; }"
                      "#startTemplate:hover { background: %7; border-color: #7BC40E; }"
                      "#startRecent { background: transparent; border: none; color: %6; outline: 0; }"
                      "#startRecent::item { padding: 8px; border-radius: 8px; }"
                      "#startRecent::item:hover { background: %7; }"
                      "#startRecent::item:selected { background: %7; color: %6; }"
                      "#startMuted { color: %8; }"
                      "#startBack { background: transparent; border: none; border-radius: 6px; }"
                      "#startBack:hover { background: %10; }")
                      .arg(hex(t.bg), dark ? QStringLiteral("#1E1E1E") : QStringLiteral("#FFFFFF"), titleColor, hex(t.paneBg), hex(t.border),
                           hex(t.text), hex(t.accentSoft), hex(t.textMuted))
                      .arg(dark ? QStringLiteral("#C9D6E3") : QStringLiteral("#5B6B80"), dark ? QStringLiteral("rgba(123,196,14,0.16)") : QStringLiteral("#EAF5DC")));

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *left = new QWidget(this);
    left->setObjectName(QStringLiteral("startLeft"));
    left->setAttribute(Qt::WA_StyledBackground);
    left->setFixedWidth(200);
    auto *lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 18, 0, 16);
    // GEOX logo (brand kit file, for dark backgrounds).
    auto *logo = new QLabel(left);
    logo->setPixmap(Theme::brand(dark ? QStringLiteral("GEOX-wordmark-for-dark-bg.svg") : QStringLiteral("GEOX-wordmark-color.svg"), QSize(120, 0)));
    logo->setContentsMargins(20, 0, 0, 0);
    lv->addWidget(logo);
    lv->addSpacing(14);
    auto *back = new QToolButton(left);
    back->setObjectName(QStringLiteral("startBack"));
    back->setContentsMargins(14, 0, 0, 0);
    back->setIcon(Theme::icon("arrow-left", dark ? QColor(Qt::white) : QColor("#042E50")));
    back->setIconSize(QSize(26, 26));
    back->setAutoRaise(true);
    back->setEnabled(inApp);
    back->setToolTip(inApp ? tr("Back to the project") : tr("Create or open a project to start"));
    connect(back, &QToolButton::clicked, this, &QDialog::reject);
    auto *backRow = new QHBoxLayout;
    backRow->setContentsMargins(14, 0, 0, 0);
    backRow->addWidget(back);
    backRow->addStretch(1);
    lv->addLayout(backRow);
    lv->addSpacing(8);
    m_nav = new QListWidget(left);
    m_nav->setObjectName(QStringLiteral("startNav"));
    m_nav->addItems({tr("New"), tr("Open"), tr("Save"), tr("Save As"), tr("Exit")});
    m_nav->item(kNavSave)->setHidden(!inApp);
    m_nav->item(kNavSaveAs)->setHidden(!inApp);
    m_nav->setFrameShape(QFrame::NoFrame);
    lv->addWidget(m_nav, 1);
    auto *tag = new QLabel(QStringLiteral("Explore. Map. Decide."), left);
    tag->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-style: italic; padding-left: 20px;").arg(dark ? QStringLiteral("#7BC40E") : QStringLiteral("#2A7D0C")));
    lv->addWidget(tag);
    auto *ver = new QLabel(tr("Version %1").arg(QStringLiteral(CARTOVA_VERSION)), left);
    ver->setStyleSheet(QStringLiteral("color: %1; font-size: 8pt; padding-left: 20px;").arg(dark ? QStringLiteral("#8FA6BD") : QStringLiteral("#5B6B80")));
    lv->addWidget(ver);
    root->addWidget(left);
    auto *edge = new QFrame(this);
    edge->setFixedWidth(1);
    edge->setStyleSheet(QStringLiteral("background: %1;").arg(hex(t.border)));
    root->addWidget(edge);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(buildNewPage());
    m_pages->addWidget(buildOpenPage());
    root->addWidget(m_pages, 1);

    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row == kNavNew)
            Motion::switchPage(m_pages, 0);
        else if (row == kNavOpen)
            Motion::switchPage(m_pages, 1);
    });
    connect(m_nav, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        const int row = m_nav->row(it);
        if (row == kNavSave)
            finish(Action::Save);
        else if (row == kNavSaveAs)
            finish(Action::SaveAs);
        else if (row == kNavExit)
            finish(Action::Exit);
    });
    showPage(page);
}

void StartPage::showEvent(QShowEvent *e)
{
    QDialog::showEvent(e);
    Motion::fadeInWindow(this, Motion::kSlow);
    if (m_hero)
        QTimer::singleShot(0, m_hero, [h = m_hero] { Motion::slideIn(h, QPoint(-24, 0), Motion::kSlow); });
}

void StartPage::showPage(Page p) { m_nav->setCurrentRow(p == Page::New ? kNavNew : kNavOpen); }

QListWidget *StartPage::recentList(QWidget *parent)
{
    auto *list = new QListWidget(parent);
    list->setObjectName(QStringLiteral("startRecent"));
    list->setIconSize(QSize(28, 28));
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    for (const QString &p : projects::recent()) {
        const QFileInfo fi(p);
        auto *it = new QListWidgetItem(Theme::icon("map", Theme::tokens().accent),
                                       QStringLiteral("%1\n%2").arg(fi.completeBaseName(), QDir::toNativeSeparators(fi.absolutePath())),
                                       list);
        it->setData(Qt::UserRole, p);
        it->setToolTip(tr("%1\nModified %2").arg(QDir::toNativeSeparators(p), fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm"))));
    }
    connect(list, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        m_path = it->data(Qt::UserRole).toString();
        finish(Action::Open);
    });
    connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        m_path = it->data(Qt::UserRole).toString();
        finish(Action::Open);
    });
    connect(list, &QListWidget::customContextMenuRequested, this, [this, list](const QPoint &pos) {
        QListWidgetItem *it = list->itemAt(pos);
        if (!it)
            return;
        QMenu menu(this);
        menu.addAction(tr("Open"), this, [this, it] {
            m_path = it->data(Qt::UserRole).toString();
            finish(Action::Open);
        });
        menu.addAction(tr("Remove From List"), this, [list, it] {
            projects::removeRecent(it->data(Qt::UserRole).toString());
            delete list->takeItem(list->row(it));
        });
        menu.exec(list->viewport()->mapToGlobal(pos));
    });
    return list;
}

QWidget *StartPage::buildNewPage()
{
    auto *w = new QWidget(this);
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(36, 18, 36, 24);
    // Hero: navy gradient, contour lines, map layers and the swoosh (GEOX illustration) + tagline.
    {
        QPixmap hero = EmptyState::illustration(QStringLiteral("illus-hero.svg"), 780);
        QPainter p(&hero);
        p.setRenderHint(QPainter::Antialiasing);
        QFont f(Theme::fontFamily());
        f.setPixelSize(30);
        f.setWeight(QFont::Black);
        f.setItalic(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRect(32, 40, 520, 40), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Explore. Map. Decide."));
        f.setPixelSize(14);
        f.setWeight(QFont::Medium);
        f.setItalic(false);
        p.setFont(f);
        p.setPen(QColor("#C9D6E3"));
        p.drawText(QRect(34, 86, 480, 44), Qt::AlignLeft | Qt::TextWordWrap,
                   tr("Start a project: it gets its own folder and geodatabase. Or open one you worked on."));
        p.end();
        auto *heroLabel = new QLabel(w);
        heroLabel->setPixmap(hero);
        heroLabel->setMaximumWidth(780);
        v->addWidget(heroLabel);
        m_hero = heroLabel;
    }
    v->addSpacing(14);
    auto *title = new QLabel(tr("New"), w);
    title->setObjectName(QStringLiteral("startTitle"));
    v->addWidget(title);
    v->addSpacing(4);
    auto *h = new QLabel(tr("New Project"), w);
    h->setObjectName(QStringLiteral("startHeading"));
    v->addWidget(h);

    auto *card = new QFrame(w);
    card->setObjectName(QStringLiteral("startCard"));
    card->setMaximumWidth(780);
    auto *ch = new QHBoxLayout(card);
    ch->setContentsMargins(18, 14, 18, 14);
    auto *map = templateButton("map", tr("Map"), tr("A project with a map, its own folder and geodatabase"), card);
    auto *catalog = templateButton("folder-tree", tr("Catalog"), tr("A project that opens with the Catalog to manage data"), card);
    ch->addWidget(map);
    ch->addWidget(catalog);
    ch->addStretch(1);
    auto *sep = new QFrame(card);
    sep->setFrameShape(QFrame::VLine);
    ch->addWidget(sep);
    auto *blank = templateButton("file-plus", tr("Start without a template"),
                                 tr("Start with an empty map; choose where to save it (and its geodatabase) later"), card);
    blank->setFixedWidth(190);
    ch->addWidget(blank);
    v->addWidget(card);
    connect(map, &QToolButton::clicked, this, [this] { newFromTemplate(Action::NewMap); });
    connect(catalog, &QToolButton::clicked, this, [this] { newFromTemplate(Action::NewCatalog); });
    connect(blank, &QToolButton::clicked, this, [this] { finish(Action::NewBlank); });

    v->addSpacing(22);
    auto *rh = new QHBoxLayout;
    auto *rl = new QLabel(tr("Recent Projects"), w);
    rl->setObjectName(QStringLiteral("startHeading"));
    rh->addWidget(rl);
    rh->addStretch(1);
    auto *other = new QPushButton(Theme::icon("folder-open"), tr("Open another project"), w);
    other->setAutoDefault(false);
    connect(other, &QPushButton::clicked, this, &StartPage::browseProject);
    rh->addWidget(other);
    auto *rhw = new QWidget(w);
    rhw->setMaximumWidth(780);
    rhw->setLayout(rh);
    v->addWidget(rhw);
    QListWidget *recent = recentList(w);
    recent->setMaximumWidth(780);
    v->addWidget(recent, 1);
    if (recent->count() == 0) {
        recent->hide();
        auto *none = new EmptyState(QStringLiteral("illus-empty-projects.svg"), tr("No recent projects yet."),
                                    tr("Choose Map above to create your first project. It gets its own folder, a .geox file and "
                                       "its own geodatabase."),
                                    w);
        none->setIllustrationWidth(170);
        none->setMaximumWidth(780);
        v->addWidget(none, 1);
    }
    return w;
}

QWidget *StartPage::buildOpenPage()
{
    auto *w = new QWidget(this);
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(36, 18, 36, 24);
    auto *title = new QLabel(tr("Open"), w);
    title->setObjectName(QStringLiteral("startTitle"));
    v->addWidget(title);
    v->addSpacing(18);
    auto *h = new QLabel(tr("Recent Projects"), w);
    h->setObjectName(QStringLiteral("startHeading"));
    v->addWidget(h);
    QListWidget *recent = recentList(w);
    recent->setMaximumWidth(780);
    v->addWidget(recent, 1);
    auto *browse = new QPushButton(Theme::icon("folder-open"), tr("Open another project..."), w);
    browse->setMaximumWidth(260);
    connect(browse, &QPushButton::clicked, this, &StartPage::browseProject);
    v->addWidget(browse);
    return w;
}

void StartPage::browseProject()
{
    const QString p = QFileDialog::getOpenFileName(this, tr("Open Project"), projects::defaultLocation(),
                                                   tr("GEOX Project (*.geox *.cartova)"));
    if (p.isEmpty())
        return;
    m_path = p;
    finish(Action::Open);
}

void StartPage::newFromTemplate(Action a)
{
    CreateProjectDialog dlg(a == Action::NewCatalog ? tr("Catalog") : tr("Map"), this);
    for (;;) {
        if (dlg.exec() != QDialog::Accepted)
            return;
        const projects::Created c = projects::create(dlg.name(), dlg.location(), dlg.newFolder());
        if (!c.error.isEmpty()) {
            QMessageBox::warning(this, tr("Create a New Project"), c.error);
            continue;
        }
        m_name = dlg.name();
        m_location = c.folder;
        m_path = c.projectFile;
        m_newFolder = dlg.newFolder();
        finish(a);
        return;
    }
}

void StartPage::finish(Action a)
{
    m_action = a;
    accept();
}

// ---------------------------------------------------------------------------

CreateProjectDialog::CreateProjectDialog(const QString &templateName, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Create a New Project — %1").arg(templateName));
    setMinimumWidth(560);
    auto *form = new QFormLayout(this);
    const QString loc = projects::defaultLocation();
    m_name = new QLineEdit(projects::nextFreeName(loc), this);
    m_location = new QLineEdit(QDir::toNativeSeparators(loc), this);
    auto *browse = new QToolButton(this);
    browse->setIcon(Theme::icon("folder-open"));
    browse->setToolTip(tr("Choose the location"));
    auto *lh = new QHBoxLayout;
    lh->addWidget(m_location, 1);
    lh->addWidget(browse);
    m_folder = new QCheckBox(tr("Create a new folder for this project"), this);
    m_folder->setChecked(true);
    auto *note = new QLabel(this);
    note->setWordWrap(true);
    note->setObjectName(QStringLiteral("startMuted"));
    auto updateNote = [this, note] {
        const QString n = m_name->text().trimmed();
        const QString folder = m_folder->isChecked() ? QDir(m_location->text()).filePath(n) : m_location->text();
        note->setText(tr("Creates %1 with the project file %2.geox and its geodatabase %2.gdb.")
                          .arg(QDir::toNativeSeparators(QDir::cleanPath(folder)), n));
    };
    connect(m_name, &QLineEdit::textChanged, this, updateNote);
    connect(m_location, &QLineEdit::textChanged, this, updateNote);
    connect(m_folder, &QCheckBox::toggled, this, updateNote);
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Location"), m_location->text());
        if (!d.isEmpty())
            m_location->setText(QDir::toNativeSeparators(d));
    });
    updateNote();
    form->addRow(tr("Name"), m_name);
    form->addRow(tr("Location"), lh);
    form->addRow(QString(), m_folder);
    form->addRow(QString(), note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_name->selectAll();
}

QString CreateProjectDialog::name() const { return m_name->text().trimmed(); }
QString CreateProjectDialog::location() const { return QDir::fromNativeSeparators(m_location->text().trimmed()); }
bool CreateProjectDialog::newFolder() const { return m_folder->isChecked(); }

} // namespace cartova
