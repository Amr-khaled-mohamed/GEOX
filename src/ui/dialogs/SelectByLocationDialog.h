#pragma once

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace cartova {

class MapDocument;

// Select By Location (Pro: Map ▸ Selection): select features of the input layer by their spatial
// relationship to the features of a selecting layer (its selection, or all of it).
class SelectByLocationDialog : public QDialog {
    Q_OBJECT
public:
    SelectByLocationDialog(MapDocument *doc, int layerIndex, QWidget *parent = nullptr);

private:
    void apply();

    MapDocument *m_doc;
    QComboBox *m_input;
    QComboBox *m_relation;
    QComboBox *m_selecting;
    QDoubleSpinBox *m_distance;
    QComboBox *m_mode;
    QLabel *m_status;
};

} // namespace cartova
