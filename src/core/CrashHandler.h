#pragma once

#include <QString>

namespace cartova::crash {

// When GEOX closes unexpectedly (a crash, an abort, a fatal Qt error) it writes a crash report
// (<LocalAppData>/GEOX/GEOX/crashes/GEOX_<time>.txt + .dmp) and starts "GEOX --crash-report
// <file>", which explains what happened and offers to restart.
void install(const QString &appVersion);
// A short note of what the user is doing (command run, project opened, layer added...). The last
// ones are written into the crash report. Cheap and safe from any thread.
void note(const QString &text);
// The window shown by "GEOX --crash-report <file>". Returns the exit code.
int showReport(const QString &reportFile);
// Reports of earlier crashes, newest first.
QString crashDirectory();

} // namespace cartova::crash
