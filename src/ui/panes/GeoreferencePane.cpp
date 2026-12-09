#include "ui/panes/GeoreferencePane.h"

#include "data/RasterLayer.h"
#include "map/MapCanvas.h"
#include "map/MapDocument.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace cartova {

GeoreferencePane::GeoreferencePane(MapDocument *doc, MapCanvas *canvas, QWidget *parent)
    : QWidget(parent), m_doc(doc), m_canvas(canvas)
{
    setObjectName("PaneBody");
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(8, 6, 8, 6);

    auto *form = new QFormLayout;
    m_raster = new QComboBox(this);
    form->addRow(tr("Raster"), m_raster);
    m_transform = new QComboBox(this);
    for (auto t : {georef::Transform::Order1, georef::Transform::Order2, georef::Transform::Order3,
                   georef::Transform::Spline})
        m_transform->addItem(georef::name(t), int(t));
    form->addRow(tr("Transformation"), m_transform);
    v->addLayout(form);

    auto *row = new QHBoxLayout;
    m_add = new QPushButton(Theme::icon("crosshair"), tr("Add Control Points"), this);
    m_add->setCheckable(true);
    m_add->setToolTip(tr("Click a location on the raster, then click where it really is on the reference data."));
    m_delete = new QPushButton(Theme::icon("trash-2"), tr("Delete"), this);
    m_reset = new QPushButton(Theme::icon("circle-x"), tr("Reset"), this);
    row->addWidget(m_add);
    row->addWidget(m_delete);
    row->addWidget(m_reset);
    v->addLayout(row);

    m_table = new QTableWidget(0, 6, this);
    m_table->setHorizontalHeaderLabels({tr("Use"), tr("Source X"), tr("Source Y"), tr("Target X"), tr("Target Y"),
                                        tr("Residual")});
    m_table->verticalHeader()->setDefaultSectionSize(20);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    v->addWidget(m_table, 1);

    m_rms = new QLabel(this);
    m_rms->setWordWrap(true);
    v->addWidget(m_rms);
    m_previewBox = new QCheckBox(tr("Preview the transformation on the map"), this);
    v->addWidget(m_previewBox);

    auto *saveRow = new QHBoxLayout;
    m_save = new QPushButton(Theme::icon("save"), tr("Save"), this);
    m_save->setToolTip(tr("Write a world file, .prj and .aux.xml next to the raster (1st order). Pixels are not changed; "
                          "previous files are backed up."));
    m_saveAs = new QPushButton(Theme::icon("file-output"), tr("Save As New..."), this);
    m_saveAs->setToolTip(tr("Write a new, rectified GeoTIFF using the chosen transformation."));
    saveRow->addWidget(m_save);
    saveRow->addWidget(m_saveAs);
    saveRow->addStretch();
    v->addLayout(saveRow);

    auto *hint = new QLabel(tr("The raster must already be placed approximately (open it with any georeferencing, "
                               "or Define Projection). Hold Space while clicking to place points without snapping."),
                            this);
    hint->setObjectName("PaneHint");
    hint->setWordWrap(true);
    v->addWidget(hint);

    connect(m_doc, &MapDocument::layersChanged, this, &GeoreferencePane::refreshRasters);
    connect(m_raster, &QComboBox::currentIndexChanged, this, [this] {
        if (m_preview)
            return; // the preview layer itself is in the list; keep the session
        m_points.clear();
        m_sourceMap.clear();
        if (MapLayerPtr r = currentRaster())
            m_source = r->source;
        recompute();
    });
    connect(m_add, &QPushButton::toggled, this, &GeoreferencePane::setAdding);
    connect(m_transform, &QComboBox::currentIndexChanged, this, &GeoreferencePane::recompute);
    connect(m_canvas, &MapCanvas::pointPicked, this, &GeoreferencePane::onPick);
    connect(m_canvas, &MapCanvas::toolChanged, this, [this](MapCanvas::Tool t) {
        if (t != MapCanvas::Tool::PickPoint && m_adding)
            m_add->setChecked(false);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const int r = m_table->currentRow();
        if (r < 0 || r >= m_points.size())
            return;
        m_points.removeAt(r);
        m_sourceMap.removeAt(r);
        recompute();
    });
    connect(m_reset, &QPushButton::clicked, this, [this] {
        m_points.clear();
        m_sourceMap.clear();
        m_waitingTarget = false;
        recompute();
    });
    connect(m_table, &QTableWidget::cellChanged, this, [this](int r, int c) {
        if (c == 0 && r < m_points.size()) {
            m_points[r].enabled = m_table->item(r, 0)->checkState() == Qt::Checked;
            recompute();
        }
    });
    connect(m_previewBox, &QCheckBox::toggled, this, &GeoreferencePane::updatePreview);
    connect(m_save, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Save georeferencing"),
                                  tr("Write a world file, .prj and .aux.xml next to\n%1\n(1st order transformation; "
                                     "existing files are backed up)?")
                                      .arg(m_source)) != QMessageBox::Yes)
            return;
        if (const QString err = georef::saveWorldFile(m_source, m_doc->crs(), m_points); !err.isEmpty())
            QMessageBox::warning(this, tr("Georeference"), err);
        else
            QMessageBox::information(this, tr("Georeference"), tr("Saved. Re-add the raster to see it in place."));
    });
    connect(m_saveAs, &QPushButton::clicked, this, [this] {
        const QString out = QFileDialog::getSaveFileName(this, tr("Save As New"),
                                                         QFileInfo(m_source).dir().filePath(
                                                             QFileInfo(m_source).completeBaseName() + "_georef.tif"),
                                                         tr("GeoTIFF (*.tif)"));
        if (out.isEmpty())
            return;
        if (const QString err = georef::saveAsNew(m_source, m_doc->crs(), m_points, transform(), out); !err.isEmpty())
            QMessageBox::warning(this, tr("Georeference"), err);
        else
            QMessageBox::information(this, tr("Georeference"), tr("Wrote %1").arg(out));
    });

    m_canvas->setOverlay([this](QPainter &p, const QTransform &w2s) { paintOverlay(p, w2s); });
    refreshRasters();
}

