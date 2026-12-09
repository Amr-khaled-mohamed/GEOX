#include "ui/panes/SymbologyPane.h"

#include "data/AttributeSource.h"
#include "data/VectorLayer.h"
#include "map/MapDocument.h"

#include <QColorDialog>
#include "ui/dialogs/FormatSymbolDialog.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace cartova {

namespace {
enum Primary { SingleSymbol = 0, UniqueValues = 1, GraduatedColors = 2 };

QIcon swatchIcon(const QColor &c)
{
    QPixmap pm(28, 14);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(QColor(0, 0, 0, 90));
    p.drawRect(pm.rect().adjusted(0, 0, -1, -1));
    return QIcon(pm);
}
} // namespace

SymbologyPane::SymbologyPane(MapDocument *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(10, 8, 10, 8);
    v->setSpacing(8);

    m_title = new QLabel(this);
    m_title->setObjectName("PaneSection");
    m_title->setWordWrap(true);
    v->addWidget(m_title);

    auto *primaryForm = new QFormLayout;
    m_primary = new QComboBox(this);
    m_primary->addItems({tr("Single Symbol"), tr("Unique Values"), tr("Graduated Colors")});
    primaryForm->addRow(tr("Primary symbology"), m_primary);
    v->addLayout(primaryForm);

    m_stack = new QStackedWidget(this);

    // Page 0: vector symbol settings
    auto *vec = new QWidget(m_stack);
    auto *vv = new QVBoxLayout(vec);
    vv->setContentsMargins(0, 0, 0, 0);
    auto *vf = new QFormLayout;
    // Pro: the symbol patch opens Format Symbol (Gallery + Properties).
    m_symbolButton = new QToolButton(vec);
    m_symbolButton->setText(tr("Format Symbol..."));
    m_symbolButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_symbolButton->setIconSize(QSize(40, 28));
    m_symbolButton->setToolTip(tr("Choose a symbol from the gallery or set its properties"));
    vf->addRow(tr("Symbol"), m_symbolButton);
    m_fillButton = new QToolButton(vec);
    m_fillButton->setFixedSize(60, 22);
    m_fillLabel = new QLabel(tr("Color"), vec);
    vf->addRow(m_fillLabel, m_fillButton);
    m_outlineButton = new QToolButton(vec);
    m_outlineButton->setFixedSize(60, 22);
    m_outlineLabel = new QLabel(tr("Outline color"), vec);
    vf->addRow(m_outlineLabel, m_outlineButton);
    m_outlineWidth = new QDoubleSpinBox(vec);
    m_outlineWidth->setRange(0, 20);
    m_outlineWidth->setSingleStep(0.25);
    m_outlineWidth->setSuffix(tr(" pt"));
    vf->addRow(tr("Width"), m_outlineWidth);
    m_pointSize = new QDoubleSpinBox(vec);
    m_pointSize->setRange(1, 60);
    m_pointSize->setSingleStep(0.5);
    m_pointSize->setSuffix(tr(" pt"));
    m_pointSizeLabel = new QLabel(tr("Size"), vec);
    vf->addRow(m_pointSizeLabel, m_pointSize);
    m_fillAlpha = new QSlider(Qt::Horizontal, vec);
    m_fillAlpha->setRange(0, 255);
    m_fillAlphaLabel = new QLabel(tr("Fill opacity"), vec);
    vf->addRow(m_fillAlphaLabel, m_fillAlpha);
    vv->addLayout(vf);

    // Classed renderers (unique values / graduated colors)
    m_classedBox = new QWidget(vec);
    auto *cv = new QVBoxLayout(m_classedBox);
    cv->setContentsMargins(0, 6, 0, 0);
    auto *cf = new QFormLayout;
    m_field = new QComboBox(m_classedBox);
    cf->addRow(tr("Field"), m_field);
    m_gradRow = new QWidget(m_classedBox);
    auto *gh = new QHBoxLayout(m_gradRow);
    gh->setContentsMargins(0, 0, 0, 0);
    m_classCount = new QSpinBox(m_gradRow);
    m_classCount->setRange(2, 12);
    m_classCount->setValue(5);
    gh->addWidget(new QLabel(tr("Classes"), m_gradRow));
    gh->addWidget(m_classCount);
    gh->addSpacing(8);
    gh->addWidget(new QLabel(tr("Color scheme"), m_gradRow));
    m_rampFrom = new QToolButton(m_gradRow);
    m_rampTo = new QToolButton(m_gradRow);
    gh->addWidget(m_rampFrom);
    gh->addWidget(m_rampTo);
    gh->addStretch();
    cf->addRow(m_gradRow);
    cv->addLayout(cf);
    m_classes = new QTreeWidget(m_classedBox);
    m_classes->setColumnCount(3);
    m_classes->setHeaderLabels({tr("Symbol / Value"), tr("Count"), QString()});
    m_classes->setRootIsDecorated(false);
    m_classes->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_classes->setColumnHidden(2, true);
    m_classes->setToolTip(tr("Double-click a class to change its colour; untick to hide it."));
    cv->addWidget(m_classes, 1);
    m_classInfo = new QLabel(m_classedBox);
    m_classInfo->setObjectName("PaneHint");
    m_classInfo->setWordWrap(true);
    cv->addWidget(m_classInfo);
    vv->addWidget(m_classedBox, 1);
    m_stack->addWidget(vec);

    // Page 1: raster
    auto *ras = new QLabel(tr("Raster: RGB composite or stretched grey band. Band combination and "
                              "stretch types arrive with the Imagery tools."),
                           m_stack);
    ras->setObjectName("PaneHint");
    ras->setWordWrap(true);
    ras->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_stack->addWidget(ras);
    v->addWidget(m_stack, 1);

    auto *common = new QFormLayout;
    m_transparency = new QSlider(Qt::Horizontal, this);
    m_transparency->setRange(0, 100);
    m_transparencyValue = new QLabel(this);
    auto *row = new QWidget(this);
    auto *rh = new QHBoxLayout(row);
    rh->setContentsMargins(0, 0, 0, 0);
    rh->addWidget(m_transparency, 1);
    rh->addWidget(m_transparencyValue);
    common->addRow(tr("Layer transparency"), row);
    v->addLayout(common);

    paintSwatch(m_rampFrom, m_from);
    paintSwatch(m_rampTo, m_to);

    connect(m_symbolButton, &QToolButton::clicked, this, [this] { formatSymbol(-1); });
    connect(m_fillButton, &QToolButton::clicked, this, [this] { pickColor(m_fillButton, m_fill); });
    connect(m_outlineButton, &QToolButton::clicked, this, [this] { pickColor(m_outlineButton, m_outline); });
    connect(m_rampFrom, &QToolButton::clicked, this, [this] { pickColor(m_rampFrom, m_from); applyClassed(); });
    connect(m_rampTo, &QToolButton::clicked, this, [this] { pickColor(m_rampTo, m_to); applyClassed(); });
    connect(m_outlineWidth, &QDoubleSpinBox::valueChanged, this, &SymbologyPane::apply);
    connect(m_pointSize, &QDoubleSpinBox::valueChanged, this, &SymbologyPane::apply);
    connect(m_fillAlpha, &QSlider::valueChanged, this, &SymbologyPane::apply);
    connect(m_transparency, &QSlider::valueChanged, this, &SymbologyPane::apply);
    connect(m_primary, &QComboBox::currentIndexChanged, this, [this] {
        if (m_loading)
            return;
        if (m_primary->currentIndex() == SingleSymbol) {
            if (VectorLayer *vl = vectorLayer())
                vl->setSingleSymbol();
            loadFromLayer();
            m_doc->notifyAppearanceChanged();
        } else {
            loadFromLayer(); // refresh field list for the chosen renderer
            applyClassed();
        }
    });
    connect(m_field, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_loading)
            applyClassed();
    });
    connect(m_classCount, &QSpinBox::valueChanged, this, [this] {
        if (!m_loading)
            applyClassed();
    });
    connect(m_classes, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        VectorLayer *vl = vectorLayer();
        if (m_loading || !vl || col != 0)
            return;
        vl->setClassVisible(it->data(2, Qt::DisplayRole).toInt(), it->checkState(0) == Qt::Checked);
        m_doc->notifyAppearanceChanged();
    });
    connect(m_classes, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        VectorLayer *vl = vectorLayer();
        if (!vl)
            return;
        formatSymbol(it->data(2, Qt::DisplayRole).toInt());
    });
    connect(m_doc, &MapDocument::layersChanged, this, [this] {
        if (m_layer && m_doc->indexOf(m_layer.get()) < 0)
            setLayer(nullptr); // layer was removed
    });

    setLayer(nullptr);
}

