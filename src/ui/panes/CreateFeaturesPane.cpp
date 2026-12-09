#include "ui/panes/CreateFeaturesPane.h"

#include "data/Subtypes.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"
#include "ui/dialogs/FormatSymbolDialog.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QButtonGroup>
#include <QTreeWidgetItemIterator>
#include <QCoreApplication>
#include <QPainter>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace cartova {

namespace {
constexpr int kLayerRole = Qt::UserRole + 1;
constexpr int kTemplateValuesRole = Qt::UserRole + 2; // QVariantMap of default attributes
constexpr int kTemplateRole = Qt::UserRole + 3;       // true on template rows

struct ToolDef {
    Sketch::Tool tool;
    const char *icon; // :/construct multi-colour icon
    const char *text;
    const char *details; // how to use it (tool details, like Pro's tool tips)
};
const ToolDef kPoint{Sketch::Tool::Point, "tool-point", QT_TRANSLATE_NOOP("Create", "Point"),
                     QT_TRANSLATE_NOOP("Create", "Click the map to place a point. Each click creates one feature.")};
const ToolDef kMultipoint{Sketch::Tool::Multipoint, "tool-multipoint", QT_TRANSLATE_NOOP("Create", "Multipoint"),
                          QT_TRANSLATE_NOOP("Create", "Click to add points to one feature. F2 or double-click finishes; Ctrl+Z removes the last point.")};
const ToolDef kLine{Sketch::Tool::Line, "tool-line", QT_TRANSLATE_NOOP("Create", "Line"),
                    QT_TRANSLATE_NOOP("Create", "Click to add vertices; double-click or F2 finishes. Ctrl+Z / Ctrl+Y undo and redo a vertex, "
                                                "Esc discards. Right-click for direction, distance and other constraints; F4 finishes a part.")};
const ToolDef kPolygon{Sketch::Tool::Polygon, "tool-polygon", QT_TRANSLATE_NOOP("Create", "Polygon"),
                       QT_TRANSLATE_NOOP("Create", "Click to add vertices; the shape closes itself. Double-click or F2 finishes, F3 squares and "
                                                   "finishes, F4 finishes a part. Ctrl+Z / Ctrl+Y undo and redo a vertex, Esc discards.")};
const ToolDef kRectangle{Sketch::Tool::Rectangle, "tool-rectangle", QT_TRANSLATE_NOOP("Create", "Rectangle"),
                         QT_TRANSLATE_NOOP("Create", "Click one corner, then the opposite corner.")};
const ToolDef kCircle{Sketch::Tool::Circle, "tool-circle", QT_TRANSLATE_NOOP("Create", "Circle"),
                      QT_TRANSLATE_NOOP("Create", "Click the centre, then a point on the edge for the radius.")};
const ToolDef kFreehand{Sketch::Tool::Freehand, "tool-freehand", QT_TRANSLATE_NOOP("Create", "Freehand"),
                        QT_TRANSLATE_NOOP("Create", "Press and drag to draw; release to finish.")};
QList<ToolDef> toolsFor(VectorLayer::GeometryKind k)
{
    switch (k) {
    case VectorLayer::GeometryKind::Point:
        return {kPoint, kMultipoint};
    case VectorLayer::GeometryKind::Line:
        return {kLine, kRectangle, kCircle, kFreehand};
    default:
        return {kPolygon, kRectangle, kCircle, kFreehand};
    }
}

} // namespace

