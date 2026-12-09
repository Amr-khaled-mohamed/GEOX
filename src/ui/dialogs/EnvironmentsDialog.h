#pragma once

#include "gp/Environments.h"

#include <QDialog>
#include <functional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;

namespace cartova {

// Environments (ArcGIS Pro: Analysis ▸ Environments, or the Environments of one tool): the
// settings every geoprocessing tool honours — workspace, output coordinate system, processing
// extent, XY resolution / tolerance, Z / M, and what travels with the fields (domains, aliases,
// defaults, domain descriptions, GlobalIDs, attachments).
class EnvironmentsDialog : public QDialog {
    Q_OBJECT
public:
    EnvironmentsDialog(const gp::Environment &env, const QString &title, QWidget *parent = nullptr);
    gp::Environment environment() const;

    // The map's current display extent and coordinate system (for "Current Display").
    static void setMapProvider(std::function<QPair<QRectF, QString>()> provider);

private:
    void load(const gp::Environment &e);
    void updateExtentEnabled();

    QLineEdit *m_workspace, *m_scratch;
    QComboBox *m_outCs;
    QComboBox *m_extentMode;
    QDoubleSpinBox *m_left, *m_bottom, *m_right, *m_top;
    QString m_extentCrs;
    QLabel *m_extentCrsLabel;
    QWidget *m_extentBox = nullptr;
    QLineEdit *m_xyRes, *m_xyTol;
    QComboBox *m_z, *m_m;
    QCheckBox *m_transferProps, *m_transferDesc, *m_preserveGid, *m_attachments;
};

} // namespace cartova