void SymbologyPane::formatSymbol(int cls)
{
    VectorLayer *vl = vectorLayer();
    if (!vl)
        return;
    using K = FormatSymbolDialog::Kind;
    const K kind = vl->geometryKind() == VectorLayer::GeometryKind::Point ? K::Point
                   : vl->geometryKind() == VectorLayer::GeometryKind::Line ? K::Line
                                                                           : K::Polygon;
    const VectorLayer::Symbol sym = vl->symbol();
    SymbolStyle s;
    s.size = sym.pointSize;
    if (cls < 0) {
        s.fill = kind == K::Line ? sym.outline : sym.fill;
        s.outline = sym.outline;
        s.width = sym.outlineWidth;
        s.fillAlpha = sym.fillAlpha;
        s.cim = sym.cim;
    } else {
        const VectorLayer::SymbolClass c = vl->classes().value(cls);
        s.cim = c.cim;
        s.fill = c.color;
        s.outline = c.outline.isValid() ? c.outline : sym.outline;
        s.width = c.outlineWidth >= 0 ? c.outlineWidth : sym.outlineWidth;
        s.fillAlpha = c.fillAlpha >= 0 ? c.fillAlpha : sym.fillAlpha;
    }
    FormatSymbolDialog d(kind, s, cls < 0 ? vl->name : vl->classes().value(cls).label, this);
    if (d.exec() != QDialog::Accepted)
        return;
    const SymbolStyle r = d.style();
    if (cls < 0) {
        VectorLayer::Symbol n = sym;
        if (kind == K::Line) {
            n.outline = r.fill;
            n.fill = r.fill;
        } else {
            n.fill = r.fill;
            n.fill.setAlpha(255);
            n.outline = r.outline;
            n.fillAlpha = r.fillAlpha;
        }
        n.outlineWidth = r.width;
        n.pointSize = r.size;
        n.cim = r.cim;
        vl->setSymbol(n);
    } else {
        VectorLayer::SymbolClass c = vl->classes().value(cls);
        c.color = r.fill;
        c.color.setAlpha(255);
        if (kind != K::Line) {
            c.outline = r.outline;
            c.fillAlpha = r.fillAlpha;
        }
        c.outlineWidth = r.width;
        c.cim = r.cim;
        vl->setClassStyle(cls, c);
    }
    loadFromLayer();
    m_doc->notifyAppearanceChanged();
}