CreateFeaturesPane::CreateFeaturesPane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);

    // Filter · Search · options (Pro's top row).
    auto *top = new QHBoxLayout;
    top->setSpacing(4);
    auto *filter = new QToolButton(this);
    filter->setIcon(Theme::icon("list-filter"));
    filter->setAutoRaise(true);
    filter->setToolTip(tr("Filter templates"));
    filter->setPopupMode(QToolButton::InstantPopup);
    auto *filterMenu = new QMenu(filter);
    QAction *all = filterMenu->addAction(tr("All feature layers"));
    QAction *editable = filterMenu->addAction(tr("Editable layers only"));
    all->setCheckable(true);
    editable->setCheckable(true);
    all->setChecked(true);
    connect(all, &QAction::triggered, this, [this, all, editable] {
        m_editableOnly = false;
        all->setChecked(true);
        editable->setChecked(false);
        applyFilter();
    });
    connect(editable, &QAction::triggered, this, [this, all, editable] {
        m_editableOnly = true;
        all->setChecked(false);
        editable->setChecked(true);
        applyFilter();
    });
    filter->setMenu(filterMenu);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Theme::icon("search"), QLineEdit::TrailingPosition);
    auto *options = new QToolButton(this);
    options->setIcon(Theme::icon("settings"));
    options->setAutoRaise(true);
    options->setToolTip(tr("Templates options"));
    options->setPopupMode(QToolButton::InstantPopup);
    auto *optMenu = new QMenu(options);
    optMenu->addAction(Theme::icon("square-plus"), tr("New Feature Class..."), this, &CreateFeaturesPane::createFeatureClassRequested);
    optMenu->addAction(Theme::icon("pencil"), tr("Edit Selected Layer"), this, &CreateFeaturesPane::editLayerRequested);
    optMenu->addSeparator();
    optMenu->addAction(Theme::icon("refresh-cw"), tr("Refresh Templates"), this, &CreateFeaturesPane::rebuild);
    options->setMenu(optMenu);
    top->addWidget(filter);
    top->addWidget(m_search, 1);
    top->addWidget(options);
    v->addLayout(top);

    m_tabs = new QTabBar(this);
    m_tabs->addTab(tr("Templates"));
    m_tabs->addTab(tr("Favorites"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    v->addWidget(m_tabs);

    m_templates = new QTreeWidget(this);
    m_templates->setHeaderHidden(true);
    m_templates->setRootIsDecorated(true);
    m_templates->setIndentation(14);
    m_templates->setIconSize(QSize(24, 18));
    m_templates->setContextMenuPolicy(Qt::CustomContextMenu);
    m_templates->setFrameShape(QFrame::NoFrame);
    v->addWidget(m_templates, 1);

    m_toolsBox = new QWidget(this);
    auto *tv = new QVBoxLayout(m_toolsBox);
    tv->setContentsMargins(0, 4, 0, 0);
    m_toolsTitle = new QLabel(m_toolsBox);
    m_toolsTitle->setObjectName("PaneHint");
    tv->addWidget(m_toolsTitle);
    m_toolsRow = new QHBoxLayout;
    m_toolsRow->setSpacing(4);
    tv->addLayout(m_toolsRow);
    // Details of the selected drawing tool (how to use it, shortcuts).
    m_toolDetails = new QLabel(m_toolsBox);
    m_toolDetails->setObjectName(QStringLiteral("ToolDetails"));
    m_toolDetails->setWordWrap(true);
    m_toolDetails->setTextFormat(Qt::RichText);
    m_toolDetails->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    tv->addWidget(m_toolDetails);
    v->addWidget(m_toolsBox);

    m_hint = new QLabel(this);
    m_hint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum); // never clipped
    m_hint->setObjectName("PaneHint");
    m_hint->setWordWrap(true);
    m_hint->setText(tr("Click on the map to add vertices. F2 or double-click finishes, Ctrl+Z (or Backspace) removes the "
                       "last vertex, Esc cancels. Edits stay pending until Edit ▸ Save."));
    v->addWidget(m_hint);

    connect(m_search, &QLineEdit::textChanged, this, &CreateFeaturesPane::applyFilter);
    connect(m_tabs, &QTabBar::currentChanged, this, &CreateFeaturesPane::applyFilter);
    connect(m_templates, &QTreeWidget::currentItemChanged, this, &CreateFeaturesPane::showTools);
    // Pro: clicking a template makes it active and starts its default construction tool.
    connect(m_templates, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it) {
        if (!it || !it->data(0, kTemplateRole).toBool())
            return;
        if (auto l = currentLayer())
            Q_EMIT startSketch(l, toolsFor(l->geometryKind()).first().tool);
    });
    connect(m_templates, &QTreeWidget::customContextMenuRequested, this, &CreateFeaturesPane::showMenu);
    connect(m_doc, &MapDocument::layersChanged, this, &CreateFeaturesPane::rebuild);
    // Templates show the symbols of Contents: rebuild when a layer's symbology changes (subtype
    // classes applied after loading, Symbology pane edits), not on every redraw.
    auto *styleTimer = new QTimer(this);
    styleTimer->setSingleShot(true);
    styleTimer->setInterval(250);
    connect(m_doc, &MapDocument::appearanceChanged, styleTimer, qOverload<>(&QTimer::start));
    connect(styleTimer, &QTimer::timeout, this, [this] {
        if (const QString sig = styleSignature(); sig != m_styleSignature) {
            m_styleSignature = sig;
            rebuild();
        }
    });
    rebuild();
}

