#include "ui/dialogs/LayerPickerDialog.h"

#include "ui/Theme.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace cartova {

LayerPickerDialog::LayerPickerDialog(const DatasetContents &contents, QWidget *parent)
    : QDialog(parent), m_contents(contents)
{
    setWindowTitle(tr("Add Data — %1").arg(contents.path));
    resize(560, 480);

    auto *v = new QVBoxLayout(this);
    auto *label = new QLabel(tr("%1 contains %2 items (%3). Choose what to add to the map:")
                                 .arg(contents.path)
                                 .arg(contents.items.size())
                                 .arg(contents.driver),
                             this);
    label->setWordWrap(true);
    v->addWidget(label);

    auto *filter = new QLineEdit(this);
    filter->setPlaceholderText(tr("Filter"));
    filter->setClearButtonEnabled(true);
    v->addWidget(filter);

    m_list = new QListWidget(this);
    for (const DatasetItem &it : contents.items) {
        auto *row = new QListWidgetItem(
            Theme::icon(it.kind == DatasetItem::Kind::Raster ? QStringLiteral("image") : QStringLiteral("layers")),
            QStringLiteral("%1   —   %2").arg(it.title, it.description), m_list);
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
        row->setCheckState(Qt::Checked);
    }
    v->addWidget(m_list, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto *all = buttons->addButton(tr("Select All"), QDialogButtonBox::ActionRole);
    auto *none = buttons->addButton(tr("Select None"), QDialogButtonBox::ActionRole);
    v->addWidget(buttons);

    auto setAll = [this](Qt::CheckState s) {
        for (int i = 0; i < m_list->count(); ++i)
            if (!m_list->item(i)->isHidden())
                m_list->item(i)->setCheckState(s);
    };
    connect(all, &QPushButton::clicked, this, [setAll] { setAll(Qt::Checked); });
    connect(none, &QPushButton::clicked, this, [setAll] { setAll(Qt::Unchecked); });
    connect(filter, &QLineEdit::textChanged, this, [this](const QString &t) {
        for (int i = 0; i < m_list->count(); ++i)
            m_list->item(i)->setHidden(!m_list->item(i)->text().contains(t, Qt::CaseInsensitive));
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QList<DatasetItem> LayerPickerDialog::selectedItems() const
{
    QList<DatasetItem> out;
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->checkState() == Qt::Checked)
            out.append(m_contents.items.at(i));
    return out;
}

} // namespace cartova
