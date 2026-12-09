#pragma once

#include <QDialog>

class QCheckBox;
class QLineEdit;
class QListWidget;
class QStackedWidget;
class QToolButton;

namespace cartova {

// The ArcGIS Pro style start page / backstage: New (Map, Catalog, Start without a template),
// Open (recent projects, browse), Save / Save As and Exit. Shown when Cartova starts and from
// Project ▸ New / Open. New Map / Catalog projects ask for a name and location (Create a New Project).
class StartPage : public QDialog {
    Q_OBJECT
public:
    enum class Action { None, NewMap, NewCatalog, NewBlank, Open, Save, SaveAs, Exit };
    enum class Page { New, Open };

    // `inApp`: a project is already open (back arrow returns to it; Save / Save As are offered).
    StartPage(bool inApp, Page page, QWidget *parent = nullptr);

    Action action() const { return m_action; }
    QString projectPath() const { return m_path; }   // Open: the project file
    QString projectName() const { return m_name; }   // New Map / Catalog
    QString location() const { return m_location; }
    bool newFolder() const { return m_newFolder; }

    void showPage(Page p);

protected:
    void showEvent(QShowEvent *e) override;

private:
    QWidget *buildNewPage();
    QWidget *buildOpenPage();
    QListWidget *recentList(QWidget *parent);
    void finish(Action a);
    void newFromTemplate(Action a);
    void browseProject();

    bool m_inApp;
    QWidget *m_hero = nullptr;
    QListWidget *m_nav = nullptr;
    QStackedWidget *m_pages = nullptr;
    Action m_action = Action::None;
    QString m_path, m_name, m_location;
    bool m_newFolder = true;
};

// Pro's "Create a New Project" dialog: name, location, create a new folder.
class CreateProjectDialog : public QDialog {
    Q_OBJECT
public:
    explicit CreateProjectDialog(const QString &templateName, QWidget *parent = nullptr);
    QString name() const;
    QString location() const;
    bool newFolder() const;

private:
    QLineEdit *m_name, *m_location;
    QCheckBox *m_folder;
};

} // namespace cartova
