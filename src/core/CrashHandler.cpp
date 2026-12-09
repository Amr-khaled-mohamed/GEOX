#include "core/CrashHandler.h"

#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUrl>
#include <QVBoxLayout>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <exception>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dbghelp.h>
#endif

namespace cartova::crash {

namespace {
constexpr int kNotes = 40;
constexpr int kNoteLen = 220;
char g_notes[kNotes][kNoteLen] = {};
std::atomic<int> g_next{0};
char g_version[64] = {};
wchar_t g_dir[MAX_PATH] = {};
wchar_t g_exe[MAX_PATH] = {};
std::atomic_bool g_handling{false};

const char *describe(unsigned long code)
{
    switch (code) {
    case 0xC0000005: return "Access violation: GEOX used memory that was not valid (a program error).";
    case 0xC00000FD: return "Stack overflow: an operation went too deep (a program error).";
    case 0xC0000094: return "Integer division by zero.";
    case 0xC000001D: return "Illegal instruction (the processor does not support an instruction).";
    case 0xC0000017: return "Out of memory.";
    case 0xC0000409: return "Stack buffer overrun / fast fail (memory corrupted, or an abort).";
    case 0xE06D7363: return "Unhandled C++ exception.";
    case 0x80000003: return "Breakpoint (internal check failed).";
    default: return "Unexpected error.";
    }
}

#ifdef Q_OS_WIN
void writeReport(EXCEPTION_POINTERS *ep, const char *kind, const char *detail)
{
    if (g_handling.exchange(true))
        return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t base[MAX_PATH];
    swprintf(base, MAX_PATH, L"%s\\GEOX_%04d%02d%02d_%02d%02d%02d", g_dir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond);
    CreateDirectoryW(g_dir, nullptr);
    wchar_t txt[MAX_PATH], dmp[MAX_PATH];
    swprintf(txt, MAX_PATH, L"%s.txt", base);
    swprintf(dmp, MAX_PATH, L"%s.dmp", base);

    // Where: the module and offset of the faulting address.
    char module[MAX_PATH] = "unknown";
    unsigned long long offset = 0;
    unsigned long code = 0;
    void *addr = nullptr;
    if (ep && ep->ExceptionRecord) {
        code = ep->ExceptionRecord->ExceptionCode;
        addr = ep->ExceptionRecord->ExceptionAddress;
        HMODULE hm = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(addr), &hm) &&
            hm) {
            char path[MAX_PATH];
            if (GetModuleFileNameA(hm, path, MAX_PATH)) {
                const char *slash = strrchr(path, '\\');
                strncpy_s(module, slash ? slash + 1 : path, _TRUNCATE);
            }
            offset = reinterpret_cast<unsigned long long>(addr) - reinterpret_cast<unsigned long long>(hm);
        }
    }
    FILE *f = _wfopen(txt, L"w");
    if (f) {
        fprintf(f, "GEOX %s closed unexpectedly\n", g_version);
        fprintf(f, "Time: %04d-%02d-%02d %02d:%02d:%02d\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        fprintf(f, "Kind: %s\n", kind);
        if (code)
            fprintf(f, "Error: 0x%08lX - %s\n", code, describe(code));
        if (detail && *detail)
            fprintf(f, "Detail: %s\n", detail);
        fprintf(f, "Where: %s + 0x%llX\n", module, offset);
        // Call stack (module!function+offset): tells the developers which code failed.
        if (ep && ep->ContextRecord) {
            HANDLE proc = GetCurrentProcess();
            SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
            SymInitialize(proc, nullptr, TRUE);
            CONTEXT ctx = *ep->ContextRecord;
            STACKFRAME64 frame{};
            frame.AddrPC.Offset = ctx.Rip;
            frame.AddrPC.Mode = AddrModeFlat;
            frame.AddrFrame.Offset = ctx.Rbp;
            frame.AddrFrame.Mode = AddrModeFlat;
            frame.AddrStack.Offset = ctx.Rsp;
            frame.AddrStack.Mode = AddrModeFlat;
            fprintf(f, "Stack:\n");
            for (int n = 0; n < 40; ++n) {
                if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx, nullptr, SymFunctionTableAccess64,
                                 SymGetModuleBase64, nullptr) ||
                    frame.AddrPC.Offset == 0)
                    break;
                const DWORD64 pc = frame.AddrPC.Offset;
                char mod[MAX_PATH] = "?";
                HMODULE hm = nullptr;
                if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       reinterpret_cast<LPCSTR>(pc), &hm) &&
                    hm) {
                    char path[MAX_PATH];
                    if (GetModuleFileNameA(hm, path, MAX_PATH)) {
                        const char *slash = strrchr(path, '\\');
                        strncpy_s(mod, slash ? slash + 1 : path, _TRUNCATE);
                    }
                }
                alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256] = {};
                auto *sym = reinterpret_cast<SYMBOL_INFO *>(buf);
                sym->SizeOfStruct = sizeof(SYMBOL_INFO);
                sym->MaxNameLen = 255;
                DWORD64 disp = 0;
                IMAGEHLP_LINE64 line{};
                line.SizeOfStruct = sizeof line;
                DWORD lineDisp = 0;
                if (SymFromAddr(proc, pc, &disp, sym)) {
                    if (SymGetLineFromAddr64(proc, pc, &lineDisp, &line))
                        fprintf(f, "  %s!%s+0x%llX (%s:%lu)\n", mod, sym->Name, disp, line.FileName, line.LineNumber);
                    else
                        fprintf(f, "  %s!%s+0x%llX\n", mod, sym->Name, disp);
                } else {
                    fprintf(f, "  %s+0x%llX\n", mod, hm ? pc - reinterpret_cast<DWORD64>(hm) : pc);
                }
            }
            SymCleanup(proc);
        }
        fprintf(f, "Last actions (oldest first):\n");
        const int next = g_next.load();
        for (int i = 0; i < kNotes; ++i) {
            const char *n = g_notes[(next + i) % kNotes];
            if (*n)
                fprintf(f, "  - %s\n", n);
        }
        fclose(f);
    }
    // Memory dump for the developers (small: threads + stacks).
    HANDLE hf = CreateFileW(dmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), ep, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), hf,
                          MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory), ep ? &mei : nullptr,
                          nullptr, nullptr);
        CloseHandle(hf);
    }
    // Show the report in a fresh GEOX process (this one is not safe to use any more).
    wchar_t cmd[2 * MAX_PATH + 64];
    swprintf(cmd, 2 * MAX_PATH + 64, L"\"%s\" --crash-report \"%s\"", g_exe, txt);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