VectorLayer *SymbologyPane::vectorLayer() const
{
    return m_layer && m_layer->kind() == MapLayer::Kind::Vector ? static_cast<VectorLayer *>(m_layer.get()) : nullptr;
}

void SymbologyPane::setLayer(const MapLayerPtr &layer)
{
    m_layer = layer;
    loadFromLayer();
}

void SymbologyPane::loadFromLayer()
{
    m_loading = true;
    const bool has = static_cast<bool>(m_layer);
    m_primary->setEnabled(has && vectorLayer());
    m_stack->setEnabled(has);
    m_transparency->setEnabled(has);
    if (!has) {
        m_title->setText(tr("Select a layer in Contents, then choose Symbology."));
        m_classedBox->hide();
        m_loading = false;
        return;
    }
    m_title->setText(m_layer->name);
    m_transparency->setValue(static_cast<int>(std::round((1.0 - m_layer->opacity) * 100)));
    m_transparencyValue->setText(QStringLiteral("%1%").arg(m_transparency->value()));

    VectorLayer *vl = vectorLayer();
    if (!vl) {
        m_stack->setCurrentIndex(1);
        m_loading = false;
        return;
    }
    m_stack->setCurrentIndex(0);
    const VectorLayer::Symbol s = vl->symbol();
    const auto kind = vl->geometryKind();
    const bool polygon = kind == VectorLayer::GeometryKind::Polygon || kind == VectorLayer::GeometryKind::Mixed;
    const bool point = kind == VectorLayer::GeometryKind::Point || kind == VectorLayer::GeometryKind::Mixed;
    const bool line = kind == VectorLayer::GeometryKind::Line;
    {
        using K = FormatSymbolDialog::Kind;
        SymbolStyle st;
        st.fill = line ? s.outline : s.fill;
        st.outline = s.outline;
        st.width = s.outlineWidth;
        st.fillAlpha = s.fillAlpha;
        st.size = s.pointSize;
        st.cim = s.cim;
        m_symbolButton->setIcon(FormatSymbolDialog::patch(line ? K::Line : kind == VectorLayer::GeometryKind::Point ? K::Point : K::Polygon, st));
    }

    // Primary renderer: the combo follows the layer unless the user just changed it.
    int primary = m_primary->currentIndex();
    if (!m_primary->hasFocus())
        primary = vl->renderer() == VectorLayer::Renderer::UniqueValues      ? UniqueValues
                  : vl->renderer() == VectorLayer::Renderer::GraduatedColors ? GraduatedColors
                                                                             : SingleSymbol;
    m_primary->setCurrentIndex(primary);
    const bool classed = primary != SingleSymbol;

    m_fill = s.fill;
    m_outline = s.outline;
    paintSwatch(m_fillButton, m_fill);
    paintSwatch(m_outlineButton, m_outline);
    m_fillLabel->setVisible(!line && !classed);
    m_fillButton->setVisible(!line && !classed);
    m_outlineLabel->setText(line ? tr("Line color") : tr("Outline color"));
    m_outlineLabel->setVisible(!(line && classed));
    m_outlineButton->setVisible(!(line && classed));
    m_outlineWidth->setValue(s.outlineWidth);
    m_pointSize->setValue(s.pointSize);
    m_pointSizeLabel->setVisible(point);
    m_pointSize->setVisible(point);
    m_fillAlpha->setValue(s.fillAlpha);
    m_fillAlphaLabel->setVisible(polygon);
    m_fillAlpha->setVisible(polygon);

    m_classedBox->setVisible(classed);
    m_gradRow->setVisible(primary == GraduatedColors);
    if (classed) {
        const QString keep = vl->rendererField();
        m_field->clear();
        QString err;
        if (auto src = AttributeSource::open(vl->source, vl->subLayer, &err)) {
            for (const FieldInfo &f : src->fields())
                if (primary == UniqueValues || f.numeric)
                    m_field->addItem(f.displayName(), f.name);
        } else {
            m_classInfo->setText(err);
        }
        const int k = m_field->findData(keep);
        if (k >= 0)
            m_field->setCurrentIndex(k);
        fillClassList();
    }
    m_loading = false;
}