QString CreateFeaturesPane::favoriteKey(const QTreeWidgetItem *it) const
{
    if (!it || !it->parent())
        return {};
    return it->parent()->text(0) + QLatin1Char('|') + it->text(0);
}

QVariantMap CreateFeaturesPane::currentTemplateValues() const
{
    const QTreeWidgetItem *it = m_templates->currentItem();
    return it && it->data(0, kTemplateRole).toBool() ? it->data(0, kTemplateValuesRole).toMap() : QVariantMap();
}

std::shared_ptr<VectorLayer> CreateFeaturesPane::currentLayer() const
{
    QTreeWidgetItem *it = m_templates->currentItem();
    if (!it || !it->data(0, kTemplateRole).toBool())
        return {};
    auto *raw = static_cast<VectorLayer *>(it->data(0, kLayerRole).value<void *>());
    for (const MapLayerPtr &l : m_doc->layers())
        if (l.get() == raw)
            return std::static_pointer_cast<VectorLayer>(l);
    return {};
}

void CreateFeaturesPane::setCurrentLayer(const std::shared_ptr<VectorLayer> &layer)
{
    const QVariantMap keepValues = currentTemplateValues(); // same subtype template after the swap
    rebuild();
    QTreeWidgetItem *pick = nullptr;
    for (int t = 0; t < m_templates->topLevelItemCount(); ++t) {
        QTreeWidgetItem *grp = m_templates->topLevelItem(t);
        for (int c = 0; c < grp->childCount(); ++c) {
            QTreeWidgetItem *it = grp->child(c);
            if (it->data(0, kLayerRole).value<void *>() != layer.get())
                continue;
            if (!pick || it->data(0, kTemplateValuesRole).toMap() == keepValues)
                pick = it;
        }
    }
    if (pick) {
        const QSignalBlocker block(m_templates); // keep the running sketch tool
        m_templates->setCurrentItem(pick);
    }
    showTools();
}

namespace {
// The symbol patch of class `cls` (-1 = the layer symbol), exactly as Contents draws it.
QIcon contentsPatch(const VectorLayer &vl, int cls)
{
    using K = FormatSymbolDialog::Kind;
    const VectorLayer::Symbol ls = vl.symbol();
    SymbolStyle st;
    const auto gk = vl.geometryKind();
    if (cls >= 0 && cls < vl.classes().size()) {
        const VectorLayer::SymbolClass &c = vl.classes()[cls];
        st.fill = c.color;
        st.outline = c.outline.isValid() ? c.outline : ls.outline;
        st.width = c.outlineWidth >= 0 ? c.outlineWidth : ls.outlineWidth;
        st.fillAlpha = c.fillAlpha >= 0 ? c.fillAlpha : 255;
        st.cim = c.cim;
    } else {
        st.fill = gk == VectorLayer::GeometryKind::Line ? ls.outline : ls.fill;
        st.outline = ls.outline;
        st.width = ls.outlineWidth;
        st.fillAlpha = ls.fillAlpha;
        st.cim = ls.cim;
    }
    st.size = ls.pointSize;
    return FormatSymbolDialog::patch(gk == VectorLayer::GeometryKind::Line ? K::Line : gk == VectorLayer::GeometryKind::Point ? K::Point : K::Polygon,
                                     st, 36, 28);
}
} // namespace