LONG WINAPI onException(EXCEPTION_POINTERS *ep)
{
    writeReport(ep, "Crash", nullptr);
    TerminateProcess(GetCurrentProcess(), 1);
    return EXCEPTION_EXECUTE_HANDLER;
}

void onAbort(int)
{
    writeReport(nullptr, "Abort", "The program stopped itself after an internal error (abort).");
    TerminateProcess(GetCurrentProcess(), 3);
}

void onTerminate()
{
    char detail[300] = "Unhandled C++ exception.";
    if (auto e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception &x) {
            snprintf(detail, sizeof detail, "Unhandled exception: %s", x.what());
        } catch (...) {
        }
    }
    writeReport(nullptr, "Unhandled exception", detail);
    TerminateProcess(GetCurrentProcess(), 3);
}

QtMessageHandler g_prevHandler = nullptr;
void onQtMessage(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (type == QtWarningMsg || type == QtCriticalMsg)
        note(QStringLiteral("Qt: %1").arg(msg.left(180)));
    if (type == QtFatalMsg)
        writeReport(nullptr, "Fatal error", msg.left(280).toLocal8Bit().constData());
    if (g_prevHandler)
        g_prevHandler(type, ctx, msg);
}
#endif
} // namespace

QString crashDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/GEOX/GEOX/crashes");
}

void install(const QString &appVersion)
{
#ifdef Q_OS_WIN
    strncpy_s(g_version, appVersion.toLocal8Bit().constData(), _TRUNCATE);
    const QString dir = QDir::toNativeSeparators(crashDirectory());
    QDir().mkpath(crashDirectory());
    wcsncpy_s(g_dir, reinterpret_cast<const wchar_t *>(dir.utf16()), _TRUNCATE);
    const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    wcsncpy_s(g_exe, reinterpret_cast<const wchar_t *>(exe.utf16()), _TRUNCATE);
    SetUnhandledExceptionFilter(onException);
    std::signal(SIGABRT, onAbort);
    std::set_terminate(onTerminate);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    g_prevHandler = qInstallMessageHandler(onQtMessage);
    note(QStringLiteral("GEOX %1 started").arg(appVersion));
#else
    Q_UNUSED(appVersion);
#endif
}