MapLayerPtr GeoreferencePane::currentRaster() const
{
    const int i = m_raster->currentData().toInt();
    MapLayerPtr l = m_doc->at(i);
    return l && l->kind() == MapLayer::Kind::Raster ? l : nullptr;
}

georef::Transform GeoreferencePane::transform() const
{
    return static_cast<georef::Transform>(m_transform->currentData().toInt());
}

void GeoreferencePane::refreshRasters()
{
    const QString keep = m_source;
    QSignalBlocker block(m_raster);
    m_raster->clear();
    for (int i = 0; i < m_doc->count(); ++i) {
        MapLayerPtr l = m_doc->at(i);
        if (l->kind() == MapLayer::Kind::Raster && l->basemapId.isEmpty() && l != m_preview)
            m_raster->addItem(Theme::icon("image"), l->name, i);
    }
    for (int k = 0; k < m_raster->count(); ++k)
        if (m_doc->at(m_raster->itemData(k).toInt())->source == keep)
            m_raster->setCurrentIndex(k);
    if (MapLayerPtr r = currentRaster(); r && m_source.isEmpty())
        m_source = r->source;
    const bool has = m_raster->count() > 0;
    m_add->setEnabled(has);
    m_save->setEnabled(has);
    m_saveAs->setEnabled(has);
    if (!has)
        m_rms->setText(tr("Add a raster to the map (Imagery ▸ Add Raster) to georeference it."));
}

void GeoreferencePane::setAdding(bool on)
{
    m_adding = on;
    m_waitingTarget = false;
    if (on) {
        m_canvas->setTool(MapCanvas::Tool::PickPoint);
        m_canvas->setFocus();
        m_rms->setText(tr("Click a recognisable location on the raster."));
    } else if (m_canvas->tool() == MapCanvas::Tool::PickPoint) {
        m_canvas->setTool(MapCanvas::Tool::Explore);
    }
}