QList<CreateFeaturesPane::FeatureTemplate> CreateFeaturesPane::templatesFor(const std::shared_ptr<VectorLayer> &vl)
{
    QList<FeatureTemplate> out;
    if (!vl)
        return out;
    const SubtypeInfo st = readSubtypes(vl->catalogSource(), vl->catalogLayer());
    const bool unique = vl->renderer() == VectorLayer::Renderer::UniqueValues && !vl->rendererField().isEmpty() && !vl->classes().isEmpty();
    if (unique) {
        // Pro builds the templates from the symbology: each class (a domain value, a subtype...)
        // is a template with that value, drawn with the class's own symbol.
        const bool bySubtype = st.isValid() && vl->rendererField().compare(st.field, Qt::CaseInsensitive) == 0;
        for (int i = 0; i < vl->classes().size(); ++i) {
            const VectorLayer::SymbolClass &c = vl->classes()[i];
            if (!c.value.isValid() || c.value.isNull())
                continue;
            QVariantMap values;
            bool ok = false;
            qint64 code = c.value.toLongLong(&ok);
            if (bySubtype && !ok) {
                // The class may hold the subtype's name ("Column"): the template needs its code.
                for (auto s = st.names.cbegin(); s != st.names.cend() && !ok; ++s)
                    if (s.value().compare(c.value.toString(), Qt::CaseInsensitive) == 0 ||
                        s.value().compare(c.label, Qt::CaseInsensitive) == 0) {
                        code = s.key();
                        ok = true;
                    }
                if (!ok)
                    continue; // not a subtype of this class
            }
            if (bySubtype && ok)
                values = st.defaultsFor(code);
            values.insert(bySubtype ? st.field : vl->rendererField(), bySubtype && ok ? QVariant(code) : c.value);
            if (c.label.startsWith(QLatin1String("<all other")))
                continue;
            const QString name = c.label.isEmpty() ? c.value.toString() : c.label; // the class's own label
            out.append({name, values, contentsPatch(*vl, i)});
        }
    } else if (st.isValid()) {
        for (auto s = st.names.cbegin(); s != st.names.cend(); ++s) {
            QVariantMap values = st.defaultsFor(s.key());
            values.insert(st.field, s.key());
            int cls = -1;
            for (int i = 0; i < vl->classes().size(); ++i)
                if (bool ok = false; vl->classes()[i].value.isValid() && vl->classes()[i].value.toLongLong(&ok) == s.key() && ok)
                    cls = i;
            out.append({s.value(), values, contentsPatch(*vl, cls)});
        }
    }
    if (out.isEmpty())
        out.append({vl->name, {}, contentsPatch(*vl, -1)});
    std::sort(out.begin(), out.end(), [](const FeatureTemplate &a, const FeatureTemplate &b) { return a.name.localeAwareCompare(b.name) < 0; });
    return out;
}

QString CreateFeaturesPane::styleSignature() const
{
    QString sig;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l)) {
            sig += vl->name + QLatin1Char('|') + QString::number(int(vl->renderer())) + vl->rendererField() +
                   vl->symbol().fill.name() + vl->symbol().outline.name();
            for (const VectorLayer::SymbolClass &c : vl->classes())
                sig += c.label + c.color.name() + QString::number(c.cim.isEmpty() ? 0 : c.cim.size());
            sig += QLatin1Char(';');
        }
    return sig;
}