void note(const QString &text)
{
    const QByteArray t = (QTime::currentTime().toString(QStringLiteral("HH:mm:ss ")) + text.simplified()).toUtf8();
    const int i = g_next.fetch_add(1) % kNotes;
    if (g_next.load() > 1000000)
        g_next = g_next.load() % kNotes;
    char *slot = g_notes[i];
    const int n = std::min<int>(t.size(), kNoteLen - 1);
    memcpy(slot, t.constData(), size_t(n));
    slot[n] = 0;
}

int showReport(const QString &reportFile)
{
    QFile f(reportFile);
    const QString report = f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QObject::tr("(the report could not be read)");
    auto line = [&report](const QString &key) {
        for (const QString &l : report.split(QLatin1Char('\n')))
            if (l.startsWith(key))
                return l.mid(key.size()).trimmed();
        return QString();
    };
    QDialog dlg;
    dlg.setWindowTitle(QObject::tr("GEOX closed unexpectedly"));
    dlg.setMinimumSize(620, 480);
    auto *v = new QVBoxLayout(&dlg);
    auto *title = new QLabel(QObject::tr("<h3>GEOX closed unexpectedly</h3>"), &dlg);
    v->addWidget(title);
    const QString error = line(QStringLiteral("Error:"));
    const QString detail = line(QStringLiteral("Detail:"));
    const QString where = line(QStringLiteral("Where:"));
    QString what = error.isEmpty() ? detail : error.section(QStringLiteral(" - "), 1);
    if (what.isEmpty())
        what = QObject::tr("Unknown error.");
    QString hint;
    if (where.contains(QLatin1String("gdal"), Qt::CaseInsensitive) || where.contains(QLatin1String("proj"), Qt::CaseInsensitive))
        hint = QObject::tr("It happened inside GDAL / PROJ (reading or projecting data). The data being opened may be damaged or unusual.");
    else if (where.contains(QLatin1String("Qt6"), Qt::CaseInsensitive))
        hint = QObject::tr("It happened in the user interface (Qt).");
    else if (where.startsWith(QLatin1String("GEOX"), Qt::CaseInsensitive))
        hint = QObject::tr("It happened in GEOX itself.");
    else if (where.contains(QLatin1String("nvoglv"), Qt::CaseInsensitive) || where.contains(QLatin1String("ig"), Qt::CaseInsensitive))
        hint = QObject::tr("It happened in the graphics driver. Updating the graphics driver may help.");
    auto *summary = new QLabel(QObject::tr("<b>What happened:</b> %1<br><b>Where:</b> %2%3<br><br>"
                                           "Your project file and geodatabases are not changed by a crash. Edits that were "
                                           "not saved are lost; the verified backups made before saving are kept.<br>"
                                           "Please send the report below (and the .dmp file in the crash folder) to the GEOX team.")
                                   .arg(what.toHtmlEscaped(), where.toHtmlEscaped(),
                                        hint.isEmpty() ? QString() : QStringLiteral("<br>") + hint.toHtmlEscaped()),
                               &dlg);
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(summary);
    auto *text = new QPlainTextEdit(report, &dlg);
    text->setReadOnly(true);
    v->addWidget(text, 1);
    auto *bb = new QDialogButtonBox(&dlg);
    QPushButton *restart = bb->addButton(QObject::tr("Restart GEOX"), QDialogButtonBox::AcceptRole);
    QPushButton *copy = bb->addButton(QObject::tr("Copy Details"), QDialogButtonBox::ActionRole);
    QPushButton *folder = bb->addButton(QObject::tr("Open Crash Folder"), QDialogButtonBox::ActionRole);
    bb->addButton(QDialogButtonBox::Close);
    v->addWidget(bb);
    QObject::connect(copy, &QPushButton::clicked, &dlg, [report] { QGuiApplication::clipboard()->setText(report); });
    QObject::connect(folder, &QPushButton::clicked, &dlg, [reportFile] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(reportFile).absolutePath()));
    });
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(restart, &QPushButton::clicked, &dlg, &QDialog::accept);
    if (qEnvironmentVariableIsSet("GEOX_SHOT")) { // documentation picture
        dlg.show();
        QApplication::processEvents();
        dlg.grab().save(qEnvironmentVariable("GEOX_SHOT"));
        return 0;
    }
    if (dlg.exec() == QDialog::Accepted)
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    return 0;
}

} // namespace cartova::crash