void SymbologyPane::fillClassList()
{
    const bool was = m_loading;
    m_loading = true;
    m_classes->clear();
    VectorLayer *vl = vectorLayer();
    if (vl) {
        const auto &classes = vl->classes();
        for (int i = 0; i < classes.size(); ++i) {
            auto *it = new QTreeWidgetItem(m_classes);
            {
                // The class's own symbol (Pro shows each class's patch).
                using K = FormatSymbolDialog::Kind;
                const VectorLayer::Symbol ls = vl->symbol();
                SymbolStyle st;
                st.fill = classes[i].color;
                st.outline = classes[i].outline.isValid() ? classes[i].outline : ls.outline;
                st.width = classes[i].outlineWidth >= 0 ? classes[i].outlineWidth : ls.outlineWidth;
                st.fillAlpha = classes[i].fillAlpha >= 0 ? classes[i].fillAlpha : 255;
                st.size = ls.pointSize;
                st.cim = classes[i].cim;
                const auto gk = vl->geometryKind();
                it->setIcon(0, FormatSymbolDialog::patch(gk == VectorLayer::GeometryKind::Line ? K::Line
                                                         : gk == VectorLayer::GeometryKind::Point ? K::Point : K::Polygon, st, 28, 18));
            }
            it->setText(0, classes[i].label);
            it->setText(1, QString::number(classes[i].count));
            it->setData(2, Qt::DisplayRole, i);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(0, classes[i].visible ? Qt::Checked : Qt::Unchecked);
        }
        m_classInfo->setText(classes.isEmpty() ? QString()
                                               : tr("%n class(es) on field %1.", nullptr, classes.size())
                                                     .arg(vl->rendererField()));
    }
    m_loading = was;
}