void CreateFeaturesPane::rebuild()
{
    m_styleSignature = styleSignature();
    const QString keepKey = favoriteKey(m_templates->currentItem());
    QSet<QString> collapsed;
    for (int t = 0; t < m_templates->topLevelItemCount(); ++t)
        if (!m_templates->topLevelItem(t)->isExpanded())
            collapsed.insert(m_templates->topLevelItem(t)->text(0));
    const QSignalBlocker block(m_templates);
    m_templates->clear();
    QList<std::shared_ptr<VectorLayer>> layers;
    for (const MapLayerPtr &l : m_doc->layers())
        if (auto vl = std::dynamic_pointer_cast<VectorLayer>(l); vl && vl->geometryKind() != VectorLayer::GeometryKind::None)
            layers << vl;
    std::sort(layers.begin(), layers.end(), [](const auto &a, const auto &b) { return a->name.localeAwareCompare(b->name) < 0; });
    QFont bold = m_templates->font();
    bold.setBold(true);
    QTreeWidgetItem *keep = nullptr;
    for (const auto &vl : layers) {
        auto *grp = new QTreeWidgetItem(m_templates, {vl->name});
        grp->setFont(0, bold);
        grp->setFlags(Qt::ItemIsEnabled);
        grp->setData(0, kLayerRole, QVariant::fromValue<void *>(vl.get()));
        grp->setToolTip(0, vl->isEditable() ? tr("%1 · editable").arg(vl->name)
                                            : tr("%1 · editing starts when you create a feature").arg(vl->name));
        auto addTemplate = [&](const QString &name, const QVariantMap &values, const QIcon &icon) {
            auto *t = new QTreeWidgetItem(grp, {name});
            t->setIcon(0, icon);
            t->setData(0, kLayerRole, QVariant::fromValue<void *>(vl.get()));
            t->setData(0, kTemplateValuesRole, values);
            t->setData(0, kTemplateRole, true);
            QStringList tip;
            for (auto it = values.cbegin(); it != values.cend(); ++it)
                tip << QStringLiteral("%1 = %2").arg(it.key(), it.value().toString());
            t->setToolTip(0, tip.isEmpty() ? tr("Template %1").arg(name) : tip.join(QLatin1Char('\n')));
            if (favoriteKey(t) == keepKey)
                keep = t;
        };
        // Pro: templates come from the layer's symbology classes / subtypes (see templatesFor).
        for (const FeatureTemplate &ft : templatesFor(vl))
            addTemplate(ft.name, ft.values, ft.icon);
        grp->setExpanded(!collapsed.contains(vl->name));
    }
    if (keep)
        m_templates->setCurrentItem(keep);
    applyFilter();
    showTools();
}

void CreateFeaturesPane::applyFilter()
{
    const QString text = m_search->text().trimmed();
    const bool favorites = m_tabs->currentIndex() == 1;
    const QStringList favs = QSettings().value("create/favorites").toStringList();
    int shown = 0;
    for (int t = 0; t < m_templates->topLevelItemCount(); ++t) {
        QTreeWidgetItem *grp = m_templates->topLevelItem(t);
        auto *vl = static_cast<VectorLayer *>(grp->data(0, kLayerRole).value<void *>());
        int visible = 0;
        for (int c = 0; c < grp->childCount(); ++c) {
            QTreeWidgetItem *it = grp->child(c);
            bool on = text.isEmpty() || it->text(0).contains(text, Qt::CaseInsensitive) ||
                      grp->text(0).contains(text, Qt::CaseInsensitive);
            if (favorites && !favs.contains(favoriteKey(it)))
                on = false;
            if (m_editableOnly && vl && !vl->isEditable())
                on = false;
            it->setHidden(!on);
            visible += on ? 1 : 0;
        }
        grp->setHidden(visible == 0);
        shown += visible;
    }
    if (shown == 0)
        m_hint->setText(favorites ? tr("No favorite templates. Right-click a template ▸ Add To Favorites.")
                        : m_templates->topLevelItemCount() == 0 ? tr("No feature layers. Add data, or create a new feature class (⚙ ▸ New Feature Class).")
                                                                 : tr("No template matches the search."));
    else
        m_hint->setText(tr("Click a template, then click on the map to add vertices. F2 or double-click finishes, "
                           "Ctrl+Z (or Backspace) removes the last vertex, Ctrl+Y puts it back, Esc cancels. Edits stay pending until Save."));
}