void GeoreferencePane::onPick(const QPointF &map)
{
    if (!m_adding || m_source.isEmpty())
        return;
    if (!m_waitingTarget) {
        QPointF pixel;
        if (!georef::mapToPixel(m_source, m_doc->crs(), map, pixel)) {
            m_rms->setText(tr("That location is not on the raster."));
            return;
        }
        m_pendingPixel = pixel;
        m_pendingMap = map;
        m_waitingTarget = true;
        m_rms->setText(tr("Now click where that location really is (on the reference data)."));
    } else {
        m_points.append({m_pendingPixel, map, true, 0});
        m_sourceMap.append(m_pendingMap);
        m_waitingTarget = false;
        recompute();
    }
    m_canvas->update();
}

void GeoreferencePane::recompute()
{
    QString err;
    const double rms = georef::computeResiduals(m_points, transform(), &err);
    fillTable();
    if (rms >= 0)
        m_rms->setText(tr("<b>Total RMS error:</b> %1 map units · %2 control point(s)")
                           .arg(rms, 0, 'f', 4)
                           .arg(m_points.size()));
    else
        m_rms->setText(err.isEmpty() ? tr("%n control point(s).", nullptr, m_points.size()) : err);
    m_save->setEnabled(m_points.size() >= 3);
    m_saveAs->setEnabled(rms >= 0);
    if (m_previewBox->isChecked())
        updatePreview();
    m_canvas->update();
}

void GeoreferencePane::fillTable()
{
    QSignalBlocker block(m_table);
    m_table->setRowCount(m_points.size());
    for (int r = 0; r < m_points.size(); ++r) {
        const auto &p = m_points[r];
        auto *use = new QTableWidgetItem;
        use->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        use->setCheckState(p.enabled ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(r, 0, use);
        m_table->setItem(r, 1, new QTableWidgetItem(QString::number(p.pixel.x(), 'f', 2)));
        m_table->setItem(r, 2, new QTableWidgetItem(QString::number(p.pixel.y(), 'f', 2)));
        m_table->setItem(r, 3, new QTableWidgetItem(QString::number(p.target.x(), 'f', 4)));
        m_table->setItem(r, 4, new QTableWidgetItem(QString::number(p.target.y(), 'f', 4)));
        m_table->setItem(r, 5, new QTableWidgetItem(p.enabled ? QString::number(p.residual, 'f', 4) : QString()));
    }
}

void GeoreferencePane::updatePreview()
{
    if (m_preview) {
        m_doc->removeLayer(m_doc->indexOf(m_preview.get()));
        m_preview.reset();
    }
    if (!m_previewBox->isChecked())
        return;
    QString err;
    if (georef::computeResiduals(m_points, transform(), &err) < 0) {
        m_rms->setText(err);
        return;
    }
    const QString vrt = georef::previewVrt(m_source, m_doc->crs(), m_points, transform(), &err);
    if (vrt.isEmpty()) {
        m_rms->setText(err);
        return;
    }
    QStringList warp;
    switch (transform()) {
    case georef::Transform::Order1: warp << "-order" << "1"; break;
    case georef::Transform::Order2: warp << "-order" << "2"; break;
    case georef::Transform::Order3: warp << "-order" << "3"; break;
    case georef::Transform::Spline: warp << "-tps"; break;
    }
    RasterLayer::OpenResult r = RasterLayer::open(vrt, m_doc->crs(), warp);
    if (!r.layer) {
        m_rms->setText(r.error);
        return;
    }
    r.layer->name = tr("Georeference preview");
    r.layer->opacity = 0.7;
    m_preview = r.layer;
    m_doc->addLayer(r.layer);
}

void GeoreferencePane::paintOverlay(QPainter &p, const QTransform &w2s) const
{
    if (m_points.isEmpty() && !m_waitingTarget)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < m_points.size(); ++i) {
        const QPointF a = w2s.map(m_sourceMap.value(i)), b = w2s.map(m_points[i].target);
        p.setPen(QPen(QColor(0, 120, 255), 1.5));
        p.drawLine(a, b);
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(QColor(0, 200, 0));
        p.drawEllipse(a, 4, 4);
        p.setBrush(QColor(220, 0, 0));
        p.drawEllipse(b, 4, 4);
        p.setPen(Qt::black);
        p.drawText(b + QPointF(6, -6), QString::number(i + 1));
    }
    if (m_waitingTarget) {
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(QColor(0, 200, 0));
        p.drawEllipse(w2s.map(m_pendingMap), 5, 5);
    }
    p.restore();
}

} // namespace cartova
