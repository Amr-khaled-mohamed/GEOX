#pragma once

#include <QString>
#include <QStringList>

namespace cartova::projects {

// Project folders like ArcGIS Pro: Documents\Cartova\Projects\<Name>\ holds <Name>.cartova and the
// project's default geodatabase <Name>.gdb. Every project gets its own folder and geodatabase.

QString defaultLocation();                       // Documents/Cartova/Projects
QString nextFreeName(const QString &location);  // MyProject, MyProject1, MyProject2, ...
bool validName(const QString &name);

struct Created {
    QString projectFile; // <folder>/<name>.cartova (not written yet: the caller saves the project)
    QString folder;      // home folder
    QString gdb;         // <folder>/<name>.gdb, created and empty
    QString error;
};
// Creates the project folder (when `newFolder`) and its default File Geodatabase.
// Refuses to overwrite an existing project file or geodatabase.
Created create(const QString &name, const QString &location, bool newFolder);
// A geodatabase for a project saved without one (Start without a template, then Save As).
QString ensureDefaultGdb(const QString &projectFile, QString *error);

// Recent projects (most recent first, existing files only, max 20).
QStringList recent();
void addRecent(const QString &projectFile);
void removeRecent(const QString &projectFile);

} // namespace cartova::projects