void CreateFeaturesPane::showMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_templates->itemAt(pos);
    if (!it || !it->data(0, kTemplateRole).toBool())
        return;
    const QString key = favoriteKey(it);
    QStringList favs = QSettings().value("create/favorites").toStringList();
    QMenu menu(this);
    if (favs.contains(key))
        menu.addAction(Theme::icon("bookmark"), tr("Remove From Favorites"), this, [this, key] {
            QStringList f = QSettings().value("create/favorites").toStringList();
            f.removeAll(key);
            QSettings().setValue("create/favorites", f);
            applyFilter();
        });
    else
        menu.addAction(Theme::icon("bookmark"), tr("Add To Favorites"), this, [this, key] {
            QStringList f = QSettings().value("create/favorites").toStringList();
            f << key;
            QSettings().setValue("create/favorites", f);
            applyFilter();
        });
    menu.exec(m_templates->viewport()->mapToGlobal(pos));
}

void CreateFeaturesPane::showTools()
{
    while (QLayoutItem *item = m_toolsRow->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater(); // may be the button whose click is being handled
        }
        delete item;
    }
    auto layer = currentLayer();
    m_toolsBox->setVisible(static_cast<bool>(layer));
    m_hint->setVisible(!layer); // the selected tool's details replace the general hint
    if (!layer)
        return;
    m_toolsTitle->setText(tr("%1 ▸ %2").arg(layer->name, m_templates->currentItem()->text(0)));
    auto *group = new QButtonGroup(m_toolsBox);
    group->setExclusive(true);
    bool first = true;
    for (const ToolDef &d : toolsFor(layer->geometryKind())) {
        auto *b = new QToolButton(m_toolsBox);
        b->setObjectName(QStringLiteral("CreateTool"));
        b->setIcon(Theme::constructIcon(QString::fromLatin1(d.icon)));
        b->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(QCoreApplication::translate("Create", d.text),
                                                            QCoreApplication::translate("Create", d.details)));
        b->setIconSize(QSize(26, 26));
        b->setFixedSize(40, 40);
        b->setCheckable(true);
        group->addButton(b);
        const Sketch::Tool tool = d.tool;
        const QString title = QCoreApplication::translate("Create", d.text);
        const QString details = QCoreApplication::translate("Create", d.details);
        auto showDetails = [this, title, details] {
            m_toolDetails->setText(QStringLiteral("<b>%1</b> — %2").arg(title, details));
        };
        connect(b, &QToolButton::clicked, this, [this, tool, showDetails] {
            showDetails();
            if (auto l = currentLayer())
                Q_EMIT startSketch(l, tool);
        });
        if (first) { // the template's default tool is shown as selected, with its details
            b->setChecked(true);
            showDetails();
            first = false;
        }
        m_toolsRow->addWidget(b);
    }
    m_toolsRow->addStretch();
}

bool CreateFeaturesPane::activateFirstTemplate(const VectorLayer *layer)
{
    for (QTreeWidgetItemIterator it(m_templates); *it; ++it)
        if ((*it)->data(0, kTemplateRole).toBool() && (*it)->parent() &&
            (*it)->parent()->data(0, kLayerRole).value<void *>() == layer) {
            m_templates->setCurrentItem(*it);
            Q_EMIT m_templates->itemClicked(*it, 0);
            return true;
        }
    return false;
}

bool CreateFeaturesPane::selectTemplate(const QString &name)
{
    for (QTreeWidgetItemIterator it(m_templates); *it; ++it)
        if ((*it)->text(0).compare(name, Qt::CaseInsensitive) == 0 && (*it)->parent()) {
            m_templates->setCurrentItem(*it);
            return true;
        }
    return false;
}

} // namespace cartova