void SymbologyPane::applyClassed()
{
    VectorLayer *vl = vectorLayer();
    if (!vl || m_field->currentIndex() < 0)
        return;
    const QString field = m_field->currentData().toString();
    QString err;
    auto src = AttributeSource::open(vl->source, vl->subLayer, &err);
    if (!src) {
        m_classInfo->setText(err);
        return;
    }
    QVector<qint64> fids(vl->featureCount());
    for (int i = 0; i < fids.size(); ++i)
        fids[i] = vl->fid(i);
    QVector<QVariant> values = src->column(field, fids);
    // Coded-value domains: classify by description, as Pro does.
    for (const FieldInfo &f : src->fields()) {
        if (f.name == field && !f.domain.isEmpty() && m_primary->currentIndex() == UniqueValues)
            for (QVariant &val : values)
                if (!val.isNull())
                    val = src->describe(f.domain, val);
    }
    bool ok = false;
    if (m_primary->currentIndex() == UniqueValues) {
        ok = vl->setUniqueValues(field, values);
        if (!ok)
            m_classInfo->setText(tr("Too many distinct values (more than 500) for Unique Values. "
                                    "Use Graduated Colors or another field."));
    } else {
        ok = vl->setGraduatedColors(field, values, m_classCount->value(), m_from, m_to);
        if (!ok)
            m_classInfo->setText(tr("The field has no numeric values."));
    }
    if (ok)
        fillClassList();
    m_doc->notifyAppearanceChanged();
}

void SymbologyPane::apply()
{
    if (m_loading || !m_layer)
        return;
    m_layer->opacity = 1.0 - m_transparency->value() / 100.0;
    m_transparencyValue->setText(QStringLiteral("%1%").arg(m_transparency->value()));
    if (VectorLayer *vl = vectorLayer()) {
        VectorLayer::Symbol s = vl->symbol();
        s.fill = m_fill;
        s.outline = m_outline;
        s.outlineWidth = m_outlineWidth->value();
        s.pointSize = m_pointSize->value();
        s.fillAlpha = m_fillAlpha->value();
        vl->setSymbol(s);
    }
    m_doc->notifyAppearanceChanged();
}

void SymbologyPane::pickColor(QToolButton *button, QColor &target)
{
    const QColor c = QColorDialog::getColor(target, this, tr("Choose color"));
    if (!c.isValid())
        return;
    target = c;
    paintSwatch(button, c);
    apply();
}

void SymbologyPane::paintSwatch(QToolButton *button, const QColor &c)
{
    QPixmap pm(48, 14);
    pm.fill(c);
    QPainter p(&pm);
    p.setPen(QColor(0, 0, 0, 80));
    p.drawRect(pm.rect().adjusted(0, 0, -1, -1));
    button->setIcon(pm);
    button->setIconSize(pm.size());
    button->setToolTip(c.name());
}

} // namespace cartova
