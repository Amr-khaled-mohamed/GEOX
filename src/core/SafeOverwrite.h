#pragma once

#include <QString>

namespace cartova::safety {

// Before a file the user chose to replace (a report, an export) is overwritten, a copy of it is kept
// in a GEOX_overwrite_backups folder next to it, with a time stamp in its name (a shapefile with its
// side files). Returns false (and says why in `error`) when the copy could not be made: then the
// caller must not overwrite. Does nothing and returns true when `path` does not exist.
bool keepCopyBeforeOverwrite(const QString &path, QString *backupPath = nullptr, QString *error = nullptr);

} // namespace cartova::safety
