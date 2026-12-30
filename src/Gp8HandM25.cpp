// Gp8HandM25.cpp - M2.5 Step 0 Guitar Pro 8 in-process handle (read-only M1 + guarded
// command-stack writes).
//
// Forked from hand\m2\src\Gp8HandM25.cpp (M2). m1/m2 files are untouched.
//
// Injected with LoadLibraryW into GuitarPro.exe (8.1.5.31, Qt 5.15.3, x64).
// DllMain only starts a worker thread. The worker waits for
// QCoreApplication::instance(), then queues work on the Qt GUI thread with
// QMetaObject::invokeMethod(..., Qt::QueuedConnection).
//
// IPC: named pipe \\.\pipe\gp8_hand_<pid>, one UTF-8 command per line, one JSON
// reply per line. The pipe server is serial (one connection at a time), with
// idle read timeout and bounded overlapped writes.
//
// Commands (all builds):
//   ping / help / list_windows / dump_tree [depth] / score_chain
//   score_summary [doc|-] [compact] [lint]
//   doc_state [doc|-] [lite] [mix|mix=<track>] [mix_compact] [tabs|tabs_compact] [compact]
//   mix_state [doc|-] [track|-] [compact]
//   set_stylesheet <doc> <f1> <f2> <f3> <f4> <f5> [compact]
//   read_bars <tracks|all> <bar_from> <bar_to> [document_id]
//   get_changes <document_id> <since_revision>
//   apply_edits <doc> <expected_rev> <request_id> <undo_policy>
//               <tracksSpec> <barFrom-barTo> <staffsSpec> <voicesSpec> <editsSpec>
//   undo <document_id> / redo <document_id> / stack_state <document_id>
//   backup <document_id> / save <document_id> [force] [clear_undo] [compact]
//   list_documents [compact] / activate_document <document_id> / close_document <document_id> [discard]
//
// Test-only commands (GP8M25_TEST_ONLY build, Gp8HandM25-test.dll):
//   test_macro_discard / test_macro_partial / test_macro_dep
//
// Write path (all through GPCore CommandStack, see gh:m2 ghidra-targets):
//   Score::setStringedNoteFret(index,string,fret,-3)  (existing note fret)
//   Score::setStringedNote(range,true/false,string,fret,-3,rv) (add/remove)
//   CommandStack::beginMacroCommand / endMacroCommand(true,true)
//
// Build: see build.bat (/MD so new/delete and std::string ABI are shared with
// Qt5Core.dll and GPCore.dll, which both depend on MSVCP140.dll).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QMetaObject>
#include <QtCore/QMetaProperty>
#include <QtCore/QVariant>
#include <fstream>
#include <QtWidgets/QAction>
#include <QtWidgets/QMenu>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QByteArray>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "version.lib")

#include "slices/gp8_rva_8_1_5_31.h"

// ---------------------------------------------------------------- logging

static void buildDefaultTempPath(wchar_t *out, size_t outCap, const wchar_t *subDir, const wchar_t *leaf)
{
    wchar_t tmp[512] = L"";
    DWORD tn = GetTempPathW(512, tmp);
    if (tn == 0 || tn >= 512) {
        wcscpy_s(tmp, L".\\");
    }
    wchar_t base[768] = L"";
    swprintf_s(base, L"%sgp8-m25", tmp);
    CreateDirectoryW(base, nullptr);
    if (subDir && subDir[0]) {
        wchar_t sub[896] = L"";
        swprintf_s(sub, L"%s\\%s", base, subDir);
        CreateDirectoryW(sub, nullptr);
        if (leaf && leaf[0]) {
            swprintf_s(out, outCap, L"%s\\%s", sub, leaf);
        } else {
            wcscpy_s(out, outCap, sub);
        }
    } else if (leaf && leaf[0]) {
        swprintf_s(out, outCap, L"%s\\%s", base, leaf);
    } else {
        wcscpy_s(out, outCap, base);
    }
}

static void initLogPath()
{
    static std::once_flag once;
    std::call_once(once, []() {
        wchar_t buf[1024];
        DWORD n = GetEnvironmentVariableW(L"GP8M25_LOG", buf, 1024);
        if (n > 0 && n < 1024) {
            wcscpy_s(g_logPath, buf);
        } else {
            buildDefaultTempPath(g_logPath, 1024, L"logs", L"hand-log.txt");
        }
    });
}

static std::string nowStamp()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[80];
    sprintf_s(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
              (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
              (unsigned)st.wMilliseconds);
    return std::string(buf);
}

static void logRaw(const std::string &line) noexcept
{
    try {
        initLogPath();
        std::lock_guard<std::mutex> lk(g_logMutex);
        HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return;
        DWORD wr = 0;
        LARGE_INTEGER sz;
        sz.QuadPart = 0;
        if (GetFileSizeEx(h, &sz) && sz.QuadPart == 0) {
            const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
            WriteFile(h, bom, 3, &wr, nullptr);
        }
        std::string full = line;
        full += "\r\n";
        WriteFile(h, full.data(), (DWORD)full.size(), &wr, nullptr);
        CloseHandle(h);
    } catch (...) {
    }
}

static void logf(const char *fmt, ...) noexcept
{
    try {
        va_list ap;
        va_start(ap, fmt);
        va_list ap2;
        va_copy(ap2, ap);
        int need = _vscprintf(fmt, ap);
        va_end(ap);
        std::string body;
        if (need > 0) {
            body.resize((size_t)need + 1);
            vsnprintf_s(&body[0], body.size(), _TRUNCATE, fmt, ap2);
            body.resize(strlen(body.c_str()));
        }
        va_end(ap2);
        logRaw(nowStamp() + " pid=" + std::to_string((unsigned long)GetCurrentProcessId()) +
               " tid=" + std::to_string((unsigned long)GetCurrentThreadId()) + " " + body);
    } catch (...) {
    }
}

// ---------------------------------------------------------------- helpers

static std::string toUtf8(const QString &s)
{
    QByteArray ba = s.toUtf8();
    return std::string(ba.constData(), (size_t)ba.size());
}

static void appendJsonEscaped(std::string &o, const std::string &s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':  o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\b': o += "\\b"; break;
        case '\f': o += "\\f"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                sprintf_s(b, sizeof(b), "\\u%04x", (unsigned)c);
                o += b;
            } else {
                o += (char)c;
            }
        }
    }
}

static std::string jsonEscape(const std::string &s)
{
    std::string o;
    o.reserve(s.size() + 8);
    appendJsonEscaped(o, s);
    return o;
}

static void appendJsonString(std::string &out, const std::string &s)
{
    out.push_back('"');
    appendJsonEscaped(out, s);
    out.push_back('"');
}

static std::string lowerCopy(const std::string &s)
{
    std::string o = s;
    for (size_t i = 0; i < o.size(); ++i)
        o[i] = (char)tolower((unsigned char)o[i]);
    return o;
}

static std::string ptrString(const void *p)
{
    char buf[40];
    sprintf_s(buf, sizeof(buf), "0x%p", p);
    return std::string(buf);
}

static std::string ptrString(uintptr_t p)
{
    return ptrString((const void *)p);
}

static std::string classNameOf(QObject *o)
{
    if (!o)
        return std::string();
    const QMetaObject *mo = o->metaObject();
    const char *cn = mo ? mo->className() : nullptr;
    return cn ? std::string(cn) : std::string();
}

// ------------------------------------------------------------ raw memory access
// SEH helpers contain only POD locals (no C++ objects requiring unwinding).

static bool safeCopy(void *dst, const void *src, size_t n) noexcept
{
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool readU64(uintptr_t addr, uint64_t &out) noexcept
{
    if (addr < 0x10000)
        return false;
    return safeCopy(&out, (const void *)addr, 8);
}

static bool readI32(uintptr_t addr, int32_t &out) noexcept
{
    if (addr < 0x10000)
        return false;
    return safeCopy(&out, (const void *)addr, 4);
}

static bool safeCallU32(uintptr_t fnAddr, const void *self, uint32_t &out) noexcept
{
    __try {
        out = ((uint32_t (__cdecl *)(const void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallI32(uintptr_t fnAddr, const void *self, int32_t &out) noexcept
{
    __try {
        out = ((int32_t (__cdecl *)(const void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallPtr(uintptr_t fnAddr, const void *self, uintptr_t &out) noexcept
{
    __try {
        out = ((uintptr_t (__cdecl *)(const void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallPtrNoArg(uintptr_t fnAddr, uintptr_t &out) noexcept
{
    __try {
        out = ((uintptr_t (__cdecl *)(void))fnAddr)();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallBool(uintptr_t fnAddr, const void *self, bool &out) noexcept
{
    __try {
        uint8_t b = ((uint8_t (__cdecl *)(const void *))fnAddr)(self);
        out = (b != 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallBoolU32(uintptr_t fnAddr, const void *self, uint32_t arg, bool &out) noexcept
{
    __try {
        uint8_t b = ((uint8_t (__cdecl *)(const void *, uint32_t))fnAddr)(self, arg);
        out = (b != 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidPtr2(uintptr_t fnAddr, void *self, const void *a, const void *b) noexcept
{
    __try {
        ((void (__cdecl *)(void *, const void *, const void *))fnAddr)(self, a, b);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallFloatU32(uintptr_t fnAddr, const void *self, uint32_t arg, float &out) noexcept
{
    __try {
        out = ((float (__cdecl *)(const void *, uint32_t))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallPtrU32(uintptr_t fnAddr, const void *self, uint32_t arg, uintptr_t &out) noexcept
{
    __try {
        out = ((uintptr_t (__cdecl *)(const void *, uint32_t))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallFloat(uintptr_t fnAddr, const void *self, float &out) noexcept
{
    __try {
        out = ((float (__cdecl *)(const void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// MSVC x64 member with hidden sret: RCX = this, RDX = out buffer, R8 = u32 arg.
static bool safeCallHiddenSecondU32(uintptr_t fnAddr, const void *self, void *outBuf, uint32_t arg) noexcept
{
    __try {
        ((void (__cdecl *)(const void *, void *, uint32_t))fnAddr)(self, outBuf, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// MSVC x64: RCX = this, RDX = u32 value, R8 = out/vector pointer.
static bool safeCallVoidU32Ptr(uintptr_t fnAddr, const void *self, uint32_t a, void *out) noexcept
{
    __try {
        ((void (__cdecl *)(const void *, uint32_t, void *))fnAddr)(self, a, out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Out buffer is the second argument (MSVC x64: RCX = this, RDX = out).
static bool safeCallHiddenSecond(uintptr_t fnAddr, const void *self, void *outBuf) noexcept
{
    __try {
        ((void (__cdecl *)(const void *, void *))fnAddr)(self, outBuf);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallDouble(uintptr_t fnAddr, const void *self, double &out) noexcept
{
    __try {
        out = ((double (__cdecl *)(const void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoid(uintptr_t fnAddr, void *self) noexcept
{
    __try {
        ((void (__cdecl *)(void *))fnAddr)(self);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidBool(uintptr_t fnAddr, void *self, bool arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, bool))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidI32(uintptr_t fnAddr, void *self, int32_t arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, int32_t))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidU32(uintptr_t fnAddr, void *self, uint32_t arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, uint32_t))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidFloat(uintptr_t fnAddr, void *self, float arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, float))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidDouble(uintptr_t fnAddr, void *self, double arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, double))fnAddr)(self, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidPtrI32(uintptr_t fnAddr, void *self, void *p, int32_t v) noexcept
{
    __try {
        ((void (__cdecl *)(void *, void *, int32_t))fnAddr)(self, p, v);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallVoidU32I32(uintptr_t fnAddr, void *self, uint32_t a, int32_t b) noexcept
{
    __try {
        ((void (__cdecl *)(void *, uint32_t, int32_t))fnAddr)(self, a, b);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Free function returning UDT by value: RCX = sret outBuf, EDX = int arg.
static bool safeCallHiddenFirstI32(uintptr_t fnAddr, void *outBuf, int32_t arg) noexcept
{
    __try {
        ((void (__cdecl *)(void *, int32_t))fnAddr)(outBuf, arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallI32Ptr(uintptr_t fnAddr, const void *arg, int32_t &out) noexcept
{
    __try {
        out = ((int32_t (__cdecl *)(const void *))fnAddr)(arg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeReadQObjectClassName(uintptr_t objAddr, char *buf, size_t cap) noexcept
{
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    if (objAddr < 0x10000) return false;
    __try {
        QObject *obj = reinterpret_cast<QObject *>(objAddr);
        const QMetaObject *mo = obj->metaObject();
        const char *cn = mo ? mo->className() : nullptr;
        if (!cn) return false;
        strncpy_s(buf, cap, cn, _TRUNCATE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        buf[0] = '\0';
        return false;
    }
}

static uintptr_t moduleBase(const wchar_t *name)
{
    HMODULE h = name ? GetModuleHandleW(name) : GetModuleHandleW(nullptr);
    return (uintptr_t)h;
}

// ------------------------------------------------------------ Qt/score helpers

struct VecRaw {
    uint64_t begin = 0;
    uint64_t end = 0;
    uint64_t cap = 0;
};

static bool readVecRaw(uintptr_t vecAddr, VecRaw &v) noexcept
{
    if (vecAddr < 0x10000)
        return false;
    if (!safeCopy(&v, (const void *)vecAddr, sizeof(VecRaw)))
        return false;
    if (v.end < v.begin)
        return false;
    uint64_t bytes = v.end - v.begin;
    if (bytes > (uint64_t)64 * 4000000ULL)
        return false;
    return true;
}

static size_t vecCount16(const VecRaw &v)
{
    return (size_t)((v.end - v.begin) / 16);
}

static bool readSharedPtrRaw(uint64_t vecBegin, size_t index, uintptr_t &raw,
                             uintptr_t *ctrl = nullptr) noexcept
{
    if (vecBegin < 0x10000)
        return false;
    uint64_t pair[2] = {0, 0};
    if (!safeCopy(pair, (const void *)(vecBegin + (uint64_t)index * 16), 16))
        return false;
    raw = (uintptr_t)pair[0];
    if (ctrl)
        *ctrl = (uintptr_t)pair[1];
    return true;
}

static std::string utf16ToUtf8(const uint16_t *w, size_t n)
{
    if (!w || n == 0)
        return std::string();
    std::string out;
    int need = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)w, (int)n,
                                   nullptr, 0, nullptr, nullptr);
    if (need > 0) {
        out.resize((size_t)need);
        WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)w, (int)n,
                            &out[0], need, nullptr, nullptr);
    }
    return out;
}

// Reads a Qt5 QString object (8-byte d pointer) at qstringAddr.
static bool readQStringValue(uintptr_t qstringAddr, std::string &out)
{
    uint64_t d = 0;
    if (!readU64(qstringAddr, d)) {
        out.clear();
        return false;
    }
    if (d < 0x10000) {
        out.clear();
        return true;
    }
    int32_t size = 0;
    int64_t off = 0;
    if (!safeCopy(&size, (const void *)(d + 4), 4)) {
        out.clear();
        return false;
    }
    if (!safeCopy(&off, (const void *)(d + 16), 8)) {
        out.clear();
        return false;
    }
    if (size < 0 || size > 20000 || off < 0 || off > 0x100000) {
        out.clear();
        return false;
    }
    if (size == 0) {
        out.clear();
        return true;
    }
    std::vector<uint16_t> w((size_t)size);
    if (!safeCopy(w.data(), (const void *)(d + (uint64_t)off), (size_t)size * 2)) {
        out.clear();
        return false;
    }
    out = utf16ToUtf8(w.data(), w.size());
    return true;
}

// MSVC 2019+ std::string layout: char[16] SSO union + size@16 + cap@24 (32 B).
static bool readMsvcString(uintptr_t addr, std::string &out) noexcept
{
    unsigned char raw[32];
    out.clear();
    if (addr < 0x10000 || !safeCopy(raw, (const void *)addr, 32))
        return false;
    uint64_t sz = 0, res = 0;
    memcpy(&sz, raw + 16, 8);
    memcpy(&res, raw + 24, 8);
    if (sz > ((uint64_t)1 << 20))
        return false;
    if (sz == 0)
        return true;
    try { out.resize((size_t)sz); } catch (...) { return false; }
    if (res >= 16) {
        uint64_t ptr = 0;
        memcpy(&ptr, raw, 8);
        if (!safeCopy(&out[0], (const void *)ptr, (size_t)sz)) {
            out.clear();
            return false;
        }
    } else {
        if (sz > 16) {
            out.clear();
            return false;
        }
        memcpy(&out[0], raw, (size_t)sz);
    }
    return true;
}

// ------------------------------------------------------------ document views

struct ViewSearch {
    int count = 0;
    QWidget *best = nullptr;
    bool bestCurrent = false;
    bool bestVisible = false;
    int bestScore = -1;
};

struct DocumentTab {
    QWidget *view = nullptr;
    QStackedWidget *stack = nullptr;
    QWidget *page = nullptr;
    int index = -1;
    bool current = false;
    bool visible = false;
};

static ViewSearch searchDocumentViews(std::vector<DocumentTab> *tabs = nullptr)
{
    ViewSearch s;
    const QList<QWidget *> ws = QApplication::allWidgets();
    for (QWidget *w : ws) {
        if (!w)
            continue;
        std::string cn = classNameOf(w);
        if (cn != "gp::gui::IDocumentView" && cn != "gp::base::DocumentView")
            continue;
        s.count++;
        DocumentTab tab;
        tab.view = w;
        tab.visible = w->isVisible();
        // The document may be wrapped in a page widget. Only the nearest
        // containing stack selects the document, not an outer workspace stack.
        for (QWidget *page = w; page && page->parentWidget(); page = page->parentWidget()) {
            auto *stack = qobject_cast<QStackedWidget *>(page->parentWidget());
            if (!stack) continue;
            int index = stack->indexOf(page);
            if (index < 0) continue;
            tab.stack = stack;
            tab.page = page;
            tab.index = index;
            tab.current = stack->currentWidget() == page;
            break;
        }
        if (tabs) tabs->push_back(tab);
        int sc = (tab.current ? 2 : 0) + (tab.visible ? 1 : 0);
        if (sc > s.bestScore) {
            s.bestScore = sc;
            s.best = w;
            s.bestCurrent = tab.current;
            s.bestVisible = tab.visible;
        }
    }
    return s;
}

static std::string mainWindowTitle()
{
    const QList<QWidget *> ws = QApplication::topLevelWidgets();
    for (QWidget *w : ws) {
        if (w && classNameOf(w) == "gp::gui::MainWindow")
            return toUtf8(w->windowTitle());
    }
    return std::string();
}

struct ChainInfo {
    bool ok = false;
    std::string error;
    int viewCount = 0;
    QWidget *view = nullptr;
    uintptr_t viewPtr = 0;
    bool viewVisible = false;
    bool viewCurrent = false;
    std::string viewClass;
    std::string viewObjectName;
    uintptr_t impl = 0;
    uintptr_t idoc = 0;
    uintptr_t idocCtrl = 0;
    uintptr_t data = 0;
    uintptr_t score = 0;
    uintptr_t scoreCtrl = 0;
};

static bool resolveViewChain(ChainInfo &ci, QWidget *view)
{
    if (!view) {
        ci.error = "no_document_view";
        return false;
    }
    ci.view = view;
    ci.viewPtr = (uintptr_t)view;
    ci.viewClass = classNameOf(view);
    ci.viewObjectName = toUtf8(view->objectName());

    uint64_t impl = 0, idoc = 0, idocCtrl = 0, data = 0, score = 0, scoreCtrl = 0;
    if (!readU64(ci.viewPtr + 0x30, impl) || impl < 0x10000) {
        ci.error = "impl_null_or_unreadable";
        return false;
    }
    ci.impl = (uintptr_t)impl;
    if (!readU64(ci.impl + 0x98, idoc)) {
        ci.error = "idoc_slot_unreadable";
        return false;
    }
    readU64(ci.impl + 0xa0, idocCtrl);
    ci.idoc = (uintptr_t)idoc;
    ci.idocCtrl = (uintptr_t)idocCtrl;
    if (ci.idoc < 0x10000) {
        ci.error = "idoc_null";
        return false;
    }
    if (!readU64(ci.idoc + 0x10, data) || data < 0x10000) {
        ci.error = "data_null_or_unreadable";
        return false;
    }
    ci.data = (uintptr_t)data;
    if (!readU64(ci.data + 0x68, score)) {
        ci.error = "score_slot_unreadable";
        return false;
    }
    readU64(ci.data + 0x70, scoreCtrl);
    ci.score = (uintptr_t)score;
    ci.scoreCtrl = (uintptr_t)scoreCtrl;
    if (ci.score < 0x10000) {
        ci.error = "score_null";
        return false;
    }
    ci.ok = true;
    return true;
}

static bool resolveChain(ChainInfo &ci, std::vector<DocumentTab> *tabs = nullptr)
{
    ViewSearch vs = searchDocumentViews(tabs);
    ci.viewCount = vs.count;
    ci.viewVisible = vs.bestVisible;
    ci.viewCurrent = vs.bestCurrent;
    return resolveViewChain(ci, vs.best);
}

// ---------------------------------------------------------- document identity
// A documentId is assigned per (view object, idoc, score) triple: the view
// pointer plus a monotonically increasing session sequence. A QObject::destroyed
// listener removes the entry so a reused heap address cannot be mistaken for the
// old document. Raw Score* values are never used after the request that resolved
// them.

struct DocIdentity {
    uintptr_t viewPtr = 0;
    uintptr_t idoc = 0;
    uintptr_t score = 0;
    std::string docId;
};

static std::mutex g_docMutex;
static std::map<uintptr_t, DocIdentity> g_docMap;
static uint64_t g_docSeq = 0;

// forward decls for snapshot cache
static void invalidateDocCache(const std::string &docId);

static void onDocumentWidgetDestroyed(QObject *obj)
{
    try {
        uintptr_t p = (uintptr_t)obj;
        std::string removedId;
        {
            std::lock_guard<std::mutex> lk(g_docMutex);
            auto it = g_docMap.find(p);
            if (it != g_docMap.end()) {
                removedId = it->second.docId;
                g_docMap.erase(it);
            }
        }
        if (!removedId.empty()) {
            invalidateDocCache(removedId);
            logf("doc: view %p destroyed; documentId=%s removed", (const void *)p, removedId.c_str());
        }
    } catch (...) {
    }
}

static std::string ensureDocumentId(QWidget *view, uintptr_t idoc, uintptr_t score)
{
    uintptr_t vp = (uintptr_t)view;
    std::string newId;
    std::string oldId;
    {
        std::lock_guard<std::mutex> lk(g_docMutex);
        auto it = g_docMap.find(vp);
        if (it != g_docMap.end() && it->second.idoc == idoc && it->second.score == score)
            return it->second.docId;
        if (it != g_docMap.end()) {
            // Same QWidget address, different document internals: treat as a new
            // document instance and drop the old identity.
            oldId = it->second.docId;
            g_docMap.erase(it);
        }
        ++g_docSeq;
        char buf[64];
        sprintf_s(buf, sizeof(buf), "d%llu-%llx", (unsigned long long)g_docSeq,
                  (unsigned long long)vp);
        DocIdentity di;
        di.viewPtr = vp;
        di.idoc = idoc;
        di.score = score;
        di.docId = buf;
        newId = di.docId;
        g_docMap[vp] = di;
    }
    if (!oldId.empty())
        invalidateDocCache(oldId);
    // Runs on the GUI thread; no destruction can interleave between the map
    // update above and this connect call.
    QObject::connect(view, &QObject::destroyed, view,
                     [](QObject *o) { onDocumentWidgetDestroyed(o); });
    logf("doc: assigned documentId=%s view=%p idoc=%p score=%p", newId.c_str(),
         (const void *)vp, (const void *)idoc, (const void *)score);
    return newId;
}

// ------------------------------------------------------- track names helper
// Score::tracksName() returns vector<string> by value. Hidden return pointer is
// RDX (this stays in RCX). The returned vector is intentionally NOT destroyed
// (same policy as hand\score-access; read-only probe, small bounded leak).

static bool readTracksNames(uintptr_t gpcoreBase, uintptr_t score,
                            std::vector<std::string> &names, std::string &err)
{
    unsigned char buf[24];
    memset(buf, 0, sizeof(buf));
    if (!safeCallHiddenSecond(gpcoreBase + RVA_SCORE_TRACKSNAME, (const void *)score, buf)) {
        err = "tracksName_call_failed";
        return false;
    }
    VecRaw v;
    memcpy(&v, buf, sizeof(VecRaw));
    if (v.end < v.begin || (v.end - v.begin) > (uint64_t)64 * 100000 ||
        ((v.end - v.begin) % 32) != 0) {
        err = "tracksName_bad_vector";
        return false;
    }
    size_t n = (size_t)((v.end - v.begin) / 32);
    names.clear();
    for (size_t i = 0; i < n; ++i) {
        std::string s;
        readMsvcString((uintptr_t)(v.begin + (uint64_t)i * 32), s);
        names.push_back(s);
    }
    return true;
}

static std::string stripTrackIndexPrefix(const std::string &raw, size_t index)
{
    std::string prefix = std::to_string(index) + " - ";
    if (raw.size() >= prefix.size() && raw.compare(0, prefix.size(), prefix) == 0)
        return raw.substr(prefix.size());
    return raw;
}

// ------------------------------------------------------- M2.5 read helpers
// RVA/field evidence: m1\fields\m1-read-field-inventory.md + hand\m25\step0-report.md.
// All calls run on the Qt GUI thread inside buildSnapshot (reads only).

struct StaffTuningMeta {
    std::string name;
    uint32_t stringCount = 0;
    std::vector<int32_t> midiNumbers;
    bool ok = false;
};

static bool readMasterTrackPtr(uintptr_t gpcoreBase, uintptr_t score, uintptr_t &mt)
{
    mt = 0;
    uint64_t model = 0;
    if (!readU64(score + 0x38, model) || model < 0x10000)
        return false;
    uintptr_t ref = 0;
    if (!safeCallPtr(gpcoreBase + RVA_SCOREMODEL_MASTERTRACK, (const void *)(uintptr_t)model, ref) ||
        ref < 0x10000)
        return false;
    uint64_t mtv = 0;
    if (!readU64(ref, mtv) || mtv < 0x10000)
        return false;
    mt = (uintptr_t)mtv;
    return true;
}

static bool readMasterBarPtrs(uintptr_t gpcoreBase, uintptr_t score, std::vector<uintptr_t> &out)
{
    out.clear();
    uintptr_t mt = 0;
    if (!readMasterTrackPtr(gpcoreBase, score, mt))
        return false;
    uintptr_t vecRef = 0;
    if (!safeCallPtr(gpcoreBase + RVA_MASTERTRACK_MASTERBARS, (const void *)(uintptr_t)mt, vecRef) ||
        vecRef < 0x10000)
        return false;
    VecRaw v;
    if (!readVecRaw(vecRef, v))
        return false;
    size_t n = vecCount16(v);
    if (n > 100000)
        return false;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uintptr_t mb = 0;
        if (!readSharedPtrRaw(v.begin, i, mb) || mb < 0x10000)
            return false;
        out.push_back(mb);
    }
    return true;
}

struct TempoAutomationSample {
    uint32_t barIndex = 0; // raw 0-based MasterBar index
    uint32_t bar = 0;      // 1-based global bar = barIndex + 1
    float position = 0;    // raw position (units not verified)
    float value = 0;       // raw tempo value in 'unit'
    int32_t unit = -1;     // TempoUnit 0..5
    std::string unitName;
    float quarterTempo = 0; // TempoAutomation::quarterTempo() const
    bool quarterOk = false;
    bool linear = false;    // Automation::isLinear()  (Batch 2-B2 readback)
    bool visible = true;    // Automation::isVisible()
    bool flagsOk = false;
};

static std::string tempoUnitName(int32_t u)
{
    switch (u) {
    case 0: return "None";
    case 1: return "Eighth";
    case 2: return "Quarter";
    case 3: return "QuarterDotted";
    case 4: return "Half";
    case 5: return "HalfDotted";
    default: return "Unknown";
    }
}

// Read MasterTrack Tempo automations without calling tempoValue/tempoUnit/tempoManager
// (those may create a default automation or run MasterTrack::update). Uses
// AutomationContainerProxy::getAutomations(Type=0x200, vector*) on MasterTrack+0x10.
// The returned vector of shared_ptr is intentionally not destroyed (bounded refcount
// leak, same read-only probe policy as tracksName); automation objects stay alive.
static bool readTempoAutomations(uintptr_t gpcoreBase, uintptr_t mt,
                                 std::vector<TempoAutomationSample> &out,
                                 std::string &detail)
{
    out.clear();
    detail.clear();
    if (gpcoreBase < 0x10000 || mt < 0x10000) {
        detail = "mastertrack_missing";
        return false;
    }
    // The AutomationContainerProxy base offset is documented as MasterTrack+0x10
    // (RTTI mdisp=16), but probe nearby/dereferenced candidates defensively: a wrong
    // 'this' is caught by SEH and costs one failed read (read-only, no writes).
    uintptr_t p10 = 0, p20 = 0, p118 = 0;
    readU64(mt + 0x10, p10);
    readU64(mt + 0x20, p20);
    readU64(mt + 0x118, p118);
    uintptr_t cand[16];
    int nc = 0;
    auto addCand = [&](uintptr_t c) {
        if (c < 0x10000) return;
        for (int i = 0; i < nc; ++i)
            if (cand[i] == c) return;
        cand[nc++] = c;
    };
    // Dynamic probe (2026-12-17): on 8.1.5.31 getAutomations expects this = MasterTrack*;
    // MasterTrack+0x10 raises (caught by SEH), so mt is tried first and kept as fallback probe.
    addCand(mt);
    addCand(mt + 0x10);
    addCand(p10);
    addCand(p10 + 0x10);
    addCand(mt + 0x18);
    addCand(mt + 0x20);
    addCand(p20);
    addCand(p20 + 0x10);
    addCand(p118);
    addCand(p118 + 0x10);
    addCand(mt + 0x8);
    VecRaw av;
    av.begin = av.end = av.cap = 0;
    bool called = false;
    int usedCand = -1;
    for (int ci = 0; ci < nc; ++ci) {
        VecRaw trial;
        trial.begin = trial.end = trial.cap = 0;
        if (!safeCallVoidU32Ptr(gpcoreBase + RVA_AUTOMATIONPROXY_GETAUTOMATIONS,
                                (const void *)cand[ci], 0x200u, &trial))
            continue;
        if (trial.end < trial.begin)
            continue;
        uint64_t tb = trial.end - trial.begin;
        if (tb > 64u * 100000u)
            continue;
        called = true;
        usedCand = ci;
        av = trial;
        if (tb > 0)
            break; // prefer a non-empty vector
    }
    if (!called) {
        detail = "getautomations_call_failed";
        return false;
    }
    detail = "tempo_automations_ok";
    logf("tempo: getAutomations ok via candidate %d", usedCand);
    uint64_t bytes = av.end - av.begin;
    size_t n = (size_t)(bytes / 16);
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        uintptr_t ap = 0;
        if (!readSharedPtrRaw(av.begin, i, ap) || ap < 0x10000) {
            detail = "tempo_automation_ptr_invalid";
            out.clear();
            return false;
        }
        TempoAutomationSample ts;
        uint32_t bi = 0;
        float pos = 0, val = 0, q = 0;
        int32_t unit = -1;
        bool ok = safeCallU32(gpcoreBase + RVA_AUTOMATION_BARINDEX, (const void *)ap, bi) &&
                  safeCallFloat(gpcoreBase + RVA_AUTOMATION_POSITION, (const void *)ap, pos) &&
                  safeCallFloat(gpcoreBase + RVA_AUTOMATION_VALUE, (const void *)ap, val) &&
                  safeCallI32(gpcoreBase + RVA_TEMPOAUTO_UNIT, (const void *)ap, unit);
        if (!ok) {
            detail = "tempo_automation_field_read_failed";
            out.clear();
            return false;
        }
        ts.barIndex = bi;
        ts.bar = bi + 1;
        ts.position = pos;
        ts.value = val;
        ts.unit = unit;
        ts.unitName = tempoUnitName(unit);
        if (safeCallFloat(gpcoreBase + RVA_TEMPOAUTO_QUARTER, (const void *)ap, q)) {
            ts.quarterTempo = q;
            ts.quarterOk = true;
        }
        {
            bool lin = false, vis = false;
            bool lok = safeCallBool(gpcoreBase + RVA_AUTOMATION_LINEAR, (const void *)ap, lin);
            bool vok = safeCallBool(gpcoreBase + RVA_AUTOMATION_VISIBLE, (const void *)ap, vis);
            if (lok) ts.linear = lin;
            if (vok) ts.visible = vis;
            ts.flagsOk = lok && vok;
        }
        out.push_back(ts);
    }
    std::sort(out.begin(), out.end(), [](const TempoAutomationSample &a, const TempoAutomationSample &b) {
        if (a.barIndex != b.barIndex) return a.barIndex < b.barIndex;
        return a.position < b.position;
    });
    return true;
}

// ---- Batch 2-B2 helpers: read ALL MasterTrack automations (Tempo + SyncPoint/Sound/etc.)
// with real std::shared_ptr ownership so the vector can be passed to
// Score::modifyMasterTrackAutomations (which needs the full container).
static bool readAllMasterAutomations(uintptr_t gpcoreBase, uintptr_t score,
                                     std::vector<std::shared_ptr<void>> &out)
{
    out.clear();
    uintptr_t mt = 0;
    if (!readMasterTrackPtr(gpcoreBase, score, mt))
        return false;
    typedef void (__cdecl *GetAllFn)(void *, void *);
    ((GetAllFn)(gpcoreBase + RVA_AUTOMATIONPROXY_GETALL))((void *)mt, (void *)&out);
    return true;
}

// Digest of every non-Tempo automation (type/bar/position/value/linear/visible), sorted.
// Used to prove modifyMasterTrackAutomations (full-container replace) kept them intact.
static std::string automationOtherDigest(uintptr_t gpcoreBase, uintptr_t score, bool &ok)
{
    ok = false;
    std::vector<std::shared_ptr<void>> all;
    if (!readAllMasterAutomations(gpcoreBase, score, all))
        return std::string();
    std::vector<std::string> parts;
    for (size_t i = 0; i < all.size(); ++i) {
        void *ap = all[i].get();
        if (!ap) continue;
        int32_t ty = 0;
        if (!safeCallI32(gpcoreBase + RVA_AUTOMATION_TYPE, ap, ty))
            return std::string();
        if (ty == 0x200) continue;
        uint32_t bi = 0; float pos = 0, val = 0; bool lin = false, vis = false;
        if (!safeCallU32(gpcoreBase + RVA_AUTOMATION_BARINDEX, ap, bi) ||
            !safeCallFloat(gpcoreBase + RVA_AUTOMATION_POSITION, ap, pos) ||
            !safeCallFloat(gpcoreBase + RVA_AUTOMATION_VALUE, ap, val) ||
            !safeCallBool(gpcoreBase + RVA_AUTOMATION_LINEAR, ap, lin) ||
            !safeCallBool(gpcoreBase + RVA_AUTOMATION_VISIBLE, ap, vis))
            return std::string();
        char buf[192];
        snprintf(buf, sizeof(buf), "%d:%u:%.9g:%.9g:%d:%d",
                 (int)ty, (unsigned)bi, (double)pos, (double)val, lin ? 1 : 0, vis ? 1 : 0);
        parts.push_back(buf);
    }
    std::sort(parts.begin(), parts.end());
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        out += parts[i];
        out.push_back(';');
    }
    ok = true;
    return out;
}

static bool readRationalPair(uintptr_t amutilsBase, uintptr_t r, int32_t &num, int32_t &den)
{
    if (amutilsBase < 0x10000 || r < 0x10000)
        return false;
    int32_t n = 0, d = 0;
    if (!safeCallI32(amutilsBase + RVA_AMUTILS_NUMERATOR, (const void *)r, n))
        return false;
    if (!safeCallI32(amutilsBase + RVA_AMUTILS_DENOMINATOR, (const void *)r, d))
        return false;
    if (d == 0)
        return false;
    num = n;
    den = d;
    return true;
}

// Canonical note-value name derived from the duration rational + dots + tuplet
// (does not depend on the raw RhythmValue::Value enum mapping). Offsets are
// all in whole-note units, e.g. quarter = 1/4, dotted eighth = 3/16.
static std::string rhythmNameFromDuration(int32_t num, int32_t den, uint32_t dots, bool hasTuplet,
                                          uint8_t tupNum, uint8_t tupDen,
                                          bool hasSecondary = false, uint8_t secNum = 0, uint8_t secDen = 0)
{
    if (den <= 0 || num <= 0)
        return "unknown";
    int64_t n = num, d = den;
    // Undo tuplets: base = duration * primaryNum/primaryDen * secondaryNum/secondaryDen.
    if (hasTuplet && tupNum > 0 && tupDen > 0) {
        n *= (int64_t)tupNum;
        d *= (int64_t)tupDen;
    }
    if (hasSecondary && secNum > 0 && secDen > 0) {
        n *= (int64_t)secNum;
        d *= (int64_t)secDen;
    }
    // Undo dots: dots=1 => 3/2, dots=2 => 7/4, dots=3 => 15/8.
    if (dots > 0) {
        if (dots == 1) { n *= 2; d *= 3; }       // base = duration / (3/2) = duration * 2/3
        else if (dots == 2) { n *= 4; d *= 7; }  // base = duration / (7/4) = duration * 4/7
        else if (dots == 3) { n *= 8; d *= 15; } // base = duration / (15/8)
        else return "unknown";
    }
    if (d == 0) return "unknown";
    // Reduce n/d by gcd.
    int64_t a = n < 0 ? -n : n, b = d;
    while (b) { int64_t t = a % b; a = b; b = t; }
    if (a > 0) { n /= a; d /= a; }
    if (n == 1) {
        switch (d) {
        case 1: return "whole";
        case 2: return "half";
        case 4: return "quarter";
        case 8: return "eighth";
        case 16: return "16th";
        case 32: return "32nd";
        case 64: return "64th";
        case 128: return "128th";
        default: break;
        }
    }
    return "unknown";
}

static std::string tripletFeelNameFromRaw(uintptr_t gpcoreBase, uint32_t raw)
{
    // static QString MasterBar::tripletFeelToQString(TripletFeel) -- returns by value.
    // Called only on the GUI thread; a crash is contained by runGuiTaskSeh.
    typedef QString (__cdecl *Fn)(uint32_t);
    Fn fn = (Fn)(gpcoreBase + RVA_MASTERBAR_TFTOQSTRING);
    QString q = fn(raw);
    std::string out = toUtf8(q);
    if (out.empty())
        out = "unknown_" + std::to_string((unsigned long)raw);
    return out;
}

static bool readTuningMeta(uintptr_t gpcoreBase, uintptr_t staff, StaffTuningMeta &out)
{
    uintptr_t tun = 0;
    if (!safeCallPtr(gpcoreBase + RVA_STAFF_TUNING, (const void *)staff, tun) || tun < 0x10000)
        return false;
    uint32_t sc = 0;
    if (!safeCallU32(gpcoreBase + RVA_TUNING_STRINGCOUNT, (const void *)tun, sc))
        return false;
    uintptr_t namePtr = 0;
    if (safeCallPtr(gpcoreBase + RVA_TUNING_NAME, (const void *)tun, namePtr) && namePtr >= 0x10000)
        readMsvcString(namePtr, out.name);
    uintptr_t vecPtr = 0;
    if (safeCallPtr(gpcoreBase + RVA_TUNING_MIDINUMBERS, (const void *)tun, vecPtr) && vecPtr >= 0x10000) {
        VecRaw v;
        if (readVecRaw(vecPtr, v)) {
            uint64_t bytes = v.end - v.begin;
            if (bytes <= (uint64_t)4 * 64 && (bytes % 4) == 0) {
                size_t n = (size_t)(bytes / 4);
                out.midiNumbers.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    int32_t m = 0;
                    if (safeCopy(&m, (const void *)(v.begin + (uint64_t)i * 4), 4))
                        out.midiNumbers.push_back(m);
                    else
                        break;
                }
            }
        }
    }
    out.stringCount = sc;
    out.ok = true;
    return true;
}

#include "slices/gp8_snapshot_diff.inl"
// ------------------------------------------------------------ GUI dispatch

struct GuiTask {
    std::mutex m;
    std::string resp;
    std::atomic<bool> done{false};
    HANDLE evt = nullptr;
    std::function<std::string()> fn;

    GuiTask() { evt = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
    ~GuiTask()
    {
        if (evt)
            CloseHandle(evt);
    }
};

static void guiTaskEntry(void *ctx) noexcept
{
    GuiTask *t = (GuiTask *)ctx;
    std::string r;
    try {
        r = t->fn ? t->fn() : std::string("{\"ok\":false,\"error\":\"no_fn\"}");
    } catch (const std::exception &e) {
        r = std::string("{\"ok\":false,\"error\":\"gui_exception\",\"detail\":") + jsonStrOrNull(true, e.what()) + "}";
    } catch (...) {
        r = "{\"ok\":false,\"error\":\"gui_exception\"}";
    }
    try {
        std::lock_guard<std::mutex> lk(t->m);
        t->resp = std::move(r);
    } catch (...) {
    }
}

// Separates the __try frame (POD locals only) from C++ object unwinding.
static bool runGuiTaskSeh(void (*entry)(void *), void *ctx) noexcept
{
    __try {
        entry(ctx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// request_id -> undo record, used by gp8_undo {request_id} for whole-request rollback.
struct RequestUndoRecord {
    std::string docId;
    unsigned undoCountBefore = 0;
    unsigned undoSteps = 0;
    unsigned undoCountAfter = 0;
    unsigned maximumUndo = 0;
    std::string revisionBefore;
    std::string revisionAfter;
    bool completed = false;
    bool inFlight = false;
    bool uncertain = false;
    bool failed = false;      // completed with an error (rolled back or rejected after write start)
    bool undoHistoryInvalidated = false;
    std::string outcome;      // "committed" | "rolled_back" | "uncertain" | "in_flight" | "failed"
};
static std::mutex g_reqRecMutex;
static std::map<std::string, RequestUndoRecord> g_reqRecords;
static std::deque<std::string> g_reqRecOrder;
static const size_t kMaxReqRecords = 32;

static void recordRequestProgress(const std::string &requestId, const RequestUndoRecord &rec)
{
    std::lock_guard<std::mutex> lk(g_reqRecMutex);
    if (g_reqRecords.find(requestId) == g_reqRecords.end())
        g_reqRecOrder.push_back(requestId);
    g_reqRecords[requestId] = rec;
    while (g_reqRecOrder.size() > kMaxReqRecords) {
        std::string old = g_reqRecOrder.front();
        g_reqRecOrder.pop_front();
        g_reqRecords.erase(old);
    }
}

static bool findRequestRecord(const std::string &requestId, RequestUndoRecord &out)
{
    std::lock_guard<std::mutex> lk(g_reqRecMutex);
    auto it = g_reqRecords.find(requestId);
    if (it == g_reqRecords.end())
        return false;
    out = it->second;
    return true;
}


// M2.5 SEH macro self-heal (defined in the write section below).
static std::string recoverMacroAfterSeh();

static std::string dispatchToGui(std::function<std::string()> fn, int timeoutMs)
{
    QCoreApplication *app = QCoreApplication::instance();
    if (!app)
        return "{\"ok\":false,\"error\":\"no_qcoreapplication\"}";
    std::shared_ptr<GuiTask> req = std::make_shared<GuiTask>();
    if (!req->evt)
        return "{\"ok\":false,\"error\":\"create_event_failed\"}";
    req->fn = std::move(fn);
    bool posted = QMetaObject::invokeMethod(
        app,
        [req]() {
            bool sehOk = runGuiTaskSeh(guiTaskEntry, req.get());
            if (!sehOk) {
                // Still on the Qt GUI thread: inspect the CommandStack macro
                // depth and discard a macro that this request left open.
                std::string rec = recoverMacroAfterSeh();
                std::lock_guard<std::mutex> lk(req->m);
                req->resp = "{\"ok\":false,\"error\":\"gui_seh_exception\"" + rec + "}";
            }
            req->done.store(true);
            if (req->evt)
                SetEvent(req->evt);
        },
        Qt::QueuedConnection);
    if (!posted)
        return "{\"ok\":false,\"error\":\"invoke_failed\"}";
    WaitForSingleObject(req->evt, (DWORD)timeoutMs);
    if (!req->done.load())
        return std::string("{\"ok\":false,\"error\":\"gui_timeout\",\"wait_ms\":") +
               std::to_string((long)timeoutMs) +
               ",\"note\":\"the GUI task may still execute on the GUI thread; do not blindly retry - "
               "the same request_id is tracked (replay when committed, request_in_flight/request_uncertain otherwise)\"}";
    std::lock_guard<std::mutex> lk(req->m);
    return req->resp;
}

// ------------------------------------------------------------- JSON command parsing

static std::vector<std::string> splitTokens(const std::string &s)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
            ++i;
        size_t b = i;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t')
            ++i;
        if (i > b)
            out.push_back(s.substr(b, i - b));
    }
    return out;
}

static int parseClampedInt(const std::string &s, int defVal, int lo, int hi)
{
    if (s.empty())
        return defVal;
    char *end = nullptr;
    long v = strtol(s.c_str(), &end, 10);
    if (!end || end == s.c_str())
        return defVal;
    if (v < lo)
        v = lo;
    if (v > hi)
        v = hi;
    return (int)v;
}

static bool parseExactInt(const std::string &s, int &out)
{
    if (s.empty())
        return false;
    char *end = nullptr;
    long v = strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0')
        return false;
    if (v < INT32_MIN || v > INT32_MAX)
        return false;
    out = (int)v;
    return true;
}

#ifdef GP8M25_TEST_ONLY
// Test-only: find a note by (track, staff, bar, voice, beat, note) and call a
// direct Note setter. Used ONLY to verify revision/get_changes in a throwaway
// process; this command is absent from the shipped (read-only) DLL.
static std::string buildTestMutateNote(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() < 8)
        return "{\"ok\":false,\"cmd\":\"test_mutate_note\",\"error\":\"needs track staff bar voice beat note field value\"}";
    int track = atoi(t[0].c_str());
    int staff = atoi(t[1].c_str());
    int bar = atoi(t[2].c_str());
    int voice = atoi(t[3].c_str());
    int beat = atoi(t[4].c_str());
    int noteIdx = atoi(t[5].c_str());
    std::string field = lowerCopy(t[6]);
    int value = atoi(t[7].c_str());

    uintptr_t gpcoreBase = moduleBase(L"GPCore.dll");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("test_mutate_note", "no_active_document", ci.error);
    uintptr_t tracksVecPtr = 0;
    VecRaw tv;
    if (!safeCallPtr(gpcoreBase + RVA_SCORE_TRACKS, (const void *)ci.score, tracksVecPtr) ||
        !readVecRaw(tracksVecPtr, tv))
        return errorJson("test_mutate_note", "score_read_failed", "tracks");
    size_t nTracks = vecCount16(tv);
    if (track < 0 || (size_t)track >= nTracks)
        return errorJson("test_mutate_note", "track_index_out_of_range");
    uintptr_t trk = 0;
    if (!readSharedPtrRaw(tv.begin, (size_t)track, trk) || trk < 0x10000)
        return errorJson("test_mutate_note", "track_ptr_invalid");
    uintptr_t stavesVecPtr = 0;
    VecRaw sv;
    if (!safeCallPtr(gpcoreBase + RVA_TRACK_STAVES, (const void *)trk, stavesVecPtr) ||
        !readVecRaw(stavesVecPtr, sv))
        return errorJson("test_mutate_note", "staves_unreadable");
    if (staff < 1 || (size_t)staff > vecCount16(sv))
        return errorJson("test_mutate_note", "staff_out_of_range");
    uintptr_t stf = 0;
    if (!readSharedPtrRaw(sv.begin, (size_t)(staff - 1), stf) || stf < 0x10000)
        return errorJson("test_mutate_note", "staff_ptr_invalid");
    uintptr_t barsVecPtr = 0;
    VecRaw bv;
    if (!safeCallPtr(gpcoreBase + RVA_STAFF_BARS, (const void *)stf, barsVecPtr) ||
        !readVecRaw(barsVecPtr, bv))
        return errorJson("test_mutate_note", "bars_unreadable");
    if (bar < 1 || (size_t)bar > vecCount16(bv))
        return errorJson("test_mutate_note", "bar_out_of_range");
    uintptr_t br = 0;
    if (!readSharedPtrRaw(bv.begin, (size_t)(bar - 1), br) || br < 0x10000)
        return errorJson("test_mutate_note", "bar_ptr_invalid");
    uintptr_t voicesPtr = 0;
    if (!safeCallPtr(gpcoreBase + RVA_BAR_VOICES, (const void *)br, voicesPtr) || voicesPtr < 0x10000)
        return errorJson("test_mutate_note", "voices_unreadable");
    uint64_t voices[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    if (!safeCopy(voices, (const void *)voicesPtr, sizeof(voices)))
        return errorJson("test_mutate_note", "voices_unreadable");
    if (voice < 1 || voice > 4)
        return errorJson("test_mutate_note", "voice_out_of_range");
    uintptr_t vc = (uintptr_t)voices[(voice - 1) * 2];
    if (vc < 0x10000)
        return errorJson("test_mutate_note", "voice_empty");
    uintptr_t beatsVecPtr = 0;
    VecRaw bev;
    if (!safeCallPtr(gpcoreBase + RVA_VOICE_BEATS, (const void *)vc, beatsVecPtr) ||
        !readVecRaw(beatsVecPtr, bev))
        return errorJson("test_mutate_note", "beats_unreadable");
    if (beat < 0 || (size_t)beat >= vecCount16(bev))
        return errorJson("test_mutate_note", "beat_out_of_range");
    uintptr_t bt = 0;
    if (!readSharedPtrRaw(bev.begin, (size_t)beat, bt) || bt < 0x10000)
        return errorJson("test_mutate_note", "beat_ptr_invalid");
    uintptr_t notesVecPtr = 0;
    VecRaw nv;
    if (!safeCallPtr(gpcoreBase + RVA_BEAT_NOTES, (const void *)bt, notesVecPtr) ||
        !readVecRaw(notesVecPtr, nv))
        return errorJson("test_mutate_note", "notes_unreadable");
    if (noteIdx < 0 || (size_t)noteIdx >= vecCount16(nv))
        return errorJson("test_mutate_note", "note_out_of_range");
    uintptr_t nt = 0;
    if (!readSharedPtrRaw(nv.begin, (size_t)noteIdx, nt) || nt < 0x10000)
        return errorJson("test_mutate_note", "note_ptr_invalid");
    bool ok = false;
    if (field == "fret")
        ok = safeCallVoidI32(gpcoreBase + RVA_NOTE_SETFret, (void *)nt, (int32_t)value);
    else if (field == "midi")
        ok = safeCallVoidI32(gpcoreBase + RVA_NOTE_SETMIDI, (void *)nt, (int32_t)value);
    else if (field == "string")
        ok = safeCallVoidU32(gpcoreBase + RVA_NOTE_SETSTRING, (void *)nt, (uint32_t)value);
    else if (field == "dynamic")
        ok = safeCallVoidI32(gpcoreBase + RVA_BEAT_SETDYNAMIC, (void *)bt, (int32_t)value);
    else if (field == "velocity")
        ok = safeCallVoidI32(gpcoreBase + RVA_NOTE_SETMIDIVELOCITY, (void *)nt, (int32_t)value);
    else if (field == "relativevelocity")
        ok = safeCallVoidI32(gpcoreBase + RVA_NOTE_SETRELVELOCITY, (void *)nt, (int32_t)value);
    else
        return errorJson("test_mutate_note", "invalid_field");
    logf("test_mutate_note: track=%d staff=%d bar=%d voice=%d beat=%d note=%d field=%s value=%d ok=%d",
         track, staff, bar, voice, beat, noteIdx, field.c_str(), value, ok ? 1 : 0);
    if (!ok)
        return errorJson("test_mutate_note", "setter_call_failed");
    std::string o = "{\"ok\":true,\"cmd\":\"test_mutate_note\",\"track\":" + std::to_string(track) +
                    ",\"staff\":" + std::to_string(staff) + ",\"bar\":" + std::to_string(bar) +
                    ",\"voice\":" + std::to_string(voice) + ",\"beat\":" + std::to_string(beat) +
                    ",\"note\":" + std::to_string(noteIdx) + ",\"field\":";
    appendJsonString(o, field);
    o += ",\"value\":" + std::to_string(value) + "}";
    return o;
}
#endif

// ============================================================ M2 write path
// Everything below runs on the Qt GUI thread (dispatchToGui). Writes are issued
// only through GPCore's CommandStack-backed wrappers (Score::setStringedNoteFret
// and Score::setStringedNote); the non-undoable Note::setFret / Beat::set* direct
// setters are never used here.
//
// Value types (8-byte handles / 0x38 RhythmValue) are constructed and destroyed
// by GPCore's own exported ctors/dtors with the shared MSVC CRT; we never touch
// their internals.

struct Handle8 { void *p; };
struct RhythmBuf { alignas(8) unsigned char b[0x38]; };

static const BeatSample *pickBeatInBar(const Snapshot &s, int bar1)
{
    for (size_t k = 0; k < s.beats.size(); ++k)
        if ((int)s.beats[k].bar == bar1) return &s.beats[k];
    return nullptr;
}

struct WriteCtx {
    uintptr_t gpcoreBase = 0;
    void *score = nullptr;
    void *model = nullptr;
    void *commandStack = nullptr;
};

static int g_guiWriteTimeoutMs = 60000; // test build may lower this via test_set_gui_timeout

static bool makeWriteCtx(const ChainInfo &ci, WriteCtx &w, std::string &err)
{
    w.gpcoreBase = moduleBase(L"GPCore.dll");
    if (w.gpcoreBase < 0x10000) { err = "gpcore_missing"; return false; }
    w.score = (void *)(uintptr_t)ci.score;
    uint64_t model = 0;
    if (!readU64(ci.score + 0x38, model) || model < 0x10000) { err = "score_model_null"; return false; }
    w.model = (void *)(uintptr_t)model;
    w.commandStack = (void *)(ci.score + 0x58); // embedded CommandStack
    return true;
}

static void wrIndexCtor(const WriteCtx &w, Handle8 &h, int track, int bar, int beat, unsigned voice, unsigned staff)
{
    h.p = nullptr;
    ((void (__cdecl *)(void *, void *, int, int, int, unsigned, unsigned))(w.gpcoreBase + RVA_INDEX_CTOR))(
        &h, w.model, track, bar, beat, voice, staff);
}

static void wrIndexDtor(const WriteCtx &w, Handle8 &h)
{
    if (!h.p) return;
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_INDEX_DTOR))(&h);
    h.p = nullptr;
}

static void wrRangeCtor(const WriteCtx &w, Handle8 &r, const Handle8 &idx, unsigned modes, int policy)
{
    r.p = nullptr;
    ((void (__cdecl *)(void *, const void *, unsigned, int))(w.gpcoreBase + RVA_RANGE_CTOR))(&r, &idx, modes, policy);
}

static void wrRangeCtor2(const WriteCtx &w, Handle8 &r, const Handle8 &base, const Handle8 &extent,
                         unsigned modes, int policy)
{
    r.p = nullptr;
    ((void (__cdecl *)(void *, const void *, const void *, unsigned, int))(w.gpcoreBase + RVA_RANGE_CTOR2))(
        &r, &base, &extent, modes, policy);
}

static void wrRangeDtor(const WriteCtx &w, Handle8 &r)
{
    if (!r.p) return;
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_RANGE_DTOR))(&r);
    r.p = nullptr;
}

// Build a ScoreModelIndex anchored on a real existing Beat of bar (1-based); falls back
// to track 0 / staff 1 / voice 1 / beat 0 for a bar without beats.
static void wrBarIndex(const WriteCtx &w, const Snapshot &s, int bar1, Handle8 &idx)
{
    const BeatSample *bp = pickBeatInBar(s, bar1);
    if (bp)
        wrIndexCtor(w, idx, (int)bp->track, bar1 - 1, (int)bp->beat,
                    (unsigned)(bp->voice - 1), (unsigned)(bp->staff - 1));
    else
        wrIndexCtor(w, idx, 0, bar1 - 1, 0, 0u, 0u);
}

static void wrSetBarRepeatStart(const WriteCtx &w, const Handle8 &range, bool checked)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_BAR_REPEAT_START))(
        w.score, &range, checked);
}
static void wrSetBarRepeatEnd(const WriteCtx &w, const Handle8 &range, bool checked, int count)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_BAR_REPEAT_END))(
        w.score, &range, checked, count);
}
static void wrSetBarAlternateEndings(const WriteCtx &w, const Handle8 &range, bool checked, int mask, bool mergeable)
{
    ((void (__cdecl *)(void *, const void *, bool, int, bool))(w.gpcoreBase + RVA_SCORE_SET_BAR_ALT_ENDINGS))(
        w.score, &range, checked, mask, mergeable);
}
static void wrSetBarDirection(const WriteCtx &w, const Handle8 &range, bool checked, int mark)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_BAR_DIRECTION))(
        w.score, &range, checked, mark);
}
static void wrUnsetBarDirections(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_BAR_DIRECTIONS))(
        w.score, &range);
}
static void wrSetMasterBarTripletFeel(const WriteCtx &w, const Handle8 &range, bool checked, int feel)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_MASTERBAR_TRIPLETFEEL))(
        w.score, &range, checked, feel);
}
// ---- Batch 2-B2: track-level lyrics wrappers (std::string passed by const& pointer)
static void wrSetLyrics(const WriteCtx &w, const Handle8 &range, unsigned line, const std::string &text)
{
    ((void (__cdecl *)(void *, const void *, unsigned, const void *))(w.gpcoreBase + RVA_SCORE_SET_LYRICS))(
        w.score, &range, line, (const void *)&text);
}
static void wrSetLyricsBarOffset(const WriteCtx &w, const Handle8 &range, unsigned line, const std::string &text)
{
    ((void (__cdecl *)(void *, const void *, unsigned, const void *))(w.gpcoreBase + RVA_SCORE_SET_LYRICS_BAR_OFFSET))(
        w.score, &range, line, (const void *)&text);
}
static void wrSetLyricsVisible(const WriteCtx &w, const Handle8 &range, bool visible)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_LYRICS_VISIBLE))(
        w.score, &range, visible);
}
static void wrUnsetLyrics(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_LYRICS))(
        w.score, &range);
}
// ---- Batch 2-B3: chord / diagram wrappers
static void wrScoreSetChordACD(const WriteCtx &w, const Handle8 &range, const void *chord, const void *diagram)
{
    ((void (__cdecl *)(void *, const void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_SET_CHORD_ACD))(
        w.score, &range, chord, diagram);
}
static void wrScoreSetChordName(const WriteCtx &w, const Handle8 &range, const void *qname)
{
    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_SET_CHORD_NAME))(
        w.score, &range, qname);
}
static void wrScoreSetChordNameDiagram(const WriteCtx &w, const Handle8 &range, const void *qname, const void *diagram)
{
    ((void (__cdecl *)(void *, const void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_SET_CHORD_NAME_D))(
        w.score, &range, qname, diagram);
}
static void wrScoreUnsetChord(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_CHORD))(w.score, &range);
}
static void wrScoreUnsetChords(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_CHORDS))(w.score, &range);
}
// NoteName: 0 C,1 D,2 E,3 F,4 G,5 A,6 B. NoteAccidental guessed 0 DoubleFlat,
// 1 Flat, 2 Natural, 3 Sharp, 4 DoubleSharp (default ctor uses 2 = Natural).
static bool parseChordNoteName(const std::string &s, int &noteVal, int &accVal)
{
    if (s.empty()) return false;
    char c = (char)toupper((unsigned char)s[0]);
    int n = -1;
    switch (c) {
    case 'C': n = 0; break;
    case 'D': n = 1; break;
    case 'E': n = 2; break;
    case 'F': n = 3; break;
    case 'G': n = 4; break;
    case 'A': n = 5; break;
    case 'B': n = 6; break;
    default: return false;
    }
    int a = 2;
    if (s.size() == 1) {
        // natural
    } else if (s.size() == 2 && s[1] == '#') {
        a = 3;
    } else if (s.size() == 2 && (s[1] == 'b' || s[1] == 'B')) {
        a = 1;
    } else if (s.size() == 3 && s[1] == '#' && s[2] == '#') {
        a = 4;
    } else if (s.size() == 3 && s[1] == 'b' && s[2] == 'b') {
        a = 0;
    } else {
        return false;
    }
    noteVal = n;
    accVal = a;
    return true;
}
static void wrSetNoteAccentFlag(const WriteCtx &w, const Handle8 &range, bool checked, int flag)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_NOTE_ACCENT_FLAG))(
        w.score, &range, checked, flag);
}
static void wrSetNoteAntiAccent(const WriteCtx &w, const Handle8 &range, bool checked, int anti)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_NOTE_ANTI_ACCENT))(
        w.score, &range, checked, anti);
}

static void wrRhythmCtor(const WriteCtx &w, RhythmBuf &rv)
{
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_RHYTHM_CTOR))(&rv);
}

static void wrRhythmDtor(const WriteCtx &w, RhythmBuf &rv)
{
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_RHYTHM_DTOR))(&rv);
}

static void wrSetFret(const WriteCtx &w, const Handle8 &idx, unsigned stringNo, int fret, int accidental)
{
    ((void (__cdecl *)(void *, const void *, unsigned, int, int))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_FRET))(
        w.score, &idx, stringNo, fret, accidental);
}

static void wrSetStringedNote(const WriteCtx &w, const Handle8 &range, bool active, int stringNo, int fret,
                              int accidental, const RhythmBuf &rv)
{
    ((void (__cdecl *)(void *, const void *, bool, int, int, int, const void *))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE))(
        w.score, &range, active, stringNo, fret, accidental, &rv);
}

static void wrSetBeatTuplet(const WriteCtx &w, const Handle8 &range, bool active,
                            uint8_t num, uint8_t den, int level)
{
    uint8_t pair[2] = {num, den};
    ((void (__cdecl *)(void *, const void *, bool, const void *, int))(w.gpcoreBase + RVA_SCORE_SET_BEAT_TUPLET))(
        w.score, &range, active, pair, level);
}

struct Rat64 {
    int64_t n = 0;
    int64_t d = 1;
    static int64_t gcd64(int64_t a, int64_t b)
    {
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        while (b != 0) {
            int64_t t = a % b;
            a = b;
            b = t;
        }
        return a ? a : 1;
    }
    void norm()
    {
        if (d < 0) { n = -n; d = -d; }
        if (d == 0) { d = 1; }
        int64_t g = gcd64(n, d);
        n /= g;
        d /= g;
    }
    Rat64(int64_t nn = 0, int64_t dd = 1) : n(nn), d(dd ? dd : 1) { norm(); }
    Rat64 operator+(const Rat64 &o) const { return Rat64(n * o.d + o.n * d, d * o.d); }
    Rat64 operator-(const Rat64 &o) const { return Rat64(n * o.d - o.n * d, d * o.d); }
    Rat64 operator*(const Rat64 &o) const { return Rat64(n * o.n, d * o.d); }
    bool operator==(const Rat64 &o) const { return n == o.n && d == o.d; }
    bool operator!=(const Rat64 &o) const { return !(*this == o); }
    std::string str() const { return std::to_string((long long)n) + "/" + std::to_string((long long)d); }
};

struct BeatTupletBytes {
    bool ok = false;
    uint8_t pNum = 0, pDen = 0;
    uint8_t sNum = 0, sDen = 0;
    bool primActive = false;
    bool secActive = false;
};

static BeatTupletBytes readBeatTupletBytesDirect(uintptr_t gpcoreBase, uintptr_t beatPtr)
{
    BeatTupletBytes r;
    if (gpcoreBase < 0x10000 || beatPtr < 0x10000) return r;
    uintptr_t rvPtr = 0;
    if (!safeCallPtr(gpcoreBase + RVA_BEAT_RHYTHM, (const void *)beatPtr, rvPtr) || rvPtr < 0x10000)
        return r;
    unsigned char raw[4] = {0, 0, 0, 0};
    if (!safeCopy(raw, (const void *)(rvPtr + 0x08), 4))
        return r;
    r.ok = true;
    r.pNum = raw[0]; r.pDen = raw[1];
    r.sNum = raw[2]; r.sDen = raw[3];
    r.primActive = (r.pNum > 0 && r.pDen > 0 && !(r.pNum == 1 && r.pDen == 1));
    r.secActive = (r.sNum > 0 && r.sDen > 0 && !(r.sNum == 1 && r.sDen == 1));
    return r;
}

// ---- task-53 technique wrappers (all push undoable commands via Score::set*/unset*)
static void wrCursorSelectRange(const WriteCtx &w, const Handle8 &base, const Handle8 &extent)
{
    uintptr_t cursorThis = (uintptr_t)w.score + 0x50;
    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_CURSOR_SELECT))(
        (void *)cursorThis, &base, &extent);
}
static uintptr_t wrCursorNote(const WriteCtx &w)
{
    uintptr_t cursorThis = (uintptr_t)w.score + 0x50;
    uint64_t pair[2] = {0, 0};
    // ScoreCursor::note() returns shared_ptr<Note> by value (hidden sret first arg).
    ((void (__cdecl *)(void *, void *))(w.gpcoreBase + RVA_CURSOR_NOTE))((void *)pair, (void *)cursorThis);
    return (uintptr_t)pair[0];
}
static void wrCursorSelectNote(const WriteCtx &w, const void *sharedNotePair, int mode)
{
    uintptr_t cursorThis = (uintptr_t)w.score + 0x50;
    ((void (__cdecl *)(void *, const void *, int))(w.gpcoreBase + RVA_CURSOR_SELECTNOTE))(
        (void *)cursorThis, sharedNotePair, mode);
}

static void wrIndexSetNote(const WriteCtx &w, Handle8 &idx, uint32_t midi, uint32_t stringNo)
{
    ((void (__cdecl *)(void *, uint32_t))(w.gpcoreBase + RVA_INDEX_SETNOTEMIDI))(&idx, midi);
    ((void (__cdecl *)(void *, uint32_t))(w.gpcoreBase + RVA_INDEX_SETNOTESTRING))(&idx, stringNo);
}

static void wrSetBend(const WriteCtx &w, const Handle8 &range, bool bended, const float p[7], bool mergeable)
{
    ((void (__cdecl *)(void *, const void *, bool, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_BEND))(
        w.score, &range, bended, p, mergeable);
}

static void wrSetSlide(const WriteCtx &w, const Handle8 &range, bool checked, int flag, int stringNo, int fret)
{
    ((void (__cdecl *)(void *, const void *, bool, int, int, int))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_SLIDE))(
        w.score, &range, checked, flag, stringNo, fret);
}

static void wrUnsetSlide(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_STRINGED_NOTE_SLIDE))(w.score, &range);
}

static void wrSetHopo(const WriteCtx &w, const Handle8 &range, bool checked, bool preview)
{
    ((void (__cdecl *)(void *, const void *, bool, bool))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_HOPO))(
        w.score, &range, checked, preview);
}

static void wrSetPalmMute(const WriteCtx &w, const Handle8 &range, bool checked, bool mergeable)
{
    ((void (__cdecl *)(void *, const void *, bool, bool))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_PALMMUTE))(
        w.score, &range, checked, mergeable);
}

static void wrSetDead(const WriteCtx &w, const Handle8 &range, bool checked, int stringNo, int fret)
{
    ((void (__cdecl *)(void *, const void *, bool, int, int))(w.gpcoreBase + RVA_SCORE_SET_STRINGED_NOTE_DEAD))(
        w.score, &range, checked, stringNo, fret);
}

static void wrSetNoteTied(const WriteCtx &w, const Handle8 &range, bool tied)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_NOTE_TIED))(w.score, &range, tied);
}

static void wrSetBeatTied(const WriteCtx &w, const Handle8 &range, bool tied)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_BEAT_TIED))(w.score, &range, tied);
}

// ---- task-59 structure write wrappers
static void wrRemoveBarRange(const WriteCtx &w, unsigned first, unsigned last)
{
    ((void (__cdecl *)(void *, unsigned, unsigned))(w.gpcoreBase + RVA_SCORE_REMOVE_BAR_RANGE))(w.score, first, last);
}
static void wrSetMasterBarSection(const WriteCtx &w, unsigned index, bool checked,
                                 const std::string &letter, const std::string &text, bool merge)
{
    struct SectionLayout { std::string letter; std::string text; };
    SectionLayout sec;
    sec.letter = letter;
    sec.text = text;
    ((void (__cdecl *)(void *, unsigned, bool, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_MASTERBAR_SECTION))(
        w.score, index, checked, &sec, merge);
}
static void wrSetBeatGraceNotes(const WriteCtx &w, const Handle8 &range, bool checked, int graceType)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_BEAT_GRACENOTES))(
        w.score, &range, checked, graceType);
}
static void wrSetBeatFreeText(const WriteCtx &w, const Handle8 &range, const std::string &text, bool checked)
{
    ((void (__cdecl *)(void *, const void *, const std::string *, bool))(w.gpcoreBase + RVA_SCORE_SET_BEAT_FREETEXT))(
        w.score, &range, &text, checked);
}
static void wrUnsetFreeText(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_FREETEXT))(w.score, &range);
}
static void wrSetTempo(const WriteCtx &w, const std::string &label, int unit, float bpm)
{
    // MSVC std::string layout: union buffer[16] / ptr; size at +16; capacity at +24.
    // Only short labels (<=15) are supported; buffer is the SSO storage.
    unsigned char sb[32];
    memset(sb, 0, sizeof(sb));
    size_t len = label.size();
    if (len > 15) len = 15;
    if (len) memcpy(sb, label.data(), len);
    sb[len] = 0;
    size_t *sz = (size_t *)(sb + 16);
    size_t *cap = (size_t *)(sb + 24);
    *sz = len;
    *cap = 15;
    ((void (__cdecl *)(void *, const void *, int, float))(w.gpcoreBase + RVA_SCORE_SET_TEMPO))(
        w.score, sb, unit, bpm);
}
static void wrSetTimeSignature(const WriteCtx &w, const Handle8 &range, int num, int den)
{
    struct Ts { int32_t num; int32_t den; } ts;
    ts.num = num; ts.den = den;
    ((void (__cdecl *)(void *, const void *, bool, const void *))(w.gpcoreBase + RVA_SCORE_SET_MASTER_TIME_SIG))(
        w.score, &range, true, &ts);
}
static void wrSetKeySignature(const WriteCtx &w, const Handle8 &range, int accidentalCount, bool isMajor,
                              bool transposeAsSharps)
{
    alignas(16) unsigned char ks[24];
    memset(ks, 0, sizeof(ks));
    ((void (__cdecl *)(void *, int, bool, bool))(w.gpcoreBase + RVA_KEYSIG_CTOR3))(
        ks, accidentalCount, isMajor, transposeAsSharps);
    ((void (__cdecl *)(void *, const void *, bool, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_MASTER_KEY_SIG))(
        w.score, &range, true, ks, true);
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_KEYSIG_DTOR))(ks);
}

// ---- task-56 second-batch notation effect wrappers
static void wrFxNoteBool(const WriteCtx &w, uint32_t rva, const Handle8 &range, bool v)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + rva))(w.score, &range, v);
}
static void wrFxNoteInt(const WriteCtx &w, uint32_t rva, const Handle8 &range, bool checked, int v)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + rva))(w.score, &range, checked, v);
}
static void wrFxBeatBool(const WriteCtx &w, uint32_t rva, const Handle8 &range, bool v)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + rva))(w.score, &range, v);
}
static void wrFxBeatInt(const WriteCtx &w, uint32_t rva, const Handle8 &range, bool checked, int v)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + rva))(w.score, &range, checked, v);
}
static void wrFxArpeggio(const WriteCtx &w, uint32_t rva, const Handle8 &range, bool checked, int dir, int speed, float delay)
{
    ((void (__cdecl *)(void *, const void *, bool, int, int, float))(w.gpcoreBase + rva))(
        w.score, &range, checked, dir, speed, delay);
}
static void wrFxRasgueado(const WriteCtx &w, const Handle8 &range, int style)
{
    ((void (__cdecl *)(void *, const void *, int))(w.gpcoreBase + RVA_SCORE_SET_BEAT_RASGUEADO))(w.score, &range, style);
}

// ---- Track B: harmonic, tremolo, trill, whammy, dead_slapped, 7 pattern wrappers
static void wrSetNaturalHarmonic(const WriteCtx &w, const Handle8 &range, bool checked, int fretEnum)
{
    ((void (__cdecl *)(void *, const void *, bool, int))(w.gpcoreBase + RVA_SCORE_SET_NOTE_NAT_HARMONIC))(
        w.score, &range, checked, fretEnum);
}
static void wrSetArtificialHarmonic(const WriteCtx &w, const Handle8 &range, bool checked, int typeEnum, int fretEnum)
{
    ((void (__cdecl *)(void *, const void *, bool, int, int))(w.gpcoreBase + RVA_SCORE_SET_NOTE_ART_HARMONIC))(
        w.score, &range, checked, typeEnum, fretEnum);
}
static void wrUnsetHarmonic(const WriteCtx &w, const Handle8 &range)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_UNSET_NOTE_HARMONIC))(w.score, &range);
}
static bool wrHarmonicValidFret(const WriteCtx &w, float f)
{
    return ((bool (__cdecl *)(float))(w.gpcoreBase + RVA_HARMONIC_VALID_FRET_FLOAT))(f);
}
static int wrHarmonicFretFromFloat(const WriteCtx &w, float f)
{
    return ((int (__cdecl *)(float))(w.gpcoreBase + RVA_HARMONIC_FRET_FROM_FLOAT))(f);
}
static void wrSetBeatTremolo(const WriteCtx &w, const Handle8 &range, bool checked, int num, int den)
{
    uintptr_t am = moduleBase(L"AMUtils.dll");
    if (!am) return;
    alignas(16) unsigned char rBuf[0x40];
    memset(rBuf, 0, sizeof(rBuf));
    ((void (__cdecl *)(void *, int, int))(am + RVA_AMUTILS_RATIONAL_CTOR_II))(rBuf, num, den);
    ((void (__cdecl *)(void *, const void *, bool, const void *))(w.gpcoreBase + RVA_SCORE_SET_BEAT_TREMOLO))(
        w.score, &range, checked, rBuf);
    ((void (__cdecl *)(void *))(am + RVA_AMUTILS_RATIONAL_DTOR))(rBuf);
}
static void wrSetNoteTrill(const WriteCtx &w, const Handle8 &range, bool checked, uint32_t fret, uint32_t speed)
{
    ((void (__cdecl *)(void *, const void *, bool, uint32_t, uint32_t))(w.gpcoreBase + RVA_SCORE_SET_NOTE_TRILL))(
        w.score, &range, checked, fret, speed);
}
static void wrSetBeatWhammy(const WriteCtx &w, const Handle8 &range, bool checked, const float p[7])
{
    ((void (__cdecl *)(void *, const void *, bool, const void *))(w.gpcoreBase + RVA_SCORE_SET_BEAT_WHAMMY))(
        w.score, &range, checked, p);
}
static void wrSetBeatDeadSlapped(const WriteCtx &w, const Handle8 &range, bool checked)
{
    ((void (__cdecl *)(void *, const void *, bool))(w.gpcoreBase + RVA_SCORE_SET_BEAT_DEADSLAPPED))(
        w.score, &range, checked);
}
static void wrSetPatternVec(const WriteCtx &w, uint32_t rva, const Handle8 &range,
                            const std::vector<int> &vec, bool repeat)
{
    ((void (__cdecl *)(void *, const void *, const void *, bool))(w.gpcoreBase + rva))(
        w.score, &range, &vec, repeat);
}
static void wrSetPickStrokeDefaultPattern(const WriteCtx &w, const Handle8 &range, int mode, bool repeat)
{
    ((void (__cdecl *)(void *, const void *, int, bool))(w.gpcoreBase + RVA_SCORE_SET_PICKSTROKE_DEF_PATTERN))(
        w.score, &range, mode, repeat);
}

static void wrCreateBeat(const WriteCtx &w, const Handle8 &range, const RhythmBuf &rv)
{
    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_CREATE_BEAT))(w.score, &range, &rv);
}

// ---- M2.5 Step 2: drums + pitched new-note helpers ----
static uintptr_t wrTrackInstrumentSet(const WriteCtx &w, uintptr_t track)
{
    uintptr_t iset = 0;
    if (!track || !safeCallPtr(w.gpcoreBase + RVA_TRACK_INSTRUMENTSET, (const void *)track, iset))
        return 0;
    return iset;
}

static bool wrReadArticulations(const WriteCtx &w, uintptr_t iset, VecRaw &v)
{
    if (!iset)
        return false;
    uintptr_t vecPtr = 0;
    if (!safeCallPtr(w.gpcoreBase + RVA_INSTRUMENTSET_ARTICULATIONS, (const void *)iset, vecPtr) ||
        vecPtr < 0x10000 || !readVecRaw(vecPtr, v))
        return false;
    if ((v.end - v.begin) % 8 != 0)
        return false;
    return true;
}

static size_t wrArtCount(const VecRaw &v)
{
    return (size_t)((v.end - v.begin) / 8);
}

static uintptr_t wrArtPtr(const VecRaw &v, int idx)
{
    return (uintptr_t)(v.begin + (uint64_t)idx * 8);
}

static bool wrArtElementIndex(const WriteCtx &w, uintptr_t artPtr, uint32_t &elem)
{
    uintptr_t ep = 0;
    if (!safeCallPtr(w.gpcoreBase + RVA_ART_ELEMENT, (const void *)artPtr, ep) || ep < 0x10000)
        return false;
    if (!safeCallU32(w.gpcoreBase + RVA_ELEMENT_INDEX, (const void *)ep, elem))
        return false;
    return true;
}

static bool wrArtInputMidis(const WriteCtx &w, uintptr_t artPtr, std::vector<uint32_t> &out)
{
    out.clear();
    uintptr_t vecPtr = 0;
    if (!safeCallPtr(w.gpcoreBase + RVA_ART_INPUT_MIDIS, (const void *)artPtr, vecPtr) || vecPtr < 0x10000)
        return false;
    VecRaw v;
    if (!readVecRaw(vecPtr, v) || (v.end - v.begin) % 4 != 0)
        return false;
    size_t n = (size_t)((v.end - v.begin) / 4);
    if (n > 64)
        return false;
    for (size_t i = 0; i < n; ++i) {
        uint32_t m = 0;
        if (!safeCopy(&m, (const void *)(uintptr_t)(v.begin + i * 4), 4))
            return false;
        out.push_back(m);
    }
    return true;
}

static void wrCreateNonPitchedNote(const WriteCtx &w, const Handle8 &range, const RhythmBuf &rv, uintptr_t artPtr)
{
    ((void (__cdecl *)(void *, const void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_CREATE_NONPITCHED))(
        w.score, &range, &rv, (const void *)artPtr);
}

static void wrClearBeat(const WriteCtx &w, const Handle8 &idx)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_CLEAR_BEAT))(
        w.score, &idx);
}

static void wrRemoveNonPitchedNote(const WriteCtx &w, const Handle8 &idx, uint32_t midi, uint32_t stringNo)
{
    ((void (__cdecl *)(void *, const void *, uint32_t, uint32_t))(w.gpcoreBase + RVA_SCORE_REMOVE_NONPITCHED))(
        w.score, &idx, midi, stringNo);
}

static void wrSetBeatDynamic(const WriteCtx &w, const Handle8 &range, int dynamicRaw, bool previewing)
{
    ((void (__cdecl *)(void *, const void *, int, bool))(w.gpcoreBase + RVA_SCORE_SET_BEAT_DYNAMIC))(
        w.score, &range, dynamicRaw, previewing);
}

static void wrRhythmFromBeat(const WriteCtx &w, uintptr_t beatPtr, RhythmBuf &rv)
{
    uintptr_t rp = 0;
    if (beatPtr && safeCallPtr(w.gpcoreBase + RVA_BEAT_RHYTHM, (const void *)beatPtr, rp) && rp >= 0x10000) {
        ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_RHYTHM_COPY_CTOR))(&rv, (const void *)rp);
    } else {
        wrRhythmCtor(w, rv);
    }
}

// computeLeftFingering(Voice const&, rational offset, rational length, uint midi)
// returns std::pair<unsigned,int> via hidden sret pointer (MSVC: RCX=out, RDX=voice,
// R8=offset, R9=length, stack=midi; verified by GuitarPro.exe 0x3D66EF..0x3D6708).
static bool wrComputeLeftFingeringForBeat(const WriteCtx &w, uintptr_t beatPtr, uintptr_t voicePtr,
                                          uint32_t midi, uint32_t &stringIdx, int32_t &fret)
{
    stringIdx = 0xFFFFFFFFu;
    fret = -1;
    if (!beatPtr || !voicePtr)
        return false;
    uintptr_t am = moduleBase(L"AMUtils.dll");
    if (am < 0x10000)
        return false;
    uintptr_t offPtr = 0;
    if (!safeCallPtr(w.gpcoreBase + RVA_BEAT_DRAWING_OFFSET, (const void *)beatPtr, offPtr) || offPtr < 0x10000)
        return false;
    alignas(16) unsigned char lenBuf[0x40];
    memset(lenBuf, 0, sizeof(lenBuf));
    ((void (__cdecl *)(void *, void *))(w.gpcoreBase + RVA_BEAT_DRAWING_LENGTH))((void *)beatPtr, lenBuf);
    struct Pair8 { uint32_t s; int32_t f; } out;
    out.s = 0xFFFFFFFFu;
    out.f = -1;
    ((void (__cdecl *)(void *, const void *, const void *, const void *, uint32_t))(
        w.gpcoreBase + RVA_COMPUTE_LEFT_FINGERING))(&out, (const void *)voicePtr, (const void *)offPtr,
                                                     (const void *)lenBuf, midi);
    try {
        ((void (__cdecl *)(void *))(am + RVA_AMUTILS_RATIONAL_DTOR))(lenBuf);
    } catch (...) {
    }
    stringIdx = out.s;
    fret = out.f;
    return true;
}

// ---- M2.5 Step 1 helpers ----
static void wrRhythmCtor4(const WriteCtx &w, RhythmBuf &rv, int value, int dots, int num, int den)
{
    ((void (__cdecl *)(void *, int, int, int, int))(w.gpcoreBase + RVA_RHYTHM_CTOR4))(&rv, value, dots, num, den);
}

static void wrSetBeatRhythm(const WriteCtx &w, const Handle8 &range, const RhythmBuf &rv)
{
    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_SCORE_SET_BEAT_RHYTHM))(
        w.score, &range, &rv);
}

static void wrSetNoteAugmentationDot(const WriteCtx &w, const Handle8 &range, bool checked, unsigned dots)
{
    ((void (__cdecl *)(void *, const void *, bool, unsigned))(w.gpcoreBase + RVA_SCORE_SET_NOTE_AUG_DOT))(
        w.score, &range, checked, (unsigned)dots);
}

static void wrRemoveBeat(const WriteCtx &w, const Handle8 &idx)
{
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_SCORE_REMOVE_BEAT))(w.score, &idx);
}

static void wrCreateBars(const WriteCtx &w, unsigned index, unsigned count)
{
    ((void (__cdecl *)(void *, unsigned, unsigned))(w.gpcoreBase + RVA_SCORE_CREATE_BARS))(w.score, index, count);
}

static void wrBeginMacro(const WriteCtx &w)
{
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_CMD_BEGIN_MACRO))(w.commandStack);
}

static void wrEndMacro(const WriteCtx &w, bool commit, bool execute)
{
    ((void (__cdecl *)(void *, bool, bool))(w.gpcoreBase + RVA_CMD_END_MACRO))(w.commandStack, commit, execute);
}

static unsigned wrUndoCount(const WriteCtx &w)
{
    return ((unsigned (__cdecl *)(const void *))(w.gpcoreBase + RVA_CMD_UNDOCOUNT))(w.commandStack);
}

static unsigned wrRedoCount(const WriteCtx &w)
{
    return ((unsigned (__cdecl *)(const void *))(w.gpcoreBase + RVA_CMD_REDOCOUNT))(w.commandStack);
}

static bool wrUndoAvailable(const WriteCtx &w)
{
    return ((uint8_t (__cdecl *)(const void *))(w.gpcoreBase + RVA_CMD_UNDOAVAILABLE))(w.commandStack) != 0;
}

static bool wrRedoAvailable(const WriteCtx &w)
{
    return ((uint8_t (__cdecl *)(const void *))(w.gpcoreBase + RVA_CMD_REDOAVAILABLE))(w.commandStack) != 0;
}

static unsigned wrMaximumUndo(const WriteCtx &w)
{
    return ((unsigned (__cdecl *)(const void *))(w.gpcoreBase + RVA_CMD_MAXIMUM_UNDO))(w.commandStack);
}

static bool wrUndoAvailable(const WriteCtx &w);
static void wrUndo(const WriteCtx &w)
{
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_CMD_UNDO))(w.commandStack);
}

static void wrRedo(const WriteCtx &w)
{
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_CMD_REDO))(w.commandStack);
}

// -------------------------------------------------- cursor isolation (Step 2 prework, GUI thread only)
// Score+0x50 is an 8-byte ScoreCursor handle; its Impl (0x98) holds:
//   +0x28 RhythmValue nextInsertRhythm (0x38), +0x60 dynamic (4B, default 9=MF),
//   +0x64 ottavia (4B, default 0), +0x68 sound fallback (4B, default 0).
// The public getters are NOT pure: nextInsertDynamic() turns raw 0 ("auto") into
// an inherited value / 9, and nextInsertSound() returns a selection-dependent
// Beat::soundIndex instead of the +0x68 fallback. So capture reads the raw Impl
// fields directly (plus a RhythmValue copy-construction), and restore uses the
// four setters. Selection is NOT restored (GP8's own createBeat/SetStringedNote
// move the selection; documented as native behavior).
struct CursorState {
    bool ok = false;
    bool implOk = false;
    bool rhythmOk = false;
    uint32_t rhythmValue = 0;
    uint32_t dots = 0;
    bool hasTuplet = false;
    uint8_t tupNum = 0, tupDen = 0;
    bool hasSecondaryTuplet = false;
    uint8_t secNum = 0, secDen = 0;
    int32_t durNum = 0, durDen = 1;
    std::string rhythmName;
    bool dynamicOk = false;
    int32_t dynamicRaw = 0;        // Impl+0x60 raw (0 = automatic sentinel)
    bool ottaviaOk = false;
    int32_t ottaviaRaw = 0;        // Impl+0x64
    bool soundOk = false;
    uint32_t soundRaw = 0;         // Impl+0x68 fallback
    bool effectiveSoundOk = false;
    uint32_t effectiveSound = 0;   // nextInsertSound() getter value (pure but selection-dependent)
    bool rhythmCopyValid = false;
    RhythmBuf rhythmCopy;
};

static uintptr_t scoreCursorAddr(const WriteCtx &w)
{
    if (w.gpcoreBase < 0x10000 || w.score == nullptr)
        return 0;
    return (uintptr_t)w.score + 0x50;
}

static void cursorStateReset(const WriteCtx &w, CursorState &c)
{
    if (c.rhythmCopyValid && w.gpcoreBase >= 0x10000) {
        try {
            ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_RHYTHM_DTOR))(&c.rhythmCopy);
        } catch (...) {
        }
    }
    c.ok = false;
    c.implOk = false;
    c.rhythmOk = false;
    c.rhythmValue = 0;
    c.dots = 0;
    c.hasTuplet = false;
    c.tupNum = 0;
    c.tupDen = 0;
    c.hasSecondaryTuplet = false;
    c.secNum = 0;
    c.secDen = 0;
    c.durNum = 0;
    c.durDen = 1;
    c.rhythmName.clear();
    c.dynamicOk = false;
    c.dynamicRaw = 0;
    c.ottaviaOk = false;
    c.ottaviaRaw = 0;
    c.soundOk = false;
    c.soundRaw = 0;
    c.effectiveSoundOk = false;
    c.effectiveSound = 0;
    c.rhythmCopyValid = false;
}

static bool captureCursorState(const WriteCtx &w, CursorState &c, std::string &detail)
{
    cursorStateReset(w, c);
    detail.clear();
    if (w.gpcoreBase < 0x10000 || w.score == nullptr) {
        detail = "no_score";
        return false;
    }
    uintptr_t cursorThis = scoreCursorAddr(w);
    uintptr_t impl = 0;
    if (!safeCopy(&impl, (const void *)cursorThis, 8) || impl < 0x10000) {
        detail = "cursor_impl_unreadable";
        return false;
    }
    uintptr_t parent = 0;
    if (!safeCopy(&parent, (const void *)impl, 8)) {
        detail = "parentScore_unreadable";
        return false;
    }
    if (parent != (uintptr_t)w.score) {
        detail = "parentScore_mismatch";
        return false;
    }
    c.implOk = true;
    // nextInsertRhythm: copy-construct the RhythmValue from Impl+0x28 (no getter side effects)
    try {
        ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_RHYTHM_COPY_CTOR))(
            &c.rhythmCopy, (const void *)(impl + CURSOR_IMPL_RHYTHM_OFF));
        c.rhythmCopyValid = true;
    } catch (...) {
        c.rhythmCopyValid = false;
    }
    if (c.rhythmCopyValid) {
        uint32_t v = 0, d = 0;
        bool hasT = false;
        uintptr_t pairPtr = 0, lenPtr = 0;
        int32_t n = 0, dn = 1;
        uintptr_t am = moduleBase(L"AMUtils.dll");
        if (safeCallU32(w.gpcoreBase + RVA_RV_GETNOTEValue, (const void *)&c.rhythmCopy, v) &&
            safeCallU32(w.gpcoreBase + RVA_RV_GETAUGDOT, (const void *)&c.rhythmCopy, d) &&
            safeCallBool(w.gpcoreBase + RVA_RV_HASPRIMTUPLET, (const void *)&c.rhythmCopy, hasT) &&
            safeCallPtr(w.gpcoreBase + RVA_RV_GETPRIMTUPLET, (const void *)&c.rhythmCopy, pairPtr) &&
            safeCallPtr(w.gpcoreBase + RVA_RV_GETLENGTH, (const void *)&c.rhythmCopy, lenPtr) &&
            am >= 0x10000 && readRationalPair(am, lenPtr, n, dn)) {
            c.rhythmValue = v;
            c.dots = d;
            c.hasTuplet = hasT;
            if (hasT && pairPtr >= 0x10000) {
                unsigned char b2[2] = {0, 0};
                if (safeCopy(b2, (const void *)pairPtr, 2)) {
                    c.tupNum = b2[0];
                    c.tupDen = b2[1];
                }
            }
            {
                unsigned char b2[2] = {0, 0};
                if (safeCopy(b2, (const void *)((uintptr_t)&c.rhythmCopy + 0x0a), 2) &&
                    (b2[0] != 0 || b2[1] != 0)) {
                    c.hasSecondaryTuplet = true; c.secNum = b2[0]; c.secDen = b2[1];
                }
            }
            int64_t num = n, den = (int64_t)dn * 4;
            int64_t aa = num < 0 ? -num : num, bb = den;
            while (bb) { int64_t tt = aa % bb; aa = bb; bb = tt; }
            if (aa > 0) { num /= aa; den /= aa; }
            c.durNum = (int32_t)num;
            c.durDen = (int32_t)den;
            c.rhythmName = rhythmNameFromDuration(c.durNum, c.durDen, c.dots, c.hasTuplet,
                                                  c.tupNum, c.tupDen, c.hasSecondaryTuplet,
                                                  c.secNum, c.secDen);
            c.rhythmOk = true;
        }
    }
    int32_t dv = 0;
    if (readI32(impl + CURSOR_IMPL_DYNAMIC_OFF, dv)) {
        c.dynamicOk = true;
        c.dynamicRaw = dv;
    }
    int32_t ot = 0;
    if (readI32(impl + CURSOR_IMPL_OTTAVIA_OFF, ot)) {
        c.ottaviaOk = true;
        c.ottaviaRaw = ot;
    }
    int32_t sr = 0;
    if (readI32(impl + CURSOR_IMPL_SOUND_OFF, sr)) {
        c.soundOk = true;
        c.soundRaw = (uint32_t)sr;
    }
    // Effective sound for the current selection: pure getter (does not modify Impl).
    uint32_t es = 0;
    if (safeCallU32(w.gpcoreBase + RVA_CURSOR_GET_SOUND, (const void *)cursorThis, es)) {
        c.effectiveSoundOk = true;
        c.effectiveSound = es;
    }
    c.ok = c.rhythmOk && c.dynamicOk && c.ottaviaOk && c.soundOk;
    if (!c.ok)
        detail = "cursor_fields_partial";
    return c.ok;
}

// Force deterministic hidden fields on new/rest->note beats: dynamic=MF(9),
// ottavia=0, sound fallback=0. The user's captured raw values are restored
// after the write. (Effective sound can still depend on the current selection;
// this is reported separately and documented as a limitation.)
static void applyCursorDefaultsForWrite(const WriteCtx &w)
{
    uintptr_t cursorThis = scoreCursorAddr(w);
    if (cursorThis == 0)
        return;
    alignas(8) unsigned char nd[0x40];
    memset(nd, 0, sizeof(nd));
    ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_NOTE_DYNAMIC_CTOR))(nd, 9);
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_DYNAMIC))(
        (void *)cursorThis, (const void *)nd);
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_NOTE_DYNAMIC_DTOR))(nd);
    ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_CURSOR_SET_OTTAVIA))((void *)cursorThis, 0);
    ((void (__cdecl *)(void *, uint32_t))(w.gpcoreBase + RVA_CURSOR_SET_SOUND))((void *)cursorThis, 0);
}

static void setCursorNextInsertDynamicRaw(const WriteCtx &w, int raw)
{
    uintptr_t cursorThis = scoreCursorAddr(w);
    if (cursorThis == 0)
        return;
    alignas(8) unsigned char nd[0x40];
    memset(nd, 0, sizeof(nd));
    ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_NOTE_DYNAMIC_CTOR))(nd, raw);
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_DYNAMIC))(
        (void *)cursorThis, (const void *)nd);
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_NOTE_DYNAMIC_DTOR))(nd);
}

static bool restoreCursorState(const WriteCtx &w, const CursorState &c, std::string &detail)
{
    detail.clear();
    uintptr_t cursorThis = scoreCursorAddr(w);
    if (cursorThis == 0) { detail = "no_score"; return false; }
    bool all = true;
    if (c.rhythmCopyValid) {
        ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_RHYTHM))(
            (void *)cursorThis, (const void *)&c.rhythmCopy);
    } else {
        all = false;
        detail += "rhythm_not_captured;";
    }
    if (c.dynamicOk) {
        alignas(8) unsigned char nd[0x40];
        memset(nd, 0, sizeof(nd));
        ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_NOTE_DYNAMIC_CTOR))(nd, c.dynamicRaw);
        ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_DYNAMIC))(
            (void *)cursorThis, (const void *)nd);
        ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_NOTE_DYNAMIC_DTOR))(nd);
    } else {
        all = false;
        detail += "dynamic_not_captured;";
    }
    if (c.ottaviaOk)
        ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_CURSOR_SET_OTTAVIA))((void *)cursorThis, c.ottaviaRaw);
    else {
        all = false;
        detail += "ottavia_not_captured;";
    }
    if (c.soundOk)
        ((void (__cdecl *)(void *, uint32_t))(w.gpcoreBase + RVA_CURSOR_SET_SOUND))((void *)cursorThis, c.soundRaw);
    else {
        all = false;
        detail += "sound_not_captured;";
    }
    return all;
}

struct CursorRestoreCtx {
    WriteCtx w;
    const CursorState *c = nullptr;
    int ok = 0;
};

static void cursorRestoreBody(void *p)
{
    CursorRestoreCtx *x = (CursorRestoreCtx *)p;
    if (x->c == nullptr) { x->ok = 0; return; }
    std::string d;
    x->ok = restoreCursorState(x->w, *x->c, d) ? 1 : 0;
}

static bool cursorStateSame(const CursorState &a, const CursorState &b)
{
    if (a.implOk != b.implOk || a.rhythmOk != b.rhythmOk || a.dynamicOk != b.dynamicOk ||
        a.ottaviaOk != b.ottaviaOk || a.soundOk != b.soundOk)
        return false;
    if (a.rhythmOk && (a.rhythmValue != b.rhythmValue || a.dots != b.dots ||
                       a.hasTuplet != b.hasTuplet || a.tupNum != b.tupNum || a.tupDen != b.tupDen ||
                       a.hasSecondaryTuplet != b.hasSecondaryTuplet || a.secNum != b.secNum || a.secDen != b.secDen))
        return false;
    if (a.dynamicOk && a.dynamicRaw != b.dynamicRaw) return false;
    if (a.ottaviaOk && a.ottaviaRaw != b.ottaviaRaw) return false;
    if (a.soundOk && a.soundRaw != b.soundRaw) return false;
    return true;
}

// ---------------------------------------------------------- task-50 selection
static std::string modelIndexEndpointJson(uintptr_t gpcoreBase, uintptr_t idx)
{
    if (gpcoreBase < 0x10000 || idx < 0x10000)
        return "null";
    int32_t trk = -1, bar = -1, beat = -1, voice = -1, staff = -1;
    bool tv = false, bv = false, bev = false, nv = false;
    safeCallI32(gpcoreBase + RVA_INDEX_TRACK, (const void *)idx, trk);
    safeCallI32(gpcoreBase + RVA_INDEX_BAR, (const void *)idx, bar);
    safeCallI32(gpcoreBase + RVA_INDEX_BEAT, (const void *)idx, beat);
    safeCallI32(gpcoreBase + RVA_INDEX_VOICE, (const void *)idx, voice);
    safeCallI32(gpcoreBase + RVA_INDEX_STAFF, (const void *)idx, staff);
    safeCallBool(gpcoreBase + RVA_INDEX_ISTRACKVALID, (const void *)idx, tv);
    safeCallBool(gpcoreBase + RVA_INDEX_ISBARVALID, (const void *)idx, bv);
    safeCallBool(gpcoreBase + RVA_INDEX_ISBEATVALID, (const void *)idx, bev);
    safeCallBool(gpcoreBase + RVA_INDEX_ISNOTEVALID, (const void *)idx, nv);
    std::string o = "{\"valid\":";
    o += (tv && bv) ? "true" : "false";
    o += ",\"track\":" + (tv ? std::to_string((long)trk) : std::string("null"));
    o += ",\"staff\":";
    if (tv && bv) o += std::to_string((long)(staff + 1)); else o += "null";
    o += ",\"bar\":";
    if (bv) o += std::to_string((long)(bar + 1)); else o += "null";
    o += ",\"voice\":" + ((tv && bv) ? std::to_string((long)(voice + 1)) : std::string("null"));
    o += ",\"beat\":" + (bev ? std::to_string((long)beat) : std::string("null"));
    o += ",\"note\":null"; // ScoreModelIndex::note() returns shared_ptr by value; omitted (unsupported)
    o += ",\"trackValid\":";
    o += tv ? "true" : "false";
    o += ",\"barValid\":";
    o += bv ? "true" : "false";
    o += ",\"beatValid\":";
    o += bev ? "true" : "false";
    o += ",\"noteValid\":";
    o += nv ? "true" : "false";
    o += "}";
    return o;
}

static std::string selectionRangeJson(uintptr_t gpcoreBase, uintptr_t rangePtr)
{
    if (gpcoreBase < 0x10000 || rangePtr < 0x10000)
        return "{\"valid\":false}";
    uintptr_t base = 0, extent = 0, lower = 0, upper = 0;
    bool baseOk = safeCallPtr(gpcoreBase + RVA_RANGE_BASE, (const void *)rangePtr, base) && base >= 0x10000;
    bool extentOk = safeCallPtr(gpcoreBase + RVA_RANGE_EXTENT, (const void *)rangePtr, extent) && extent >= 0x10000;
    bool lowerOk = safeCallPtr(gpcoreBase + RVA_RANGE_LOWER, (const void *)rangePtr, lower) && lower >= 0x10000;
    bool upperOk = safeCallPtr(gpcoreBase + RVA_RANGE_UPPER, (const void *)rangePtr, upper) && upper >= 0x10000;
    uint32_t modes = 0;
    safeCallU32(gpcoreBase + RVA_RANGE_MODES, (const void *)rangePtr, modes);
    auto fl = [&](uint32_t rva) {
        bool b = false;
        safeCallBool(gpcoreBase + rva, (const void *)rangePtr, b);
        return b;
    };
    std::string o = "{\"valid\":";
    o += (baseOk && extentOk) ? "true" : "false";
    o += ",\"base\":" + (baseOk ? modelIndexEndpointJson(gpcoreBase, base) : std::string("null"));
    o += ",\"extent\":" + (extentOk ? modelIndexEndpointJson(gpcoreBase, extent) : std::string("null"));
    o += ",\"lower\":" + (lowerOk ? modelIndexEndpointJson(gpcoreBase, lower) : std::string("null"));
    o += ",\"upper\":" + (upperOk ? modelIndexEndpointJson(gpcoreBase, upper) : std::string("null"));
    o += ",\"selectionModes\":" + std::to_string((unsigned long)modes);
    auto addBool = [&](const char *name, bool v) {
        o += ",\"";
        o += name;
        o += "\":";
        o += v ? "true" : "false";
    };
    addBool("isMultiSelection", fl(RVA_RANGE_ISMULTISEL));
    addBool("isMultiVoice", fl(RVA_RANGE_ISMULTIVOICE));
    addBool("isMultiTrack", fl(RVA_RANGE_ISMULTITRACK));
    addBool("isMultiBar", fl(RVA_RANGE_ISMULTIBAR));
    addBool("isSingleBeat", fl(RVA_RANGE_ISSINGLEBEAT));
    addBool("isPlaceholder", fl(RVA_RANGE_ISPLACEHOLDER));
    addBool("hasAnyBeat", fl(RVA_RANGE_HASANYBEAT));
    addBool("isFullRange", fl(RVA_RANGE_ISFULLRANGE));
    addBool("isSorted", fl(RVA_RANGE_ISSORTED));
    o += ",\"note\":\"base=anchor, extent=focus; lower/upper are normalized endpoints; isMultiTrack follows modes==7; "
         "lower/upper may update internal index cache only; selection is read-only and is not restored\"}";
    return o;
}

static std::string selectionContextJson(uintptr_t gpcoreBase, uintptr_t score)
{
    uintptr_t cursorThis = score + 0x50;
    int32_t trk = -1, staff = -1, bar = -1, voice = -1, beat = -1;
    bool tv = false, bv = false, bev = false, nv = false;
    safeCallI32(gpcoreBase + RVA_CURSOR_TRACK, (const void *)cursorThis, trk);
    safeCallI32(gpcoreBase + RVA_CURSOR_STAFF, (const void *)cursorThis, staff);
    safeCallI32(gpcoreBase + RVA_CURSOR_BAR, (const void *)cursorThis, bar);
    safeCallI32(gpcoreBase + RVA_CURSOR_VOICE, (const void *)cursorThis, voice);
    safeCallI32(gpcoreBase + RVA_CURSOR_BEAT, (const void *)cursorThis, beat);
    safeCallBool(gpcoreBase + RVA_CURSOR_ISTRACKVALID, (const void *)cursorThis, tv);
    safeCallBool(gpcoreBase + RVA_CURSOR_ISBARVALID, (const void *)cursorThis, bv);
    safeCallBool(gpcoreBase + RVA_CURSOR_ISBEATVALID, (const void *)cursorThis, bev);
    safeCallBool(gpcoreBase + RVA_CURSOR_ISNOTEVALID, (const void *)cursorThis, nv);
    std::string o = "\"cursorPosition\":{\"valid\":";
    o += (tv && bv) ? "true" : "false";
    o += ",\"track\":" + (tv ? std::to_string((long)trk) : std::string("null"));
    o += ",\"staff\":" + ((tv && bv) ? std::to_string((long)(staff + 1)) : std::string("null"));
    o += ",\"bar\":" + (bv ? std::to_string((long)(bar + 1)) : std::string("null"));
    o += ",\"voice\":" + ((tv && bv) ? std::to_string((long)(voice + 1)) : std::string("null"));
    o += ",\"beat\":" + (bev ? std::to_string((long)beat) : std::string("null"));
    o += ",\"trackValid\":";
    o += tv ? "true" : "false";
    o += ",\"barValid\":";
    o += bv ? "true" : "false";
    o += ",\"beatValid\":";
    o += bev ? "true" : "false";
    o += ",\"noteValid\":";
    o += nv ? "true" : "false";
    o += "}";
    uintptr_t rangeRef = 0;
    if (safeCallPtr(gpcoreBase + RVA_SCORE_CURSOR_SELECTIONRANGE, (const void *)cursorThis, rangeRef) &&
        rangeRef >= 0x10000) {
        o += ",\"selection\":" + selectionRangeJson(gpcoreBase, rangeRef);
    } else {
        o += ",\"selection\":{\"valid\":false,\"error\":\"selection_range_unreadable\"}";
    }
    o += ",\"selectionRestored\":false";
    return o;
}

static std::string cursorStateJson(const CursorState &c)
{
    std::string o = "{\"ok\":";
    o += c.ok ? "true" : "false";
    o += ",\"implOk\":";
    o += c.implOk ? "true" : "false";
    o += ",\"nextInsertRhythm\":";
    if (c.rhythmOk) {
        o += "{\"rhythm\":";
        appendJsonString(o, c.rhythmName);
        o += ",\"rhythmRaw\":" + std::to_string((long)c.rhythmValue);
        o += ",\"dots\":" + std::to_string((unsigned long)c.dots);
        o += ",\"tuplet\":";
        if (c.hasTuplet)
            o += "{\"num\":" + std::to_string((int)c.tupNum) + ",\"den\":" + std::to_string((int)c.tupDen) + "}";
        else
            o += "null";
        o += ",\"secondaryTuplet\":";
        if (c.hasSecondaryTuplet)
            o += "{\"num\":" + std::to_string((int)c.secNum) + ",\"den\":" + std::to_string((int)c.secDen) + "}";
        else
            o += "null";
        o += ",\"duration\":\"" + std::to_string((long)c.durNum) + "/" + std::to_string((long)c.durDen) + "\"}";
    } else {
        o += "null";
    }
    o += ",\"nextInsertDynamicRaw\":";
    if (c.dynamicOk) o += std::to_string((long)c.dynamicRaw); else o += "null";
    o += ",\"nextInsertOttaviaRaw\":";
    if (c.ottaviaOk) o += std::to_string((long)c.ottaviaRaw); else o += "null";
    o += ",\"nextInsertSoundRaw\":";
    if (c.soundOk) o += std::to_string((unsigned long)c.soundRaw); else o += "null";
    o += ",\"nextInsertSoundEffective\":";
    if (c.effectiveSoundOk) o += std::to_string((unsigned long)c.effectiveSound); else o += "null";
    o += ",\"selectionRestored\":false";
    o += ",\"note\":\"raw fields read directly from ScoreCursor Impl (+0x60/+0x64/+0x68); "
         "nextInsertSoundEffective is the selection-dependent getter value; user selection is not restored\"";
    o += "}";
    return o;
}

static std::string getCursorStateJson()
{
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("cursor_state", "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson("cursor_state", "no_active_document", "no_current_document_view");
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    WriteCtx w;
    w.gpcoreBase = moduleBase(L"GPCore.dll");
    w.score = (void *)(uintptr_t)ci.score;
    if (w.gpcoreBase < 0x10000)
        return errorJson("cursor_state", "gpcore_missing", "GPCore.dll not loaded");
    CursorState c;
    std::string detail;
    bool ok = captureCursorState(w, c, detail);
    std::string cs = cursorStateJson(c);
    cursorStateReset(w, c); // release the RhythmValue copy
    std::string o = "{\"ok\":";
    o += ok ? "true" : "false";
    o += ",\"cmd\":\"cursor_state\",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += std::string(",\"cursor\":") + cs;
    if (w.gpcoreBase >= 0x10000 && ci.score >= 0x10000)
        o += "," + selectionContextJson(w.gpcoreBase, (uintptr_t)ci.score);
    else
        o += ",\"cursorPosition\":null,\"selection\":null,\"selectionRestored\":false";
    o += ",\"detail\":";
    appendJsonString(o, detail);
    o += "}";
    return o;
}

// -------------------------------------------------- M2.5 SEH macro self-heal
// GUI-thread only. Records whether the current request opened a macro on the
// CommandStack, and at which macro depth, so a hardware exception caught by
// runGuiTaskSeh can be cleaned up without blind double endMacroCommand calls.
// Macro depth lives at CommandStack+0x58 (ghidra-gpcore-api.md §3.2); verified
// in M2 test_stack_debug (0 -> 1 after a SEH with an open macro).
struct MacroGuardState {
    int phase = 0; // 0 idle, 1 open, 2 ending (endMacroCommand called), 3 closed
    uintptr_t gpcoreBase = 0;
    uintptr_t commandStack = 0;
    int32_t depthBefore = -1;
};
static MacroGuardState g_macroGuard;

static int32_t readMacroDepth(uintptr_t cs)
{
    int32_t d = -1;
    if (cs < 0x10000) return -1;
    if (!readI32(cs + 0x58, d)) return -1;
    return d;
}

struct MacroRecoveryCtx {
    uintptr_t gpcoreBase;
    uintptr_t commandStack;
    int phase;
    int32_t depthBefore;
    int32_t depthNow;
    int32_t depthAfter;
    int calledEnd;
    int ok;
    int ambiguous;
};

static void macroRecoveryBody(void *p)
{
    MacroRecoveryCtx *c = (MacroRecoveryCtx *)p;
    c->ok = 0;
    c->depthNow = -1;
    c->depthAfter = -1;
    if (c->commandStack < 0x10000)
        return;
    int32_t d = -1;
    if (!readI32(c->commandStack + 0x58, d))
        return;
    c->depthNow = d;
    if (c->phase == 1 && d > c->depthBefore) {
        // Only when our macro is actually still on the stack: discard it.
        WriteCtx w;
        w.gpcoreBase = c->gpcoreBase;
        w.commandStack = (void *)c->commandStack;
        wrEndMacro(w, false, false);
        c->calledEnd = 1;
    } else if (c->phase == 2) {
        // endMacroCommand already popped the macro (or is mid-redo): never call it again.
        c->ambiguous = 1;
    }
    int32_t d2 = -1;
    if (readI32(c->commandStack + 0x58, d2))
        c->depthAfter = d2;
    c->ok = 1;
}

// M2.5 Step 1 request-level transaction ledger (GUI thread only). Tracks how
// many structure commands / the content macro were committed so a hardware
// exception (SEH) can roll the request back even though C++ catch handlers are
// bypassed by SEH.
struct TxState {
    bool active = false;
    bool uncertain = false;
    std::string requestId;
    std::string docId;
    int phase = 0; // 1=structure, 2=content macro, 3=post-commit/readback
    unsigned plannedSteps = 0;        // planned undo steps (structure waves/commands + content macro)
    unsigned structureUndoSteps = 0;  // undo steps committed by the structure phase (1 per command or per wave)
    unsigned structureCommands = 0;   // structural commands executed (e.g. 21)
    unsigned contentCommitted = 0;    // 1 after the content macro committed
    unsigned maximumUndo = 0;
    uintptr_t gpcoreBase = 0;
    void *score = nullptr;
    void *model = nullptr;
    void *commandStack = nullptr;
    bool cursorValid = false;
};
static TxState g_tx;
// The single captured CursorState for the active request (holds a RhythmValue copy;
// kept global so TxState copies never memcpy a non-trivial RhythmValue).
static CursorState g_txCursor;
static bool g_stackSuspect = false; // SEH cleanup could not prove a clean macro stack: block writes until stack_state

struct TxRecoveryCtx {
    uintptr_t gpcoreBase;
    void *score;
    void *model;
    void *commandStack;
    unsigned stepsToRollback;
    unsigned rolledBack;
    int ok;
    int undoAvailStopped;
};

static void txRecoveryBody(void *p)
{
    TxRecoveryCtx *c = (TxRecoveryCtx *)p;
    c->ok = 0;
    c->rolledBack = 0;
    c->undoAvailStopped = 0;
    if (c->gpcoreBase < 0x10000 || c->commandStack == nullptr)
        return;
    WriteCtx w;
    w.gpcoreBase = c->gpcoreBase;
    w.score = c->score;
    w.model = c->model;
    w.commandStack = c->commandStack;
    for (unsigned k = 0; k < c->stepsToRollback; ++k) {
        if (!wrUndoAvailable(w)) {
            c->undoAvailStopped = 1;
            break;
        }
        wrUndo(w);
        c->rolledBack++;
    }
    c->ok = 1;
}

static std::string recoverMacroAfterSeh()
{
    int macroPhase = g_macroGuard.phase;
    std::string rec;
    bool cleanupOk = true;
    bool ambiguous = false;
    if (macroPhase != 0) {
        MacroRecoveryCtx c;
        memset(&c, 0, sizeof(c));
        c.gpcoreBase = g_macroGuard.gpcoreBase;
        c.commandStack = g_macroGuard.commandStack;
        c.phase = macroPhase;
        c.depthBefore = g_macroGuard.depthBefore;
        c.depthNow = -1;
        c.depthAfter = -1;
        bool sehOk = runGuiTaskSeh(macroRecoveryBody, &c);
        cleanupOk = sehOk && c.depthAfter >= 0 && c.depthAfter == c.depthBefore;
        ambiguous = (macroPhase == 2);
        while (!rec.empty()) rec.pop_back();
        rec = ",\"macro_recovery\":{\"phase\":";
        rec += std::to_string((long)macroPhase);
        rec += ",\"phaseName\":\"";
        rec += macroPhase == 1 ? "open" : (macroPhase == 2 ? "ending" : (macroPhase == 3 ? "closed" : "idle"));
        rec += "\",\"depthBefore\":";
        if (c.depthBefore < 0) rec += "null"; else rec += std::to_string((long)c.depthBefore);
        rec += ",\"depthNow\":";
        if (c.depthNow < 0) rec += "null"; else rec += std::to_string((long)c.depthNow);
        rec += ",\"calledEnd\":";
        rec += c.calledEnd ? "true" : "false";
        rec += ",\"depthAfter\":";
        if (c.depthAfter < 0) rec += "null"; else rec += std::to_string((long)c.depthAfter);
        rec += ",\"recovery_ran\":";
        rec += sehOk ? "true" : "false";
        rec += ",\"cleanupOk\":";
        rec += cleanupOk ? "true" : "false";
        rec += ",\"ambiguous\":";
        rec += ambiguous ? "true" : "false";
        rec += ",\"note\":\"";
        if (macroPhase == 1) {
            if (c.calledEnd)
                rec += "SEH before endMacroCommand: residual macro discarded with endMacroCommand(false,false)";
            else
                rec += "SEH before endMacroCommand, but actual macroDepth did not exceed depthBefore; no endMacroCommand call";
        } else if (macroPhase == 2) {
            rec += "SEH during/after endMacroCommand: not calling endMacroCommand again; score may be partially modified, verify by snapshot";
        } else {
            rec += "SEH after endMacroCommand completed: not calling endMacroCommand again; writes may have committed, verify by snapshot";
        }
        rec += "\"";
    }
    g_macroGuard.phase = 0;

    if (macroPhase == 0 && g_tx.active) {
        // Structure phase (no open macro) or post-commit readback: emit an explicit
        // idle macro_recovery so every SEH response has the same field set.
        int32_t md = -1;
        if (g_tx.commandStack != nullptr)
            md = readMacroDepth((uintptr_t)g_tx.commandStack);
        bool cleanup = (md == 0);
        rec = ",\"macro_recovery\":{\"phase\":0,\"phaseName\":\"idle\",\"depthBefore\":null";
        rec += ",\"depthNow\":";
        if (md < 0) rec += "null"; else rec += std::to_string((long)md);
        rec += ",\"calledEnd\":false,\"depthAfter\":";
        if (md < 0) rec += "null"; else rec += std::to_string((long)md);
        rec += ",\"recovery_ran\":true,\"cleanupOk\":";
        rec += cleanup ? "true" : "false";
        rec += ",\"ambiguous\":false,\"note\":\"SEH outside an open macro (structure phase / post-commit): "
               "no endMacroCommand call; macroDepth checked\"}";
        if (!cleanup)
            g_stackSuspect = true;
    }

    if (g_tx.active) {
        TxState tx = g_tx;
        unsigned stepsCommitted = tx.structureUndoSteps + tx.contentCommitted;
        bool uncertain = tx.uncertain;
        bool skipRollback = false;
        unsigned stepsToRollback = 0;
        if (macroPhase == 2) {
            // endMacroCommand called but did not return: cannot know whether the
            // content macro was pushed -> do not touch the stack blindly.
            uncertain = true;
            skipRollback = true;
        } else if (macroPhase == 1) {
            // macro was open; macroRecoveryBody discarded it (not pushed)
            stepsToRollback = tx.structureUndoSteps;
        } else {
            stepsToRollback = stepsCommitted;
        }
        if (!cleanupOk) {
            uncertain = true;
            skipRollback = true;
        }
        unsigned rolledBack = 0;
        bool rollbackOk = false;
        if (skipRollback) {
            rollbackOk = false;
        } else if (stepsToRollback == 0) {
            rollbackOk = true;
        } else {
            TxRecoveryCtx tc;
            memset(&tc, 0, sizeof(tc));
            tc.gpcoreBase = tx.gpcoreBase;
            tc.score = tx.score;
            tc.model = tx.model;
            tc.commandStack = tx.commandStack;
            tc.stepsToRollback = stepsToRollback;
            bool txSeh = runGuiTaskSeh(txRecoveryBody, &tc);
            rolledBack = tc.rolledBack;
            rollbackOk = txSeh && tc.ok && rolledBack == stepsToRollback;
            if (!rollbackOk)
                uncertain = true;
        }
        unsigned remaining = stepsToRollback - rolledBack; // rolledBack <= stepsToRollback
        bool writesCommitted = uncertain || (remaining > 0);
        const char *txState = uncertain ? "uncertain" : (remaining == 0 ? "rolled_back" : "rollback_incomplete");

        // Tombstone: record the outcome so a retry with the same request_id does
        // not blindly re-execute.
        RequestUndoRecord trec;
        trec.docId = tx.docId;
        trec.undoSteps = remaining;
        trec.maximumUndo = tx.maximumUndo;
        trec.completed = true;
        trec.inFlight = false;
        trec.uncertain = uncertain || remaining > 0;
        trec.failed = true;
        trec.outcome = txState;
        try {
            WriteCtx w;
            w.gpcoreBase = tx.gpcoreBase;
            w.score = tx.score;
            w.model = tx.model;
            w.commandStack = tx.commandStack;
            trec.undoCountAfter = wrUndoCount(w);
            trec.undoCountBefore = trec.undoCountAfter + remaining;
        } catch (...) {}
        recordRequestProgress(tx.requestId, trec);

        bool cursorRestored = false;
        if (tx.cursorValid) {
            CursorRestoreCtx crc;
            crc.w.gpcoreBase = tx.gpcoreBase;
            crc.w.score = tx.score;
            crc.w.model = tx.model;
            crc.w.commandStack = tx.commandStack;
            crc.c = &g_txCursor;
            bool cSeh = runGuiTaskSeh(cursorRestoreBody, &crc);
            cursorRestored = cSeh && crc.ok;
            WriteCtx cw;
            cw.gpcoreBase = tx.gpcoreBase;
            cw.score = tx.score;
            cw.model = tx.model;
            cw.commandStack = tx.commandStack;
            cursorStateReset(cw, g_txCursor);
        }

        std::string txj = ",\"transaction\":{\"active\":true,\"requestId\":";
        appendJsonString(txj, tx.requestId);
        txj += ",\"phase\":" + std::to_string(tx.phase);
        txj += ",\"plannedSteps\":" + std::to_string(tx.plannedSteps);
        txj += ",\"stepsCommittedBeforeRecovery\":" + std::to_string(stepsCommitted);
        txj += ",\"commandsCommittedBeforeRecovery\":" + std::to_string(tx.structureCommands);
        txj += ",\"stepsToRollback\":" + std::to_string(stepsToRollback);
        txj += ",\"stepsRolledBack\":" + std::to_string(rolledBack);
        txj += ",\"stepsRemaining\":" + std::to_string(remaining);
        txj += ",\"rollbackOk\":";
        txj += rollbackOk ? "true" : "false";
        txj += ",\"skipRollback\":";
        txj += skipRollback ? "true" : "false";
        txj += ",\"transactionState\":";
        appendJsonString(txj, txState);
        txj += ",\"writesCommitted\":";
        txj += writesCommitted ? "true" : "false";
        txj += ",\"uncertain\":";
        txj += (uncertain || remaining > 0) ? "true" : "false";
        txj += ",\"cursor_restored\":";
        txj += cursorRestored ? "true" : "false";
        txj += "}";
        rec += txj;
        if (!cleanupOk)
            g_stackSuspect = true;
        g_tx.active = false;
        g_tx.uncertain = uncertain || remaining > 0;
    } else if (macroPhase != 0 && !cleanupOk) {
        g_stackSuspect = true;
    }
    if (macroPhase != 0)
        rec += "}"; // close the macro_recovery object (transaction was appended inside it)
    return rec;
}

static std::vector<std::string> splitBy(const std::string &s, char sep)
{
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        size_t n = s.find(sep, pos);
        if (n == std::string::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, n - pos));
        pos = n + 1;
    }
    return out;
}

static std::string wideToUtf8(const wchar_t *w)
{
    if (!w || !*w) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s((size_t)(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

// ------------------------------------------------------------ apply_edits request

// RhythmValue::Value enum (m25-research §3.1, calibrated against GPIF):
// 0=Long,1=DWhole,2=Whole,3=Half,4=Quarter,5=Eighth,6=Sixteenth,7=ThirtySecond,
// 8=SixtyFourth,9=128th,10=256th.
static int rhythmValueForName(const std::string &name, bool &ok)
{
    ok = true;
    if (name == "long") return 0;
    if (name == "dwhole") return 1;
    if (name == "whole") return 2;
    if (name == "half") return 3;
    if (name == "quarter") return 4;
    if (name == "eighth") return 5;
    if (name == "16th") return 6;
    if (name == "32nd") return 7;
    if (name == "64th") return 8;
    if (name == "128th") return 9;
    if (name == "256th") return 10;
    ok = false;
    return -1;
}

struct TechOpParams {
    std::string mode;      // bend preset
    std::string scope;     // tie: note|beat
    double semitones = 1.0;
    bool hasMode = false, hasSemitones = false;
    bool enabled = true;   // canonical enabled/checked (default true)
    bool hasEnabled = false, hasChecked = false;
    bool enabledVal = true, checkedVal = true;
    std::string parseErrorCode, parseErrorDetail;
    bool preview = false;
    bool tied = true;
    bool hasTied = false;
    bool mergeable = false;
    bool clear = false;    // slide: enabled=false or types empty
    std::vector<std::string> types;
    std::vector<std::pair<double, double>> points; // pos_pct, semitones
    int stringNo = -1, fret = -1;
    bool hasString = false, hasFret = false;
    // task-56 second-batch simple effect params
    int intVal = 0; bool hasInt = false;
    int speed = 190; bool hasSpeed = false;
    double delay = 0.22; bool hasDelay = false;
    // Track B params
    float harmonicFret = -1.0f; bool hasHarmonicFret = false;
    int trillFret = -1; bool hasTrillFret = false;
    int trillSpeed = 16; bool hasTrillSpeed = false;
    bool confirmClearNotes = false;
    bool whammyExtend = false;
    std::vector<int> patternVals;
    int patternBeatCount = 1; bool hasPatternBeatCount = false;
    // task-63 A1 tie destination (explicit to or resolved default)
    bool hasTo = false;
    int toTrack = -1, toStaff = -1, toBar = -1, toVoice = -1, toBeat = -1, toNote = -1;
    int toMidi = -1, toString = -1, toFret = -1;
    // task-63 A3 dynamic value (5=ppp .. 12=fff)
    int dynamicVal = -1;
    // task-63 A4 FreeText / grace mode
    std::string text; bool hasText = false;
    // B-001 tuplet v0.1 (set_tuplet_group / settuplet)
    int tupletBeatCount = 0;
    std::string tupletRatioRaw;
    int tupletNum = 0, tupletDen = 0;
    std::string tupletLevelRaw;
    int tupletLevel = 0;
    std::string tupletCompensation = "preexisting";
    int tupletBaseRhythmValue = -1;
    int64_t tupletExpectedNum = 0, tupletExpectedDen = 1;
    // resolved bend params (7 floats) and flags (for plans)
    float bendVals[7] = {0, 0, 0, 0, 50, 50, 100};
    int expectBendType = -1;
    std::vector<int> slideFlags;
};

struct ApplyEdit {
    std::string op; // fret | setnote | add | del | setrhythm | setdots | replace (+ test-only seh | seh_after_end)
    int track = 0, staff = 0, bar = 0, voice = 0, beat = 0, note = -1;
    int stringNo = 0;        // raw value: stringIndex when stringMode=0, stringNumber when 1
    int stringMode = 0;      // 0 = GPIF 0-based stringIndex, 1 = 1-based player stringNumber
    int fret = 0;
    bool addDead = false;    // for add: optionally mark added note as dead in same macro
    std::string rhythmName;  // for setrhythm
    int rhythmValue = -1;    // resolved RhythmValue::Value for setrhythm
    int dots = 0;            // for setdots (0..3)
    // Step 2 music ops: adddrum (midi + optional articulation) / addmidi (midi + optional accidental)
    int midi = -1;
    int accidental = -3;     // -3 = automatic sentinel (GUI virtual keyboard default)
    int articulation = -1;   // -1 = lookup by midi; >=0 = explicit InstrumentSet art index
    TechOpParams tech;       // task-53 technique op params
    // ---- Batch 2-B1 (W1 first batch): repeat / alternate endings / directions / accent / triplet feel
    bool hasStart = false, startVal = false;
    bool hasEnd = false, endVal = false;
    int countVal = 0; bool hasCount = false;
    int altMask = -1; bool hasAltMask = false;
    bool hasBarEnd = false; int barEnd = 0;
    int directionMark = -1; bool hasDirectionMark = false;
    std::vector<int> directionMarks; bool hasDirections = false; bool directionClear = false;
    int tripletFeelVal = -1; bool hasTripletFeel = false;
    uint32_t accentAdd = 0, accentDel = 0; bool hasAccent = false;
    int antiAccentVal = -1; bool hasAntiAccent = false;
    // ---- Batch 2-B2 (W1 second batch): tempo automation / lyrics
    int tempoAction = 0; bool hasTempoAction = false; // 0 set, 1 delete
    double tempoPos = 0.0; bool hasTempoPos = false;
    double tempoBpm = 0.0; bool hasTempoBpm = false;
    int tempoUnit = 2; bool hasTempoUnit = false;
    bool tempoLinear = false; bool hasTempoLinear = false;
    bool tempoVisible = true; bool hasTempoVisible = false;
    bool tempoClear = false;
    int lyricLine = -1; bool hasLyricLine = false;
    std::string lyricText; bool hasLyricText = false;
    int lyricBarOffset = 0; bool hasLyricBarOffset = false;
    int lyricVisible = -1; // -1 not given, 0 false, 1 true
    bool lyricClearAll = false;
    // ---- Batch 2-B3 (W1 third batch): chord / diagram
    std::string chordName; bool hasChordName = false;
    int chordType = -1; bool hasChordType = false; // 0..28
    std::string chordRoot, chordBass; bool hasChordRoot = false, hasChordBass = false;
    std::vector<int> chordFrets; bool hasChordFrets = false; // relative: -1 muted, 0 open, 1..5
    int chordBaseFret = 1; bool hasChordBaseFret = false;
    bool chordShowDiagram = true, chordShowName = true, chordShowFingering = true;
    bool hasChordShowDiagram = false, hasChordShowName = false, hasChordShowFingering = false;
    std::vector<int> chordBarres; bool hasChordBarres = false;
    bool chordOverwriteNotes = false; bool hasChordOverwriteNotes = false;
};

// Structure op: executed one command at a time, re-reading the model after each
// (never inside a macro with later commands that depend on the new indexes).
struct StructOp {
    std::string op; // createbeat | removebeat | addbars | removebars | settempo | settimesig | setkeysig
    int track = 0, staff = 0, bar = 0, voice = 0, beat = 0;
    std::string rhythmName;
    int rhythmValue = 0;
    int dots = 0;
    // task-59 document/bar structure ops
    int index = -1, count = 0;      // add_bars
    int first = 0, last = 0;        // remove_bars / range
    double bpm = 0; int unit = 2; std::string label; // set_tempo
    int numerator = 0, denominator = 0; // set_time_signature
    int fromBar = 0, toBar = 0;     // set_time_signature / set_key_signature
    int accidentalCount = 0; bool isMajor = true, transposeAsSharps = true; // set_key_signature
    std::string sectionLetter, sectionText; bool sectionPresent = true; // task-63 set_section
    bool anacrusis = false;
};

struct ApplyReq {
    std::string docId, expectedRev, requestId, undoPolicy;
    bool allTracks = true;
    std::vector<int> tracks;
    int barFrom = 0, barTo = 0;
    bool allStaffs = true;
    std::vector<int> staffs;
    bool allVoices = true;
    std::vector<int> voices;
    std::vector<ApplyEdit> edits;
    std::vector<StructOp> structureOps;
    std::string responseMode = "full";   // full | compact
    std::string snapshotScope = "auto";  // auto | full
    std::string rawKey;
};

static bool parseIdList(const std::string &tok, int lo, int hi, std::vector<int> &out)
{
    out.clear();
    if (tok.empty()) return false;
    std::vector<std::string> parts = splitBy(tok, ',');
    if (parts.empty() || parts.size() > 256) return false;
    for (size_t i = 0; i < parts.size(); ++i) {
        int v = 0;
        if (!parseExactInt(parts[i], v) || v < lo || v > hi) return false;
        out.push_back(v);
    }
    return !out.empty();
}

static bool parseStructureSpec(const std::string &spec, std::vector<StructOp> &out, std::string &err)
{
    std::vector<std::string> items = splitBy(spec, ';');
    if (items.size() > 200) { err = "too_many_structure_ops"; return false; }
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].empty()) continue;
        std::vector<std::string> f = splitBy(items[i], ',');
        StructOp o;
        o.op = lowerCopy(f[0]);
        if (o.op == "setanacrusis") {
            if (f.size() != 7) { err = "structure_field_count"; return false; }
            if ((f[1] != "0" && f[1] != "1") || f[2] != "0" || f[3] != "0" ||
                f[4] != "0" || f[5] != "-" || f[6] != "0") {
                err = "invalid_set_anacrusis"; return false;
            }
            o.anacrusis = f[1] == "1";
            out.push_back(o);
            continue;
        }
        if (f.size() != 8) { err = "structure_field_count"; return false; }
        // task-59: document/bar structure ops use an op-specific 8-field layout.
        if (o.op == "addbars" || o.op == "removebars" || o.op == "settempo" ||
            o.op == "settimesig" || o.op == "setkeysig" || o.op == "setsection") {
            auto pi = [&](size_t idx, int &out) -> bool { return parseExactInt(f[idx], out); };
            auto hexDecode = [](const std::string &h, std::string &out) -> bool {
                out.clear();
                if (h == "-") return true;
                if (h.size() % 2 != 0) return false;
                for (size_t z = 0; z < h.size(); z += 2) {
                    auto hv = [](char c) -> int {
                        if (c >= '0' && c <= '9') return c - '0';
                        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                        return -1;
                    };
                    int hi = hv(h[z]), lo = hv(h[z + 1]);
                    if (hi < 0 || lo < 0) return false;
                    out.push_back((char)((hi << 4) | lo));
                }
                return true;
            };
            if (o.op == "setsection") {
                int present = 1;
                if (!pi(1, o.bar) || !pi(2, present)) { err = "structure_int_parse"; return false; }
                o.sectionPresent = present != 0;
                if (!hexDecode(f[3], o.sectionLetter) || !hexDecode(f[4], o.sectionText)) {
                    err = "invalid_section_text"; return false;
                }
                if (o.bar < 1 || o.bar > 1000000) { err = "structure_value_out_of_range"; return false; }
                out.push_back(o); continue;
            }
            if (o.op == "addbars") {
                if (!pi(1, o.index) || !pi(2, o.count)) { err = "structure_int_parse"; return false; }
                if (o.index < 0 || o.index > 1000000 || o.count < 1 || o.count > 64) {
                    err = "structure_value_out_of_range"; return false;
                }
            } else if (o.op == "removebars") {
                if (!pi(1, o.first) || !pi(2, o.last)) { err = "structure_int_parse"; return false; }
                if (o.first < 1 || o.last < o.first || o.last > 1000000) {
                    err = "structure_value_out_of_range"; return false;
                }
            } else if (o.op == "settempo") {
                int bpmMilli = 0;
                if (!pi(1, o.unit) || !pi(2, bpmMilli)) { err = "structure_int_parse"; return false; }
                o.bpm = (double)bpmMilli / 1000.0;
                o.label = f[3];
                if (o.unit < 0 || o.unit > 5 || o.bpm < 10.0 || o.bpm > 500.0) {
                    err = "structure_value_out_of_range"; return false;
                }
                if (o.label == "-") o.label.clear();
                if (o.label.size() > 15) { err = "tempo_label_too_long"; return false; }
                for (size_t z = 0; z < o.label.size(); ++z) {
                    unsigned char ch = (unsigned char)o.label[z];
                    if (ch < 0x20 || ch > 0x7e || ch == ',' || ch == ';' || ch == '|') {
                        err = "invalid_tempo_label"; return false;
                    }
                }
            } else if (o.op == "settimesig") {
                if (!pi(1, o.fromBar) || !pi(2, o.toBar) || !pi(3, o.numerator) || !pi(4, o.denominator)) {
                    err = "structure_int_parse"; return false;
                }
                if (o.fromBar < 1 || o.toBar < o.fromBar || o.numerator < 1 || o.numerator > 64 ||
                    o.denominator < 1 || o.denominator > 64 ||
                    (o.denominator & (o.denominator - 1)) != 0) {
                    err = "structure_value_out_of_range"; return false;
                }
            } else if (o.op == "setkeysig") {
                int maj = 1, trans = 1;
                if (!pi(1, o.fromBar) || !pi(2, o.toBar) || !pi(3, o.accidentalCount) || !pi(4, maj) || !pi(5, trans)) {
                    err = "structure_int_parse"; return false;
                }
                o.isMajor = maj != 0;
                o.transposeAsSharps = trans != 0;
                if (o.fromBar < 1 || o.toBar < o.fromBar || o.accidentalCount < -7 || o.accidentalCount > 7) {
                    err = "structure_value_out_of_range"; return false;
                }
            }
            out.push_back(o);
            continue;
        }
        int v[5];
        for (int k = 0; k < 5; ++k) {
            if (!parseExactInt(f[(size_t)k + 1], v[k])) { err = "structure_int_parse"; return false; }
        }
        o.track = v[0]; o.staff = v[1]; o.bar = v[2]; o.voice = v[3]; o.beat = v[4];
#ifdef GP8M25_TEST_ONLY
        if (o.op == "seh") { out.push_back(o); continue; }
        if (o.op == "sleep") { out.push_back(o); continue; } // beat = milliseconds (test-only timeout probe)
#endif
        if (o.op != "createbeat" && o.op != "removebeat") { err = "unsupported_structure_op"; return false; }
        if (o.track < 0 || o.staff < 1 || o.bar < 1 || o.voice < 1 || o.voice > 4 || o.beat < 0 || o.beat > 100000) {
            err = "structure_value_out_of_range";
            return false;
        }
        if (o.op == "createbeat") {
            o.rhythmName = lowerCopy(f[6]);
            bool ok = false;
            o.rhythmValue = rhythmValueForName(o.rhythmName, ok);
            if (!ok) { err = "invalid_rhythm_name"; return false; }
            if (!parseExactInt(f[7], o.dots) || o.dots < 0 || o.dots > 3) { err = "invalid_dots"; return false; }
        }
        out.push_back(o);
    }
    return true;
}

static bool isPatternOpToken(const std::string &op)
{
    return op == "pick_stroke_pattern" || op == "pick_stroke_default_pattern"
        || op == "arpeggio_pattern" || op == "brush_pattern"
        || op == "golpe_pattern" || op == "wah_pattern" || op == "bass_attack_pattern";
}

static bool isFxNoteOpToken(const std::string &op)
{
    return op == "let_ring" || op == "tapping_right" || op == "tapping_left"
        || op == "ornament" || op == "vibrato" || op == "pick_scrape"
        || op == "harmonic" || op == "trill";
}

static bool isFxStringedOpToken(const std::string &op)
{
    return op == "tapping_right" || op == "tapping_left" || op == "vibrato"
        || op == "pick_scrape" || op == "slap" || op == "pop" || op == "wide_vibrato"
        || op == "harmonic" || op == "trill" || op == "whammy" || op == "bass_attack_pattern";
}

static bool isFxOpToken(const std::string &op)
{
    return op == "let_ring" || op == "tapping_right" || op == "tapping_left" || op == "ornament"
        || op == "vibrato" || op == "pick_stroke" || op == "golpe" || op == "fadding" || op == "wah"
        || op == "slashed" || op == "timer" || op == "slap" || op == "pop" || op == "wide_vibrato"
        || op == "beat_legato" || op == "pick_scrape" || op == "arpeggio" || op == "brush"
        || op == "rasgueado"
        || op == "harmonic" || op == "tremolo_picking" || op == "trill" || op == "whammy"
        || op == "dead_slapped" || isPatternOpToken(op);
}

static bool isP0BeatOpToken(const std::string &op)
{
    return op == "setdynamic" || op == "setfreetext" || op == "setgrace" || op == "settuplet";
}

static bool isTechniqueOpToken(const std::string &op)
{
    return op == "bend" || op == "slide" || op == "hopo" || op == "palm" || op == "dead" || op == "tie"
        || isFxOpToken(op) || isP0BeatOpToken(op);
}

static void techParamFail(TechOpParams &t, const std::string &code, const std::string &detail)
{
    if (t.parseErrorCode.empty()) {
        t.parseErrorCode = code;
        t.parseErrorDetail = detail;
    }
}

static bool parseTechBool(const std::string &v, bool &out)
{
    std::string s = lowerCopy(v);
    if (s == "1" || s == "true" || s == "yes") { out = true; return true; }
    if (s == "0" || s == "false" || s == "no") { out = false; return true; }
    return false;
}

static bool parseTechDouble(const std::string &v, double &out)
{
    if (v.empty()) return false;
    char *end = nullptr;
    errno = 0;
    double d = strtod(v.c_str(), &end);
    if (end == v.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(d))
        return false;
    out = d;
    return true;
}

// Compact technique extra format produced by the MCP server:
//   key=value|key=value ...   (no commas or semicolons; points use '~' and ':')
static void parseTechExtra(const std::string &op, const std::string &extra, ApplyEdit &e)
{
    TechOpParams &t = e.tech;
    if (op == "tie") { t.tied = true; t.scope = "note"; }
    if (extra.empty() || extra == "-")
        return;
    std::vector<std::string> parts = splitBy(extra, '|');
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].empty()) continue;
        size_t eq = parts[i].find('=');
        if (eq == std::string::npos) {
            techParamFail(t, "invalid_parameter", "technique parameter must be key=value: " + parts[i]);
            continue;
        }
        std::string k = lowerCopy(parts[i].substr(0, eq));
        std::string v = parts[i].substr(eq + 1);
        if (k == "enabled" || k == "checked") {
            bool b = true;
            if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", k + " must be boolean"); continue; }
            if (k == "enabled") { t.hasEnabled = true; t.enabledVal = b; }
            else { t.hasChecked = true; t.checkedVal = b; }
            continue;
        }
        if (isFxOpToken(op)) {
            if (k == "mode" || k == "style" || k == "direction") {
                t.mode = lowerCopy(v); t.hasMode = true; continue;
            }
            if (k == "value") {
                int iv = 0;
                if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", "value must be an integer"); continue; }
                t.intVal = iv; t.hasInt = true; continue;
            }
            if (k == "speed") {
                int iv = 0;
                if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", "speed must be an integer"); continue; }
                t.speed = iv; t.hasSpeed = true; continue;
            }
            if (k == "delay") {
                double d = 0;
                if (!parseTechDouble(v, d)) { techParamFail(t, "invalid_parameter", "delay must be a number"); continue; }
                t.delay = d; t.hasDelay = true; continue;
            }
            if (k == "harmonic_fret") {
                double d = 0;
                if (!parseTechDouble(v, d)) { techParamFail(t, "invalid_parameter", "harmonic_fret must be a number"); continue; }
                t.harmonicFret = (float)d; t.hasHarmonicFret = true; continue;
            }
            if (k == "trill_fret") {
                int iv = 0;
                if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", "trill_fret must be an integer"); continue; }
                t.trillFret = iv; t.hasTrillFret = true; continue;
            }
            if (k == "trill_speed") {
                int iv = 0;
                if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", "trill_speed must be an integer"); continue; }
                t.trillSpeed = iv; t.hasTrillSpeed = true; continue;
            }
            if (k == "confirm_clear_notes") {
                bool b = false;
                if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "confirm_clear_notes must be boolean"); continue; }
                t.confirmClearNotes = b; continue;
            }
            if (k == "whammy_extend") {
                bool b = false;
                if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "whammy_extend must be boolean"); continue; }
                t.whammyExtend = b; continue;
            }
            if (k == "beat_count") {
                int iv = 0;
                if (!parseExactInt(v, iv) || iv < 1 || iv > 500) {
                    techParamFail(t, "invalid_parameter", "beat_count must be an integer 1..500"); continue;
                }
                t.patternBeatCount = iv; t.hasPatternBeatCount = true; continue;
            }
            if (k == "pattern") {
                t.patternVals.clear();
                std::vector<std::string> ps = splitBy(v, '+');
                for (size_t pi = 0; pi < ps.size(); ++pi) {
                    if (ps[pi].empty()) continue;
                    int iv = 0;
                    if (!parseExactInt(ps[pi], iv)) { techParamFail(t, "invalid_parameter", "pattern entries must be integers"); break; }
                    t.patternVals.push_back(iv);
                }
                continue;
            }
            if (op == "whammy" && k == "semitones") {
                double d = 0;
                if (!parseTechDouble(v, d)) { techParamFail(t, "invalid_semitones", "semitones must be a number"); continue; }
                t.semitones = d; t.hasSemitones = true; continue;
            }
            if (op == "whammy" && k == "points") {
                std::vector<std::string> pts = splitBy(v, '~');
                if (pts.size() > 3) { techParamFail(t, "unsupported_whammy_points", "at most 3 whammy points are representable"); continue; }
                if (pts.size() < 2) { techParamFail(t, "invalid_whammy_points", "points requires 2 or 3 anchors"); continue; }
                bool ok = true;
                for (size_t p = 0; p < pts.size(); ++p) {
                    size_t c = pts[p].find(':');
                    double pos = 0, semi = 0;
                    if (c == std::string::npos || !parseTechDouble(pts[p].substr(0, c), pos) ||
                        !parseTechDouble(pts[p].substr(c + 1), semi)) { ok = false; break; }
                    t.points.push_back(std::make_pair(pos, semi));
                }
                if (!ok) { t.points.clear(); techParamFail(t, "invalid_whammy_points", "point must be pos_pct:semitones"); }
                continue;
            }
        }
        if (op == "bend" && (k == "mode" || k == "preset")) {
            if (t.hasMode && t.mode != lowerCopy(v)) { techParamFail(t, "conflicting_parameters", "mode/preset conflict"); continue; }
            t.mode = lowerCopy(v); t.hasMode = true; continue;
        }
        if (op == "bend" && k == "semitones") {
            double d = 0;
            if (!parseTechDouble(v, d)) { techParamFail(t, "invalid_semitones", "semitones must be a number"); continue; }
            t.semitones = d; t.hasSemitones = true; continue;
        }
        if (op == "bend" && k == "points") {
            std::vector<std::string> pts = splitBy(v, '~');
            if (pts.size() > 3) { techParamFail(t, "unsupported_bend_points", "at most 3 bend points are representable"); continue; }
            if (pts.size() < 2) { techParamFail(t, "invalid_bend_points", "points requires 2 or 3 anchors"); continue; }
            bool ok = true;
            for (size_t p = 0; p < pts.size(); ++p) {
                size_t c = pts[p].find(':');
                double pos = 0, semi = 0;
                if (c == std::string::npos || !parseTechDouble(pts[p].substr(0, c), pos) ||
                    !parseTechDouble(pts[p].substr(c + 1), semi)) { ok = false; break; }
                t.points.push_back(std::make_pair(pos, semi));
            }
            if (!ok) { t.points.clear(); techParamFail(t, "invalid_bend_points", "point must be pos_pct:semitones"); }
            continue;
        }
        if (op == "bend" && k == "mergeable") {
            bool b = false;
            if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "mergeable must be boolean"); continue; }
            t.mergeable = b; continue;
        }
        if (op == "slide" && k == "types") {
            t.types.clear();
            if (!v.empty()) {
                std::vector<std::string> ts = splitBy(v, '+');
                for (size_t q = 0; q < ts.size(); ++q) {
                    std::string ty = lowerCopy(ts[q]);
                    if (!ty.empty()) t.types.push_back(ty);
                }
            }
            continue;
        }
        if ((op == "slide" || op == "dead") && (k == "string" || k == "fret")) {
            int iv = 0;
            if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", k + " must be an integer"); continue; }
            if (k == "string") { t.stringNo = iv; t.hasString = true; }
            else { t.fret = iv; t.hasFret = true; }
            continue;
        }
        if (op == "hopo" && k == "preview") {
            bool b = false;
            if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "preview must be boolean"); continue; }
            t.preview = b; continue;
        }
        if (op == "palm" && k == "mergeable") {
            bool b = false;
            if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "mergeable must be boolean"); continue; }
            t.mergeable = b; continue;
        }
        if (op == "tie" && k == "tied") {
            bool b = true;
            if (!parseTechBool(v, b)) { techParamFail(t, "invalid_parameter", "tied must be boolean"); continue; }
            t.tied = b; t.hasTied = true; continue;
        }
        if (op == "tie" && k == "scope") {
            std::string s = lowerCopy(v);
            if (s != "note" && s != "beat") { techParamFail(t, "invalid_parameter", "scope must be note or beat"); continue; }
            t.scope = s; continue;
        }
        if (op == "tie" && (k == "to_bar" || k == "to_beat" || k == "to_note" || k == "to_track" ||
                            k == "to_staff" || k == "to_voice" || k == "to_midi" || k == "to_string" || k == "to_fret")) {
            int iv = 0;
            if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_parameter", k + " must be an integer"); continue; }
            t.hasTo = true;
            if (k == "to_bar") t.toBar = iv;
            else if (k == "to_beat") t.toBeat = iv;
            else if (k == "to_note") t.toNote = iv;
            else if (k == "to_track") t.toTrack = iv;
            else if (k == "to_staff") t.toStaff = iv;
            else if (k == "to_voice") t.toVoice = iv;
            else if (k == "to_midi") t.toMidi = iv;
            else if (k == "to_string") t.toString = iv;
            else if (k == "to_fret") t.toFret = iv;
            continue;
        }
        if (op == "setgrace" && k == "mode") {
            std::string s = lowerCopy(v);
            if (s != "on_beat" && s != "before_beat" && s != "none" && s != "onbeat" && s != "beforebeat") {
                techParamFail(t, "invalid_parameter", "mode must be on_beat/before_beat/none");
                continue;
            }
            t.mode = s; t.hasMode = true; continue;
        }
        if (op == "setdynamic" && (k == "dynamic" || k == "value")) {
            int iv = -1;
            if (k == "value") {
                if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_dynamic", "value must be integer 5..12"); continue; }
            } else {
                std::string s = lowerCopy(v);
                if (s == "ppp") iv = 5; else if (s == "pp") iv = 6; else if (s == "p") iv = 7;
                else if (s == "mp") iv = 8; else if (s == "mf") iv = 9; else if (s == "f") iv = 10;
                else if (s == "ff") iv = 11; else if (s == "fff") iv = 12;
                else if (!parseExactInt(v, iv)) { techParamFail(t, "invalid_dynamic", "dynamic must be ppp..fff or 5..12"); continue; }
            }
            if (iv < 5 || iv > 12) { techParamFail(t, "invalid_dynamic", "dynamic must be 5..12 (ppp..fff)"); continue; }
            t.dynamicVal = iv; t.intVal = iv; t.hasInt = true; continue;
        }
        if (op == "setfreetext" && k == "text_hex") {
            // hex-encoded UTF-8 text (MCP encodes to keep the pipe/space token format)
            std::string out;
            bool ok = (v.size() % 2 == 0);
            for (size_t z = 0; ok && z < v.size(); z += 2) {
                auto hv = [](char c) -> int {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                    return -1;
                };
                int hi = hv(v[z]), lo = hv(v[z + 1]);
                if (hi < 0 || lo < 0) { ok = false; break; }
                out.push_back((char)((hi << 4) | lo));
            }
            if (!ok) { techParamFail(t, "invalid_parameter", "text_hex must be valid hex"); continue; }
            t.text = out; t.hasText = true; continue;
        }
        if (op == "settuplet") {
            if (k == "beat_count") {
                int iv = 0;
                if (!parseExactInt(v, iv)) { techParamFail(t, "tuplet_group_size_mismatch", "beat_count must be an integer"); continue; }
                t.tupletBeatCount = iv; continue;
            }
            if (k == "ratio") {
                t.tupletRatioRaw = v; continue;
            }
            if (k == "level") {
                t.tupletLevelRaw = lowerCopy(v); continue;
            }
            if (k == "compensation") {
                t.tupletCompensation = lowerCopy(v); continue;
            }
        }
        techParamFail(t, "unknown_technique_parameter", "parameter " + k + " is not supported for " + op);
    }
    if (t.hasEnabled && t.hasChecked && t.enabledVal != t.checkedVal)
        techParamFail(t, "conflicting_parameters", "enabled/checked conflict");
    if (op == "tie") {
        // tied is canonical; enabled/checked are accepted aliases. If more than one is present
        // with differing values, fail closed.
        bool saw = false; bool val = true;
        if (t.hasTied) { saw = true; val = t.tied; }
        if (t.hasEnabled) { if (saw && t.enabledVal != val) techParamFail(t, "conflicting_parameters", "tied/enabled conflict"); saw = true; val = t.enabledVal; }
        if (t.hasChecked) { if (saw && t.checkedVal != val) techParamFail(t, "conflicting_parameters", "tied/checked conflict"); saw = true; val = t.checkedVal; }
        if (saw) { t.tied = val; t.hasTied = true; }
    } else {
        if (t.hasEnabled) t.enabled = t.enabledVal;
        else if (t.hasChecked) t.enabled = t.checkedVal;
        else t.enabled = true;
    }
}

static bool parseW1Extra(const std::string &op, const std::string &extra, ApplyEdit &e, std::string &err)
{
    if (!(extra.empty() || extra == "-")) {
        std::vector<std::string> parts = splitBy(extra, '|');
        for (size_t i = 0; i < parts.size(); ++i) {
            if (parts[i].empty()) continue;
            size_t eq = parts[i].find('=');
            if (eq == std::string::npos) { err = "invalid_parameter"; return false; }
            std::string k = lowerCopy(parts[i].substr(0, eq));
            std::string v = parts[i].substr(eq + 1);
            if (op == "setrepeat") {
                if (k == "start" || k == "end") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    if (k == "start") { e.hasStart = true; e.startVal = b; }
                    else { e.hasEnd = true; e.endVal = b; }
                } else if (k == "count") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 100000) { err = "invalid_repeat_count"; return false; }
                    e.hasCount = true; e.countVal = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "setaltendings") {
                if (k == "mask") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 255) { err = "invalid_alternate_ending_mask"; return false; }
                    e.hasAltMask = true; e.altMask = iv;
                } else if (k == "bar_end") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 100000) { err = "invalid_bar_range"; return false; }
                    e.hasBarEnd = true; e.barEnd = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "setdirection") {
                if (k == "mark") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 20 || iv == 19) { err = "invalid_direction_mark"; return false; }
                    e.hasDirectionMark = true; e.directionMark = iv;
                } else if (k == "marks") {
                    e.directionMarks.clear();
                    if (!v.empty()) {
                        std::vector<std::string> ms = splitBy(v, '+');
                        for (size_t q = 0; q < ms.size(); ++q) {
                            int iv = 0;
                            if (!parseExactInt(ms[q], iv) || iv < 0 || iv > 18) { err = "invalid_direction_mark"; return false; }
                            if (std::find(e.directionMarks.begin(), e.directionMarks.end(), iv) == e.directionMarks.end())
                                e.directionMarks.push_back(iv);
                        }
                    }
                    e.hasDirections = true;
                } else if (k == "clear") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    e.directionClear = b;
                } else if (k == "bar_end") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 100000) { err = "invalid_bar_range"; return false; }
                    e.hasBarEnd = true; e.barEnd = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "setaccent") {
                if (k == "accent_add" || k == "accent_del") {
                    uint32_t m = 0;
                    if (!v.empty()) {
                        std::vector<std::string> bs = splitBy(v, '+');
                        for (size_t q = 0; q < bs.size(); ++q) {
                            int iv = 0;
                            if (!parseExactInt(bs[q], iv) ||
                                !(iv == 1 || iv == 2 || iv == 4 || iv == 8 || iv == 16)) {
                                err = "invalid_accent_flag"; return false;
                            }
                            m |= (uint32_t)iv;
                        }
                    }
                    if (k == "accent_add") e.accentAdd |= m; else e.accentDel |= m;
                    e.hasAccent = true;
                } else if (k == "anti") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 3) { err = "invalid_anti_accent"; return false; }
                    e.hasAntiAccent = true; e.antiAccentVal = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "settripletfeel") {
                if (k == "feel") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 6) { err = "invalid_triplet_feel"; return false; }
                    e.hasTripletFeel = true; e.tripletFeelVal = iv;
                } else if (k == "bar_end") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 100000) { err = "invalid_bar_range"; return false; }
                    e.hasBarEnd = true; e.barEnd = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "settempoautomation") {
                if (k == "action") {
                    std::string a = lowerCopy(v);
                    if (a == "set") { e.tempoAction = 0; e.hasTempoAction = true; }
                    else if (a == "delete") { e.tempoAction = 1; e.hasTempoAction = true; }
                    else { err = "invalid_tempo_action"; return false; }
                } else if (k == "clear") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    e.tempoClear = b;
                } else if (k == "position") {
                    double d = 0;
                    if (!parseTechDouble(v, d)) { err = "invalid_tempo_position"; return false; }
                    e.hasTempoPos = true; e.tempoPos = d;
                } else if (k == "bpm") {
                    double d = 0;
                    if (!parseTechDouble(v, d)) { err = "invalid_bpm"; return false; }
                    e.hasTempoBpm = true; e.tempoBpm = d;
                } else if (k == "unit") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 5) { err = "invalid_tempo_unit"; return false; }
                    e.hasTempoUnit = true; e.tempoUnit = iv;
                } else if (k == "linear" || k == "visible") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    if (k == "linear") { e.hasTempoLinear = true; e.tempoLinear = b; }
                    else { e.hasTempoVisible = true; e.tempoVisible = b; }
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "setlyrics") {
                if (k == "line") {
                    int iv = -1;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 4) { err = "invalid_lyrics_line"; return false; }
                    e.hasLyricLine = true; e.lyricLine = iv;
                } else if (k == "text_hex") {
                    std::string out;
                    if (v.size() % 2 != 0) { err = "invalid_parameter"; return false; }
                    bool ok = true;
                    for (size_t z = 0; z < v.size(); z += 2) {
                        auto hv = [](char c) -> int {
                            if (c >= '0' && c <= '9') return c - '0';
                            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                            return -1;
                        };
                        int hi = hv(v[z]), lo = hv(v[z + 1]);
                        if (hi < 0 || lo < 0) { ok = false; break; }
                        out.push_back((char)((hi << 4) | lo));
                    }
                    if (!ok) { err = "invalid_parameter"; return false; }
                    e.hasLyricText = true; e.lyricText = out;
                } else if (k == "bar_offset") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 100000) { err = "invalid_lyrics_bar_offset"; return false; }
                    e.hasLyricBarOffset = true; e.lyricBarOffset = iv;
                } else if (k == "visible") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    e.lyricVisible = b ? 1 : 0;
                } else if (k == "clear_all") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    e.lyricClearAll = b;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "setchord") {
                if (k == "name_hex") {
                    std::string out;
                    if (v.size() % 2 != 0) { err = "invalid_parameter"; return false; }
                    bool ok = true;
                    for (size_t z = 0; z < v.size(); z += 2) {
                        auto hv = [](char c) -> int {
                            if (c >= '0' && c <= '9') return c - '0';
                            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                            return -1;
                        };
                        int hi = hv(v[z]), lo = hv(v[z + 1]);
                        if (hi < 0 || lo < 0) { ok = false; break; }
                        out.push_back((char)((hi << 4) | lo));
                    }
                    if (!ok) { err = "invalid_parameter"; return false; }
                    e.hasChordName = true; e.chordName = out;
                } else if (k == "type") {
                    int iv = -1;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 28) { err = "invalid_chord_type"; return false; }
                    e.hasChordType = true; e.chordType = iv;
                } else if (k == "root" || k == "bass") {
                    if (v.empty() || v.size() > 4) { err = "invalid_chord_note"; return false; }
                    if (k == "root") { e.hasChordRoot = true; e.chordRoot = v; }
                    else { e.hasChordBass = true; e.chordBass = v; }
                } else if (k == "frets") {
                    e.chordFrets.clear();
                    if (!v.empty()) {
                        std::vector<std::string> fs = splitBy(v, '+');
                        for (size_t q = 0; q < fs.size(); ++q) {
                            int iv = 0;
                            if (!parseExactInt(fs[q], iv) || iv < -1 || iv > 5) { err = "invalid_chord_frets"; return false; }
                            e.chordFrets.push_back(iv);
                        }
                    }
                    e.hasChordFrets = true;
                } else if (k == "base_fret") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 0 || iv > 24) { err = "invalid_chord_base_fret"; return false; }
                    e.hasChordBaseFret = true; e.chordBaseFret = iv;
                } else if (k == "show_diagram" || k == "show_name" || k == "show_fingering") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    if (k == "show_diagram") { e.hasChordShowDiagram = true; e.chordShowDiagram = b; }
                    else if (k == "show_name") { e.hasChordShowName = true; e.chordShowName = b; }
                    else { e.hasChordShowFingering = true; e.chordShowFingering = b; }
                } else if (k == "barres") {
                    e.chordBarres.clear();
                    if (!v.empty()) {
                        std::vector<std::string> bs = splitBy(v, '+');
                        for (size_t q = 0; q < bs.size(); ++q) {
                            int iv = 0;
                            if (!parseExactInt(bs[q], iv) || iv < 1 || iv > 5) { err = "invalid_chord_barres"; return false; }
                            if (std::find(e.chordBarres.begin(), e.chordBarres.end(), iv) == e.chordBarres.end())
                                e.chordBarres.push_back(iv);
                        }
                    }
                    e.hasChordBarres = true;
                } else if (k == "overwrite_notes") {
                    bool b = false;
                    if (!parseTechBool(v, b)) { err = "invalid_parameter"; return false; }
                    e.hasChordOverwriteNotes = true; e.chordOverwriteNotes = b;
                } else { err = "unknown_technique_parameter"; return false; }
            } else if (op == "unsetchord") {
                if (k == "bar_end") {
                    int iv = 0;
                    if (!parseExactInt(v, iv) || iv < 1 || iv > 100000) { err = "invalid_bar_range"; return false; }
                    e.hasBarEnd = true; e.barEnd = iv;
                } else { err = "unknown_technique_parameter"; return false; }
            }
        }
    }
    if (op == "setrepeat") {
        if (!e.hasStart && !e.hasEnd) { err = "missing_parameter"; return false; }
        if (e.hasEnd && e.endVal) {
            if (!e.hasCount || e.countVal < 2) { err = "invalid_repeat_count"; return false; }
        }
    } else if (op == "setaltendings") {
        if (!e.hasAltMask) { err = "missing_parameter"; return false; }
        if (e.hasBarEnd && e.barEnd < e.bar) { err = "invalid_bar_range"; return false; }
    } else if (op == "setdirection") {
        if (!e.hasDirectionMark && !e.hasDirections && !e.directionClear) { err = "missing_parameter"; return false; }
        if ((e.hasDirectionMark && e.hasDirections) ||
            (e.directionClear && (e.hasDirectionMark || e.hasDirections))) { err = "conflicting_parameters"; return false; }
        if (e.hasBarEnd && !e.directionClear) { err = "conflicting_parameters"; return false; }
        if (e.hasBarEnd && e.barEnd < e.bar) { err = "invalid_bar_range"; return false; }
    } else if (op == "setaccent") {
        if (!e.hasAccent && !e.hasAntiAccent) { err = "missing_parameter"; return false; }
        if ((e.accentAdd & 0x03) == 0x03) { err = "accent_flag_conflict"; return false; }
        if ((e.accentAdd & 0x0C) == 0x0C) { err = "accent_flag_conflict"; return false; }
        if (e.accentAdd & e.accentDel) { err = "conflicting_parameters"; return false; }
    } else if (op == "settripletfeel") {
        if (!e.hasTripletFeel) { err = "missing_parameter"; return false; }
        if (e.hasBarEnd && e.barEnd < e.bar) { err = "invalid_bar_range"; return false; }
    } else if (op == "settempoautomation") {
        if (e.hasTempoAction && e.tempoClear && e.tempoAction != 1) { err = "conflicting_parameters"; return false; }
        if (e.tempoClear) e.tempoAction = 1;
        if (e.hasTempoPos && (e.tempoPos < 0.0 || e.tempoPos > 1.0)) { err = "invalid_tempo_position"; return false; }
        if (e.tempoAction == 0) {
            if (!e.hasTempoBpm || !(e.tempoBpm > 0.0) || e.tempoBpm > 999.0) { err = "invalid_bpm"; return false; }
        } else {
            if (e.hasTempoBpm || e.hasTempoUnit || e.hasTempoLinear || e.hasTempoVisible) {
                err = "conflicting_parameters"; return false;
            }
        }
    } else if (op == "setlyrics") {
        if (e.lyricClearAll) {
            if (e.hasLyricLine || e.hasLyricText || e.lyricVisible >= 0) { err = "conflicting_parameters"; return false; }
        } else if (e.lyricVisible >= 0) {
            if (e.hasLyricLine || e.hasLyricText) { err = "conflicting_parameters"; return false; }
        } else {
            if (!e.hasLyricLine) { err = "missing_parameter"; return false; }
            if (!e.hasLyricText && !e.hasLyricBarOffset) { err = "missing_parameter"; return false; }
        }
    } else if (op == "setchord") {
        if (!e.hasChordName || e.chordName.empty()) { err = "invalid_chord_name"; return false; }
        if (e.hasChordFrets) {
            if (e.chordFrets.empty()) { err = "invalid_chord_frets"; return false; }
            if (!e.hasChordBaseFret) e.chordBaseFret = 1;
        }
        if (e.hasChordBarres && e.chordBarres.size() > 0 && !e.hasChordFrets) { err = "invalid_chord_barres"; return false; }
    } else if (op == "unsetchord") {
        if (e.hasBarEnd && e.barEnd < e.bar) { err = "invalid_bar_range"; return false; }
    }
    return true;
}

static bool parseApplyEdits(const std::string &arg, ApplyReq &req, std::string &err)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() < 9 || t.size() > 11) {
        err = "apply_edits needs 9..11 arguments: <document_id> <expected_revision> <request_id> <undo_policy> "
              "<tracksSpec> <barFrom-barTo> <staffsSpec> <voicesSpec> <editsSpec|-> [structureSpec|-] [opts]";
        return false;
    }
    req.docId = t[0];
    req.expectedRev = t[1];
    req.requestId = t[2];
    req.undoPolicy = t[3];
    if (req.docId.empty() || req.expectedRev.empty() || req.requestId.empty()) { err = "empty_id"; return false; }
    if (req.requestId.size() > 128) { err = "request_id_too_long"; return false; }
    if (req.undoPolicy != "single_macro" && req.undoPolicy != "two_phase" &&
        req.undoPolicy != "two_phase_waves") {
        err = "unsupported_undo_policy";
        return false;
    }
    if (t[4] == "all") {
        req.allTracks = true;
    } else {
        req.allTracks = false;
        if (!parseIdList(t[4], 0, 10000, req.tracks)) { err = "invalid_tracks_scope"; return false; }
    }
    size_t dash = t[5].find('-');
    if (dash == std::string::npos ||
        !parseExactInt(t[5].substr(0, dash), req.barFrom) ||
        !parseExactInt(t[5].substr(dash + 1), req.barTo)) {
        err = "invalid_bar_scope";
        return false;
    }
    if (req.barFrom < 1 || req.barTo < req.barFrom || req.barTo > 100000) { err = "invalid_bar_scope"; return false; }
    if (t[6] == "all") {
        req.allStaffs = true;
    } else {
        req.allStaffs = false;
        if (!parseIdList(t[6], 1, 100, req.staffs)) { err = "invalid_staff_scope"; return false; }
    }
    if (t[7] == "all") {
        req.allVoices = true;
    } else {
        req.allVoices = false;
        if (!parseIdList(t[7], 1, 4, req.voices)) { err = "invalid_voice_scope"; return false; }
    }
    if (t[8] == "-") {
        // no content edits (structure-only request)
    } else {
        if (t[8].empty()) { err = "no_edits"; return false; }
        std::vector<std::string> items = splitBy(t[8], ';');
        if (items.empty() || items.size() > 500) { err = "invalid_edit_count"; return false; }
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].empty()) continue;
            std::vector<std::string> f = splitBy(items[i], ',');
            if (f.size() != 9 && f.size() != 10) { err = "edit_field_count"; return false; }
            ApplyEdit e;
            e.op = lowerCopy(f[0]);
            int vals[8];
            for (int k = 0; k < 8; ++k) {
                const std::string &raw = f[k + 1];
                if (k == 6) {
                    // string token: optional i<idx> (GPIF 0-based) or n<num> (1-based player string number)
                    std::string tok = raw;
                    if (!tok.empty() && (tok[0] == 'i' || tok[0] == 'I')) {
                        e.stringMode = 0;
                        tok = tok.substr(1);
                    } else if (!tok.empty() && (tok[0] == 'n' || tok[0] == 'N')) {
                        e.stringMode = 1;
                        tok = tok.substr(1);
                    }
                    if (!parseExactInt(tok, vals[k])) { err = "edit_int_parse"; return false; }
                } else {
                    if (!parseExactInt(raw, vals[k])) { err = "edit_int_parse"; return false; }
                }
            }
            e.track = vals[0];
            e.staff = vals[1];
            e.bar = vals[2];
            e.voice = vals[3];
            e.beat = vals[4];
            e.note = vals[5];
            e.stringNo = vals[6];
            e.fret = vals[7];
            const std::string extra = (f.size() == 10) ? f[9] : std::string();
            bool testSehOp = false;
#ifdef GP8M25_TEST_ONLY
            if (e.op == "seh" || e.op == "seh_after_end")
                testSehOp = true;
#endif
            bool midiOp = (e.op == "adddrum" || e.op == "addmidi");
            if (e.op == "setrepeat" || e.op == "setaltendings" || e.op == "setdirection" ||
                e.op == "setaccent" || e.op == "settripletfeel" ||
                e.op == "settempoautomation" || e.op == "setlyrics" ||
                e.op == "setchord" || e.op == "unsetchord") {
                if (!parseW1Extra(e.op, extra, e, err)) return false;
                if (e.track < 0 || e.staff < 1 || e.bar < 1 || e.voice < 1 || e.voice > 4 || e.beat < 0) {
                    err = "edit_value_out_of_range";
                    return false;
                }
                if (e.op == "setaccent") {
                    if (e.note < 0) { err = "note_index_required"; return false; }
                    if (e.stringMode == 1 && (e.stringNo < 1 || e.stringNo > 64)) {
                        err = "edit_value_out_of_range";
                        return false;
                    }
                    if (e.stringMode == 0 && (e.stringNo < 0 || e.stringNo > 32)) {
                        err = "edit_value_out_of_range";
                        return false;
                    }
                } else {
                    e.note = -1; e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                }
                req.edits.push_back(e);
                continue;
            }
            if (isTechniqueOpToken(e.op)) {
                parseTechExtra(e.op, extra, e);
                if (e.track < 0 || e.staff < 1 || e.bar < 1 || e.voice < 1 || e.voice > 4 || e.beat < 0) {
                    err = "edit_value_out_of_range";
                    return false;
                }
                bool fxBeat = isFxOpToken(e.op) && !isFxNoteOpToken(e.op);
                if (!(e.op == "tie" && e.tech.scope == "beat") && !fxBeat && !isP0BeatOpToken(e.op) && e.note < 0) {
                    err = "note_index_required";
                    return false;
                }
                req.edits.push_back(e);
                continue;
            }
            bool needString = false;
            if (!testSehOp) {
                if (e.op == "fret" || e.op == "setnote" || e.op == "add" || e.op == "del" || e.op == "replace") {
                    needString = true;
                    if (e.op == "add" && (extra == "dead=1" || extra == "dead"))
                        e.addDead = true;
                } else if (e.op == "clearbeat") {
                    e.note = -1;
                    e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                } else if (e.op == "deldrum") {
                    e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                } else if (e.op == "adddrum") {
                    e.midi = vals[7];
                    e.note = -1;
                    e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                    if (extra.empty() || extra == "-") {
                        e.articulation = -1;
                    } else if (!parseExactInt(extra, e.articulation) || e.articulation < 0 || e.articulation > 10000) {
                        err = "invalid_articulation";
                        return false;
                    }
                } else if (e.op == "addmidi") {
                    e.midi = vals[7];
                    e.note = -1;
                    e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                    if (extra.empty() || extra == "-") {
                        e.accidental = -3;
                    } else if (!parseExactInt(extra, e.accidental) || e.accidental < -3 || e.accidental > 2) {
                        err = "invalid_accidental";
                        return false;
                    }
                } else if (e.op == "setrhythm") {
                    e.rhythmName = lowerCopy(extra);
                    bool ok = false;
                    e.rhythmValue = rhythmValueForName(e.rhythmName, ok);
                    if (!ok) { err = "invalid_rhythm_name"; return false; }
                    e.note = -1; e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                } else if (e.op == "setdots") {
                    if (!parseExactInt(extra, e.dots) || e.dots < 0 || e.dots > 3) { err = "invalid_dots"; return false; }
                    e.note = -1; e.stringMode = 0; e.stringNo = 0; e.fret = 0;
                } else {
                    err = "unsupported_op";
                    return false;
                }
            }
            if (midiOp) {
                if (e.track < 0 || e.staff < 1 || e.bar < 1 || e.voice < 1 || e.voice > 4 || e.beat < 0) {
                    err = "edit_value_out_of_range";
                    return false;
                }
                if (e.midi < 0 || e.midi > 127) {
                    err = "invalid_midi";
                    return false;
                }
                if (e.note != -1) {
                    err = "add_requires_note_minus1";
                    return false;
                }
            } else if (e.track < 0 || e.staff < 1 || e.bar < 1 || e.voice < 1 || e.voice > 4 || e.beat < 0 ||
                e.fret < 0 || e.fret > 48 ||
                (needString && (e.stringMode == 1 ? (e.stringNo < 1 || e.stringNo > 64)
                                                   : (e.stringNo < 0 || e.stringNo > 32)))) {
                err = "edit_value_out_of_range";
                return false;
            }
            if (testSehOp || e.op == "setrhythm" || e.op == "setdots" || midiOp || e.op == "clearbeat") {
                // no note requirement
            } else if (e.op == "add") {
                if (e.note != -1) { err = "add_requires_note_minus1"; return false; }
            } else if (e.note < 0) {
                err = "note_index_required";
                return false;
            }
            req.edits.push_back(e);
        }
    }
    if (t.size() >= 10 && t[9] != "-" && !t[9].empty()) {
        if (!parseStructureSpec(t[9], req.structureOps, err))
            return false;
    }
    if (t.size() == 11 && t[10] != "-" && !t[10].empty()) {
        std::vector<std::string> opts = splitBy(t[10], ',');
        for (size_t oi = 0; oi < opts.size(); ++oi) {
            if (opts[oi].empty()) continue;
            size_t eq = opts[oi].find('=');
            if (eq == std::string::npos) { err = "invalid_option"; return false; }
            std::string ok_k = lowerCopy(opts[oi].substr(0, eq));
            std::string ok_v = lowerCopy(opts[oi].substr(eq + 1));
            if (ok_k == "response_mode") {
                if (ok_v != "full" && ok_v != "compact") { err = "invalid_response_mode"; return false; }
                req.responseMode = ok_v;
            } else if (ok_k == "snapshot_scope") {
                if (ok_v != "auto" && ok_v != "full") { err = "invalid_snapshot_scope"; return false; }
                req.snapshotScope = ok_v;
            } else {
                err = "unknown_option:" + ok_k;
                return false;
            }
        }
    }
    if (req.edits.empty() && req.structureOps.empty()) { err = "no_edits"; return false; }
    if (!req.structureOps.empty() && req.undoPolicy == "single_macro") {
        err = "structure_ops_require_two_phase";
        return false;
    }
    req.rawKey = arg;
    return true;
}

static const BeatSample *findBeatSample(const Snapshot &s, int track, int staff, int bar, int voice, int beat)
{
    for (size_t i = 0; i < s.beats.size(); ++i) {
        const BeatSample &b = s.beats[i];
        if ((int)b.track == track && (int)b.staff == staff && (int)b.bar == bar &&
            (int)b.voice == voice && (int)b.beat == beat)
            return &b;
    }
    return nullptr;
}

static bool beatNotePair(const BeatSample *b, int noteIdx, uint64_t outPair[2])
{
    outPair[0] = outPair[1] = 0;
    if (!b || !b->beatPtr || noteIdx < 0) return false;
    uintptr_t nvp = 0;
    VecRaw nbv;
    if (!safeCallPtr(moduleBase(L"GPCore.dll") + RVA_BEAT_NOTES, (const void *)b->beatPtr, nvp)) return false;
    if (nvp < 0x10000 || !readVecRaw(nvp, nbv) || nbv.end < nbv.begin ||
        (nbv.end - nbv.begin) % 16 != 0) return false;
    size_t cnt = (size_t)((nbv.end - nbv.begin) / 16);
    if ((size_t)noteIdx >= cnt) return false;
    return safeCopy(outPair, (const void *)(nbv.begin + (uint64_t)noteIdx * 16), 16);
}
static uintptr_t beatNotePtr(const BeatSample *b, int noteIdx)
{
    uint64_t pair[2] = {0, 0};
    if (!beatNotePair(b, noteIdx, pair)) return 0;
    return (uintptr_t)pair[0];
}

static bool scopeAllows(const ApplyReq &req, const ApplyEdit &e)
{
    if (e.op == "setlyrics") {
        if (!req.allTracks && std::find(req.tracks.begin(), req.tracks.end(), e.track) == req.tracks.end())
            return false;
        if (e.hasLyricBarOffset && (e.lyricBarOffset < req.barFrom || e.lyricBarOffset > req.barTo))
            return false;
        return true;
    }
    if (e.bar < req.barFrom || e.bar > req.barTo) return false;
    if (!req.allTracks && std::find(req.tracks.begin(), req.tracks.end(), e.track) == req.tracks.end())
        return false;
    if (!req.allStaffs && std::find(req.staffs.begin(), req.staffs.end(), e.staff) == req.staffs.end())
        return false;
    if (!req.allVoices && std::find(req.voices.begin(), req.voices.end(), e.voice) == req.voices.end())
        return false;
    return true;
}

static std::string beatReadbackJson(const Snapshot &s, const BeatSample &b)
{
    std::string o = "{\"track\":" + std::to_string((long)b.track);
    o += ",\"staff\":" + std::to_string((long)b.staff);
    o += ",\"bar\":" + std::to_string((long)b.bar);
    o += ",\"voice\":" + std::to_string((long)b.voice);
    o += ",\"beat\":" + std::to_string((long)b.beat);
    o += ",\"placeholder\":" + std::string(b.placeholder ? "true" : "false");
    o += ",\"rest\":" + std::string(b.rest ? "true" : "false");
    o += ",\"rhythm\":";
    appendJsonString(o, b.rhythmName);
    o += ",\"rhythmRaw\":" + std::to_string((unsigned long)b.rhythmValue);
    o += ",\"dots\":" + std::to_string((unsigned long)b.dots);
    o += ",\"tuplet\":" + tupletJson(b);
    o += ",\"secondaryTuplet\":" + secondaryTupletJson(b);
    o += ",\"duration\":" + durationJson(b);
    o += ",\"dynamicRaw\":" + jsonOptInt(b.dynamicOk, b.dynamicRaw);
    o += ",\"ottaviaRaw\":" + jsonOptInt(b.ottaviaOk, b.ottaviaRaw);
    o += ",\"soundIndex\":" + jsonOptInt(b.soundIndexOk, b.soundIndex);
    o += ",\"legatoOrigin\":";
    o += b.legatoOk ? (b.legatoOrigin ? "true" : "false") : "null";
    o += ",\"legatoDestination\":";
    o += b.legatoOk ? (b.legatoDestination ? "true" : "false") : "null";
    o += ",\"dead\":";
    o += b.deadOk ? (b.dead ? "true" : "false") : "null";
    o += ",\"deadSlapped\":";
    o += b.deadOk ? (b.deadSlapped ? "true" : "false") : "null";
    o += ",\"chordId\":";
    if (b.chordOk && !b.chordId.empty()) appendJsonString(o, b.chordId); else o += "null";
    o += ",\"chord\":";
    o += chordJson(b);
    if (b.bar >= 1 && (size_t)b.bar <= s.barMeta.size()) {
        o += ",\"tripletFeel\":";
        appendJsonString(o, s.barMeta[(size_t)b.bar - 1].tripletFeel);
    } else {
        o += ",\"tripletFeel\":null";
    }
    const TrackMeta *tm = (b.track < s.tracks.size()) ? &s.tracks[(size_t)b.track] : nullptr;
    o += ",\"notes\":[";
    for (size_t i = 0; i < b.notes.size(); ++i) {
        if (i) o += ",";
        o += "{\"index\":" + std::to_string((unsigned long long)i);
        o += ",\"midi\":" + std::to_string((long)b.notes[i].midi);
        o += ",\"string\":" + std::to_string((unsigned long)b.notes[i].stringNo);
        o += ",\"stringIndex\":" + std::to_string((unsigned long)b.notes[i].stringNo);
        o += ",\"stringNumber\":";
        int sn = 0;
        if (tm && noteStringNumber(*tm, b.staff, b.notes[i].stringNo, sn))
            o += std::to_string(sn);
        else
            o += "null";
        o += ",\"fret\":" + std::to_string((long)b.notes[i].fret);
        o += ",\"tieOrigin\":";
        o += b.notes[i].tieOrigin ? "true" : "false";
        o += ",\"tieDestination\":";
        o += b.notes[i].tieDestination ? "true" : "false";
        o += ",\"velocity\":" + jsonOptInt(b.notes[i].midiVelocityOk, b.notes[i].midiVelocity);
        o += ",\"relativeVelocity\":" + jsonOptInt(b.notes[i].relativeVelocityOk, b.notes[i].relativeVelocity);
        o += ",\"accidental\":" + jsonOptInt(b.notes[i].accidentalOk, b.notes[i].accidental);
        o += ",\"instrumentArticulation\":" + jsonOptInt(b.notes[i].instrumentArticulationOk, b.notes[i].instrumentArticulation);
        o += ",\"elementIndex\":" + jsonOptInt(b.notes[i].elementIndexOk, b.notes[i].elementIndex);
        o += ",\"palmMuted\":";
        o += b.notes[i].palmMutedOk ? (b.notes[i].palmMuted ? "true" : "false") : "null";
        o += ",\"dead\":";
        o += b.notes[i].deadOk ? (b.notes[i].dead ? "true" : "false") : "null";
        o += ",\"accentFlags\":" + jsonOptInt(b.notes[i].accentFlagsOk, b.notes[i].accentFlags);
        o += ",\"antiAccent\":" + jsonOptInt(b.notes[i].antiAccentOk, b.notes[i].antiAccent);
        o += "}";
    }
    o += "]}";
    return o;
}

// ------------------------------------------------------------ backup

struct BackupInfo {
    bool ok = false;
    std::string id, path, level, detail;
    uint64_t size = 0;
    std::string sha256;
};

static std::string sha256FileHex(const std::wstring &path);
static std::atomic<uint64_t> g_backupSeq{0};

static BackupInfo makeBackupFile(const std::string &docPath, const std::string &docId, uintptr_t idocPtr = 0)
{
    BackupInfo b;
    if (docPath.empty()) {
        b.level = "none";
        b.detail = "document_path_empty";
        return b;
    }
    wchar_t dir[1024];
    DWORD n = GetEnvironmentVariableW(L"GP8M25_BACKUP_DIR", dir, 1024);
    if (n == 0 || n >= 1024)
        buildDefaultTempPath(dir, 1024, L"backups", nullptr);
    CreateDirectoryW(dir, nullptr);
    SYSTEMTIME st;
    GetLocalTime(&st);
    uint64_t seq = ++g_backupSeq;
    char stamp[96];
    sprintf_s(stamp, sizeof(stamp), "%04u%02u%02u-%02u%02u%02u-%03u-%llu",
              (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
              (unsigned)st.wMilliseconds, (unsigned long long)seq);
    std::string safeId;
    for (size_t i = 0; i < docId.size() && i < 40; ++i) {
        char c = docId[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_')
            safeId.push_back(c);
        else
            safeId.push_back('_');
    }
    if (safeId.empty()) safeId = "doc";
    char leaf[256];
    sprintf_s(leaf, sizeof(leaf), "backup-%s-%s.gp", stamp, safeId.c_str());
    int wsrcLen = MultiByteToWideChar(CP_UTF8, 0, docPath.c_str(), (int)docPath.size(), nullptr, 0);
    int wdirLen = (int)wcslen(dir);
    int wleafLen = MultiByteToWideChar(CP_UTF8, 0, leaf, -1, nullptr, 0);
    if (wsrcLen <= 0 || wleafLen <= 0) {
        b.level = "none";
        b.detail = "path_encoding_failed";
        return b;
    }
    std::wstring src((size_t)wsrcLen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, docPath.c_str(), (int)docPath.size(), &src[0], wsrcLen);
    std::wstring dst;
    dst.reserve((size_t)wdirLen + 1 + (size_t)wleafLen + 4);
    dst.append(dir, (size_t)wdirLen);
    dst.push_back(L'\\');
    std::wstring leafW((size_t)wleafLen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, leaf, -1, &leafW[0], wleafLen);
    dst.append(leafW.c_str(), leafW.size() - 1);
    // M3a: try a true full-file backup first (IDocument::saveToFile writes the full
    // in-memory .gp ZIP without changing the document's binding path or dirty flag;
    // verified with the Chinese+space path experiment 2026-12-17). Only if that is
    // unavailable/fails do we honestly fall back to the on-disk copy.
    bool fullAttempted = false;
    std::string fullFail;
    if (idocPtr >= 0x10000) {
        fullAttempted = true;
        try {
            QObject *docObj = reinterpret_cast<QObject *>(idocPtr);
            QString qp = QString::fromUtf8(wideToUtf8(dst.c_str()).c_str());
            bool invoked = QMetaObject::invokeMethod(docObj, "saveToFile", Qt::DirectConnection,
                                                     Q_ARG(QString, qp));
            if (!invoked) {
                fullFail = "saveToFile_invoke_failed";
            } else {
                WIN32_FILE_ATTRIBUTE_DATA fad;
                bool okFile = false;
                if (GetFileAttributesExW(dst.c_str(), GetFileExInfoStandard, &fad) &&
                    fad.nFileSizeHigh == 0 && fad.nFileSizeLow > 4) {
                    HANDLE h = CreateFileW(dst.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (h != INVALID_HANDLE_VALUE) {
                        unsigned char magic[4] = {0, 0, 0, 0};
                        DWORD got = 0;
                        if (ReadFile(h, magic, 4, &got, nullptr) && got == 4 &&
                            magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 && magic[3] == 4)
                            okFile = true;
                        CloseHandle(h);
                    }
                }
                if (okFile) {
                    b.ok = true;
                    b.id = leaf;
                    b.path = wideToUtf8(dst.c_str());
                    b.level = "full_file";
                    b.size = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
                    b.sha256 = sha256FileHex(dst);
                    b.detail = "full in-memory .gp written via IDocument::saveToFile; opened/save path and isDirty are unchanged (verified in M3a five-step experiment)";
                    return b;
                }
                fullFail = "saveToFile_output_invalid";
                DeleteFileW(dst.c_str());
            }
        } catch (const std::exception &ex) {
            fullFail = std::string("saveToFile_exception: ") + ex.what();
            DeleteFileW(dst.c_str());
        } catch (...) {
            fullFail = "saveToFile_exception";
            DeleteFileW(dst.c_str());
        }
    }
    if (!CopyFileW(src.c_str(), dst.c_str(), TRUE)) {
        DWORD e = GetLastError();
        b.level = "none";
        b.detail = (fullAttempted ? ("full_file_failed(" + fullFail + "); ") : "") +
                   "copy_failed_err_" + std::to_string((unsigned long)e);
        return b;
    }
    WIN32_FILE_ATTRIBUTE_DATA fad2;
    if (GetFileAttributesExW(dst.c_str(), GetFileExInfoStandard, &fad2))
        b.size = ((uint64_t)fad2.nFileSizeHigh << 32) | fad2.nFileSizeLow;
    b.sha256 = sha256FileHex(dst);
    b.ok = true;
    b.id = leaf;
    b.path = wideToUtf8(dst.c_str());
    b.level = "disk_file_only";
    b.detail = "copy of the on-disk .gp at write time; dirty state unverified, unsaved in-memory edits are not serialized";
    if (fullAttempted)
        b.detail += "; full_file unavailable/failed: " + fullFail;
    return b;
}

// ------------------------------------------------------------ apply_edits

struct CachedApply {
    std::string key;        // full argument fingerprint (raw pipe command)
    std::string docId;      // document the outcome belongs to
    std::string beforeRev;  // revision before the request
    std::string afterRev;   // revision after (== beforeRev for rolled_back/rejected)
    std::string outcome;    // committed | rejected | rolled_back
    std::string response;
};

static std::mutex g_applyCacheMutex;
static std::map<std::string, CachedApply> g_applyCache;
static std::deque<std::string> g_applyCacheOrder;
static const size_t kMaxApplyCache = 64;

struct EditPlan {
    int editIndex = 0;
    std::string op;
    int track = 0, staff = 0, bar = 0, voice = 0, beat = 0, note = -1;
    int origString = -1, origFret = -1, origMidi = -1;
    int newString = -1, newFret = -1;
    bool addDead = false;     // for kind==2 (add): also call setStringedNoteDead(true)
    int newRhythmValue = -1;
    int newDots = -1;
    // Step 2 music ops
    int newMidi = -1;         // add_drum / add_midi requested midi
    int accidental = -3;      // add_midi accidental (or -3 auto)
    int artIndex = -1;        // add_drum chosen InstrumentSet articulation index
    uint32_t artElement = 0;  // add_drum articulation element index
    int artEndMidi = -1;      // add_drum resulting note midi (first input midi of the articulation)
    bool preRest = false;     // target beat was a rest before the write (dynamic must be preserved)
    int preRestDynamic = 0;   // dynamic raw to re-assert via Score::setBeatDynamic for undo/redo
    // 0=setfret 1=del 2=add 3=setnote(del+add) 4=setrhythm 5=setdots 6=replace(del+add, force)
    // 7=adddrum (createNonPitchedNote) 8=addmidi (computeLeftFingering + setStringedNote)
    // 9=internal beat dynamic guard; 10=bend 11=slide 12=hopo 13=palmMute 14=deadNote 15=tie
    TechOpParams tech;
    // ---- Batch 2-B1 (W1 first batch)
    bool w1HasStart = false, w1Start = false, w1HasEnd = false, w1End = false;
    int w1Count = 0;
    int w1AltMask = 0;
    int w1BarEnd = 0;
    int w1DirectionMark = -1;
    std::vector<int> w1DirectionMarks;
    bool w1DirectionClear = false;
    int w1Feel = 0;
    int w1AccentTarget = 0;
    int w1CurAccent = 0, w1CurAnti = 0;
    int w1ExpAccent = 0, w1ExpAnti = 0;
    int w1Anti = -1;
    // ---- Batch 2-B2: tempo automation / lyrics
    int tempoAction = 0; // 0 set, 1 delete
    float tempoPos = 0.0f;
    float tempoBpm = 0.0f;
    int tempoUnit = 2;
    bool tempoLinear = false, tempoVisible = true;
    std::string tempoOtherDigest; // digest of non-Tempo automations before the write
    int lyricOpKind = 0; // 1 set text, 2 offset only, 3 visible, 4 clear_all
    int lyricLine = -1;
    std::string lyricText;
    int lyricBarOffset = 1; // 1-based
    int lyricVisible = -1;
    std::string lyricExpText;
    int lyricExpOffset = 0;
    bool lyricExpDispatched = false;
    // ---- Batch 2-B3: chord / diagram
    std::string chordName;
    bool chordTyped = false;      // true -> A-1 (Chord + Diagram); false -> A-3/A-4 (name only)
    int chordType = 0;
    std::string chordRoot = "C", chordBass = "C";
    bool chordHasFrets = false;
    std::vector<int> chordFrets;
    int chordBaseFret = 1;
    bool chordShowDiagram = false, chordShowName = true, chordShowFingering = true;
    std::vector<int> chordBarres;
    uint32_t chordStringCount = 0;
    bool chordRangeUnset = false;
    int chordBarEnd = 0;
    int chordPreNotes = 0;
    std::vector<std::string> chordPreNoteSigs;
    int kind = 0;
    bool noop = false;
    bool applied = false;
    std::string result;
};

static void eraseRequestRecord(const std::string &requestId)
{
    {
        std::lock_guard<std::mutex> lk(g_reqRecMutex);
        g_reqRecords.erase(requestId);
        for (auto it = g_reqRecOrder.begin(); it != g_reqRecOrder.end();) {
            if (*it == requestId) it = g_reqRecOrder.erase(it); else ++it;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_applyCacheMutex);
        g_applyCache.erase(requestId);
        for (auto it = g_applyCacheOrder.begin(); it != g_applyCacheOrder.end();) {
            if (*it == requestId) it = g_applyCacheOrder.erase(it); else ++it;
        }
    }
}

static void cacheApplyResult(const std::string &requestId, const std::string &key,
                             const std::string &docId, const std::string &beforeRev,
                             const std::string &afterRev, const std::string &outcome,
                             const std::string &response)
{
    std::lock_guard<std::mutex> lk(g_applyCacheMutex);
    auto it = g_applyCache.find(requestId);
    if (it == g_applyCache.end()) {
        g_applyCacheOrder.push_back(requestId);
    }
    CachedApply ce;
    ce.key = key;
    ce.docId = docId;
    ce.beforeRev = beforeRev;
    ce.afterRev = afterRev;
    ce.outcome = outcome;
    ce.response = response;
    g_applyCache[requestId] = ce;
    while (g_applyCacheOrder.size() > kMaxApplyCache) {
        std::string old = g_applyCacheOrder.front();
        g_applyCacheOrder.pop_front();
        if (old != requestId)
            g_applyCache.erase(old);
    }
}

static int32_t barVoiceBeatCount(const Snapshot &s, int track, int staff, int bar, int voice)
{
    int32_t maxIdx = -1;
    for (size_t i = 0; i < s.beats.size(); ++i) {
        const BeatSample &b = s.beats[i];
        if ((int)b.track == track && (int)b.staff == staff && (int)b.bar == bar &&
            (int)b.voice == voice && (int)b.beat > maxIdx)
            maxIdx = (int32_t)b.beat;
    }
    return maxIdx + 1;
}


static bool isDocStructureOp(const std::string &op)
{
    return op == "addbars" || op == "removebars" || op == "settempo" ||
           op == "settimesig" || op == "setkeysig" || op == "setsection" || op == "setanacrusis";
}

static std::string docStructError(const char *code, const std::string &detail, int index = -1,
                                  const std::string &op = std::string())
{
    std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_validation_failed\",\"code\":";
    appendJsonString(o, code);
    if (index >= 0) {
        o += ",\"structureIndex\":" + std::to_string(index);
        o += ",\"op\":";
        appendJsonString(o, op);
    }
    o += ",\"detail\":";
    appendJsonString(o, detail);
    o += ",\"writes\":0}";
    return o;
}

static std::string doApplyDocStructureOps(const ApplyReq &req, const std::shared_ptr<Snapshot> &before,
                                          const ChainInfo &ci, const std::string &curDoc)
{
    uintptr_t gb = moduleBase(L"GPCore.dll");
    for (size_t i = 0; i < req.structureOps.size(); ++i) {
        if (!isDocStructureOp(req.structureOps[i].op))
            return docStructError("structure_mixed_unsupported",
                                  "document/bar structure ops cannot be mixed with create_beat/remove_beat in one request", (int)i,
                                  req.structureOps[i].op);
    }
    if (!req.edits.empty())
        return docStructError("structure_content_mixed_unsupported",
                              "document/bar structure ops must be requested without content edits");
    if (!req.allTracks || !req.allStaffs || !req.allVoices)
        return docStructError("scope_violation", "document/bar structure ops act on all tracks/staffs/voices; target_scope must be all");

    uint32_t curCount = before->globalBarCount;
    uint32_t simCount = curCount;
    std::optional<bool> expectedAnacrusis;
    for (size_t i = 0; i < req.structureOps.size(); ++i) {
        const StructOp &s = req.structureOps[i];
        auto fail = [&](const char *code, const std::string &d) {
            return docStructError(code, d, (int)i, s.op);
        };
        if (s.op == "addbars") {
            if (s.index < 0 || (uint32_t)s.index > simCount)
                return fail("bar_index_out_of_range", "add_bars index must be in 0..masterBarCount");
            if (s.count < 1 || s.count > 64)
                return fail("invalid_bar_count", "add_bars count must be 1..64");
            if (!(req.barFrom == 1 && (uint32_t)req.barTo >= before->globalBarCount))
                return fail("scope_violation", "add_bars requires target_scope covering all current bars");
            simCount += (uint32_t)s.count;
        } else if (s.op == "removebars") {
            if (s.first < 1 || s.last < s.first || (uint32_t)s.last > simCount)
                return fail("bar_range_out_of_range", "remove_bars first/last must be in 1..masterBarCount");
            uint32_t rm = (uint32_t)(s.last - s.first + 1);
            if (simCount <= rm)
                return fail("cannot_remove_all_bars", "remove_bars must leave at least one bar");
            if (!(req.barFrom == 1 && (uint32_t)req.barTo >= before->globalBarCount))
                return fail("scope_violation", "remove_bars requires target_scope covering all current bars");
            simCount -= rm;
        } else if (s.op == "setanacrusis") {
            if (!simCount || req.barFrom != 1 || req.barTo < 1)
                return fail("scope_violation", "set_anacrusis requires the first master bar");
            expectedAnacrusis = s.anacrusis;
        } else if (s.op == "settempo") {
            if (s.bpm < 10.0 || s.bpm > 500.0 || s.unit < 0 || s.unit > 5)
                return fail("invalid_tempo", "bpm must be 10..500 and unit 0..5");
            if (s.label.size() > 15)
                return fail("tempo_label_too_long", "tempo label is limited to 15 ASCII characters");
            if (!(req.barFrom == 1 && (uint32_t)req.barTo >= before->globalBarCount))
                return fail("scope_violation", "set_tempo is document-global; target_scope must cover all current bars");
        } else if (s.op == "settimesig") {
            if (s.fromBar < 1 || s.toBar < s.fromBar || (uint32_t)s.toBar > simCount)
                return fail("bar_range_out_of_range", "set_time_signature bar range out of bounds");
            if (s.numerator < 1 || s.numerator > 64 || s.denominator < 1 || s.denominator > 64 ||
                (s.denominator & (s.denominator - 1)) != 0)
                return fail("invalid_time_signature", "numerator 1..64 and denominator power of two 1..64 required");
            if (req.barFrom > s.fromBar || req.barTo < s.toBar)
                return fail("scope_violation", "target_scope must cover the set_time_signature bar range");
        } else if (s.op == "setkeysig") {
            if (s.fromBar < 1 || s.toBar < s.fromBar || (uint32_t)s.toBar > simCount)
                return fail("bar_range_out_of_range", "set_key_signature bar range out of bounds");
            if (s.accidentalCount < -7 || s.accidentalCount > 7)
                return fail("invalid_key_signature", "accidental_count must be -7..7");
            if (req.barFrom > s.fromBar || req.barTo < s.toBar)
                return fail("scope_violation", "target_scope must cover the set_key_signature bar range");
        } else if (s.op == "setsection") {
            if (s.bar < 1 || (uint32_t)s.bar > simCount)
                return fail("bar_range_out_of_range", "set_section bar out of bounds");
            if (s.bar < req.barFrom || s.bar > req.barTo)
                return fail("scope_violation", "target_scope must cover the set_section bar");
        }
    }

    // Backup before touching the model (remove_bars requires a full in-memory .gp backup).
    BackupInfo bk = makeBackupFile(before->path, curDoc, ci.idoc);
    if (bk.level == "none")
        return docStructError("backup_unavailable", "cannot create a disk backup; refusing structure write");
    bool hasRemove = false;
    for (size_t i = 0; i < req.structureOps.size(); ++i)
        if (req.structureOps[i].op == "removebars") hasRemove = true;
    if (hasRemove && bk.level != "full_file")
        return docStructError("backup_full_required_for_remove_bars",
                              "remove_bars requires a full_file in-memory backup; got " + bk.level);

    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("apply_edits", "write_ctx_failed", werr);
    if (readMacroDepth((uintptr_t)w.commandStack) != 0)
        return errorJson("apply_edits", "macro_stack_not_idle", "CommandStack macroDepth is not 0 before the write");

    unsigned maximumUndo = 0, undoStart = 0, redoBefore = 0;
    try {
        maximumUndo = wrMaximumUndo(w);
        undoStart = wrUndoCount(w);
        redoBefore = wrRedoCount(w);
    } catch (...) {
        return errorJson("apply_edits", "undo_capacity_unavailable", "cannot read CommandStack capacity/counts");
    }
    unsigned nOps = (unsigned)req.structureOps.size();
    if (maximumUndo == 0 || undoStart + nOps > maximumUndo)
        return docStructError("undo_capacity_insufficient", "not enough undo capacity for structure ops");

    unsigned committed = 0;
    std::string writeError;
    std::vector<std::string> warnings;
    std::vector<int> changedBars;
    for (size_t i = 0; i < req.structureOps.size(); ++i) {
        const StructOp &s = req.structureOps[i];
        try {
            if (s.op == "addbars") {
                wrCreateBars(w, (unsigned)s.index, (unsigned)s.count);
            } else if (s.op == "removebars") {
                // Score wrappers are 0-based MasterBar indexes; validate args are 1-based inclusive.
                wrRemoveBarRange(w, (unsigned)(s.first - 1), (unsigned)(s.last - 1));
            } else if (s.op == "setanacrusis") {
                // An unchanged flag may add no command. Never undo a prior edit for that case.
                unsigned prev = wrUndoCount(w);
                bool called = safeCallVoidBool(gb + RVA_SCORE_SET_ANACRUSIS, w.score, s.anacrusis);
                unsigned now = wrUndoCount(w);
                if (now > prev) committed += now - prev;
                if (!called) { writeError = "set_anacrusis_failed"; break; }
                continue;
            } else if (s.op == "settempo") {
                wrSetTempo(w, s.label, s.unit, (float)s.bpm);
            } else if (s.op == "setsection") {
                wrSetMasterBarSection(w, (unsigned)(s.bar - 1), s.sectionPresent,
                                      s.sectionLetter, s.sectionText, false);
            } else if (s.op == "settimesig" || s.op == "setkeysig") {
                Handle8 base, ext, range;
                // Prefer an existing Beat's track/staff/voice/beat coordinates for the
                // range endpoints. An index on an empty voice (e.g. track0 bar1 voice1)
                // can make GP8 materialize placeholder beats in that voice as an
                // unrelated side effect (observed after key-signature undo).
                auto pickBeat = [&](int bar1) -> const BeatSample * {
                    for (size_t k = 0; k < before->beats.size(); ++k)
                        if ((int)before->beats[k].bar == bar1) return &before->beats[k];
                    return nullptr;
                };
                const BeatSample *bp = pickBeat(s.fromBar);
                const BeatSample *ep = pickBeat(s.toBar);
                if (bp)
                    wrIndexCtor(w, base, (int)bp->track, s.fromBar - 1, (int)bp->beat,
                                (int)bp->voice - 1, (int)bp->staff - 1);
                else
                    wrIndexCtor(w, base, 0, s.fromBar - 1, 0, 0, 0);
                if (ep)
                    wrIndexCtor(w, ext, (int)ep->track, s.toBar - 1, (int)ep->beat,
                                (int)ep->voice - 1, (int)ep->staff - 1);
                else
                    wrIndexCtor(w, ext, 0, s.toBar - 1, 0, 0, 0);
                if (!base.p || !ext.p) {
                    if (base.p) wrIndexDtor(w, base);
                    if (ext.p) wrIndexDtor(w, ext);
                    writeError = "index_ctor_failed";
                    break;
                }
                // set_time_signature uses a non-multi range so GP8's native contiguous-bar
                // auto-expansion is preserved (reported via changedBarsOutsideRange/warning).
                // set_key_signature uses a multi-selection range to pin the exact requested
                // bars; GP8 otherwise expands across all contiguous same-key bars and can
                // clear a dangling tie as an unrelated side effect (observed + documented).
                wrRangeCtor2(w, range, base, ext, s.op == "setkeysig" ? 1u : 0u, 0);
                if (s.op == "settimesig")
                    wrSetTimeSignature(w, range, s.numerator, s.denominator);
                else
                    wrSetKeySignature(w, range, s.accidentalCount, s.isMajor, s.transposeAsSharps);
                wrRangeDtor(w, range);
                wrIndexDtor(w, ext);
                wrIndexDtor(w, base);
            } else {
                writeError = "unsupported_structure_op";
                break;
            }
            committed++;
        } catch (const std::exception &ex) {
            writeError = std::string("structure_exception: ") + ex.what();
            break;
        } catch (...) {
            writeError = "structure_exception: unknown";
            break;
        }
    }

    auto rollback = [&](unsigned n) -> bool {
        bool ok = true;
        for (unsigned k = 0; k < n; ++k) {
            try {
                if (!wrUndoAvailable(w)) { ok = false; break; }
                wrUndo(w);
            } catch (...) { ok = false; break; }
        }
        return ok;
    };

    if (!writeError.empty()) {
        bool rb = rollback(committed);
        RequestUndoRecord trec;
        trec.docId = curDoc; trec.undoCountBefore = undoStart; trec.undoSteps = 0;
        trec.undoCountAfter = wrUndoCount(w); trec.maximumUndo = maximumUndo;
        trec.revisionBefore = before->revision; trec.revisionAfter = before->revision;
        trec.completed = true; trec.failed = true; trec.outcome = rb ? "rolled_back" : "uncertain";
        trec.uncertain = !rb;
        recordRequestProgress(req.requestId, trec);
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_write_failed\",\"detail\":";
        appendJsonString(o, writeError);
        o += ",\"rolled_back_steps\":" + std::to_string(committed) + ",\"rollback_ok\":" + (rb ? "true" : "false");
        o += ",\"writes\":0}";
        return o;
    }

    std::shared_ptr<Snapshot> after = makeSnapshot();
    bool ok = after && after->ok;
    std::string verifyDetail;
    if (!ok) {
        verifyDetail = "post_write_snapshot_failed";
    } else {
        if (after->globalBarCount != simCount) {
            ok = false; verifyDetail = "global_bar_count_mismatch";
        }
        if (ok && expectedAnacrusis.has_value()) {
            if (after->barMeta.empty() || !after->barMeta[0].flagsOk) {
                ok = false; verifyDetail = "anacrusis_readback_unavailable";
            } else if (after->barMeta[0].hasAnacrusis != *expectedAnacrusis) {
                ok = false; verifyDetail = "anacrusis_readback_mismatch";
            }
        }
        // per-track staff bar counts must change consistently for add/remove
        if (ok) {
            int addTotal = 0, removeTotal = 0;
            for (size_t i = 0; i < req.structureOps.size(); ++i) {
                if (req.structureOps[i].op == "addbars") addTotal += req.structureOps[i].count;
                if (req.structureOps[i].op == "removebars") removeTotal += req.structureOps[i].last - req.structureOps[i].first + 1;
            }
            long long wantBars = (long long)before->totalStaffBars + (long long)addTotal * (long long)before->totalStaves
                                 - (long long)removeTotal * (long long)before->totalStaves;
            if ((long long)after->totalStaffBars != wantBars) {
                ok = false; verifyDetail = "staff_bar_count_mismatch";
            }
        }
        if (ok) {
            for (size_t i = 0; i < req.structureOps.size(); ++i) {
                const StructOp &s = req.structureOps[i];
                if (s.op == "settempo") {
                    bool found = false;
                    for (size_t k = 0; k < after->tempoAutomations.size(); ++k) {
                        const TempoAutomationSample &t = after->tempoAutomations[k];
                        if (t.barIndex == 0 && t.position == 0.0f) {
                            found = true;
                            if (t.unit != s.unit || std::fabs(t.value - s.bpm) > 0.051) {
                                ok = false; verifyDetail = "tempo_readback_mismatch";
                            }
                            break;
                        }
                    }
                    if (!found) { ok = false; verifyDetail = "tempo_automation_missing"; }
                    if (ok && !s.label.empty()) {
                        uintptr_t mt = 0;
                        if (readMasterTrackPtr(gb, ci.score, mt)) {
                            uintptr_t sref = 0;
                            std::string lab;
                            if (safeCallPtr(gb + RVA_MASTERTRACK_TEMPO_LABEL, (const void *)mt, sref) &&
                                sref >= 0x10000 && readMsvcString(sref, lab)) {
                                if (lab != s.label) { ok = false; verifyDetail = "tempo_label_readback_mismatch"; }
                            }
                        }
                    }
                } else if (s.op == "settimesig") {
                    for (int b = s.fromBar; b <= s.toBar; ++b) {
                        if ((size_t)(b - 1) >= after->barMeta.size() ||
                            !after->barMeta[(size_t)(b - 1)].timeOk ||
                            after->barMeta[(size_t)(b - 1)].timeNum != s.numerator ||
                            after->barMeta[(size_t)(b - 1)].timeDen != s.denominator) {
                            ok = false; verifyDetail = "time_signature_readback_mismatch";
                            break;
                        }
                    }
                    if (ok) {
                        for (size_t b = 0; b < after->barMeta.size(); ++b) {
                            bool inRange = ((int)b + 1 >= s.fromBar && (int)b + 1 <= s.toBar);
                            bool changed = (b < before->barMeta.size()) &&
                                (before->barMeta[b].timeNum != after->barMeta[b].timeNum ||
                                 before->barMeta[b].timeDen != after->barMeta[b].timeDen);
                            if (changed && !inRange) changedBars.push_back((int)b + 1);
                        }
                    }
                } else if (s.op == "setsection") {
                    if ((size_t)(s.bar - 1) >= after->barMeta.size()) {
                        ok = false; verifyDetail = "section_readback_missing";
                    } else {
                        const BarMeta &bmA = after->barMeta[(size_t)(s.bar - 1)];
                        if (!bmA.sectionOk) { ok = false; verifyDetail = "section_readback_unavailable"; }
                        else if (!s.sectionPresent) {
                            if (bmA.hasSection) { ok = false; verifyDetail = "section_not_cleared"; }
                        } else if (!bmA.hasSection || bmA.sectionLetter != s.sectionLetter ||
                                   bmA.sectionText != s.sectionText) {
                            ok = false; verifyDetail = "section_readback_mismatch";
                        }
                    }
                } else if (s.op == "setkeysig") {
                    for (int b = s.fromBar; b <= s.toBar; ++b) {
                        if ((size_t)(b - 1) >= after->barMeta.size() ||
                            !after->barMeta[(size_t)(b - 1)].keyOk ||
                            after->barMeta[(size_t)(b - 1)].keyAccidental != s.accidentalCount ||
                            after->barMeta[(size_t)(b - 1)].keyMajor != s.isMajor ||
                            after->barMeta[(size_t)(b - 1)].keyTransposeSharps != s.transposeAsSharps) {
                            ok = false; verifyDetail = "key_signature_readback_mismatch";
                            break;
                        }
                    }
                    if (ok) {
                        for (size_t b = 0; b < after->barMeta.size(); ++b) {
                            bool inRange = ((int)b + 1 >= s.fromBar && (int)b + 1 <= s.toBar);
                            bool changed = (b < before->barMeta.size()) &&
                                (before->barMeta[b].keyAccidental != after->barMeta[b].keyAccidental ||
                                 before->barMeta[b].keyMajor != after->barMeta[b].keyMajor ||
                                 before->barMeta[b].keyTransposeSharps != after->barMeta[b].keyTransposeSharps);
                            if (changed && !inRange) changedBars.push_back((int)b + 1);
                        }
                    }
                }
            }
        }
        if (ok) {
            // add_bars must not change beat/note totals; remove_bars may only reduce them.
            int addTotal = 0, removeTotal = 0;
            for (size_t i = 0; i < req.structureOps.size(); ++i) {
                if (req.structureOps[i].op == "addbars") addTotal += req.structureOps[i].count;
                if (req.structureOps[i].op == "removebars") removeTotal += req.structureOps[i].last - req.structureOps[i].first + 1;
            }
            if (addTotal > 0 && (after->totalBeats != before->totalBeats || after->totalNotes != before->totalNotes)) {
                ok = false; verifyDetail = "add_bars_content_not_empty";
            }
            if (removeTotal > 0 && (after->totalBeats > before->totalBeats || after->totalNotes > before->totalNotes)) {
                ok = false; verifyDetail = "remove_bars_content_grew";
            }
        }
        if (ok) {
            for (size_t k = 0; k < after->barDurationChecks.size(); ++k) {
                const BarDurationCheck &c = after->barDurationChecks[k];
                if (c.mismatch)
                    warnings.push_back("bar_duration_mismatch:" + std::to_string((unsigned long long)c.track) + ":" +
                                       std::to_string((unsigned long long)c.staff) + ":" +
                                       std::to_string((unsigned long long)c.bar) + ":" + c.reason);
            }
            if (!changedBars.empty()) {
                std::sort(changedBars.begin(), changedBars.end());
                changedBars.erase(std::unique(changedBars.begin(), changedBars.end()), changedBars.end());
                warnings.push_back("time_or_key_expanded_to_adjacent_bars");
            }
        }
    }

    if (!ok) {
        bool rb = rollback(committed);
        RequestUndoRecord trec;
        trec.docId = curDoc; trec.undoCountBefore = undoStart; trec.undoSteps = 0;
        trec.undoCountAfter = wrUndoCount(w); trec.maximumUndo = maximumUndo;
        trec.revisionBefore = before->revision; trec.revisionAfter = before->revision;
        trec.completed = true; trec.failed = true; trec.outcome = rb ? "rolled_back" : "uncertain";
        trec.uncertain = !rb;
        recordRequestProgress(req.requestId, trec);
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"verification_failed\",\"detail\":";
        appendJsonString(o, verifyDetail);
        o += ",\"rolled_back_steps\":" + std::to_string(committed) + ",\"rollback_ok\":" + (rb ? "true" : "false");
        o += ",\"writes\":0}";
        return o;
    }

    unsigned undoAfter = wrUndoCount(w);
    unsigned redoAfter = wrRedoCount(w);
    unsigned stepsAdded = undoAfter >= undoStart ? (undoAfter - undoStart) : 0;
    RequestUndoRecord rec;
    rec.docId = curDoc; rec.undoCountBefore = undoStart; rec.undoSteps = stepsAdded;
    rec.undoCountAfter = undoAfter; rec.maximumUndo = maximumUndo;
    rec.revisionBefore = before->revision; rec.revisionAfter = after->revision;
    rec.completed = true; rec.outcome = "committed";
    recordRequestProgress(req.requestId, rec);

    std::string o = "{\"ok\":true,\"cmd\":\"apply_edits\",\"structure_only\":true,\"structure_applied\":" +
                    std::to_string((unsigned long long)committed) + ",\"structure_ops_total\":" +
                    std::to_string((unsigned long long)req.structureOps.size()) +
                    ",\"new_revision\":";
    appendJsonString(o, after->revision);
    o += ",\"before_after_diff\":{\"structure\":true,\"globalBarCountBefore\":" + std::to_string((unsigned long long)before->globalBarCount) +
         ",\"globalBarCountAfter\":" + std::to_string((unsigned long long)after->globalBarCount) +
         ",\"totalStaffBarsBefore\":" + std::to_string((unsigned long long)before->totalStaffBars) +
         ",\"totalStaffBarsAfter\":" + std::to_string((unsigned long long)after->totalStaffBars) +
         ",\"totalBeatsBefore\":" + std::to_string((unsigned long long)before->totalBeats) +
         ",\"totalBeatsAfter\":" + std::to_string((unsigned long long)after->totalBeats) +
         ",\"totalNotesBefore\":" + std::to_string((unsigned long long)before->totalNotes) +
         ",\"totalNotesAfter\":" + std::to_string((unsigned long long)after->totalNotes) + "}";
    o += ",\"readback\":{\"globalBarCount\":" + std::to_string((unsigned long long)after->globalBarCount) +
         ",\"counts\":{\"tracks\":" + std::to_string((unsigned long long)after->tracks.size()) +
         ",\"staffBars\":" + std::to_string((unsigned long long)after->totalStaffBars) +
         ",\"beats\":" + std::to_string((unsigned long long)after->totalBeats) +
         ",\"notes\":" + std::to_string((unsigned long long)after->totalNotes) + "}";
    if (!after->tempoAutomations.empty()) {
        const TempoAutomationSample &t0 = after->tempoAutomations[0];
        o += ",\"tempo\":{\"value\":" + std::to_string(t0.value) + ",\"unit\":" + std::to_string((long long)t0.unit) +
             ",\"unitName\":";
        appendJsonString(o, t0.unitName);
        o += ",\"quarterBpm\":" + std::to_string(t0.quarterTempo) + "}";
    } else {
        o += ",\"tempo\":null";
    }
    o += ",\"barMeta\":[";
    for (size_t i = 0; i < after->barMeta.size(); ++i) {
        if (i) o += ",";
        const BarMeta &bm = after->barMeta[i];
        o += "{\"bar\":" + std::to_string((unsigned long long)bm.bar) +
             ",\"time\":";
        if (bm.timeOk) o += "\"" + std::to_string((long long)bm.timeNum) + "/" + std::to_string((long long)bm.timeDen) + "\"";
        else o += "null";
        o += ",\"hasAnacrusis\":" + jsonBool(bm.hasAnacrusis) + ",\"flagsOk\":" + jsonBool(bm.flagsOk);
        o += ",\"hasFermata\":" + jsonBool(bm.hasFermata) + ",\"fermataOk\":" + jsonBool(bm.fermataOk);
        o += ",\"key\":";
        if (bm.keyOk) o += "{\"accidentalCount\":" + std::to_string((long long)bm.keyAccidental) +
                         ",\"isMajor\":" + (bm.keyMajor ? "true" : "false") +
                         ",\"transposeAsSharps\":" + (bm.keyTransposeSharps ? "true" : "false") + "}";
        else o += "null";
        o += "}";
    }
    o += "]}";
    o += ",\"warnings\":[";
    for (size_t i = 0; i < warnings.size(); ++i) {
        if (i) o += ",";
        appendJsonString(o, warnings[i]);
    }
    o += "],\"changedBarsOutsideRange\":[";
    for (size_t i = 0; i < changedBars.size(); ++i) {
        if (i) o += ",";
        o += std::to_string((long long)changedBars[i]);
    }
    o += "]";
    o += ",\"undo_policy\":";
    appendJsonString(o, req.undoPolicy);
    o += ",\"undo_steps_added\":" + std::to_string((unsigned long long)stepsAdded) +
         ",\"undo_steps_expected\":" + std::to_string((unsigned long long)nOps) +
         ",\"undo_count_before\":" + std::to_string((unsigned long long)undoStart) +
         ",\"undo_count\":" + std::to_string((unsigned long long)undoAfter) +
         ",\"redo_count\":" + std::to_string((unsigned long long)redoAfter);
    o += ",\"backup\":{\"ok\":" + std::string(bk.ok ? "true" : "false") + ",\"level\":";
    appendJsonString(o, bk.level);
    o += ",\"path\":";
    appendJsonString(o, bk.path);
    o += ",\"size\":" + std::to_string((unsigned long long)bk.size) + ",\"sha256\":";
    appendJsonString(o, bk.sha256);
    o += "},\"request_id\":";
    appendJsonString(o, req.requestId);
    o += ",\"tool\":\"gp8_apply_edits\"}";
    cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, after->revision, "committed", o);
    return o;
}

static bool scopeAllowsStruct(const ApplyReq &req, const StructOp &e)
{
    if (e.bar < req.barFrom || e.bar > req.barTo) return false;
    if (!req.allTracks && std::find(req.tracks.begin(), req.tracks.end(), e.track) == req.tracks.end()) return false;
    if (!req.allStaffs && std::find(req.staffs.begin(), req.staffs.end(), e.staff) == req.staffs.end()) return false;
    if (!req.allVoices && std::find(req.voices.begin(), req.voices.end(), e.voice) == req.voices.end()) return false;
    return true;
}

static std::string doApplyEdits(const ApplyReq &req)
{
    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("apply_edits", "gpcore_missing", "GPCore.dll not loaded");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("apply_edits", "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson("apply_edits", "no_active_document", "no_current_document_view");
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (curDoc != req.docId) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, req.docId);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, curDoc);
        o += "}";
        return o;
    }
    if (QApplication::activeModalWidget() != nullptr)
        return errorJson("apply_edits", "gp8_modal_dialog_open", "a modal Qt dialog is open; close it and retry");
    if (g_stackSuspect)
        return errorJson("apply_edits", "stack_state_suspect",
                         "a previous SEH recovery could not prove a clean macro stack; call gp8_stack_state "
                         "(macroDepth must be 0) before writing again");

    auto qpcNow = []() -> int64_t {
        LARGE_INTEGER li;
        QueryPerformanceCounter(&li);
        return (int64_t)li.QuadPart;
    };
    LARGE_INTEGER qpcFreqLi;
    QueryPerformanceFrequency(&qpcFreqLi);
    const double qpcToMs = (qpcFreqLi.QuadPart > 0) ? (1000.0 / (double)qpcFreqLi.QuadPart) : 0.0;
    auto qpcMs = [&](int64_t t0, int64_t t1) -> double {
        return (t1 > t0) ? ((double)(t1 - t0) * qpcToMs) : 0.0;
    };
    int64_t tTotal0 = qpcNow();
    int64_t tBefore0 = qpcNow();
    std::shared_ptr<Snapshot> before = makeSnapshot();
    double msBeforeSnap = qpcMs(tBefore0, qpcNow());
    if (!before || !before->ok) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"snapshot_failed\",\"rootError\":";
        appendJsonString(o, before ? before->error : "null_snapshot");
        o += "}";
        return o;
    }

    // F8: idempotency replay is checked AFTER resolving the current document and
    // snapshotting it. A replay is only returned when the argument fingerprint,
    // document id and revision state all match the cached outcome.
    {
        CachedApply hit;
        bool has = false;
        {
            std::lock_guard<std::mutex> lk(g_applyCacheMutex);
            auto it = g_applyCache.find(req.requestId);
            if (it != g_applyCache.end()) {
                if (it->second.key != req.rawKey) {
                    std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_id_conflict\",\"requestId\":";
                    appendJsonString(o, req.requestId);
                    o += ",\"note\":\"request_id was already used with different parameters "
                         "(argument fingerprint mismatch)\"}";
                    return o;
                }
                hit = it->second;
                has = true;
            }
        }
        if (has) {
            if (hit.docId != curDoc) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_id_document_mismatch\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"recordDocumentId\":";
                appendJsonString(o, hit.docId);
                o += ",\"currentDocumentId\":";
                appendJsonString(o, curDoc);
                o += ",\"note\":\"cached outcome belongs to another document; refusing to return it as ok\"}";
                return o;
            }
            bool committed = (hit.outcome == "committed");
            const std::string &wantRev = committed ? hit.afterRev : hit.beforeRev;
            if (before->revision != wantRev) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_outcome_stale\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"outcome\":";
                appendJsonString(o, hit.outcome);
                o += ",\"expectedRevision\":";
                appendJsonString(o, wantRev);
                o += ",\"currentRevision\":";
                appendJsonString(o, before->revision);
                o += ",\"note\":\"cached outcome was recorded for a different score state; not replaying it. "
                     "Use a new request_id for another write\"}";
                return o;
            }
            std::string r = hit.response;
            if (r.compare(0, 10, "{\"ok\":true") == 0)
                r.insert(10, ",\"idempotent_replay\":true");
            else if (r.compare(0, 11, "{\"ok\":false") == 0)
                r.insert(11, ",\"idempotent_replay\":true");
            return r;
        }
    }

    {
        // F8: failed / uncertain outcomes are tombstoned with the same request_id.
        RequestUndoRecord existing;
        if (findRequestRecord(req.requestId, existing)) {
            if (existing.docId != curDoc) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_id_conflict\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"recordDocumentId\":";
                appendJsonString(o, existing.docId);
                o += ",\"currentDocumentId\":";
                appendJsonString(o, curDoc);
                o += ",\"note\":\"request_id was already used on another document\"}";
                return o;
            }
            if (existing.inFlight) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_in_flight\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"note\":\"this request_id is still in flight (possibly queued after a gui_timeout); "
                     "do not retry blindly - inspect the score/stack first\"}";
                return o;
            }
            if (existing.uncertain) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_uncertain\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"note\":\"this request_id ended in an uncertain transaction state; inspect the score and "
                     "use a new request_id after recovery\"}";
                return o;
            }
            if (existing.completed) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"request_outcome_recorded\",\"requestId\":";
                appendJsonString(o, req.requestId);
                o += ",\"outcome\":";
                appendJsonString(o, existing.outcome);
                o += ",\"revisionAfter\":";
                appendJsonString(o, existing.revisionAfter);
                o += ",\"note\":\"this request_id already has a recorded outcome; the cached response was evicted - "
                     "do not re-run it, use a new request_id if another write is intended\"}";
                return o;
            }
        }
    }

    if (before->revision != req.expectedRev) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"revision_mismatch\",\"expectedRevision\":";
        appendJsonString(o, req.expectedRev);
        o += ",\"currentRevision\":";
        appendJsonString(o, before->revision);
        o += ",\"documentId\":";
        appendJsonString(o, before->documentId);
        o += "}";
        return o;
    }
    {
        bool hasDocStruct = false;
        for (size_t i = 0; i < req.structureOps.size(); ++i)
            if (isDocStructureOp(req.structureOps[i].op)) { hasDocStruct = true; break; }
        if (hasDocStruct)
            return doApplyDocStructureOps(req, before, ci, curDoc);
    }
    if ((uint32_t)req.barTo > before->globalBarCount) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"bar_range_out_of_bounds\",\"barFrom\":" +
                        std::to_string(req.barFrom) + ",\"barTo\":" + std::to_string(req.barTo) +
                        ",\"globalBarCount\":" + std::to_string((unsigned long)before->globalBarCount) + "}";
        return o;
    }
    if (!req.allTracks) {
        for (size_t i = 0; i < req.tracks.size(); ++i) {
            if (req.tracks[i] < 0 || (size_t)req.tracks[i] >= before->tracks.size()) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"track_index_out_of_range\",\"track\":" +
                                std::to_string(req.tracks[i]) + ",\"trackCount\":" +
                                std::to_string((unsigned long long)before->tracks.size()) + "}";
                return o;
            }
        }
    }

    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("apply_edits", "write_ctx_failed", werr);
    if (readMacroDepth((uintptr_t)w.commandStack) != 0)
        return errorJson("apply_edits", "macro_stack_not_idle",
                         "CommandStack macroDepth is not 0 before the write; refuse to open a nested macro");

    // 2) Pre-validate the structure plan against a simulated beat-count model
    //    (fail closed: nothing is written on any error).
    {
        std::map<std::tuple<int, int, int, int>, int> simCounts;
        for (size_t i = 0; i < req.structureOps.size(); ++i) {
            const StructOp &s = req.structureOps[i];
            auto fail = [&](const char *code, const std::string &detail) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_validation_failed\",\"code\":";
                appendJsonString(o, code);
                o += ",\"structureIndex\":" + std::to_string((unsigned long long)i);
                o += ",\"op\":";
                appendJsonString(o, s.op);
                o += ",\"location\":{\"track\":" + std::to_string(s.track) + ",\"staff\":" + std::to_string(s.staff) +
                     ",\"bar\":" + std::to_string(s.bar) + ",\"voice\":" + std::to_string(s.voice) +
                     ",\"beat\":" + std::to_string(s.beat) + "}";
                o += ",\"detail\":";
                appendJsonString(o, detail);
                o += ",\"writes\":0}";
                cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
                return o;
            };
            if (!scopeAllowsStruct(req, s))
                return fail("scope_violation", "structure op lies outside target_scope");
            if (s.track < 0 || (size_t)s.track >= before->tracks.size())
                return fail("track_index_out_of_range", "track not found");
            {
                const TrackMeta &stm = before->tracks[(size_t)s.track];
                if (s.staff < 1 || (size_t)s.staff > stm.staffBarCounts.size())
                    return fail("staff_out_of_range", "staff not found on the target track");
                if (s.bar < 1 || (uint32_t)s.bar > stm.staffBarCounts[(size_t)s.staff - 1])
                    return fail("bar_out_of_range", "bar not found on the target staff");
            }
            auto key = std::make_tuple(s.track, s.staff, s.bar, s.voice);
            int origRealCount = barVoiceBeatCount(*before, s.track, s.staff, s.bar, s.voice);
            for (size_t pi = 0; pi < before->filteredPlaceholders.size(); ++pi) {
                const Snapshot::PlaceholderKey &ph = before->filteredPlaceholders[pi];
                if ((int)ph.track == s.track && (int)ph.staff == s.staff &&
                    (int)ph.bar == s.bar && (int)ph.voice == s.voice) {
                    // Command-backed create_beat / remove_beat are safe when filtered empty
                    // loading placeholder beat(s) are strictly trailing (ph.beat >= origRealCount):
                    // e.g. a fresh empty bar on a newly-added track (origRealCount==0, ph.beat==0)
                    // or a trailing placeholder shifted after prior create_beat calls.
                    // Score::createBeat (cmd::CreateBeat) inserts a real non-placeholder beat at
                    // s.beat via CommandStack (1-step ModifyBarRange::undo) and shifts any trailing
                    // placeholder to index >= realCount+1 (still filtered by buildSnapshot).
                    // Reject any leading/interleaved placeholder (ph.beat < origRealCount) whose
                    // raw index would desynchronize filtered beat indices.
                    if ((s.op != "createbeat" && s.op != "removebeat") || (int)ph.beat < origRealCount)
                        return fail("placeholder_beat_unsupported",
                                    "structure ops on a voice that contains a non-trailing filtered empty placeholder beat are not supported");
                }
            }
            if (simCounts.find(key) == simCounts.end())
                simCounts[key] = origRealCount;
            int &cnt = simCounts[key];
            if (s.op == "createbeat") {
                if (s.beat > cnt)
                    return fail("beat_index_out_of_range", "create_beat index must be in 0..beatCount");
                const BeatSample *tb = findBeatSample(*before, s.track, s.staff, s.bar, s.voice, s.beat);
                const BeatSample *pv = (s.beat > 0) ? findBeatSample(*before, s.track, s.staff, s.bar, s.voice, s.beat - 1) : nullptr;
                if ((tb && (tb->hasTuplet || tb->hasSecondaryTuplet)) ||
                    (pv && (pv->hasTuplet || pv->hasSecondaryTuplet)))
                    return fail("tuplet_edit_unsupported", "create_beat inside/adjacent to a tuplet group would tear the tuplet; fail closed");
                cnt += 1;
            } else if (s.op == "removebeat") {
                if (s.beat >= cnt)
                    return fail("beat_index_out_of_range", "remove_beat index must be < beatCount");
                const BeatSample *tb = findBeatSample(*before, s.track, s.staff, s.bar, s.voice, s.beat);
                if (tb && (tb->hasTuplet || tb->hasSecondaryTuplet))
                    return fail("tuplet_edit_unsupported", "remove_beat on a tuplet Beat would tear the tuplet group; fail closed");
                cnt -= 1;
            }
#ifdef GP8M25_TEST_ONLY
            else if (s.op == "seh" || s.op == "sleep") {
                // test-only triggers: no beat-count change
            }
#endif
            else {
                return fail("unsupported_structure_op", "unknown structure op");
            }
        }
    }

    // 2b) B-001 tuplet v0.1 preflight (runs BEFORE backup/capacity/cursor/writes so any
    //     rejection guarantees zero side effects and returns exact gap-c error codes).
    std::vector<StructOp> effStructOps = req.structureOps;
    struct TupletCheckOut {
        int num = 0, den = 0;
        int baseRhythmValue = -1;
        Rat64 sBefore, gBefore, gAfter, sAfter, sExpected, delta, baseLen;
        bool needAutoRest = false;
        int insertBeat = -1;
    };
    auto checkOneTuplet = [&](const Snapshot &snap, const ApplyEdit &e, bool allowAutoAdd,
                              TupletCheckOut &out, std::string &errCode, std::string &errDetail,
                              std::string &extraJson) -> bool {
        errCode.clear(); errDetail.clear(); extraJson.clear();
        if (!e.tech.parseErrorCode.empty()) {
            errCode = e.tech.parseErrorCode; errDetail = e.tech.parseErrorDetail; return false;
        }
        // Level check: v0.1 supports primary (0) ONLY.
        std::string lvl = e.tech.tupletLevelRaw.empty() ? std::string("primary") : lowerCopy(e.tech.tupletLevelRaw);
        if (lvl == "secondary" || lvl == "1") {
            errCode = "tuplet_secondary_unsupported";
            errDetail = "Nested/Secondary tuplet writing is unsupported in B-001 v0.1 (primary only)";
            return false;
        }
        if (lvl != "primary" && lvl != "0") {
            errCode = "tuplet_level_unsupported";
            errDetail = "level must be 'primary' (0) in B-001 v0.1";
            return false;
        }
        // Ratio check: parse num:den; reject <=0, ==, >255, 256/999; 2:3 & 4:6 -> unsupported; whitelist {3:2, 5:4}.
        const std::string &rs = e.tech.tupletRatioRaw;
        size_t colon = rs.find(':');
        int rNum = 0, rDen = 0;
        if (colon == std::string::npos || rs.find(':', colon + 1) != std::string::npos ||
            !parseExactInt(rs.substr(0, colon), rNum) || !parseExactInt(rs.substr(colon + 1), rDen)) {
            errCode = "tuplet_ratio_invalid";
            errDetail = "ratio must be '<num>:<den>' (e.g. '3:2' or '5:4')";
            return false;
        }
        if (rNum <= 0 || rDen <= 0 || rNum == rDen || rNum > 255 || rDen > 255) {
            errCode = "tuplet_ratio_invalid";
            errDetail = "ratio num/den must be in 1..255 with num != den (256/999/0/equal rejected)";
            return false;
        }
        if ((rNum == 2 && rDen == 3) || (rNum == 4 && rDen == 6) || rNum < rDen) {
            errCode = "tuplet_ratio_unsupported";
            errDetail = "lengthening tuplets (2:3, 4:6, num<den) are unsupported in B-001 v0.1";
            return false;
        }
        if (!((rNum == 3 && rDen == 2) || (rNum == 5 && rDen == 4))) {
            errCode = "tuplet_ratio_invalid";
            errDetail = "B-001 v0.1 only supports preset ratios 3:2 and 5:4";
            return false;
        }
        std::string comp = e.tech.tupletCompensation.empty() ? std::string("preexisting") : lowerCopy(e.tech.tupletCompensation);
        if (comp != "preexisting" && comp != "auto_add_rest") {
            errCode = "invalid_parameter";
            errDetail = "compensation must be 'preexisting' or 'auto_add_rest'";
            return false;
        }
        // Scope & single-voice / single-bar check
        if (!scopeAllows(req, e)) {
            errCode = "tuplet_range_not_single_voice";
            errDetail = "set_tuplet_group target lies outside target_scope";
            return false;
        }
        // Group size check
        if (e.tech.tupletBeatCount != rNum) {
            errCode = "tuplet_group_size_mismatch";
            errDetail = "beat_count (" + std::to_string(e.tech.tupletBeatCount) +
                        ") must equal ratio numerator (" + std::to_string(rNum) + ") in B-001 v0.1";
            return false;
        }
        // Track / staff / bar existence
        if (e.track < 0 || (size_t)e.track >= snap.tracks.size()) {
            errCode = "track_index_out_of_range"; errDetail = "track not found"; return false;
        }
        const TrackMeta &tm = snap.tracks[(size_t)e.track];
        if (e.staff < 1 || (size_t)e.staff > tm.staffBarCounts.size()) {
            errCode = "staff_out_of_range"; errDetail = "staff not found"; return false;
        }
        if (e.bar < 1 || (uint32_t)e.bar > tm.staffBarCounts[(size_t)e.staff - 1]) {
            errCode = "bar_out_of_range"; errDetail = "bar not found"; return false;
        }
        // Filtered empty placeholder check (empty bar) BEFORE beat existence so empty bar returns tuplet_placeholder_unsupported.
        for (size_t pi = 0; pi < snap.filteredPlaceholders.size(); ++pi) {
            const Snapshot::PlaceholderKey &ph = snap.filteredPlaceholders[pi];
            if ((int)ph.track == e.track && (int)ph.staff == e.staff &&
                (int)ph.bar == e.bar && (int)ph.voice == e.voice) {
                errCode = "tuplet_placeholder_unsupported";
                errDetail = "target bar/voice contains a placeholder beat (empty bar); setBeatTuplet placeholder path has no undo";
                return false;
            }
        }
        // Collect all beats in target (track, staff, bar, voice) sorted by beat index
        std::vector<const BeatSample *> vBeats;
        for (size_t k = 0; k < snap.beats.size(); ++k) {
            const BeatSample &cb = snap.beats[k];
            if ((int)cb.track == e.track && (int)cb.staff == e.staff &&
                (int)cb.bar == e.bar && (int)cb.voice == e.voice)
                vBeats.push_back(&cb);
        }
        if (vBeats.empty()) {
            errCode = "tuplet_placeholder_unsupported";
            errDetail = "target voice/bar has no real beats (empty voice/placeholder)";
            return false;
        }
        std::sort(vBeats.begin(), vBeats.end(), [](const BeatSample *a, const BeatSample *b) {
            return a->beat < b->beat;
        });
        // Check contiguous beat indices & cross-bar spill
        int voiceCount = (int)vBeats.size();
        if (e.beat < 0 || e.beat >= voiceCount) {
            errCode = "beat_not_found"; errDetail = "starting beat index out of range"; return false;
        }
        if (e.beat + rNum > voiceCount) {
            errCode = "tuplet_cross_bar_unsupported";
            errDetail = "tuplet group spills past end of bar (beat " + std::to_string(e.beat) +
                        " + beat_count " + std::to_string(rNum) + " > voice beat count " + std::to_string(voiceCount) + ")";
            return false;
        }
        // Scan entire target voice/bar for placeholders & ANY existing Primary/Secondary tuplet (direct byte check + snapshot!)
        Rat64 sBefore(0, 1);
        for (size_t k = 0; k < vBeats.size(); ++k) {
            const BeatSample *cb = vBeats[k];
            if (cb->placeholder) {
                errCode = "tuplet_placeholder_unsupported";
                errDetail = "placeholder beat present in target voice/bar at beat " + std::to_string(cb->beat);
                return false;
            }
            BeatTupletBytes tb = readBeatTupletBytesDirect(w.gpcoreBase, cb->beatPtr);
            if (cb->hasTuplet || cb->hasSecondaryTuplet || (tb.ok && (tb.primActive || tb.secActive))) {
                errCode = "tuplet_existing_tuplet";
                errDetail = "target voice/bar already contains a Primary/Secondary tuplet at beat " + std::to_string(cb->beat);
                return false;
            }
            if (!cb->rhythmOk || cb->durationDen <= 0) {
                errCode = "rhythm_unavailable"; errDetail = "beat rhythm/duration unreadable"; return false;
            }
            sBefore = sBefore + Rat64(cb->durationNum, cb->durationDen);
        }
        // Validate target group members: contiguous, homogeneous NoteValue & dots==0, no tie, no grace
        int baseRv = -1;
        Rat64 baseLen(0, 1);
        Rat64 gBefore(0, 1);
        for (int g = 0; g < rNum; ++g) {
            const BeatSample *gb = vBeats[(size_t)(e.beat + g)];
            if ((int)gb->beat != e.beat + g) {
                errCode = "tuplet_group_size_mismatch";
                errDetail = "beats in target group are not contiguous";
                return false;
            }
            if (gb->isGraced || (gb->graceTypeOk && gb->graceType != 0)) {
                errCode = "tuplet_grace_conflict";
                errDetail = "group beat " + std::to_string(gb->beat) + " has grace notes";
                return false;
            }
            for (size_t ni = 0; ni < gb->notes.size(); ++ni) {
                if (gb->notes[ni].tieOrigin || gb->notes[ni].tieDestination) {
                    errCode = "tuplet_tie_conflict";
                    errDetail = "group beat " + std::to_string(gb->beat) + " contains a tied note (extendedTiedBarRange risk)";
                    return false;
                }
            }
            if (gb->dots != 0) {
                errCode = "tuplet_group_heterogeneous";
                errDetail = "group beat " + std::to_string(gb->beat) + " has dots=" + std::to_string(gb->dots) + " (v0.1 requires dots==0)";
                return false;
            }
            if (g == 0) {
                baseRv = (int)gb->rhythmValue;
                baseLen = Rat64(gb->durationNum, gb->durationDen);
            } else if ((int)gb->rhythmValue != baseRv || Rat64(gb->durationNum, gb->durationDen) != baseLen) {
                errCode = "tuplet_group_heterogeneous";
                errDetail = "group beats do not share a homogeneous base NoteValue";
                return false;
            }
            gBefore = gBefore + baseLen;
        }
        // Expected bar duration from MasterBar timeSignature
        const BarMeta *mb = (e.bar >= 1 && (size_t)e.bar <= snap.barMeta.size())
                                ? &snap.barMeta[(size_t)(e.bar - 1)] : nullptr;
        if (!mb || !mb->timeOk || mb->timeDen <= 0 || mb->timeNum <= 0) {
            errCode = "time_signature_unavailable";
            errDetail = "MasterBar timeSignature unavailable for bar " + std::to_string(e.bar);
            return false;
        }
        Rat64 sExpected(mb->timeNum, mb->timeDen);
        Rat64 gAfter = gBefore * Rat64(rDen, rNum);
        Rat64 sAfter = sBefore - gBefore + gAfter;
        Rat64 delta = sExpected - sAfter;

        out.num = rNum; out.den = rDen;
        out.baseRhythmValue = baseRv;
        out.sBefore = sBefore; out.gBefore = gBefore; out.gAfter = gAfter;
        out.sAfter = sAfter; out.sExpected = sExpected; out.delta = delta; out.baseLen = baseLen;
        out.needAutoRest = false; out.insertBeat = -1;

        auto makeDurJson = [&]() {
            return ",\"S_before\":\"" + sBefore.str() + "\",\"G_before\":\"" + gBefore.str() +
                   "\",\"G_after\":\"" + gAfter.str() + "\",\"S_after\":\"" + sAfter.str() +
                   "\",\"S_expected\":\"" + sExpected.str() + "\",\"delta\":\"" + delta.str() + "\"";
        };
        if (comp == "preexisting" || !allowAutoAdd) {
            if (sAfter != sExpected) {
                errCode = "tuplet_bar_compensation_required";
                errDetail = "predicted post-tuplet voice duration S_after (" + sAfter.str() +
                            ") != S_expected (" + sExpected.str() + "), delta=" + delta.str() +
                            "; add outside compensation rest before calling set_tuplet_group or use compensation='auto_add_rest'";
                extraJson = makeDurJson();
                return false;
            }
        } else {
            // Path B: auto_add_rest (only when delta == +1 * baseLen)
            if (delta != baseLen) {
                errCode = "tuplet_compensation_unavailable";
                errDetail = "auto_add_rest requires exact deficit == 1 base beat (" + baseLen.str() +
                            "), got delta=" + delta.str() + " (S_before=" + sBefore.str() +
                            ", S_after=" + sAfter.str() + ", S_expected=" + sExpected.str() + ")";
                extraJson = makeDurJson();
                return false;
            }
            out.needAutoRest = true;
            out.insertBeat = e.beat + rNum; // immediately after group (does not shift group beat indices)
        }
        return true;
    };

    {
        std::set<std::tuple<int, int, int, int>> tupletVoices;
        for (size_t i = 0; i < req.edits.size(); ++i) {
            const ApplyEdit &e = req.edits[i];
            if (e.op != "settuplet") continue;
            if (!req.structureOps.empty()) {
                std::string comp = e.tech.tupletCompensation.empty() ? std::string("preexisting") : lowerCopy(e.tech.tupletCompensation);
                if (comp != "preexisting") {
                    std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"tuplet_structural_content_same_macro_unsupported\","
                                    "\"code\":\"tuplet_structural_content_same_macro_unsupported\",\"editIndex\":" +
                                    std::to_string((unsigned long long)i) +
                                    ",\"detail\":\"do not mix structure_ops with set_tuplet_group compensation!='preexisting'; use preexisting rest or omit structure_ops\",\"writes\":0}";
                    cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
                    return o;
                }
                // Validate post-structure in step 5 against *cur (rolls back structure_ops on failure).
                auto vkey = std::make_tuple(e.track, e.staff, e.bar, e.voice);
                if (!tupletVoices.insert(vkey).second) {
                    std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"tuplet_existing_tuplet\","
                                    "\"code\":\"tuplet_existing_tuplet\",\"editIndex\":" +
                                    std::to_string((unsigned long long)i) +
                                    ",\"detail\":\"only one set_tuplet_group per voice/bar is allowed in B-001 v0.1\",\"writes\":0}";
                    cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
                    return o;
                }
                continue;
            }
            auto vkey = std::make_tuple(e.track, e.staff, e.bar, e.voice);
            if (!tupletVoices.insert(vkey).second) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"tuplet_existing_tuplet\","
                                "\"code\":\"tuplet_existing_tuplet\",\"editIndex\":" +
                                std::to_string((unsigned long long)i) +
                                ",\"detail\":\"only one set_tuplet_group per voice/bar is allowed in B-001 v0.1\",\"writes\":0}";
                cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
                return o;
            }
            TupletCheckOut tc;
            std::string ec, ed, ej;
            if (!checkOneTuplet(*before, e, true, tc, ec, ed, ej)) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":";
                appendJsonString(o, ec);
                o += ",\"code\":"; appendJsonString(o, ec);
                o += ",\"editIndex\":" + std::to_string((unsigned long long)i);
                o += ",\"op\":\"set_tuplet_group\"";
                o += ",\"location\":{\"track\":" + std::to_string(e.track) + ",\"staff\":" + std::to_string(e.staff) +
                     ",\"bar\":" + std::to_string(e.bar) + ",\"voice\":" + std::to_string(e.voice) +
                     ",\"beat\":" + std::to_string(e.beat) + "}";
                o += ",\"detail\":"; appendJsonString(o, ed);
                o += ej;
                o += ",\"writes\":0}";
                cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
                return o;
            }
            if (tc.needAutoRest) {
                StructOp compOp;
                compOp.op = "createbeat";
                compOp.track = e.track;
                compOp.staff = e.staff;
                compOp.bar = e.bar;
                compOp.voice = e.voice;
                compOp.beat = tc.insertBeat;
                compOp.rhythmValue = tc.baseRhythmValue;
                compOp.dots = 0;
                effStructOps.push_back(compOp);
            }
        }
    }

    // 3) Backup the on-disk .gp before touching the model.
    int64_t tBk0 = qpcNow();
    BackupInfo bk = makeBackupFile(before->path, curDoc, ci.idoc);
    double msBackup = qpcMs(tBk0, qpcNow());
    SnapshotRescanFilter partialFilter;
    bool canPartial = false;
    if (req.snapshotScope != "full" && !req.allTracks && !req.tracks.empty() && before->globalBarCount > 0) {
        canPartial = true;
        for (size_t i = 0; i < req.edits.size(); ++i) {
            const std::string &op = req.edits[i].op;
            if (op == "setlyrics" || op == "setrepeat" || op == "setaltendings" ||
                op == "setdirection" || op == "settripletfeel" || op == "settempoauto" ||
                op == "seh" || op == "seh_after_end" || op == "sleep") {
                canPartial = false;
                break;
            }
        }
        if (canPartial) {
            for (size_t i = 0; i < req.structureOps.size(); ++i) {
                const std::string &op = req.structureOps[i].op;
                if (op != "createbeat" && op != "removebeat") {
                    canPartial = false;
                    break;
                }
            }
        }
        if (canPartial) {
            partialFilter.tracks = req.tracks;
            partialFilter.barFrom = (req.barFrom > 1) ? (req.barFrom - 1) : 1;
            int gbc = (int)before->globalBarCount;
            partialFilter.barTo = (req.barTo < gbc) ? (req.barTo + 1) : gbc;
        }
    }
    int64_t tExec0 = qpcNow();
    if (bk.level == "none") {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"backup_unavailable\",\"detail\":";
        appendJsonString(o, bk.detail);
        o += ",\"writes\":0,\"note\":\"cannot create a disk backup of the current document; refusing to write\"}";
        cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
        return o;
    }

    // F2: CommandStack capacity check (fixed 69-slot ring; undoCount() saturates
    // at maximumUndo once full, so never rely on undoCount deltas past capacity).
    unsigned maximumUndo = 0;
    unsigned undoCountStart = 0;
    unsigned redoBefore = 0;
    try {
        maximumUndo = wrMaximumUndo(w);
        undoCountStart = wrUndoCount(w);
        redoBefore = wrRedoCount(w);
    } catch (...) {
        return errorJson("apply_edits", "undo_capacity_unavailable", "cannot read CommandStack capacity/counts");
    }
    bool waveMode = (req.undoPolicy == "two_phase_waves");
    std::vector<std::vector<size_t>> waves;
    if (waveMode) {
        // Wave grouping: wave k = k-th structural op of each (track,staff,bar,voice).
        // Commands in one wave touch different bars/voices, so they do not depend on
        // each other's beat-index changes and can share one macro (1 undo step).
        std::map<std::tuple<int, int, int, int>, unsigned> ord;
        for (size_t i = 0; i < effStructOps.size(); ++i) {
            const StructOp &s = effStructOps[i];
            auto key = std::make_tuple(s.track, s.staff, s.bar, s.voice);
            unsigned o = ++ord[key];
            if (waves.size() < o) waves.resize(o);
            waves[o - 1].push_back(i);
        }
    } else {
        waves.reserve(effStructOps.size());
        for (size_t i = 0; i < effStructOps.size(); ++i)
            waves.push_back(std::vector<size_t>(1, i));
    }
    unsigned plannedStructureSteps = waveMode ? (unsigned)waves.size() : (unsigned)effStructOps.size();
    unsigned plannedMax = plannedStructureSteps + (req.edits.empty() ? 0u : 1u);
    if (maximumUndo == 0 || undoCountStart + plannedMax > maximumUndo) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"undo_capacity_insufficient\",\"undo_count\":" +
                        std::to_string((unsigned long)undoCountStart) + ",\"maximum_undo\":" +
                        std::to_string((unsigned long)maximumUndo) + ",\"planned_steps\":" +
                        std::to_string((unsigned long)plannedMax) + ",\"planned_structure_steps\":" +
                        std::to_string((unsigned long)plannedStructureSteps) + ",\"undo_policy\":" +
                        "\"" + req.undoPolicy + "\"" + ",\"writes\":0" +
                        ",\"note\":\"CommandStack has too little undo capacity for this request; undo/clear some "
                        "history first (setMaximumUndo is never called)\"}";
        cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rejected", o);
        return o;
    }

    // P2/F5: cursor capture is a required preflight (fail-closed, zero writes).
    CursorState &cursorBefore = g_txCursor;
    std::string cursorDetail;
    bool cursorCaptured = captureCursorState(w, cursorBefore, cursorDetail);
    if (!cursorCaptured) {
        cursorStateReset(w, cursorBefore);
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"cursor_capture_failed\",\"requestId\":";
        appendJsonString(o, req.requestId);
        o += ",\"detail\":";
        appendJsonString(o, cursorDetail);
        o += ",\"writes\":0,\"note\":\"cursor nextInsert* raw values could not be captured; refusing to write (fail-closed)\"}";
        return o;
    }
    // P1-3: create_beat reads the selection-dependent nextInsertSound(); only allow it
    // when the effective sound is known to be 0 (otherwise fail-closed before writing).
    uint32_t structureSoundEffective = 0;
    bool structureSoundKnown = false;
    bool hasStructureCreate = false;
    for (size_t i = 0; i < effStructOps.size(); ++i)
        if (effStructOps[i].op == "createbeat") hasStructureCreate = true;
    if (hasStructureCreate) {
        uintptr_t ct = scoreCursorAddr(w);
        if (ct && safeCallU32(w.gpcoreBase + RVA_CURSOR_GET_SOUND, (const void *)ct, structureSoundEffective))
            structureSoundKnown = true;
        if (!structureSoundKnown || structureSoundEffective != 0) {
            cursorStateReset(w, cursorBefore);
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":";
            appendJsonString(o, structureSoundKnown ? "sound_selection_dependent" : "sound_selection_unknown");
            o += ",\"requestId\":";
            appendJsonString(o, req.requestId);
            if (structureSoundKnown)
                o += ",\"effectiveSound\":" + std::to_string((unsigned long)structureSoundEffective);
            o += ",\"writes\":0,\"note\":\"create_beat uses ScoreCursor::nextInsertSound(), which is selection-dependent; "
                 "move the selection to a soundIndex=0 beat (or no selection) and retry, or avoid create_beat on this track\"}";
            return o;
        }
    }

    RequestUndoRecord rec;
    rec.docId = curDoc;
    rec.undoCountBefore = undoCountStart;
    rec.undoSteps = 0;
    rec.undoCountAfter = undoCountStart;
    rec.maximumUndo = maximumUndo;
    rec.revisionBefore = before->revision;
    rec.completed = false;
    rec.inFlight = true;
    rec.uncertain = false;
    rec.failed = false;
    rec.outcome = "in_flight";
    recordRequestProgress(req.requestId, rec);

    // F1: request-level transaction ledger (GUI thread only). Active before the
    // first write and through the post-write readback.
    g_tx = TxState();
    g_tx.active = true;
    g_tx.requestId = req.requestId;
    g_tx.docId = curDoc;
    g_tx.phase = effStructOps.empty() ? 2 : 1;
    g_tx.plannedSteps = plannedMax;
    g_tx.maximumUndo = maximumUndo;
    g_tx.gpcoreBase = w.gpcoreBase;
    g_tx.score = w.score;
    g_tx.model = w.model;
    g_tx.commandStack = w.commandStack;

    // Raw cursor values were captured (and create_beat sound checked) in preflight.
    // Force deterministic defaults for the write path (dynamic=MF 9, ottavia=0,
    // sound fallback=0); the user's raw values are restored after the write / rollback / SEH.
    g_tx.cursorValid = true;
    applyCursorDefaultsForWrite(w);

    auto rollbackKnown = [&](unsigned want) -> unsigned {
        unsigned done = 0;
        for (unsigned k = 0; k < want; ++k) {
            try {
                if (!wrUndoAvailable(w)) break;
                wrUndo(w);
                done++;
            } catch (...) { break; }
        }
        return done;
    };
    auto withRollback = [&](const std::string &body) -> std::string {
        unsigned want = g_tx.structureUndoSteps + g_tx.contentCommitted;
        unsigned done = rollbackKnown(want);
        bool rollbackOk = (done == want);
        unsigned uc = 0, rc = 0;
        try { uc = wrUndoCount(w); rc = wrRedoCount(w); } catch (...) {}
        bool cursorRestored = false;
        if (cursorCaptured) {
            std::string cdet;
            try { cursorRestored = restoreCursorState(w, cursorBefore, cdet); } catch (...) {}
            cursorStateReset(w, cursorBefore);
        }
        std::string o = body;
        if (!o.empty() && o.back() == '}') o.pop_back();
        o += ",\"rolled_back_steps\":" + std::to_string(done);
        o += ",\"steps_to_rollback\":" + std::to_string(want);
        o += ",\"rollback_ok\":";
        o += rollbackOk ? "true" : "false";
        o += ",\"undo_count\":" + std::to_string((unsigned long)uc);
        o += ",\"redo_count\":" + std::to_string((unsigned long)rc);
        o += ",\"cursor_restored\":";
        o += cursorRestored ? "true" : "false";
        o += "}";
        rec.completed = true;
        rec.inFlight = false;
        rec.uncertain = !rollbackOk;
        rec.failed = true;
        rec.outcome = rollbackOk ? "rolled_back" : "uncertain";
        rec.undoSteps = want - done;
        rec.undoCountAfter = uc;
        rec.undoCountBefore = uc + rec.undoSteps;
        recordRequestProgress(req.requestId, rec);
        if (rollbackOk)
            cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, before->revision, "rolled_back", o);
        g_tx.active = false;
        return o;
    };

    // 4) Structure phase. The 59-note plan's structural commands are executed
    //    either one-by-one (undo_policy=two_phase) or grouped into cross-bar
    //    waves (undo_policy=two_phase_waves; each wave = one macro = one undo
    //    step). Within one wave every command targets a different bar/voice.
    std::shared_ptr<Snapshot> cur = before;
    int structureApplied = 0; // commands executed
    auto runOneStruct = [&](const StructOp &s, std::string &opErr) {
        opErr.clear();
        try {
#ifdef GP8M25_TEST_ONLY
            if (s.op == "sleep") {
                // test-only: block the GUI task to provoke a gui_timeout on the caller side
                DWORD ms = (DWORD)(s.beat <= 0 ? 1 : (s.beat > 30000 ? 30000 : s.beat));
                Sleep(ms);
            } else if (s.op == "seh") {
                // test-only: trigger a hardware exception at this structural op
                Handle8 bad;
                wrIndexCtor(w, bad, 9999, s.bar - 1, s.beat, (unsigned)(s.voice - 1), (unsigned)(s.staff - 1));
                if (bad.p)
                    wrSetFret(w, bad, 0, 0, -3);
                wrIndexDtor(w, bad);
                opErr = "seh_trigger";
            } else
#endif
            if (s.op == "createbeat") {
                Handle8 idx;
                wrIndexCtor(w, idx, s.track, s.bar - 1, s.beat, (unsigned)(s.voice - 1), (unsigned)(s.staff - 1));
                if (!idx.p) {
                    opErr = "index_ctor_failed";
                } else {
                    Handle8 range;
                    wrRangeCtor(w, range, idx, 0, 0);
                    RhythmBuf rv;
                    wrRhythmCtor4(w, rv, s.rhythmValue, s.dots, 0, 0);
                    wrCreateBeat(w, range, rv);
                    wrRhythmDtor(w, rv);
                    wrRangeDtor(w, range);
                    wrIndexDtor(w, idx);
                }
            } else if (s.op == "removebeat") {
                Handle8 idx;
                wrIndexCtor(w, idx, s.track, s.bar - 1, s.beat, (unsigned)(s.voice - 1), (unsigned)(s.staff - 1));
                if (!idx.p) {
                    opErr = "index_ctor_failed";
                } else {
                    wrRemoveBeat(w, idx);
                    wrIndexDtor(w, idx);
                }
            } else {
                opErr = "unsupported_structure_op";
            }
        } catch (const std::exception &ex) {
            opErr = std::string("structure_exception: ") + ex.what();
        } catch (...) {
            opErr = "structure_exception: unknown";
        }
    };

    for (size_t wi = 0; wi < waves.size(); ++wi) {
        const std::vector<size_t> &wv = waves[wi];
        bool multi = (wv.size() > 1);
        std::vector<int> preCount(wv.size());
        for (size_t k = 0; k < wv.size(); ++k) {
            const StructOp &s = effStructOps[wv[k]];
            preCount[k] = barVoiceBeatCount(*cur, s.track, s.staff, s.bar, s.voice);
        }
        unsigned ucBeforeWave = wrUndoCount(w);
        std::string waveErr;
        size_t failOpIndex = (size_t)-1;
        size_t waveCmdCount = 0;
        bool macroOpen = false;
        int phaseAtThrow = 0;
        g_macroGuard.phase = 0;
        g_macroGuard.gpcoreBase = w.gpcoreBase;
        g_macroGuard.commandStack = (uintptr_t)w.commandStack;
        g_macroGuard.depthBefore = readMacroDepth((uintptr_t)w.commandStack);
        bool endMacroCalled = false;
        try {
            if (multi) {
                g_macroGuard.phase = 1;
                wrBeginMacro(w);
                macroOpen = true;
            }
            for (size_t k = 0; k < wv.size(); ++k) {
                const StructOp &s = effStructOps[wv[k]];
                if (s.op != "seh" && s.op != "sleep") waveCmdCount++;
                std::string opErr;
                runOneStruct(s, opErr);
                if (!opErr.empty()) {
                    waveErr = opErr;
                    failOpIndex = wv[k];
                    break;
                }
            }
            if (macroOpen) {
                macroOpen = false;
                g_macroGuard.phase = 2;
                endMacroCalled = true;
                bool commit = waveErr.empty();
                wrEndMacro(w, commit, commit);
                g_macroGuard.phase = 3;
                if (commit)
                    g_tx.structureUndoSteps++; // provisional; verified below
            } else if (waveErr.empty() && waveCmdCount > 0) {
                g_tx.structureUndoSteps++; // single direct command = one undo step
            }
        } catch (const std::exception &ex) {
            phaseAtThrow = g_macroGuard.phase;
            if (macroOpen) {
                macroOpen = false;
                try { g_macroGuard.phase = 2; wrEndMacro(w, false, false); } catch (...) {}
            }
            g_macroGuard.phase = 0;
            waveErr = std::string("structure_exception: ") + ex.what();
            if (failOpIndex == (size_t)-1 && !wv.empty()) failOpIndex = wv[0];
        } catch (...) {
            phaseAtThrow = g_macroGuard.phase;
            if (macroOpen) {
                macroOpen = false;
                try { g_macroGuard.phase = 2; wrEndMacro(w, false, false); } catch (...) {}
            }
            g_macroGuard.phase = 0;
            waveErr = "structure_exception: unknown";
            if (failOpIndex == (size_t)-1 && !wv.empty()) failOpIndex = wv[0];
        }
        g_macroGuard.phase = 0;

        if (phaseAtThrow == 2) {
            // endMacroCommand threw inside its push/redo: stack state is ambiguous.
            unsigned uc = 0;
            try { uc = wrUndoCount(w); } catch (...) {}
            rec.completed = true;
            rec.inFlight = false;
            rec.uncertain = true;
            rec.failed = true;
            rec.outcome = "uncertain";
            rec.undoCountAfter = uc;
            rec.undoSteps = 0;
            recordRequestProgress(req.requestId, rec);
            if (cursorCaptured) {
                std::string cdet;
                try { restoreCursorState(w, cursorBefore, cdet); } catch (...) {}
                cursorStateReset(w, cursorBefore);
            }
            g_tx.uncertain = true;
            g_tx.active = false;
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_wave_ambiguous\",\"waveIndex\":" +
                            std::to_string((unsigned long long)wi) + ",\"waveSize\":" +
                            std::to_string((unsigned long long)wv.size()) + ",\"detail\":";
            appendJsonString(o, waveErr);
            o += ",\"transactionState\":\"uncertain\",\"writesCommitted\":true,\"uncertain\":true}";
            return o;
        }
        if (!waveErr.empty()) {
            size_t fidx = (failOpIndex == (size_t)-1) ? (wv.empty() ? 0 : wv[0]) : failOpIndex;
            const StructOp &fs = effStructOps[fidx];
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_write_failed\",\"structureIndex\":" +
                            std::to_string((unsigned long long)fidx) + ",\"waveIndex\":" +
                            std::to_string((unsigned long long)wi) + ",\"waveSize\":" +
                            std::to_string((unsigned long long)wv.size()) + ",\"op\":";
            appendJsonString(o, fs.op);
            o += ",\"detail\":";
            appendJsonString(o, waveErr);
            o += ",\"backup_level\":";
            appendJsonString(o, bk.level);
            o += ",\"backup_path\":";
            appendJsonString(o, bk.path);
            return withRollback(o);
        }
        if (waveCmdCount > 0) {
            unsigned ucAfterWave = wrUndoCount(w);
            if (ucAfterWave != ucBeforeWave + 1) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_undo_count_mismatch\",\"waveIndex\":" +
                                std::to_string((unsigned long long)wi) + ",\"waveSize\":" +
                                std::to_string((unsigned long long)wv.size()) + ",\"undo_count_before_wave\":" +
                                std::to_string((unsigned long)ucBeforeWave) + ",\"undo_count_after_wave\":" +
                                std::to_string((unsigned long)ucAfterWave) +
                                ",\"detail\":\"a structure wave did not add exactly one undo step (silent init failure?)\"}";
                return withRollback(o);
            }
            rec.undoSteps = g_tx.structureUndoSteps;
            rec.undoCountAfter = ucAfterWave;
            recordRequestProgress(req.requestId, rec);
        }
        if (canPartial) {
            bool wavePartial = false;
            cur = makePartialSnapshot(*cur, partialFilter, false, &wavePartial);
        } else {
            cur = makeSnapshotEx(false);
        }
        if (!cur || !cur->ok) {
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_post_read_failed\",\"waveIndex\":" +
                            std::to_string((unsigned long long)wi) + ",\"detail\":";
            appendJsonString(o, cur ? cur->error : "null_snapshot");
            return withRollback(o);
        }
        for (size_t k = 0; k < wv.size(); ++k) {
            const StructOp &s = effStructOps[wv[k]];
            if (s.op == "seh" || s.op == "sleep")
                continue;
            int expected = preCount[k] + ((s.op == "createbeat") ? 1 : -1);
            int got = barVoiceBeatCount(*cur, s.track, s.staff, s.bar, s.voice);
            if (got != expected) {
                std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_postcondition_failed\",\"structureIndex\":" +
                                std::to_string((unsigned long long)wv[k]) + ",\"waveIndex\":" +
                                std::to_string((unsigned long long)wi) + ",\"op\":";
                appendJsonString(o, s.op);
                o += ",\"expectedBeatCount\":" + std::to_string(expected);
                o += ",\"actualBeatCount\":" + std::to_string(got);
                return withRollback(o);
            }
            if (s.op == "createbeat") {
                const BeatSample *nb = findBeatSample(*cur, s.track, s.staff, s.bar, s.voice, s.beat);
                const char *why = nullptr;
                if (!nb || nb->placeholder || (int)nb->rhythmValue != s.rhythmValue || (int)nb->dots != s.dots)
                    why = "placeholder/rhythmValue/dots";
                else if (nb->dynamicOk && nb->dynamicRaw != 9)
                    why = "dynamicRaw!=9";
                else if (nb->ottaviaOk && nb->ottaviaRaw != 0)
                    why = "ottaviaRaw!=0";
                else if (nb->soundIndexOk && nb->soundIndex != 0)
                    why = "soundIndex!=0";
                else if (nb->legatoOk && (nb->legatoOrigin || nb->legatoDestination))
                    why = "legato flag set";
                if (why) {
                    std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"structure_postcondition_failed\",\"structureIndex\":" +
                                    std::to_string((unsigned long long)wv[k]) + ",\"waveIndex\":" +
                                    std::to_string((unsigned long long)wi) + ",\"op\":";
                    appendJsonString(o, s.op);
                    o += ",\"detail\":\"created beat readback mismatch (";
                    o += why;
                    o += ")\"}";
                    return withRollback(o);
                }
            }
        }
        g_tx.structureCommands += (unsigned)waveCmdCount;
        structureApplied = (int)g_tx.structureCommands;
    }

    // 5) Validate + plan content edits against the post-structure snapshot
    //    (fail closed: on error the structure commands are rolled back).
    std::vector<EditPlan> plans;
    plans.reserve(req.edits.size());
    auto plannedStringConflict = [&](int track, int staff, int bar, int voice, int beat, int str) -> bool {
        // Scan backwards: a clearbeat resets all earlier reservations on this beat.
        for (size_t k = plans.size(); k-- > 0; ) {
            const EditPlan &q = plans[k];
            if (q.track != track || q.staff != staff || q.bar != bar || q.voice != voice || q.beat != beat)
                continue;
            if (q.kind == 25)
                return false;
            if ((q.kind == 2 || q.kind == 3 || q.kind == 6 || q.kind == 8) && q.newString == str)
                return true;
            if (q.kind == 1 && q.origString == str)
                return false;
        }
        return false;
    };
    auto plannedBeatCleared = [&](int track, int staff, int bar, int voice, int beat) -> bool {
        for (size_t k = 0; k < plans.size(); ++k) {
            const EditPlan &q = plans[k];
            if (q.kind == 25 && q.track == track && q.staff == staff && q.bar == bar &&
                q.voice == voice && q.beat == beat)
                return true;
        }
        return false;
    };
    auto plannedStringDeleted = [&](int track, int staff, int bar, int voice, int beat, int str) -> bool {
        for (size_t k = plans.size(); k-- > 0; ) {
            const EditPlan &q = plans[k];
            if (q.track != track || q.staff != staff || q.bar != bar || q.voice != voice || q.beat != beat)
                continue;
            if (q.kind == 25)
                return false;
            if ((q.kind == 2 || q.kind == 3 || q.kind == 6 || q.kind == 8) && q.newString == str)
                return false;
            if (q.kind == 1 && q.origString == str)
                return true;
        }
        return false;
    };
    auto plannedDrumNoteDeleted = [&](int track, int staff, int bar, int voice, int beat, int noteIdx) -> bool {
        for (size_t k = 0; k < plans.size(); ++k) {
            const EditPlan &q = plans[k];
            if (q.kind == 26 && q.track == track && q.staff == staff && q.bar == bar &&
                q.voice == voice && q.beat == beat && q.note == noteIdx)
                return true;
        }
        return false;
    };
    for (size_t i = 0; i < req.edits.size(); ++i) {
        const ApplyEdit &e = req.edits[i];
        auto fail = [&](const char *code, const std::string &detail) {
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"edit_validation_failed\",\"code\":";
            appendJsonString(o, code);
            o += ",\"editIndex\":" + std::to_string((unsigned long long)i);
            o += ",\"op\":";
            appendJsonString(o, e.op);
            o += ",\"location\":{\"track\":" + std::to_string(e.track) + ",\"staff\":" + std::to_string(e.staff) +
                 ",\"bar\":" + std::to_string(e.bar) + ",\"voice\":" + std::to_string(e.voice) +
                 ",\"beat\":" + std::to_string(e.beat) + ",\"note\":" + std::to_string(e.note) + "}";
            o += ",\"detail\":";
            appendJsonString(o, detail);
            o += "}";
            return withRollback(o);
        };
        if (!scopeAllows(req, e))
            return fail("scope_violation", "edit lies outside target_scope");
#ifdef GP8M25_TEST_ONLY
        if (e.op == "seh" || e.op == "seh_after_end") {
            EditPlan tp;
            tp.editIndex = (int)i;
            tp.op = e.op;
            tp.track = e.track; tp.staff = e.staff; tp.bar = e.bar;
            tp.voice = e.voice; tp.beat = e.beat; tp.note = e.note;
            tp.kind = (e.op == "seh") ? 99 : 98;
            tp.result = "test_only";
            plans.push_back(tp);
            continue;
        }
#endif
        // ---- Batch 2-B1: bar-level ops (repeat / alternate endings / directions / triplet feel)
        if (e.op == "setrepeat" || e.op == "setaltendings" || e.op == "setdirection" || e.op == "settripletfeel") {
            if (e.bar < 1 || (uint32_t)e.bar > cur->globalBarCount)
                return fail("bar_out_of_range", "bar is out of range");
            if (e.hasBarEnd && ((uint32_t)e.barEnd < (uint32_t)e.bar || (uint32_t)e.barEnd > cur->globalBarCount))
                return fail("bar_out_of_range", "bar_end is out of range");
            EditPlan bp;
            bp.editIndex = (int)i;
            bp.op = e.op;
            bp.track = e.track; bp.staff = e.staff; bp.bar = e.bar;
            bp.voice = e.voice; bp.beat = e.beat; bp.note = -1;
            bp.w1BarEnd = e.hasBarEnd ? e.barEnd : e.bar;
            if (e.op == "setrepeat") {
                bp.w1HasStart = e.hasStart; bp.w1Start = e.startVal;
                bp.w1HasEnd = e.hasEnd; bp.w1End = e.endVal;
                bp.w1Count = e.hasCount ? e.countVal : 0;
                const BarMeta &bm = cur->barMeta[(size_t)e.bar - 1];
                bool noop = true;
                if (bp.w1HasStart && bm.repeatStart != bp.w1Start) noop = false;
                if (bp.w1HasEnd) {
                    if (bm.repeatEnd != bp.w1End) noop = false;
                    if (bp.w1End && (int)bm.repeatCount != bp.w1Count) noop = false;
                }
                bp.noop = noop;
                bp.kind = 30;
            } else if (e.op == "setaltendings") {
                bp.w1AltMask = e.altMask & 0xFF;
                bool noop = true;
                for (int b = bp.bar; b <= bp.w1BarEnd; ++b) {
                    if ((int)(cur->barMeta[(size_t)b - 1].alternateEndingMask & 0xFF) != bp.w1AltMask) {
                        noop = false; break;
                    }
                }
                bp.noop = noop;
                bp.kind = 31;
            } else if (e.op == "setdirection") {
                bp.w1DirectionClear = e.directionClear || (e.hasDirectionMark && e.directionMark == 20);
                bp.w1DirectionMark = e.hasDirectionMark ? e.directionMark : -1;
                bp.w1DirectionMarks = e.directionMarks;
                bool noop = false;
                if (bp.w1DirectionClear) {
                    noop = true;
                    for (int b = bp.bar; b <= bp.w1BarEnd; ++b) {
                        if (!cur->barMeta[(size_t)b - 1].directions.empty()) { noop = false; break; }
                    }
                } else if (bp.w1DirectionMark >= 0) {
                    const std::vector<int> &curD = cur->barMeta[(size_t)bp.bar - 1].directions;
                    bool here = std::find(curD.begin(), curD.end(), bp.w1DirectionMark) != curD.end();
                    bool elsewhere = false;
                    for (size_t b = 0; b < cur->barMeta.size(); ++b) {
                        if ((int)b == bp.bar - 1) continue;
                        const std::vector<int> &o = cur->barMeta[b].directions;
                        if (std::find(o.begin(), o.end(), bp.w1DirectionMark) != o.end()) { elsewhere = true; break; }
                    }
                    noop = here && !elsewhere;
                } else {
                    std::vector<int> want = bp.w1DirectionMarks;
                    std::vector<int> got = cur->barMeta[(size_t)bp.bar - 1].directions;
                    std::sort(want.begin(), want.end());
                    std::sort(got.begin(), got.end());
                    noop = (want == got);
                }
                bp.noop = noop;
                bp.kind = 32;
            } else { // settripletfeel
                bp.w1Feel = e.tripletFeelVal;
                bool noop = true;
                for (int b = bp.bar; b <= bp.w1BarEnd; ++b) {
                    if ((int)cur->barMeta[(size_t)b - 1].tripletFeelRaw != bp.w1Feel) { noop = false; break; }
                }
                bp.noop = noop;
                bp.kind = 34;
            }
            plans.push_back(bp);
            continue;
        }
        // ---- Batch 2-B2: set_tempo_automation (bar-scoped Tempo automation point)
        if (e.op == "settempoautomation") {
            if (e.bar < 1 || (uint32_t)e.bar > cur->globalBarCount)
                return fail("bar_out_of_range", "bar is out of range");
            EditPlan bp;
            bp.editIndex = (int)i;
            bp.op = e.op;
            bp.track = e.track; bp.staff = e.staff; bp.bar = e.bar;
            bp.voice = e.voice; bp.beat = e.beat; bp.note = -1;
            bp.tempoAction = e.tempoAction;
            bp.tempoPos = (float)e.tempoPos;
            bp.tempoBpm = (float)e.tempoBpm;
            bp.tempoUnit = e.hasTempoUnit ? e.tempoUnit : 2;
            bp.tempoLinear = e.hasTempoLinear ? e.tempoLinear : false;
            bp.tempoVisible = e.hasTempoVisible ? e.tempoVisible : true;
            int found = -1;
            for (size_t ti = 0; ti < cur->tempoAutomations.size(); ++ti) {
                const TempoAutomationSample &t = cur->tempoAutomations[ti];
                if (t.barIndex == (uint32_t)(e.bar - 1) &&
                    fabs((double)t.position - e.tempoPos) <= 1e-4) {
                    found = (int)ti;
                    break;
                }
            }
            if (e.tempoAction == 1) {
                if (found < 0)
                    return fail("tempo_point_not_found", "no Tempo automation at (bar, position) to delete");
                if (cur->tempoAutomations.size() <= 1)
                    return fail("tempo_last_point_protected", "cannot delete the last Tempo automation point");
                bp.noop = false;
            } else if (found >= 0) {
                const TempoAutomationSample &t = cur->tempoAutomations[(size_t)found];
                bp.noop = (fabs((double)t.position - e.tempoPos) <= 1e-4 &&
                           fabs((double)t.value - e.tempoBpm) <= 1e-3 &&
                           t.unit == bp.tempoUnit && t.linear == bp.tempoLinear && t.visible == bp.tempoVisible);
            } else {
                bp.noop = false;
            }
            bool dok = false;
            bp.tempoOtherDigest = automationOtherDigest(gb, ci.score, dok);
            if (!dok)
                return fail("automation_read_failed", "failed to read existing MasterTrack automations");
            bp.kind = 35;
            plans.push_back(bp);
            continue;
        }
        // ---- Batch 2-B2: set_lyrics (track-level, line 0..4, offset / visible / clear_all)
        if (e.op == "setlyrics") {
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_out_of_range", "track index is out of range");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            if (!tm.lyrics.ok)
                return fail("lyrics_unavailable", "Track::lyrics() readback unavailable");
            EditPlan bp;
            bp.editIndex = (int)i;
            bp.op = e.op;
            bp.track = e.track; bp.staff = 1; bp.bar = 1; bp.voice = 1; bp.beat = 0; bp.note = -1;
            bp.kind = 36;
            if (e.lyricClearAll) {
                int baseBar = e.hasLyricBarOffset ? e.lyricBarOffset : 1;
                if (baseBar < 1 || (uint32_t)baseBar > cur->globalBarCount)
                    return fail("lyrics_bar_offset_out_of_range", "bar_offset is out of range");
                bp.lyricOpKind = 4;
                bp.lyricBarOffset = baseBar;
                bp.noop = false;
            } else if (e.lyricVisible >= 0) {
                int baseBar = e.hasLyricBarOffset ? e.lyricBarOffset : 1;
                if (baseBar < 1 || (uint32_t)baseBar > cur->globalBarCount)
                    return fail("lyrics_bar_offset_out_of_range", "bar_offset is out of range");
                bp.lyricOpKind = 3;
                bp.lyricVisible = e.lyricVisible;
                bp.lyricBarOffset = baseBar;
                bool desired = (e.lyricVisible != 0);
                bp.noop = (tm.lyrics.dispatched == desired); // idempotent guard: only toggle when different
                bp.lyricExpDispatched = desired;
            } else if (e.hasLyricText) {
                int line = e.lyricLine;
                int baseBar = e.hasLyricBarOffset ? e.lyricBarOffset : ((int)tm.lyrics.offset[line] + 1);
                if (baseBar < 1 || (uint32_t)baseBar > cur->globalBarCount)
                    return fail("lyrics_bar_offset_out_of_range", "bar_offset is out of range");
                bp.lyricOpKind = 1;
                bp.lyricLine = line;
                bp.lyricText = e.lyricText;
                bp.lyricBarOffset = baseBar;
                bp.lyricExpText = e.lyricText;
                bp.lyricExpOffset = baseBar - 1;
                bp.noop = (tm.lyrics.text[line] == e.lyricText && (int)tm.lyrics.offset[line] == baseBar - 1);
            } else {
                int line = e.lyricLine;
                int baseBar = e.lyricBarOffset;
                if (baseBar < 1 || (uint32_t)baseBar > cur->globalBarCount)
                    return fail("lyrics_bar_offset_out_of_range", "bar_offset is out of range");
                bp.lyricOpKind = 2;
                bp.lyricLine = line;
                bp.lyricText = tm.lyrics.text[line];
                bp.lyricBarOffset = baseBar;
                bp.lyricExpText = tm.lyrics.text[line];
                bp.lyricExpOffset = baseBar - 1;
                bp.noop = ((int)tm.lyrics.offset[line] == baseBar - 1);
            }
            plans.push_back(bp);
            continue;
        }
        // ---- Batch 2-B3: set_chord (beat-level voice 1; never clears existing notes)
        if (e.op == "setchord") {
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_out_of_range", "track index is out of range");
            if (e.voice != 1)
                return fail("chord_voice_unsupported", "set_chord only supports voice 1 (GP8 Beat::setChord requires voice index 0)");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            if (e.staff < 1 || (size_t)e.staff > tm.staffCount)
                return fail("staff_out_of_range", "staff is out of range for track");
            if (e.bar < 1 || (uint32_t)e.bar > cur->globalBarCount)
                return fail("bar_out_of_range", "bar is out of range");
            const BeatSample *bs = findBeatSample(*cur, e.track, e.staff, e.bar, e.voice, e.beat);
            if (!bs)
                return fail("beat_not_found", "target beat does not exist");
            if (bs->placeholder)
                return fail("placeholder_beat_unsupported", "target beat is a placeholder");
            if (!tm.pitchedOk || !tm.pitched)
                return fail("chord_track_unsupported", "set_chord requires a pitched track (drum track is not supported)");
            uint32_t stringCount = 0;
            if (e.staff >= 1 && (size_t)(e.staff - 1) < tm.staffTunings.size())
                stringCount = tm.staffTunings[(size_t)e.staff - 1].stringCount;
            if (stringCount == 0)
                return fail("chord_string_count_unavailable", "track/staff tuning stringCount unavailable");
            EditPlan bp;
            bp.editIndex = (int)i;
            bp.op = e.op;
            bp.track = e.track; bp.staff = e.staff; bp.bar = e.bar;
            bp.voice = e.voice; bp.beat = e.beat; bp.note = -1;
            bp.chordName = e.chordName;
            bp.chordStringCount = stringCount;
            if (e.chordOverwriteNotes)
                return fail("chord_overwrite_notes_unsupported",
                            "overwrite_notes=true is not supported: existing notes are never cleared; native GP8 auto-note generation only applies to an empty beat");
            if (e.hasChordFrets) {
                if (e.chordFrets.size() != (size_t)stringCount)
                    return fail("invalid_chord_frets", "frets length must equal track staff stringCount");
                for (size_t k = 0; k < e.chordFrets.size(); ++k) {
                    if (e.chordFrets[k] < -1 || e.chordFrets[k] > 5)
                        return fail("invalid_chord_frets", "frets entries must be -1 (muted) or 0..5 (relative; >5 would be skipped by GP8 GPIF export)");
                }
                if (e.chordBaseFret < 0 || e.chordBaseFret > 24)
                    return fail("invalid_chord_base_fret", "base_fret must be 0..24");
                for (size_t k = 0; k < e.chordBarres.size(); ++k) {
                    if (e.chordBarres[k] < 1 || e.chordBarres[k] > 5)
                        return fail("invalid_chord_barres", "barres entries must be 1..5 (relative fret)");
                }
            }
            bp.chordTyped = (e.hasChordType || e.hasChordRoot || e.hasChordBass);
            if (bp.chordTyped) {
                bp.chordType = e.hasChordType ? e.chordType : 0;
                std::string rootS = e.hasChordRoot ? e.chordRoot : "C";
                std::string bassS = e.hasChordBass ? e.chordBass : rootS;
                int rn = 0, ra = 0, bn = 0, ba = 0;
                if (!parseChordNoteName(rootS, rn, ra))
                    return fail("invalid_chord_note", "root must be a note A-G with optional #/b/##/bb");
                if (!parseChordNoteName(bassS, bn, ba))
                    return fail("invalid_chord_note", "bass must be a note A-G with optional #/b/##/bb");
                bp.chordRoot = rootS; bp.chordBass = bassS;
            }
            bp.chordHasFrets = e.hasChordFrets;
            if (e.hasChordFrets) {
                bp.chordFrets = e.chordFrets;
                bp.chordBaseFret = e.hasChordBaseFret ? e.chordBaseFret : 1;
                bp.chordShowDiagram = e.hasChordShowDiagram ? e.chordShowDiagram : true;
                bp.chordShowName = e.hasChordShowName ? e.chordShowName : true;
                bp.chordShowFingering = e.hasChordShowFingering ? e.chordShowFingering : true;
                bp.chordBarres = e.chordBarres;
            } else {
                bp.chordShowDiagram = false;
                bp.chordShowName = e.hasChordShowName ? e.chordShowName : true;
                bp.chordShowFingering = e.hasChordShowFingering ? e.chordShowFingering : true;
            }
            bp.chordPreNotes = (int)bs->notes.size();
            for (size_t k = 0; k < bs->notes.size(); ++k) {
                const NoteSample &nn = bs->notes[k];
                bp.chordPreNoteSigs.push_back(std::to_string((long)nn.midi) + ":" +
                                               std::to_string((unsigned long)nn.stringNo) + ":" +
                                               std::to_string((long)nn.fret));
            }
            bp.noop = false;
            bp.kind = 37;
            plans.push_back(bp);
            continue;
        }
        // ---- Batch 2-B3: unset_chord (single beat unsetChord / bar..bar_end unsetChords)
        if (e.op == "unsetchord") {
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_out_of_range", "track index is out of range");
            if (e.voice != 1)
                return fail("chord_voice_unsupported", "unset_chord only supports voice 1");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            if (e.staff < 1 || (size_t)e.staff > tm.staffCount)
                return fail("staff_out_of_range", "staff is out of range for track");
            if (e.bar < 1 || (uint32_t)e.bar > cur->globalBarCount)
                return fail("bar_out_of_range", "bar is out of range");
            EditPlan bp;
            bp.editIndex = (int)i;
            bp.op = e.op;
            bp.track = e.track; bp.staff = e.staff; bp.bar = e.bar; bp.voice = 1;
            bp.beat = e.beat; bp.note = -1;
            bool range = (e.hasBarEnd && e.barEnd > e.bar);
            if (range) {
                if ((uint32_t)e.barEnd > cur->globalBarCount)
                    return fail("bar_out_of_range", "bar_end is out of range");
                int chordBeats = 0;
                for (size_t k = 0; k < cur->beats.size(); ++k) {
                    const BeatSample &b = cur->beats[k];
                    if ((int)b.track == e.track && (int)b.staff == e.staff &&
                        (int)b.bar >= e.bar && (int)b.bar <= e.barEnd &&
                        b.chordOk && !b.chordId.empty())
                        chordBeats++;
                }
                bp.chordRangeUnset = true;
                bp.chordBarEnd = e.barEnd;
                bp.noop = (chordBeats == 0);
            } else {
                const BeatSample *bs = findBeatSample(*cur, e.track, e.staff, e.bar, 1, e.beat);
                if (!bs)
                    return fail("beat_not_found", "target beat does not exist");
                if (bs->placeholder)
                    return fail("placeholder_beat_unsupported", "target beat is a placeholder");
                bp.noop = !(bs->chordOk && !bs->chordId.empty());
            }
            bp.kind = 38;
            plans.push_back(bp);
            continue;
        }
        for (size_t pi = 0; pi < cur->filteredPlaceholders.size(); ++pi) {
            const Snapshot::PlaceholderKey &ph = cur->filteredPlaceholders[pi];
            if ((int)ph.track == e.track && (int)ph.staff == e.staff && (int)ph.bar == e.bar &&
                (int)ph.voice == e.voice && (int)ph.beat == e.beat)
                return fail("placeholder_beat_unsupported", "target beat is a filtered empty loading placeholder");
        }
        // task-53: for technique ops, validate the track class BEFORE beat lookup so a
        // non-applicable track (piano/vocal/drums) reports unsupported_track_type rather
        // than being masked by voice_slot_empty/beat_not_found on an empty target slot.
        if (isTechniqueOpToken(e.op)) {
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_index_out_of_range", "track not found");
            const TrackMeta &ptm = cur->tracks[(size_t)e.track];
            if (!ptm.instrumentTypeOk || ptm.rawPtr == 0)
                return fail("instrument_set_unavailable", "track instrument type unavailable");
            bool pk = false, pp = false, ps = false;
            if (!safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                              (const void *)(uintptr_t)ptm.instrumentType, pk) ||
                !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPITCHED,
                              (const void *)(uintptr_t)ptm.instrumentType, pp) ||
                !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISSTRINGED,
                              (const void *)(uintptr_t)ptm.instrumentType, ps))
                return fail("instrument_set_unavailable", "track instrument type calls failed");
            if (isFxOpToken(e.op)) {
                bool noteLevel = isFxNoteOpToken(e.op);
                bool stringedOnly = isFxStringedOpToken(e.op);
                if (stringedOnly) {
                    if (!(ps && pp && !pk))
                        return fail("unsupported_track_type", "this effect requires a stringed pitched track (guitar/bass)");
                } else if (noteLevel) {
                    if (!(pp && !pk))
                        return fail("unsupported_track_type", "this note effect requires a pitched track");
                }
            } else if (isP0BeatOpToken(e.op)) {
                // task-63 beat-level ops (set_dynamic / set_free_text / grace_notes): any track
            } else if (e.op == "tie") {
                if (!(pp && !pk))
                    return fail("unsupported_track_type", "tie requires a pitched track (guitar/bass/piano/vocal)");
            } else if (!(ps && pp && !pk)) {
                return fail("unsupported_track_type", "this technique requires a stringed pitched track (guitar/bass)");
            }
        }
        const BeatSample *b = findBeatSample(*cur, e.track, e.staff, e.bar, e.voice, e.beat);
        if (!b) {
            bool validBar = false;
            // distinguish an empty voice slot (no Voice/Beat objects at all) from a bad beat index
            if (e.track >= 0 && (size_t)e.track < cur->tracks.size()) {
                const TrackMeta &tmv = cur->tracks[(size_t)e.track];
                if (e.staff >= 1 && (size_t)e.staff <= tmv.staffBarCounts.size())
                    validBar = (e.bar >= 1 && (uint32_t)e.bar <= tmv.staffBarCounts[(size_t)e.staff - 1]);
            }
            bool anyVoiceBeat = false;
            if (validBar) {
                for (size_t k = 0; k < cur->beats.size(); ++k) {
                    const BeatSample &cb = cur->beats[k];
                    if ((int)cb.track == e.track && (int)cb.staff == e.staff &&
                        (int)cb.bar == e.bar && (int)cb.voice == e.voice) {
                        anyVoiceBeat = true;
                        break;
                    }
                }
            }
            if (validBar && !anyVoiceBeat)
                return fail("voice_slot_empty", "target voice slot has no Voice/Beat objects (empty voice)");
            return fail("beat_not_found", "no beat at this location in the current score");
        }
        EditPlan p;
        p.editIndex = (int)i;
        p.op = e.op;
        p.track = e.track; p.staff = e.staff; p.bar = e.bar; p.voice = e.voice; p.beat = e.beat; p.note = e.note;
        // ---- Batch 2-B1: set_accent (note-level accent / anti-accent)
        if (e.op == "setaccent") {
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot set accent on a placeholder beat");
            if (e.note < 0 || (size_t)e.note >= b->notes.size())
                return fail("note_not_found", "note index out of range within beat");
            const NoteSample &sn = b->notes[(size_t)e.note];
            if (!sn.accentFlagsOk || !sn.antiAccentOk)
                return fail("note_fields_unavailable", "accent fields unavailable in snapshot");
            int curA = (int)(sn.accentFlags & 0x1F);
            int curAnti = (int)sn.antiAccent;
            int add = (int)(e.accentAdd & 0x1F), del = (int)(e.accentDel & 0x1F);
            int target = curA;
            static const int kBits[5] = {1, 2, 4, 8, 16};
            for (int z = 0; z < 5; ++z) {
                int bit = kBits[z];
                if (add & bit) {
                    target |= bit;
                    if (bit == 1) target &= ~2;
                    else if (bit == 2) target &= ~1;
                    else if (bit == 4) target &= ~8;
                    else if (bit == 8) target &= ~4;
                }
                if (del & bit) target &= ~bit;
            }
            target &= 0x1F;
            int expAccent = target;
            int expAnti = curAnti;
            if (target != curA) expAnti = 0; // any accent change clears antiAccent (GP8 pre-helper)
            if (e.hasAntiAccent) {
                expAnti = e.antiAccentVal;
                if (e.antiAccentVal != 0) expAccent = 0; // setAntiAccent(non-zero) clears accentFlags
            }
            p.origString = (int)sn.stringNo;
            p.origFret = sn.fret;
            p.origMidi = sn.midi;
            p.w1CurAccent = curA;
            p.w1CurAnti = curAnti;
            p.w1AccentTarget = target;
            p.w1ExpAccent = expAccent;
            p.w1ExpAnti = expAnti;
            p.w1Anti = e.hasAntiAccent ? e.antiAccentVal : -1;
            p.kind = 33;
            p.noop = (expAccent == curA && expAnti == curAnti);
            plans.push_back(p);
            continue;
        }
        if (e.op == "setrhythm") {
            // setBeatRhythm on a placeholder Beat mutates the model without pushing
            // a command (write-api.md); reject explicitly.
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot set rhythm on a placeholder beat");
            if (b->hasTuplet || b->hasSecondaryTuplet)
                return fail("tuplet_edit_unsupported", "set_rhythm on a tuplet Beat would change the tuplet group duration; tuplet editing is not supported in P0");
            p.newRhythmValue = e.rhythmValue;
            if ((int)b->rhythmValue == e.rhythmValue) p.noop = true;
            p.kind = 4;
            plans.push_back(p);
            continue;
        }
        if (e.op == "setdots") {
            // setNoteAugmentationDot has the same placeholder fast path; reject.
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot set dots on a placeholder beat");
            if (b->hasTuplet || b->hasSecondaryTuplet)
                return fail("tuplet_edit_unsupported", "set_dots on a tuplet Beat would change the tuplet group duration; tuplet editing is not supported in P0");
            p.newDots = e.dots;
            if ((int)b->dots == e.dots) p.noop = true;
            p.kind = 5;
            plans.push_back(p);
            continue;
        }
        if (e.op == "clearbeat") {
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot clear a loading placeholder beat");
            bool earlierAdded = false;
            for (size_t k = 0; k < plans.size(); ++k) {
                const EditPlan &q = plans[k];
                if ((q.kind == 2 || q.kind == 7 || q.kind == 8) &&
                    q.track == e.track && q.staff == e.staff && q.bar == e.bar &&
                    q.voice == e.voice && q.beat == e.beat && !q.noop) {
                    earlierAdded = true;
                    break;
                }
            }
            p.kind = 25;
            p.noop = b->notes.empty() && !earlierAdded;
            plans.push_back(p);
            continue;
        }
        if (e.op == "deldrum") {
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot delete a drum note on a loading placeholder beat");
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_index_out_of_range", "track not found");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            bool isKit = false;
            if (!tm.instrumentTypeOk ||
                !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                              (const void *)(uintptr_t)tm.instrumentType, isKit))
                return fail("instrument_set_unavailable", "track instrument type unavailable");
            if (!isKit)
                return fail("not_a_drum_track", "delete_drum requires a percussion/drum track");
            if (e.note < 0 || (size_t)e.note >= b->notes.size())
                return fail("note_not_found", "drum note index out of range within beat");
            if (plannedDrumNoteDeleted(e.track, e.staff, e.bar, e.voice, e.beat, e.note))
                return fail("drum_note_already_deleted", "duplicate delete_drum for the same note index on this beat");
            const NoteSample &dn = b->notes[(size_t)e.note];
            p.kind = 26;
            p.origMidi = dn.midi;
            p.origString = (int)dn.stringNo;
            p.origFret = dn.fret;
            p.artIndex = dn.instrumentArticulation;
            plans.push_back(p);
            continue;
        }
        if (e.op == "adddrum" || e.op == "addmidi") {
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot add a music note to a loading placeholder beat");
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_index_out_of_range", "track not found");
            if (b->beatPtr == 0 || b->voicePtr == 0)
                return fail("beat_not_found", "target beat has no live pointer in the current snapshot");
            int refs = 0;
            for (size_t k = 0; k < cur->beats.size(); ++k)
                if (cur->beats[k].beatPtr == b->beatPtr) refs++;
            if (refs > 1)
                return fail("beat_shared", "target beat is shared across bars/voices; replace it with a unique beat first");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            if (!tm.instrumentTypeOk || tm.rawPtr == 0)
                return fail("instrument_set_unavailable", "track instrument type unavailable");
            if (e.op == "adddrum") {
                bool isKit = false;
                if (!safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                                  (const void *)(uintptr_t)tm.instrumentType, isKit) || !isKit)
                    return fail("not_a_drum_track", "add_drum requires a percussion/drum track");
                if (e.staff < 1 || (size_t)e.staff > tm.staffCount)
                    return fail("staff_out_of_range", "staff not found");
                uintptr_t iset = wrTrackInstrumentSet(w, tm.rawPtr);
                VecRaw arts;
                if (!iset || !wrReadArticulations(w, iset, arts) || wrArtCount(arts) == 0)
                    return fail("instrument_set_unavailable", "track instrumentSet/articulations unavailable");
                int ai = e.articulation;
                if (ai < 0) {
                    typedef int (__cdecl *IndexByMidiFn)(const void *, uint32_t);
                    ai = ((IndexByMidiFn)(w.gpcoreBase + RVA_INSTRUMENTSET_INDEX_OF_ART_MIDI))(
                        (const void *)iset, (uint32_t)e.midi);
                    if (ai < 0 || (size_t)ai >= wrArtCount(arts))
                        return fail("drum_articulation_not_found", "no articulation for this midi on the drum track");
                } else if ((size_t)ai >= wrArtCount(arts)) {
                    return fail("drum_articulation_not_found", "explicit articulation index out of range");
                }
                uintptr_t artPtr = wrArtPtr(arts, ai);
                uint32_t elem = 0;
                if (!wrArtElementIndex(w, artPtr, elem))
                    return fail("instrument_set_unavailable", "cannot read articulation element index");
                std::vector<uint32_t> inMidis;
                if (!wrArtInputMidis(w, artPtr, inMidis) || inMidis.empty())
                    return fail("drum_articulation_not_found", "articulation has no input midi numbers");
                bool midiInList = false;
                for (size_t k = 0; k < inMidis.size(); ++k)
                    if (inMidis[k] == (uint32_t)e.midi) midiInList = true;
                if (!midiInList)
                    return fail("drum_articulation_mismatch", "requested midi is not an input midi of the articulation");
                bool beatCleared = plannedBeatCleared(e.track, e.staff, e.bar, e.voice, e.beat);
                for (size_t k = 0; k < b->notes.size(); ++k) {
                    if (beatCleared || plannedDrumNoteDeleted(e.track, e.staff, e.bar, e.voice, e.beat, (int)k))
                        continue;
                    if (!b->notes[k].instrumentArticulationOk) continue;
                    int nai = b->notes[k].instrumentArticulation;
                    if (nai < 0 || (size_t)nai >= wrArtCount(arts)) continue;
                    uint32_t ne = 0;
                    if (wrArtElementIndex(w, wrArtPtr(arts, nai), ne) && ne == elem)
                        return fail("drum_element_duplicate",
                                    "target beat already has a note for this drum element; createNonPitchedNote would reuse/modify it");
                }
                for (size_t k = plans.size(); k-- > 0; ) {
                    if (plans[k].track != e.track || plans[k].staff != e.staff ||
                        plans[k].bar != e.bar || plans[k].voice != e.voice || plans[k].beat != e.beat)
                        continue;
                    if (plans[k].kind == 25) break;
                    if (plans[k].kind == 7 && plans[k].artElement == elem)
                        return fail("drum_element_duplicate",
                                    "request contains two drum notes for the same element on one beat");
                }
                p.kind = 7;
                p.newMidi = e.midi;
                p.artIndex = ai;
                p.artElement = elem;
                p.artEndMidi = (int)inMidis[0];
                p.newString = -1;
                p.newFret = -1;
                plans.push_back(p);
                continue;
            }
            // addmidi (pitched track: piano / vocal / guitar / bass)
            bool pitched = false;
            if (!safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPITCHED,
                              (const void *)(uintptr_t)tm.instrumentType, pitched) || !pitched)
                return fail("not_a_pitched_track", "add_midi requires a pitched track");
            if (e.staff < 1 || (size_t)e.staff > tm.staffTunings.size())
                return fail("staff_out_of_range", "staff not found");
            const StaffTuningMeta &st = tm.staffTunings[(size_t)e.staff - 1];
            if (!st.ok || st.stringCount == 0 || st.midiNumbers.empty())
                return fail("staff_tuning_empty", "target staff has no tuning; cannot compute fingering");
            uint32_t sIdx = 0xFFFFFFFFu;
            int32_t fr = -1;
            if (!wrComputeLeftFingeringForBeat(w, b->beatPtr, b->voicePtr, (uint32_t)e.midi, sIdx, fr))
                return fail("fingering_unavailable", "computeLeftFingering call failed");
            if (fr < 0 || sIdx >= st.stringCount || sIdx >= st.midiNumbers.size() ||
                (int64_t)st.midiNumbers[(size_t)sIdx] + (int64_t)fr != (int64_t)e.midi)
                return fail("fingering_unavailable", "solver returned an invalid string/fret for this midi on the target staff");
            bool beatCleared = plannedBeatCleared(e.track, e.staff, e.bar, e.voice, e.beat);
            if (!beatCleared) {
                for (size_t k = 0; k < b->notes.size(); ++k) {
                    if (plannedStringDeleted(e.track, e.staff, e.bar, e.voice, e.beat, (int)b->notes[k].stringNo))
                        continue;
                    if (b->notes[k].midi == e.midi)
                        return fail("duplicate_midi", "target beat already has a note with this midi");
                }
            }
            for (size_t k = plans.size(); k-- > 0; ) {
                const EditPlan &q = plans[k];
                if (q.track != e.track || q.staff != e.staff || q.bar != e.bar || q.voice != e.voice || q.beat != e.beat)
                    continue;
                if (q.kind == 25) break;
                if (q.kind == 8 && q.newMidi == e.midi)
                    return fail("duplicate_midi", "another add_midi in this request has the same midi on this beat");
            }
            auto isStringBusy = [&](uint32_t s) -> bool {
                if (plannedStringConflict(e.track, e.staff, e.bar, e.voice, e.beat, (int)s))
                    return true;
                if (!beatCleared && !plannedStringDeleted(e.track, e.staff, e.bar, e.voice, e.beat, (int)s)) {
                    for (size_t k = 0; k < b->notes.size(); ++k) {
                        if (b->notes[k].stringNo == s)
                            return true;
                    }
                }
                return false;
            };
            if (isStringBusy(sIdx)) {
                uint32_t bestS = 0xFFFFFFFFu;
                int32_t bestF = -1;
                for (uint32_t altS = 0; altS < st.stringCount && altS < st.midiNumbers.size(); ++altS) {
                    if (isStringBusy(altS)) continue;
                    int64_t altF = (int64_t)e.midi - (int64_t)st.midiNumbers[(size_t)altS];
                    if (altF < 0 || altF > 127) continue;
                    if (bestF < 0 || (int32_t)altF < bestF) {
                        bestS = altS;
                        bestF = (int32_t)altF;
                    }
                }
                if (bestF < 0)
                    return fail("string_conflict",
                                "no free virtual string remains on this beat for add_midi; send remaining notes in a separate request");
                sIdx = bestS;
                fr = bestF;
            }
            p.kind = 8;
            p.newString = (int)sIdx;
            p.newFret = fr;
            p.newMidi = e.midi;
            p.accidental = e.accidental;
            plans.push_back(p);
            continue;
        }
        // task-53: technique ops (bend/slide/hopo/palm/dead/tie) — note/beat targeted
        if (isTechniqueOpToken(e.op)) {
            if (!e.tech.parseErrorCode.empty())
                return fail(e.tech.parseErrorCode.c_str(), e.tech.parseErrorDetail);
            if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
                return fail("track_index_out_of_range", "track not found");
            const TrackMeta &tm = cur->tracks[(size_t)e.track];
            if (!tm.instrumentTypeOk || tm.rawPtr == 0)
                return fail("instrument_set_unavailable", "track instrument type unavailable");
            bool isKit = false, isPitched = false, isStringed = false;
            if (!safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                              (const void *)(uintptr_t)tm.instrumentType, isKit) ||
                !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPITCHED,
                              (const void *)(uintptr_t)tm.instrumentType, isPitched) ||
                !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISSTRINGED,
                              (const void *)(uintptr_t)tm.instrumentType, isStringed))
                return fail("instrument_set_unavailable", "track instrument type calls failed");
            bool stringedPitched = isStringed && isPitched && !isKit;
            bool pitchedAny = isPitched && !isKit;
            if (isFxOpToken(e.op)) {
                bool fxNoteLevel = isFxNoteOpToken(e.op);
                bool fxStringedOnly = isFxStringedOpToken(e.op);
                if (fxStringedOnly) {
                    if (!stringedPitched)
                        return fail("unsupported_track_type", "this effect requires a stringed pitched track (guitar/bass)");
                } else if (fxNoteLevel) {
                    if (!pitchedAny)
                        return fail("unsupported_track_type", "this note effect requires a pitched track");
                }
                // beat-level fx: no track-type restriction (any track with an existing Beat, including drums)
            } else if (isP0BeatOpToken(e.op)) {
                // task-63 beat-level ops: any track with an existing Beat
            } else if (e.op == "tie") {
                if (!pitchedAny)
                    return fail("unsupported_track_type", "tie requires a pitched track (guitar/bass/piano/vocal)");
            } else if (!stringedPitched) {
                return fail("unsupported_track_type", "this technique requires a stringed pitched track (guitar/bass)");
            }
            EditPlan tp;
            tp.editIndex = (int)i;
            tp.op = e.op;
            tp.track = e.track; tp.staff = e.staff; tp.bar = e.bar;
            tp.voice = e.voice; tp.beat = e.beat; tp.note = e.note;
            tp.tech = e.tech;
            if (isFxOpToken(e.op)) {
                tp.kind = 20;
                bool noteLevel = isFxNoteOpToken(e.op);
                if (noteLevel) {
                    if (e.note < 0 || (size_t)e.note >= b->notes.size())
                        return fail("note_not_found", "note index out of range within beat");
                    const NoteSample &n = b->notes[(size_t)e.note];
                    tp.origString = (int)n.stringNo;
                    tp.origFret = n.fret;
                    tp.origMidi = n.midi;
                }
                bool explicitEnabled = tp.tech.hasEnabled || tp.tech.hasChecked;
                bool en = tp.tech.hasEnabled ? tp.tech.enabledVal : (tp.tech.hasChecked ? tp.tech.checkedVal : true);
                bool toggle = (e.op == "let_ring" || e.op == "tapping_right" || e.op == "tapping_left" ||
                               e.op == "slashed" || e.op == "timer" || e.op == "slap" || e.op == "pop" ||
                               e.op == "beat_legato");
                if (toggle) {
                    if (!explicitEnabled)
                        return fail("missing_parameter", e.op + " requires enabled (or checked)");
                    tp.tech.enabled = en;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "pick_scrape") {
                    if (!explicitEnabled && !tp.tech.hasMode)
                        return fail("missing_parameter", "pick_scrape requires enabled or mode down/up");
                    if (!en) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    if (!tp.tech.hasMode || (tp.tech.mode != "down" && tp.tech.mode != "up"))
                        return fail("invalid_parameter", "pick_scrape mode must be down or up");
                    tp.tech.enabled = true;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "rasgueado") {
                    if (!explicitEnabled && !tp.tech.hasInt && !tp.tech.hasMode)
                        return fail("missing_parameter", "rasgueado requires value 1..19 or enabled=false");
                    int st = 0;
                    if (tp.tech.hasInt) st = tp.tech.intVal;
                    else if (tp.tech.hasMode) { if (!parseExactInt(tp.tech.mode, st)) st = -1; }
                    if (!en) st = 0;
                    if (st < 0 || st > 19)
                        return fail("invalid_parameter", "rasgueado value must be 0..19");
                    tp.tech.intVal = st; tp.tech.hasInt = true; tp.tech.enabled = st != 0;
                    plans.push_back(tp);
                    continue;
                }
                // ---- Track B planning ----
                if (e.op == "harmonic") {
                    static const std::map<std::string, int> harmMap = {
                        {"natural",0},{"artificial",1},{"pinch",2},{"tap",3},{"semi",4},{"feedback",5}};
                    std::string md = tp.tech.mode;
                    if (!en || md == "none") {
                        tp.tech.enabled = false;
                        plans.push_back(tp);
                        continue;
                    }
                    auto it = harmMap.find(md);
                    if (!tp.tech.hasMode || it == harmMap.end())
                        return fail("invalid_parameter", "harmonic mode must be natural/artificial/pinch/tap/semi/feedback/none");
                    int hty = it->second;
                    float hf = tp.tech.hasHarmonicFret ? tp.tech.harmonicFret
                                                       : (hty == 0 ? (float)tp.origFret : 12.0f);
                    if (hf <= 0.0f) hf = 12.0f;
                    if (!wrHarmonicValidFret(w, hf))
                        return fail("invalid_harmonic_fret", "fret is not a valid GP8 harmonic fret (try 2.4/2.7/3.2/4/5/7/9/12/16/19/24)");
                    tp.tech.intVal = hty;
                    tp.tech.harmonicFret = hf;
                    tp.tech.hasHarmonicFret = true;
                    tp.tech.enabled = true;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "tremolo_picking") {
                    static const std::map<std::string, int> tremMap = {
                        {"8th",8},{"16th",16},{"32nd",32},{"64th",64},{"128th",128}};
                    std::string md = tp.tech.mode;
                    if (!en || md == "none") {
                        tp.tech.enabled = false;
                        tp.tech.intVal = 16;
                        plans.push_back(tp);
                        continue;
                    }
                    auto it = tremMap.find(md);
                    if (!tp.tech.hasMode || it == tremMap.end())
                        return fail("invalid_parameter", "tremolo_picking mode must be 8th/16th/32nd/64th/128th/none");
                    tp.tech.enabled = true;
                    tp.tech.intVal = it->second;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "trill") {
                    if (!en) {
                        tp.tech.enabled = false;
                        plans.push_back(tp);
                        continue;
                    }
                    if (!tp.tech.hasTrillFret || tp.tech.trillFret < 0 || tp.tech.trillFret > 48)
                        return fail("invalid_parameter", "trill requires fret (0..48)");
                    int spd = tp.tech.hasTrillSpeed ? tp.tech.trillSpeed : 16;
                    if (spd < 1 || spd > 128)
                        return fail("invalid_parameter", "trill speed must be 1..128");
                    tp.tech.enabled = true;
                    tp.tech.trillSpeed = spd;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "whammy") {
                    std::string md = tp.tech.mode;
                    if (!en || md == "none") {
                        tp.tech.enabled = false;
                        plans.push_back(tp);
                        continue;
                    }
                    if (!tp.tech.points.empty()) {
                        if (tp.tech.points.size() < 2 || tp.tech.points.size() > 3)
                            return fail("invalid_whammy_points", "whammy points requires 2 or 3 anchors");
                        for (size_t k = 0; k < tp.tech.points.size(); ++k) {
                            if (tp.tech.points[k].first < 0 || tp.tech.points[k].first > 100 ||
                                tp.tech.points[k].second < -12.0 || tp.tech.points[k].second > 12.0)
                                return fail("invalid_whammy_points", "point must satisfy pos_pct 0..100 and semitones -12..12");
                        }
                        if (tp.tech.points.size() == 2) {
                            tp.tech.bendVals[0] = (float)tp.tech.points[0].second;
                            tp.tech.bendVals[1] = (float)tp.tech.points[1].second;
                            tp.tech.bendVals[2] = (float)tp.tech.points[1].second;
                            tp.tech.bendVals[3] = (float)tp.tech.points[0].first;
                            tp.tech.bendVals[4] = (float)tp.tech.points[1].first;
                            tp.tech.bendVals[5] = (float)tp.tech.points[1].first;
                            tp.tech.bendVals[6] = (float)tp.tech.points[1].first;
                        } else {
                            tp.tech.bendVals[0] = (float)tp.tech.points[0].second;
                            tp.tech.bendVals[1] = (float)tp.tech.points[1].second;
                            tp.tech.bendVals[2] = (float)tp.tech.points[2].second;
                            tp.tech.bendVals[3] = (float)tp.tech.points[0].first;
                            tp.tech.bendVals[4] = (float)tp.tech.points[1].first;
                            tp.tech.bendVals[5] = (float)tp.tech.points[1].first;
                            tp.tech.bendVals[6] = (float)tp.tech.points[2].first;
                        }
                    } else {
                        float s = (float)(tp.tech.hasSemitones ? tp.tech.semitones : -2.0);
                        if (s < -12.0f || s > 12.0f)
                            return fail("invalid_semitones", "whammy semitones must be -12..12");
                        if (md == "dive") {
                            float v[7] = {0, s, s, 0, 100, 100, 100}; memcpy(tp.tech.bendVals, v, sizeof(v));
                        } else if (md == "dip") {
                            float v[7] = {0, s, 0, 0, 50, 50, 100}; memcpy(tp.tech.bendVals, v, sizeof(v));
                        } else if (md == "hold") {
                            float v[7] = {s, s, s, 0, 50, 50, 100}; memcpy(tp.tech.bendVals, v, sizeof(v));
                        } else if (md == "pre_dive") {
                            float v[7] = {s, s, s, 0, 0, 0, 100}; memcpy(tp.tech.bendVals, v, sizeof(v));
                        } else if (md == "pre_dive_n_dive") {
                            float v[7] = {s * 0.5f, s, s, 0, 50, 50, 100}; memcpy(tp.tech.bendVals, v, sizeof(v));
                        } else {
                            return fail("invalid_parameter", "whammy mode must be dive/dip/hold/pre_dive/pre_dive_n_dive/none or points");
                        }
                    }
                    tp.tech.enabled = true;
                    plans.push_back(tp);
                    continue;
                }
                if (e.op == "dead_slapped") {
                    if (!explicitEnabled)
                        return fail("missing_parameter", "dead_slapped requires enabled (or checked)");
                    if (!b->notes.empty() && !tp.tech.confirmClearNotes)
                        return fail("dead_slapped_requires_confirm",
                                    "setBeatDeadSlapped clears all notes on the target beat; pass confirm_clear_notes=true to proceed");
                    tp.tech.enabled = en;
                    plans.push_back(tp);
                    continue;
                }
                if (isPatternOpToken(e.op)) {
                    int bc = 1;
                    if (e.op == "pick_stroke_default_pattern") {
                        static const std::map<std::string, int> pspMap = {
                            {"alternate",0},{"economy",1},{"legato",2}};
                        auto it = pspMap.find(tp.tech.mode);
                        if (!tp.tech.hasMode || it == pspMap.end())
                            return fail("invalid_parameter", "pick_stroke_default_pattern mode must be alternate/economy/legato");
                        tp.tech.intVal = it->second;
                        bc = tp.tech.hasPatternBeatCount ? tp.tech.patternBeatCount : 1;
                    } else {
                        if (tp.tech.patternVals.empty())
                            return fail("missing_parameter", e.op + " requires non-empty pattern array");
                        bc = tp.tech.hasPatternBeatCount ? tp.tech.patternBeatCount : (int)tp.tech.patternVals.size();
                    }
                    if (bc < 1)
                        return fail("invalid_parameter", "beat_count must be >= 1");
                    for (int g = 0; g < bc; ++g) {
                        const BeatSample *gb = findBeatSample(*cur, e.track, e.staff, e.bar, e.voice, e.beat + g);
                        if (!gb || gb->placeholder)
                            return fail("beat_not_found", "pattern range beat missing or placeholder at beat " + std::to_string(e.beat + g));
                    }
                    tp.tech.patternBeatCount = bc;
                    tp.tech.enabled = explicitEnabled ? en : true;
                    plans.push_back(tp);
                    continue;
                }
                // mode-driven effects
                static const std::map<std::string, int> ornMap = {{"turn",1},{"inverted_turn",2},{"lower_mordent",3},{"upper_mordent",4}};
                static const std::map<std::string, int> vibMap = {{"slight",1},{"wide",2}};
                static const std::map<std::string, int> dirMap = {{"up",1},{"down",2}};
                static const std::map<std::string, int> golpeMap = {{"thumb",1},{"finger",2}};
                static const std::map<std::string, int> fadMap = {{"fade_in",1},{"fade_out",2},{"volume_swell",3}};
                static const std::map<std::string, int> wahMap = {{"closed",1},{"opened",2}};
                std::string md = tp.tech.mode;
                bool clearMode = (!en) || md == "none";
                if (e.op == "ornament") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = ornMap.find(md);
                    if (!tp.tech.hasMode || it == ornMap.end())
                        return fail("invalid_parameter", "ornament mode must be turn/inverted_turn/lower_mordent/upper_mordent");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                } else if (e.op == "vibrato" || e.op == "wide_vibrato") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = vibMap.find(md);
                    if (!tp.tech.hasMode || it == vibMap.end())
                        return fail("invalid_parameter", e.op + " mode must be slight or wide");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                } else if (e.op == "pick_stroke" || e.op == "arpeggio" || e.op == "brush") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = dirMap.find(md);
                    if (!tp.tech.hasMode || it == dirMap.end())
                        return fail("invalid_parameter", e.op + " mode must be up or down");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                    if (e.op == "arpeggio" || e.op == "brush") {
                        if (tp.tech.hasSpeed && (tp.tech.speed < 0 || tp.tech.speed > 255))
                            return fail("invalid_parameter", "speed must be 0..255");
                        if (tp.tech.hasDelay && (tp.tech.delay < 0 || tp.tech.delay > 10))
                            return fail("invalid_parameter", "delay must be 0..10");
                        if (e.op == "brush" && !tp.tech.hasSpeed) tp.tech.speed = 51;
                        if (e.op == "brush" && !tp.tech.hasDelay) tp.tech.delay = 0.07;
                    }
                } else if (e.op == "golpe") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = golpeMap.find(md);
                    if (!tp.tech.hasMode || it == golpeMap.end())
                        return fail("invalid_parameter", "golpe mode must be thumb or finger");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                } else if (e.op == "fadding") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = fadMap.find(md);
                    if (!tp.tech.hasMode || it == fadMap.end())
                        return fail("invalid_parameter", "fadding mode must be fade_in/fade_out/volume_swell");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                } else if (e.op == "wah") {
                    if (clearMode) { tp.tech.enabled = false; plans.push_back(tp); continue; }
                    auto it = wahMap.find(md);
                    if (!tp.tech.hasMode || it == wahMap.end())
                        return fail("invalid_parameter", "wah mode must be closed or opened");
                    tp.tech.intVal = it->second; tp.tech.hasInt = true;
                } else {
                    return fail("unsupported_op", "unknown effect op");
                }
                tp.tech.enabled = true;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "tie" && e.tech.scope == "beat") {
                if (!e.tech.hasTied && !e.tech.hasEnabled && !e.tech.hasChecked)
                    return fail("missing_parameter", "tie requires tied/enabled/checked");
                tp.kind = 15;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "setdynamic") {
                if (tp.tech.dynamicVal < 5 || tp.tech.dynamicVal > 12)
                    return fail("missing_parameter", "set_dynamic requires dynamic (ppp..fff) or value 5..12");
                for (size_t q = 0; q < plans.size(); ++q) {
                    const EditPlan &sp = plans[q];
                    if (sp.kind == 21 && sp.track == tp.track && sp.staff == tp.staff && sp.bar == tp.bar &&
                        sp.voice == tp.voice && sp.beat == tp.beat && sp.tech.dynamicVal != tp.tech.dynamicVal)
                        return fail("dynamic_conflict", "same Beat has two set_dynamic edits with different values");
                }
                tp.kind = 21;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "setfreetext") {
                if (!tp.tech.hasText)
                    return fail("missing_parameter", "set_free_text requires text (use empty string to clear)");
                if (!tp.tech.text.empty() && b->placeholder)
                    return fail("freetext_target_placeholder",
                                "SetBeatFreeText skips placeholder Beats and writes to the first non-placeholder at the same drawingOffset; pick a non-placeholder target");
                tp.kind = 22;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "setgrace") {
                bool explicitEnabled = tp.tech.hasEnabled || tp.tech.hasChecked;
                bool en = tp.tech.hasEnabled ? tp.tech.enabledVal : (tp.tech.hasChecked ? tp.tech.checkedVal : true);
                if (!tp.tech.hasMode && !explicitEnabled)
                    return fail("missing_parameter", "grace_notes requires mode on_beat/before_beat/none or enabled=false");
                if (tp.tech.hasMode && (tp.tech.mode == "none" || !en)) {
                    // A4 research: setBeatGraceNotes(false) forces the Beat to 32nd and
                    // propagates; only safe on an existing non-rest grace Beat.
                    if (!(b->isGracedOk && b->isGraced))
                        return fail("grace_not_graced",
                                    "clear is only allowed on an existing isGraced Beat (false forces 32nd rhythm); use remove_beat to delete a grace Beat");
                    if (b->rest)
                        return fail("grace_target_empty", "setBeatGraceNotes skips rest Beats");
                    tp.tech.enabled = false;
                    tp.kind = 23;
                    plans.push_back(tp);
                    continue;
                }
                if (!tp.tech.hasMode || (tp.tech.mode != "on_beat" && tp.tech.mode != "before_beat" &&
                                         tp.tech.mode != "onbeat" && tp.tech.mode != "beforebeat"))
                    return fail("invalid_parameter", "grace_notes mode must be on_beat/before_beat/none");
                // setBeatGraceNotes does NOT create a Beat; it is skipped on rest Beats.
                if (b->rest || b->placeholder)
                    return fail("grace_target_empty",
                                "setBeatGraceNotes only changes an existing non-rest Beat; create a Beat + note first (structure create_beat then content note/dynamic/grace)");
                tp.tech.enabled = true;
                tp.kind = 23;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "settuplet") {
                // Re-validate against *cur (which now includes any Step 1 auto_add_rest).
                TupletCheckOut tc;
                std::string ec, ed, ej;
                if (!checkOneTuplet(*cur, e, false, tc, ec, ed, ej)) {
                    if (g_tx.structureUndoSteps > 0)
                        return fail("tuplet_compensation_step_failed", "post-compensation re-check failed: " + ec + " " + ed);
                    return fail(ec.c_str(), ed);
                }
                tp.tech.tupletNum = tc.num;
                tp.tech.tupletDen = tc.den;
                tp.tech.tupletLevel = 0;
                tp.tech.tupletBaseRhythmValue = tc.baseRhythmValue;
                tp.tech.tupletExpectedNum = tc.sExpected.n;
                tp.tech.tupletExpectedDen = tc.sExpected.d;
                tp.kind = 24;
                plans.push_back(tp);
                continue;
            }
            if (e.note < 0 || (size_t)e.note >= b->notes.size())
                return fail("note_not_found", "note index out of range within beat");
            const NoteSample &n = b->notes[(size_t)e.note];
            tp.origString = (int)n.stringNo;
            tp.origFret = n.fret;
            tp.origMidi = n.midi;
            // helper: find nearest same-string note before/after this beat (same track/staff/voice)
            auto findSameStringNeighbor = [&](bool next) -> const NoteSample * {
                // GP8's HOPO/slide destination lookup is reliable for the adjacent beat
                // in the same bar/voice (dynamic tests: beat 11->12 works; non-adjacent
                // beat 6->8 produces hasIncompleteHopo/slideValid=false). Fail closed on
                // anything else rather than writing an incomplete technique.
                int wantBeat = next ? (e.beat + 1) : (e.beat - 1);
                if (wantBeat < 0)
                    return nullptr;
                for (size_t k = 0; k < cur->beats.size(); ++k) {
                    const BeatSample &cb = cur->beats[k];
                    if ((int)cb.track != e.track || (int)cb.staff != e.staff || (int)cb.voice != e.voice ||
                        (int)cb.bar != e.bar || (int)cb.beat != wantBeat)
                        continue;
                    for (size_t z = 0; z < cb.notes.size(); ++z) {
                        if (cb.notes[z].stringNo == n.stringNo && cb.notes[z].fret != n.fret)
                            return &cb.notes[z];
                    }
                }
                return nullptr;
            };
            if (e.op == "bend") {
                tp.kind = 10;
                if (!tp.tech.enabled) {
                    tp.tech.expectBendType = -1;
                    plans.push_back(tp);
                    continue;
                }
                if (!tp.tech.points.empty()) {
                    if (tp.tech.points.size() > 3)
                        return fail("unsupported_bend_points", "at most 3 bend points are representable");
                    if (tp.tech.points.size() < 2)
                        return fail("invalid_bend_points", "points requires 2 or 3 anchors");
                    for (size_t k = 0; k < tp.tech.points.size(); ++k) {
                        double pos = tp.tech.points[k].first, semi = tp.tech.points[k].second;
                        if (pos < 0 || pos > 100 || semi < 0 || semi > 3.0)
                            return fail("invalid_bend_points", "point must satisfy pos_pct 0..100 and semitones 0..3");
                    }
                    if (tp.tech.points.front().first != 0 || tp.tech.points.back().first != 100)
                        return fail("invalid_bend_points", "first point pos_pct must be 0 and last must be 100");
                    if (tp.tech.points.size() == 2) {
                        tp.tech.bendVals[0] = (float)tp.tech.points[0].second;
                        tp.tech.bendVals[1] = (float)tp.tech.points[1].second;
                        tp.tech.bendVals[2] = (float)tp.tech.points[1].second;
                        tp.tech.bendVals[3] = 0; tp.tech.bendVals[4] = 100;
                        tp.tech.bendVals[5] = 100; tp.tech.bendVals[6] = 100;
                    } else {
                        double midPos = tp.tech.points[1].first;
                        if (tp.tech.points[1].first > tp.tech.points[2].first)
                            return fail("invalid_bend_points", "points must be sorted by pos_pct");
                        tp.tech.bendVals[0] = (float)tp.tech.points[0].second;
                        tp.tech.bendVals[1] = (float)tp.tech.points[1].second;
                        tp.tech.bendVals[2] = (float)tp.tech.points[2].second;
                        tp.tech.bendVals[3] = 0; tp.tech.bendVals[4] = (float)midPos;
                        tp.tech.bendVals[5] = (float)midPos; tp.tech.bendVals[6] = 100;
                    }
                    tp.tech.expectBendType = -1;
                } else {
                    double S = tp.tech.hasSemitones ? tp.tech.semitones : 1.0;
                    if (S < 0.25 || S > 3.0)
                        return fail("invalid_semitones", "semitones must be in 0.25..3.0");
                    std::string mode = tp.tech.hasMode ? tp.tech.mode : std::string("bend");
                    float s = (float)S;
                    if (mode == "bend") { tp.tech.bendVals[0]=0; tp.tech.bendVals[1]=s; tp.tech.bendVals[2]=s; tp.tech.expectBendType=1; }
                    else if (mode == "bend_release") { tp.tech.bendVals[0]=0; tp.tech.bendVals[1]=s; tp.tech.bendVals[2]=0; tp.tech.expectBendType=5; }
                    else if (mode == "pre_bend") { tp.tech.bendVals[0]=s; tp.tech.bendVals[1]=s; tp.tech.bendVals[2]=s; tp.tech.expectBendType=2; }
                    else if (mode == "pre_bend_release") { tp.tech.bendVals[0]=s; tp.tech.bendVals[1]=0; tp.tech.bendVals[2]=0; tp.tech.expectBendType=7; }
                    else if (mode == "pre_bend_bend") { tp.tech.bendVals[0]=s; tp.tech.bendVals[1]=2*s; tp.tech.bendVals[2]=2*s; tp.tech.expectBendType=6; }
                    else if (mode == "hold" || mode == "release")
                        return fail("unsupported_bend_preset", "hold/release bends on tieDestination notes are not supported in this batch (GP8 skips a leading tieDestination note; unverified range behavior)");
                    else return fail("unsupported_bend_preset", "unsupported bend mode/preset: " + mode);
                    tp.tech.bendVals[3]=0; tp.tech.bendVals[4]=50; tp.tech.bendVals[5]=50; tp.tech.bendVals[6]=100;
                }
                plans.push_back(tp);
                continue;
            }
            if (e.op == "slide") {
                tp.kind = 11;
                bool clear = !tp.tech.enabled;
                if (clear) {
                    tp.tech.slideFlags.clear();
                    plans.push_back(tp);
                    continue;
                }
                if (tp.tech.types.empty())
                    return fail("missing_parameter", "slide requires types or enabled=false");
                if (tp.tech.types.size() > 1)
                    return fail("multiple_slide_types_unsupported", "this batch supports exactly one slide type per request (multi-flag combinations unverified)");
                static const std::map<std::string, int> flagMap = {
                    {"shift_slide", 1}, {"legato_slide", 2},
                    {"slide_out_downwards", 4}, {"slide_out_upwards", 8},
                    {"slide_in_from_below", 16}, {"slide_in_from_above", 32}};
                for (size_t k = 0; k < tp.tech.types.size(); ++k) {
                    auto it = flagMap.find(tp.tech.types[k]);
                    if (it == flagMap.end())
                        return fail("invalid_slide_type", "unknown slide type: " + tp.tech.types[k]);
                    int fl = it->second;
                    if (fl == 1 || fl == 2) {
                        if (!findSameStringNeighbor(true))
                            return fail("slide_requires_next_note", "shift/legato slide origin requires a later note on the same string with a different fret");
                    }
                    // slide_out_downwards (4), slide_out_upwards (8), slide_in_from_below (16),
                    // and slide_in_from_above (32) are standalone ornaments requiring no adjacent note.
                    tp.tech.slideFlags.push_back(fl);
                }
                plans.push_back(tp);
                continue;
            }
            if (e.op == "hopo") {
                tp.kind = 12;
                if (tp.tech.enabled && !findSameStringNeighbor(true))
                    return fail("hopo_requires_next_note", "HOPO origin requires a later note on the same string with a different fret");
                plans.push_back(tp);
                continue;
            }
            if (e.op == "palm") {
                if (!tp.tech.hasEnabled && !tp.tech.hasChecked)
                    return fail("missing_parameter", "palm_mute requires enabled (or checked)");
                tp.kind = 13;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "dead") {
                if (!tp.tech.hasEnabled && !tp.tech.hasChecked)
                    return fail("missing_parameter", "dead_note requires enabled (or checked)");
                if (!tp.tech.hasString) tp.tech.stringNo = (int)n.stringNo;
                if (!tp.tech.hasFret) tp.tech.fret = n.fret;
                tp.kind = 14;
                plans.push_back(tp);
                continue;
            }
            if (e.op == "tie") {
                if (!tp.tech.hasTied && !tp.tech.hasEnabled && !tp.tech.hasChecked)
                    return fail("missing_parameter", "tie requires tied (or enabled/checked)");
                int dTrack = e.track, dStaff = e.staff, dBar = e.bar, dVoice = e.voice, dBeat = -1;
                if (tp.tech.hasTo) {
                    if (tp.tech.toTrack >= 0) dTrack = tp.tech.toTrack;
                    if (tp.tech.toStaff >= 0) dStaff = tp.tech.toStaff;
                    if (tp.tech.toBar >= 0) dBar = tp.tech.toBar;
                    if (tp.tech.toVoice >= 0) dVoice = tp.tech.toVoice;
                    dBeat = tp.tech.toBeat;
                    if (dBeat < 0)
                        return fail("tie_invalid_destination", "tie to destination requires to.beat");
                } else {
                    // Default destination: next beat in the same bar if it exists, otherwise the
                    // first beat of the next bar. Never jump over an existing next beat.
                    const BeatSample *next = nullptr;
                    for (size_t z = 0; z < cur->beats.size(); ++z) {
                        const BeatSample &bb = cur->beats[z];
                        if ((int)bb.track == e.track && (int)bb.staff == e.staff &&
                            (int)bb.voice == e.voice && (int)bb.bar == e.bar && (int)bb.beat == e.beat + 1) {
                            if (bb.isGracedOk && bb.isGraced) continue; // never target a grace Beat by default
                            next = &bb; break;
                        }
                    }
                    if (!next) {
                        int firstBeat = -1;
                        for (size_t z = 0; z < cur->beats.size(); ++z) {
                            const BeatSample &bb = cur->beats[z];
                            if ((int)bb.track == e.track && (int)bb.staff == e.staff &&
                                (int)bb.voice == e.voice && (int)bb.bar == e.bar + 1) {
                                if (bb.isGracedOk && bb.isGraced) continue; // never target a grace Beat by default
                                if (firstBeat < 0 || (int)bb.beat < firstBeat) firstBeat = (int)bb.beat;
                            }
                        }
                        if (firstBeat >= 0) {
                            dBar = e.bar + 1; dBeat = firstBeat;
                        }
                    } else {
                        dBeat = (int)next->beat;
                    }
                    if (dBeat < 0)
                        return fail("tie_destination_not_found",
                                    "no next beat (same bar or next bar) for tie; pass to.{bar,beat,note}");
                }
                const BeatSample *db = findBeatSample(*cur, dTrack, dStaff, dBar, dVoice, dBeat);
                if (!db)
                    return fail("tie_destination_not_found", "tie destination beat not found");
                if (dTrack != e.track || dStaff != e.staff || dVoice != e.voice)
                    return fail("tie_invalid_destination", "tie destination must stay in the same track/staff/voice (cross-staff/voice ties unsupported)");
                if (!(dBar > e.bar || (dBar == e.bar && dBeat > e.beat)))
                    return fail("tie_invalid_direction", "tie destination must be after the source (bar/beat order)");
                if (dTrack == e.track && dStaff == e.staff && dBar == e.bar && dVoice == e.voice && dBeat == e.beat)
                    return fail("tie_invalid_destination", "tie destination must be a different beat");
                int dNote = tp.tech.toNote;
                if (dNote >= 0) {
                    if ((size_t)dNote >= db->notes.size())
                        return fail("tie_destination_not_found", "tie destination note index out of range");
                } else {
                    for (size_t z = 0; z < db->notes.size(); ++z) {
                        if (db->notes[z].midi == n.midi && db->notes[z].stringNo == n.stringNo &&
                            db->notes[z].fret == n.fret) { dNote = (int)z; break; }
                    }
                    if (dNote < 0)
                        return fail("tie_destination_no_matching_note",
                                    "destination beat has no note with the same midi/string/fret");
                }
                const NoteSample &dn = db->notes[(size_t)dNote];
                // task-63: relocate the destination note index across earlier replace /
                // delete / add edits on the same destination beat. GP8 replace removes
                // the old note and appends the fresh note at the end of the beat vector.
                int finNote = dNote;
                int finMidi = dn.midi, finString = (int)dn.stringNo, finFret = dn.fret;
                int finCount = (int)db->notes.size();
                bool finReplaced = false;
                for (size_t q = 0; q < plans.size(); ++q) {
                    const EditPlan &pr = plans[q];
                    if (pr.track != dTrack || pr.staff != dStaff || pr.bar != dBar ||
                        pr.voice != dVoice || pr.beat != dBeat)
                        continue;
                    if (pr.kind == 1) { // delete
                        if (pr.note == finNote)
                            return fail("tie_destination_deleted", "tie destination note is deleted by an earlier edit");
                        if (pr.note >= 0 && pr.note < finNote) finNote--;
                        finCount--;
                    } else if (pr.kind == 2) { // append
                        finNote = (pr.note < 0) ? (finCount - 1) : finNote;
                    } else if (pr.kind == 3 || pr.kind == 6) { // del + append new note
                        if (pr.note == finNote) {
                            finString = pr.newString; finFret = pr.newFret;
                            finMidi = (pr.newString == (int)n.stringNo && pr.newFret == n.fret) ? n.midi : -1;
                            finReplaced = true;
                            finNote = finCount - 1; // fresh note appended at end
                        } else if (pr.note >= 0 && pr.note < finNote) {
                            finNote--;
                        }
                    } else if (pr.kind == 7 || pr.kind == 8) {
                        finCount++;
                    }
                }
                if (finString != (int)n.stringNo || finFret != n.fret || finMidi < 0)
                    return fail("tie_destination_after_replace_mismatch",
                                "earlier replace on destination changes its string/fret/pitch; tie target must remain the same pitch/string/fret as the source");
                if (tp.tech.toMidi >= 0 && tp.tech.toMidi != finMidi)
                    return fail("tie_destination_pitch_mismatch", "tie.to.midi does not match the resolved destination note");
                if (tp.tech.toString >= 0 && tp.tech.toString != finString)
                    return fail("tie_destination_position_mismatch", "tie.to.string does not match the resolved destination note");
                if (tp.tech.toFret >= 0 && tp.tech.toFret != finFret)
                    return fail("tie_destination_position_mismatch", "tie.to.fret does not match the resolved destination note");
                if (finMidi != n.midi)
                    return fail("tie_destination_pitch_mismatch",
                                "tie destination pitch differs; refusing GP8 pitch rewrite/clone");
                if (finString != (int)n.stringNo || finFret != n.fret)
                    return fail("tie_destination_position_mismatch",
                                "tie destination string/fret differs; refusing GP8 rewrite/clone");
                tp.tech.hasTo = true;
                tp.tech.toTrack = dTrack; tp.tech.toStaff = dStaff; tp.tech.toBar = dBar;
                tp.tech.toVoice = dVoice; tp.tech.toBeat = dBeat; tp.tech.toNote = finNote;
                tp.tech.toMidi = finMidi; tp.tech.toString = finString; tp.tech.toFret = finFret;
                tp.kind = 15;
                // task-63 A1 legal path: GP8 SetNoteTied has no explicit source/dest
                // parameters; it ties the cursor-selected destination B to the previous
                // same-locator note. Only adjacent beats with the same locator are safe
                // (gap/crossing would clone intermediate notes or rewrite B).
                int srcBB = -1, srcBeatNo = -1, dstBB = -1, dstBeatNo = -1;
                for (size_t z = 0; z < cur->beats.size(); ++z) {
                    const BeatSample &bb = cur->beats[z];
                    if ((int)bb.track == e.track && (int)bb.staff == e.staff && (int)bb.voice == e.voice &&
                        (int)bb.bar == e.bar && (int)bb.beat == e.beat) { srcBB = (int)bb.bar; srcBeatNo = (int)bb.beat; break; }
                }
                for (size_t z = 0; z < cur->beats.size(); ++z) {
                    const BeatSample &bb = cur->beats[z];
                    if ((int)bb.track == dTrack && (int)bb.staff == dStaff && (int)bb.voice == dVoice &&
                        (int)bb.bar == dBar && (int)bb.beat == dBeat) { dstBB = (int)bb.bar; dstBeatNo = (int)bb.beat; break; }
                }
                int nextBar = -1, nextBeat = -1;
                for (size_t z = 0; z < cur->beats.size(); ++z) {
                    const BeatSample &bb = cur->beats[z];
                    if ((int)bb.track != e.track || (int)bb.staff != e.staff || (int)bb.voice != e.voice) continue;
                    if ((int)bb.bar < srcBB || ((int)bb.bar == srcBB && (int)bb.beat <= srcBeatNo)) continue;
                    if (nextBar < 0 || (int)bb.bar < nextBar || ((int)bb.bar == nextBar && (int)bb.beat < nextBeat)) {
                        nextBar = (int)bb.bar; nextBeat = (int)bb.beat;
                    }
                }
                if (nextBar != dstBB || nextBeat != dstBeatNo)
                    return fail("tie_requires_adjacent_beats",
                                "GP8 setNoteTied finds the previous same-locator note and clones intermediate beats; tie source and destination must be adjacent beats in the same voice");
                bool srcOrigin = finReplaced ? false : n.tieOrigin;
                bool dstDest = finReplaced ? false : dn.tieDestination;
                bool already = false;
                if (tp.tech.tied) {
                    if (srcOrigin && dstDest) already = true;
                    else if (srcOrigin) return fail("tie_source_conflict", "source note already has an outgoing tieOrigin");
                    else if (dstDest) return fail("tie_destination_conflict", "destination note already has an incoming tieDestination");
                } else {
                    if (!(srcOrigin && dstDest))
                        return fail("tie_no_existing_edge", "tied=false requires an existing A->B edge (source tieOrigin + destination tieDestination)");
                }
                if (already)
                    tp.noop = true;
                plans.push_back(tp);
                continue;
            }
            return fail("unsupported_op", "unknown technique op");
        }
        // P1-1: legacy note ops are only allowed on stringed (pitched) tracks.
        // Drums must use add_drum; piano/vocal must use add_midi. Legacy `string`
        // must be < stringCount (not merely 0..32).
        if (e.track < 0 || (size_t)e.track >= cur->tracks.size())
            return fail("track_index_out_of_range", "track not found");
        const TrackMeta &ltm = cur->tracks[(size_t)e.track];
        bool lKit = false, lPitched = false;
        if (!ltm.instrumentTypeOk ||
            !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPERCUSSIONKIT,
                          (const void *)(uintptr_t)ltm.instrumentType, lKit) ||
            !safeCallBool(w.gpcoreBase + RVA_INSTRUMENTSET_ISPITCHED,
                          (const void *)(uintptr_t)ltm.instrumentType, lPitched))
            return fail("instrument_set_unavailable", "track instrument type unavailable");
        if (lKit)
            return fail("drum_requires_add_drum",
                        "legacy note ops are not allowed on drum tracks; use add_drum");
        if (!lPitched)
            return fail("not_a_pitched_track", "legacy note ops require a pitched track");
        if (e.staff < 1 || (size_t)e.staff > ltm.staffTunings.size())
            return fail("staff_out_of_range", "staff not found");
        const StaffTuningMeta &lst = ltm.staffTunings[(size_t)e.staff - 1];
        if (!ltm.tuningSupported || !lst.ok || lst.stringCount == 0 || lst.midiNumbers.empty())
            return fail("staff_tuning_empty", "target staff has no usable tuning/stringCount");
        int resolvedString = e.stringNo;
        if (e.stringMode == 1) {
            if (!ltm.stringed)
                return fail("string_number_not_supported",
                            "stringNumber requires a stringed track; use the legacy 0-based 'string' field on piano/vocal");
            if (e.stringNo < 1 || (uint32_t)e.stringNo > lst.stringCount)
                return fail("string_number_out_of_range", "stringNumber must be 1..stringCount");
            resolvedString = (int)lst.stringCount - e.stringNo;
        } else {
            if (resolvedString < 0 || (uint32_t)resolvedString >= lst.stringCount)
                return fail("string_index_out_of_range",
                            "resolved stringIndex must be < stringCount for the target staff");
        }
        if (e.op == "add") {
            if (b->placeholder)
                return fail("placeholder_beat_unsupported", "cannot add a note to a loading placeholder beat");
            bool beatCleared = plannedBeatCleared(e.track, e.staff, e.bar, e.voice, e.beat);
            bool strDeleted = plannedStringDeleted(e.track, e.staff, e.bar, e.voice, e.beat, resolvedString);
            if (!beatCleared && !strDeleted) {
                for (size_t k = 0; k < b->notes.size(); ++k) {
                    if (b->notes[k].stringNo == (uint32_t)resolvedString)
                        return fail("string_already_has_note", "beat already has a note on that string");
                }
            }
            if (plannedStringConflict(e.track, e.staff, e.bar, e.voice, e.beat, resolvedString))
                return fail("string_conflict", "another string-writing op in this request reserves the same string on this beat");
            p.kind = 2;
            p.newString = resolvedString;
            p.newFret = e.fret;
            p.addDead = e.addDead;
            if (e.addDead && (size_t)resolvedString < lst.midiNumbers.size())
                p.newMidi = (int)lst.midiNumbers[(size_t)resolvedString] + e.fret;
        } else {
            if (e.note < 0 || (size_t)e.note >= b->notes.size())
                return fail("note_not_found", "note index out of range within beat");
            const NoteSample &n = b->notes[(size_t)e.note];
            p.origString = (int)n.stringNo;
            p.origFret = n.fret;
            p.origMidi = n.midi;
            p.newString = resolvedString;
            p.newFret = e.fret;
            if (e.op == "del") {
                if (n.stringNo != (uint32_t)resolvedString)
                    return fail("string_mismatch", "edit string does not match the note's current string");
                if (n.fret != e.fret)
                    return fail("note_value_mismatch", "delete fret does not match the note's current fret");
                p.kind = 1;
            } else if (e.op == "fret") {
                if (n.stringNo != (uint32_t)resolvedString)
                    return fail("string_mismatch", "edit string does not match the note's current string");
                if (n.fret == e.fret) p.noop = true;
                p.kind = 0;
            } else if (e.op == "replace") {
                p.kind = 6; // force: remove old note + add a fresh note (clears tie flags on the fresh note)
            } else { // set_note: string is the NEW string; may differ from current
                if (n.stringNo == (uint32_t)resolvedString) {
                    if (n.fret == e.fret) p.noop = true;
                    p.kind = 0;
                } else {
                    p.kind = 3; // remove old note, add new note on the target string (same macro)
                }
            }
            if ((p.kind == 3 || p.kind == 6) && p.newString != p.origString) {
                for (size_t k = 0; k < b->notes.size(); ++k) {
                    if ((int)k == e.note)
                        continue;
                    if (b->notes[k].stringNo == (uint32_t)p.newString)
                        return fail("string_conflict", "target beat already has another note on the new string");
                }
                if (plannedStringConflict(e.track, e.staff, e.bar, e.voice, e.beat, p.newString))
                    return fail("string_conflict", "another string-writing op in this request reserves the same string on this beat");
            }
        }
        plans.push_back(p);
    }

    // P1-2: every content op that can add/remove notes can make a Beat momentarily rest
    // and cause SetStringedNote/createNonPitchedNote to overwrite its dynamic with
    // cursor.nextInsertDynamic (also on redo). Append one internal undoable
    // Score::setBeatDynamic per touched Beat (using the pre-write snapshot dynamic) at
    // the end of the macro, so apply/undo/redo all preserve PP/F/... for every kind
    // (add, delete, set_note, replace, delete+add in one request, add_drum, add_midi).
    {
        std::vector<std::tuple<int, int, int, int, int>> seen;
        std::vector<EditPlan> guards;
        for (size_t i = 0; i < plans.size(); ++i) {
            const EditPlan &p = plans[i];
            if (!(p.kind == 1 || p.kind == 2 || p.kind == 3 || p.kind == 6 || p.kind == 7 || p.kind == 8 || p.kind == 25 || p.kind == 26 || (p.kind == 20 && p.op == "dead_slapped")))
                continue;
            auto key = std::make_tuple(p.track, p.staff, p.bar, p.voice, p.beat);
            bool dup = false;
            for (size_t k = 0; k < seen.size(); ++k)
                if (seen[k] == key) { dup = true; break; }
            if (dup)
                continue;
            seen.push_back(key);
            const BeatSample *cb = findBeatSample(*cur, p.track, p.staff, p.bar, p.voice, p.beat);
            if (!cb || !cb->dynamicOk)
                continue;
            EditPlan g;
            g.editIndex = -1;
            g.op = "internal_beat_dynamic";
            g.track = p.track; g.staff = p.staff; g.bar = p.bar; g.voice = p.voice; g.beat = p.beat;
            g.kind = 9;
            g.preRest = true;
            g.preRestDynamic = cb->dynamicRaw;
            // task-63: if this request also sets the beat dynamic, the end-of-macro guard
            // must re-assert the NEW dynamic, not the pre-write value.
            for (size_t q = 0; q < plans.size(); ++q) {
                const EditPlan &sp = plans[q];
                if (sp.kind == 21 && sp.track == g.track && sp.staff == g.staff &&
                    sp.bar == g.bar && sp.voice == g.voice && sp.beat == g.beat)
                    g.preRestDynamic = sp.tech.dynamicVal;
            }
            g.newString = -1;
            g.newFret = -1;
            guards.push_back(g);
        }
        for (size_t i = 0; i < guards.size(); ++i)
            plans.push_back(guards[i]);
    }

    // 6) Content phase: one macro for all non-structure edits (beat indexes stable).
    size_t commandCount = 0;
    for (size_t i = 0; i < plans.size(); ++i) {
        if (plans[i].noop)
            continue;
        if (plans[i].kind == 98 || plans[i].kind == 99)
            continue; // test-only SEH triggers do not push commands
        int cmds = (plans[i].kind == 3 || plans[i].kind == 6 || (plans[i].kind == 2 && plans[i].addDead)) ? 2 : 1;
        if (plans[i].kind == 11 && plans[i].tech.enabled && plans[i].tech.slideFlags.size() > 1)
            cmds = (int)plans[i].tech.slideFlags.size();
        if (plans[i].kind == 30) {
            cmds = (plans[i].w1HasStart ? 1 : 0) + (plans[i].w1HasEnd ? 1 : 0);
            if (cmds < 1) cmds = 1;
        } else if (plans[i].kind == 31 || plans[i].kind == 34) {
            cmds = 1;
        } else if (plans[i].kind == 32) {
            cmds = (!plans[i].w1DirectionClear && plans[i].w1DirectionMark < 0)
                       ? (1 + (int)plans[i].w1DirectionMarks.size()) : 1;
        } else if (plans[i].kind == 33) {
            static const int kCmdBits[5] = {1, 2, 4, 8, 16};
            int c = 0;
            for (int z = 0; z < 5; ++z) {
                int bit = kCmdBits[z];
                if ((plans[i].w1CurAccent & bit) != (plans[i].w1AccentTarget & bit)) c++;
            }
            if (plans[i].w1Anti >= 0) c++;
            cmds = c > 0 ? c : 1;
        }
        commandCount += (size_t)cmds;
    }
    std::string writeError;
    bool macroOpen = false;
    g_tx.phase = 2; // content phase (macro may be open)
    g_macroGuard.phase = 0;
    g_macroGuard.gpcoreBase = w.gpcoreBase;
    g_macroGuard.commandStack = (uintptr_t)w.commandStack;
    g_macroGuard.depthBefore = readMacroDepth((uintptr_t)w.commandStack);
    try {
        if (commandCount > 0) {
            g_macroGuard.phase = 1;
            wrBeginMacro(w);
            macroOpen = true;
        }
        for (size_t i = 0; i < plans.size(); ++i) {
            EditPlan &p = plans[i];
            if (p.noop)
                continue;
#ifdef GP8M25_TEST_ONLY
            if (p.kind == 99) {
                // test-only: trigger a hardware exception while our macro is open
                // (valid prior edits are already queued inside the macro)
                Handle8 bad;
                wrIndexCtor(w, bad, 9999, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                if (bad.p)
                    wrSetFret(w, bad, (unsigned)p.newString, p.newFret, -3);
                wrIndexDtor(w, bad);
                continue;
            }
            if (p.kind == 98)
                continue; // handled after endMacroCommand
#endif
            bool barLevelOp = (p.kind == 30 || p.kind == 31 || p.kind == 32 || p.kind == 34 ||
                               p.kind == 35 || p.kind == 36 || p.kind == 37 || p.kind == 38);
            Handle8 idx;
            if (!barLevelOp) {
                wrIndexCtor(w, idx, p.track, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                if (!idx.p) {
                    writeError = "index_ctor_failed";
                    break;
                }
            }
            if (p.kind == 0) {
                wrSetFret(w, idx, (unsigned)p.newString, p.newFret, -3);
                wrIndexDtor(w, idx);
            } else if (p.kind == 1) {
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                RhythmBuf rv;
                wrRhythmCtor(w, rv);
                wrSetStringedNote(w, range, false, p.origString, p.origFret, -3, rv);
                wrRhythmDtor(w, rv);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 2) {
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                RhythmBuf rv;
                wrRhythmCtor(w, rv);
                wrSetStringedNote(w, range, true, p.newString, p.newFret, -3, rv);
                wrRhythmDtor(w, rv);
                wrRangeDtor(w, range);
                if (p.addDead) {
                    if (p.newMidi >= 0)
                        wrIndexSetNote(w, idx, (uint32_t)p.newMidi, (uint32_t)p.newString);
                    Handle8 deadRange;
                    wrRangeCtor(w, deadRange, idx, 0, 0);
                    wrSetDead(w, deadRange, true, p.newString, p.newFret);
                    wrRangeDtor(w, deadRange);
                }
                wrIndexDtor(w, idx);
            } else if (p.kind == 25) { // clear_beat
                wrClearBeat(w, idx);
                wrIndexDtor(w, idx);
            } else if (p.kind == 26) { // delete_drum
                wrRemoveNonPitchedNote(w, idx, (uint32_t)p.origMidi, (uint32_t)p.origString);
                wrIndexDtor(w, idx);
            } else if (p.kind == 3 || p.kind == 6) {
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                RhythmBuf rv;
                wrRhythmCtor(w, rv);
                wrSetStringedNote(w, range, false, p.origString, p.origFret, -3, rv);
                wrSetStringedNote(w, range, true, p.newString, p.newFret, -3, rv);
                wrRhythmDtor(w, rv);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 4) { // setBeatRhythm (NoteValue only; keeps existing dots/tuplet)
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                RhythmBuf rv;
                wrRhythmCtor4(w, rv, p.newRhythmValue, 0, 0, 0);
                wrSetBeatRhythm(w, range, rv);
                wrRhythmDtor(w, rv);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 5) { // setNoteAugmentationDot
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                wrSetNoteAugmentationDot(w, range, p.newDots > 0, (unsigned)p.newDots);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 7 || p.kind == 8) {
                const BeatSample *tb = findBeatSample(*cur, p.track, p.staff, p.bar, p.voice, p.beat);
                if (!tb || !tb->beatPtr) {
                    wrIndexDtor(w, idx);
                    writeError = "beat_not_found";
                    break;
                }
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                RhythmBuf rv;
                wrRhythmFromBeat(w, tb->beatPtr, rv);
                if (p.kind == 7) {
                    uintptr_t trackPtr = (p.track >= 0 && (size_t)p.track < cur->tracks.size())
                                             ? cur->tracks[(size_t)p.track].rawPtr : 0;
                    uintptr_t iset = wrTrackInstrumentSet(w, trackPtr);
                    VecRaw arts;
                    if (!iset || !wrReadArticulations(w, iset, arts) || p.artIndex < 0 ||
                        (size_t)p.artIndex >= wrArtCount(arts)) {
                        writeError = "drum_articulation_not_found";
                    } else {
                        wrCreateNonPitchedNote(w, range, rv, wrArtPtr(arts, p.artIndex));
                    }
                } else {
                    wrSetStringedNote(w, range, true, p.newString, p.newFret, p.accidental, rv);
                }
                wrRhythmDtor(w, rv);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
                if (!writeError.empty())
                    break;
            } else if (p.kind == 9) { // internal: restore the Beat's pre-write dynamic (undoable)
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                wrSetBeatDynamic(w, range, p.preRestDynamic, false);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 30) { // set_repeat (base bar only)
                Handle8 base;
                wrBarIndex(w, *cur, p.bar, base);
                if (!base.p) { writeError = "index_ctor_failed"; break; }
                Handle8 range;
                wrRangeCtor(w, range, base, 0, 0);
                if (p.w1HasStart) wrSetBarRepeatStart(w, range, p.w1Start);
                if (p.w1HasEnd) wrSetBarRepeatEnd(w, range, p.w1End, p.w1Count);
                wrRangeDtor(w, range);
                wrIndexDtor(w, base);
            } else if (p.kind == 31) { // set_alternate_endings (range bar..bar_end)
                Handle8 base, idxEnd, range;
                wrBarIndex(w, *cur, p.bar, base);
                if (!base.p) { writeError = "index_ctor_failed"; break; }
                wrBarIndex(w, *cur, p.w1BarEnd, idxEnd);
                if (!idxEnd.p) { wrIndexDtor(w, base); writeError = "index_ctor_failed"; break; }
                // always explicit multi-selection with two distinct Index8 handles
                // (single-selection range / aliased base==extent both crashed GP8)
                wrRangeCtor2(w, range, base, idxEnd, 1u, 0);
                wrSetBarAlternateEndings(w, range, true, p.w1AltMask, false);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idxEnd);
                wrIndexDtor(w, base);
            } else if (p.kind == 32) { // set_direction
                Handle8 base;
                wrBarIndex(w, *cur, p.bar, base);
                if (!base.p) { writeError = "index_ctor_failed"; break; }
                Handle8 range;
                if (p.w1DirectionClear) {
                    Handle8 idxEnd;
                    wrBarIndex(w, *cur, p.w1BarEnd, idxEnd);
                    if (!idxEnd.p) { wrIndexDtor(w, base); writeError = "index_ctor_failed"; break; }
                    // explicit multi-selection with two distinct Index8 handles
                    wrRangeCtor2(w, range, base, idxEnd, 1u, 0);
                    wrUnsetBarDirections(w, range);
                    wrRangeDtor(w, range);
                    wrIndexDtor(w, idxEnd);
                } else if (p.w1DirectionMark >= 0) {
                    wrRangeCtor(w, range, base, 0, 0);
                    wrSetBarDirection(w, range, true, p.w1DirectionMark);
                    wrRangeDtor(w, range);
                } else {
                    // Complete-set replacement for base bar: clear base bar then set each mark.
                    wrRangeCtor(w, range, base, 0, 0);
                    wrSetBarDirection(w, range, true, 20);
                    for (size_t k = 0; k < p.w1DirectionMarks.size(); ++k)
                        wrSetBarDirection(w, range, true, p.w1DirectionMarks[k]);
                    wrRangeDtor(w, range);
                }
                wrIndexDtor(w, base);
            } else if (p.kind == 34) { // set_triplet_feel: explicit multi-selection range (no auto-expansion)
                Handle8 base, idxEnd, range;
                wrBarIndex(w, *cur, p.bar, base);
                if (!base.p) { writeError = "index_ctor_failed"; break; }
                wrBarIndex(w, *cur, p.w1BarEnd, idxEnd);
                if (!idxEnd.p) { wrIndexDtor(w, base); writeError = "index_ctor_failed"; break; }
                // two distinct Index8 handles; explicit multi-selection pins exact bars
                wrRangeCtor2(w, range, base, idxEnd, 1u, 0);
                wrSetMasterBarTripletFeel(w, range, true, p.w1Feel);
                wrRangeDtor(w, range);
                wrIndexDtor(w, idxEnd);
                wrIndexDtor(w, base);
            } else if (p.kind == 33) { // set_accent
                wrIndexSetNote(w, idx, (uint32_t)p.origMidi, (uint32_t)p.origString);
                Handle8 range;
                wrRangeCtor(w, range, idx, 0, 0);
                int curA = p.w1CurAccent & 0x1F;
                int tgtA = p.w1AccentTarget & 0x1F;
                static const int kW1Bits[5] = {1, 2, 4, 8, 16};
                for (int z = 0; z < 5; ++z) {
                    int bit = kW1Bits[z];
                    if ((curA & bit) && !(tgtA & bit)) wrSetNoteAccentFlag(w, range, false, bit);
                }
                for (int z = 0; z < 4; ++z) {
                    int bit = kW1Bits[z];
                    if (!(curA & bit) && (tgtA & bit)) wrSetNoteAccentFlag(w, range, true, bit);
                }
                if (!(curA & 16) && (tgtA & 16)) wrSetNoteAccentFlag(w, range, true, 16);
                if (p.w1Anti >= 0) {
                    if (p.w1Anti == 0) wrSetNoteAntiAccent(w, range, false, 0);
                    else wrSetNoteAntiAccent(w, range, true, p.w1Anti);
                }
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else if (p.kind == 35) { // set_tempo_automation: full MasterTrack container replace, preserve every non-Tempo automation
                uintptr_t mt = 0;
                if (!readMasterTrackPtr(w.gpcoreBase, (uintptr_t)w.score, mt)) {
                    writeError = "mastertrack_unreadable";
                    break;
                }
                std::vector<std::shared_ptr<void>> all;
                if (!readAllMasterAutomations(w.gpcoreBase, (uintptr_t)w.score, all)) {
                    writeError = "automation_read_failed";
                    break;
                }
                // Full-state bypass map: all known types + every type present in the container.
                std::map<int, bool> bypass;
                auto addBypass = [&](int ty) {
                    if (bypass.find(ty) != bypass.end()) return;
                    bool bpv = false;
                    bool bok = safeCallBoolU32(w.gpcoreBase + RVA_AUTOMATIONPROXY_BYPASSED,
                                               (const void *)mt, (uint32_t)ty, bpv);
                    bypass[ty] = bok ? bpv : false;
                };
                addBypass(0x200); addBypass(0x400); addBypass(0x800); addBypass(0x1000); addBypass(0x2000);
                for (int ty = 0x100; ty <= 0x11F; ++ty) addBypass(ty);
                int targetIdx = -1;
                for (size_t ai = 0; ai < all.size(); ++ai) {
                    void *ap = all[ai].get();
                    if (!ap) continue;
                    int32_t ty = 0;
                    if (!safeCallI32(w.gpcoreBase + RVA_AUTOMATION_TYPE, ap, ty)) continue;
                    addBypass((int)ty);
                    if (ty == 0x200) {
                        uint32_t bi = 0;
                        float pos = 0;
                        if (safeCallU32(w.gpcoreBase + RVA_AUTOMATION_BARINDEX, ap, bi) &&
                            safeCallFloat(w.gpcoreBase + RVA_AUTOMATION_POSITION, ap, pos) &&
                            bi == (uint32_t)(p.bar - 1) &&
                            fabs((double)pos - (double)p.tempoPos) <= 1e-4) {
                            targetIdx = (int)ai;
                        }
                    }
                }
                typedef void (__cdecl *MakeFn)(void *, int);
                typedef void (__cdecl *SetU32Fn)(void *, uint32_t);
                typedef void (__cdecl *SetI32Fn)(void *, int);
                typedef void (__cdecl *SetFloatFn)(void *, float);
                typedef void (__cdecl *SetBoolFn)(void *, bool);
                if (p.tempoAction == 1) {
                    if (targetIdx >= 0)
                        all.erase(all.begin() + targetIdx);
                } else {
                    std::shared_ptr<void> sp;
                    ((MakeFn)(w.gpcoreBase + RVA_AUTOMATION_MAKE))(&sp, 0x200);
                    void *np = sp.get();
                    if (!np) {
                        writeError = "automation_make_failed";
                        break;
                    }
                    ((SetU32Fn)(w.gpcoreBase + RVA_AUTOMATION_SETBARINDEX))(np, (uint32_t)(p.bar - 1));
                    ((SetFloatFn)(w.gpcoreBase + RVA_AUTOMATION_SETPOSITION))(np, p.tempoPos);
                    ((SetFloatFn)(w.gpcoreBase + RVA_AUTOMATION_SETVALUE))(np, p.tempoBpm);
                    ((SetI32Fn)(w.gpcoreBase + RVA_TEMPOAUTO_SETUNIT))(np, p.tempoUnit);
                    ((SetBoolFn)(w.gpcoreBase + RVA_AUTOMATION_SETLINEAR))(np, p.tempoLinear);
                    ((SetBoolFn)(w.gpcoreBase + RVA_AUTOMATION_SETVISIBLE))(np, p.tempoVisible);
                    if (targetIdx >= 0)
                        all[(size_t)targetIdx] = sp;
                    else
                        all.push_back(sp);
                }
                if (!safeCallVoidPtr2(w.gpcoreBase + RVA_SCORE_MODIFY_MASTER_AUTOMATIONS,
                                      (void *)w.score, (const void *)&all, (const void *)&bypass)) {
                    writeError = "modify_master_automations_failed";
                    break;
                }
            } else if (p.kind == 36) { // set_lyrics (track-level; line 0..4; visible guarded idempotent)
                if (p.track < 0 || (size_t)p.track >= cur->tracks.size()) {
                    writeError = "track_out_of_range";
                    break;
                }
                const BeatSample *lb = nullptr;
                for (size_t bi2 = 0; bi2 < cur->beats.size(); ++bi2) {
                    const BeatSample &bb = cur->beats[bi2];
                    if ((int)bb.track == p.track && (int)bb.bar == p.lyricBarOffset) {
                        lb = &bb;
                        break;
                    }
                }
                Handle8 base, ext, range;
                if (lb) {
                    wrIndexCtor(w, base, p.track, p.lyricBarOffset - 1, (int)lb->beat,
                                (unsigned)(lb->voice - 1), (unsigned)(lb->staff - 1));
                    wrIndexCtor(w, ext, p.track, p.lyricBarOffset - 1, (int)lb->beat,
                                (unsigned)(lb->voice - 1), (unsigned)(lb->staff - 1));
                } else {
                    wrIndexCtor(w, base, p.track, p.lyricBarOffset - 1, 0, 0u, 0u);
                    wrIndexCtor(w, ext, p.track, p.lyricBarOffset - 1, 0, 0u, 0u);
                }
                if (!base.p || !ext.p) {
                    if (base.p) wrIndexDtor(w, base);
                    if (ext.p) wrIndexDtor(w, ext);
                    writeError = "index_ctor_failed";
                    break;
                }
                // explicit multi-selection range with two distinct Index handles (single beat)
                wrRangeCtor2(w, range, base, ext, 1u, 0);
                if (p.lyricOpKind == 1)
                    wrSetLyrics(w, range, (unsigned)p.lyricLine, p.lyricText);
                else if (p.lyricOpKind == 2)
                    wrSetLyricsBarOffset(w, range, (unsigned)p.lyricLine, p.lyricText);
                else if (p.lyricOpKind == 3)
                    wrSetLyricsVisible(w, range, p.lyricVisible != 0);
                else
                    wrUnsetLyrics(w, range);
                wrRangeDtor(w, range);
                wrIndexDtor(w, ext);
                wrIndexDtor(w, base);
            } else if (p.kind == 37) { // set_chord (beat-level; cursor pinned to target track/beat, restored after)
                CursorState cBefore;
                std::string cDet;
                bool cCap = false;
                try { cCap = captureCursorState(w, cBefore, cDet); } catch (...) { cCap = false; }
                Handle8 idx, cbase, cext, range;
                wrIndexCtor(w, idx, p.track, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                wrIndexCtor(w, cbase, p.track, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                wrIndexCtor(w, cext, p.track, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                if (!idx.p || !cbase.p || !cext.p) {
                    if (idx.p) wrIndexDtor(w, idx);
                    if (cbase.p) wrIndexDtor(w, cbase);
                    if (cext.p) wrIndexDtor(w, cext);
                    writeError = "index_ctor_failed";
                    break;
                }
                wrRangeCtor(w, range, idx, 0, 0);
                wrCursorSelectRange(w, cbase, cext);
                QString qname = QString::fromUtf8(p.chordName.c_str(), (int)p.chordName.size());
                alignas(16) unsigned char diagramBuf[0x90];
                memset(diagramBuf, 0, sizeof(diagramBuf));
                // A-3 (QString-only) failed post-verify on GP8 8.1.5.31; always pass a Diagram
                // (empty with showDiagram=false when no frets) through A-4 / A-1.
                bool needDiagram = true;
                if (needDiagram) {
                    ((void (__cdecl *)(void *, unsigned, unsigned))(w.gpcoreBase + RVA_DIAGRAM_CTOR))(
                        (void *)diagramBuf, (unsigned)p.chordStringCount, 5u);
                    if (p.chordHasFrets) {
                        ((void (__cdecl *)(void *, unsigned))(w.gpcoreBase + RVA_FREEDIAGRAM_SETBASEFRET))(
                            (void *)diagramBuf, (unsigned)p.chordBaseFret);
                        for (size_t k = 0; k < p.chordFrets.size(); ++k) {
                            unsigned fv = p.chordFrets[k] < 0 ? 0xFFFFFFFFu : (unsigned)p.chordFrets[k];
                            ((void (__cdecl *)(void *, unsigned, unsigned, int))(w.gpcoreBase + RVA_DIAGRAM_SETFREET))(
                                (void *)diagramBuf, (unsigned)k, fv, 1);
                        }
                        for (size_t k = 0; k < p.chordBarres.size(); ++k) {
                            ((void (__cdecl *)(void *, unsigned, bool))(w.gpcoreBase + RVA_DIAGRAM_SETBARENABLED))(
                                (void *)diagramBuf, (unsigned)p.chordBarres[k], true);
                        }
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWDIAGRAM))(
                            (void *)diagramBuf, p.chordShowDiagram);
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWNAME))(
                            (void *)diagramBuf, p.chordShowName);
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWFINGERING))(
                            (void *)diagramBuf, p.chordShowFingering);
                    } else {
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWDIAGRAM))(
                            (void *)diagramBuf, false);
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWNAME))(
                            (void *)diagramBuf, p.chordShowName);
                        ((void (__cdecl *)(void *, bool))(w.gpcoreBase + RVA_DIAGRAM_SETSHOWFINGERING))(
                            (void *)diagramBuf, p.chordShowFingering);
                    }
                }
                if (p.chordTyped) {
                    alignas(16) unsigned char chordBuf[0x50];
                    memset(chordBuf, 0, sizeof(chordBuf));
                    int rn = 0, ra = 2, bn = 0, ba = 2;
                    parseChordNoteName(p.chordRoot, rn, ra);
                    parseChordNoteName(p.chordBass, bn, ba);
                    alignas(16) unsigned char keyPc[0x10];
                    alignas(16) unsigned char bassPc[0x10];
                    memset(keyPc, 0, sizeof(keyPc));
                    memset(bassPc, 0, sizeof(bassPc));
                    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_PITCHCLASS_CTOR))(
                        (void *)keyPc, (const void *)&rn, (const void *)&ra);
                    ((void (__cdecl *)(void *, const void *, const void *))(w.gpcoreBase + RVA_PITCHCLASS_CTOR))(
                        (void *)bassPc, (const void *)&bn, (const void *)&ba);
                    ((void (__cdecl *)(void *, const void *, const void *, int))(w.gpcoreBase + RVA_CHORD_CTOR))(
                        (void *)chordBuf, (const void *)keyPc, (const void *)bassPc, p.chordType);
                    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CHORD_SETNAME))(
                        (void *)chordBuf, (const void *)&qname);
                    wrScoreSetChordACD(w, range, (const void *)chordBuf,
                                       needDiagram ? (const void *)diagramBuf : nullptr);
                } else if (needDiagram) {
                    wrScoreSetChordNameDiagram(w, range, (const void *)&qname, (const void *)diagramBuf);
                } else {
                    wrScoreSetChordName(w, range, (const void *)&qname);
                }
                wrRangeDtor(w, range);
                wrIndexDtor(w, cext);
                wrIndexDtor(w, cbase);
                wrIndexDtor(w, idx);
                if (cCap) {
                    std::string rd;
                    try { restoreCursorState(w, cBefore, rd); } catch (...) {}
                    cursorStateReset(w, cBefore);
                }
            } else if (p.kind == 38) { // unset_chord (single beat unsetChord / bar..bar_end unsetChords)
                if (p.chordRangeUnset) {
                    const BeatSample *first = nullptr;
                    const BeatSample *last = nullptr;
                    for (size_t k = 0; k < cur->beats.size(); ++k) {
                        const BeatSample &b = cur->beats[k];
                        if ((int)b.track != p.track || (int)b.staff != p.staff) continue;
                        if ((int)b.bar == p.bar) {
                            int bv = (int)b.voice * 100000 + (int)b.beat;
                            int fv = first ? ((int)first->voice * 100000 + (int)first->beat) : 0x7fffffff;
                            if (!first || bv < fv) first = &b;
                        }
                        if ((int)b.bar == p.chordBarEnd) {
                            int bv = (int)b.voice * 100000 + (int)b.beat;
                            int lv = last ? ((int)last->voice * 100000 + (int)last->beat) : -1;
                            if (!last || bv > lv) last = &b;
                        }
                    }
                    Handle8 base, ext, range;
                    if (first)
                        wrIndexCtor(w, base, p.track, p.bar - 1, (int)first->beat, (unsigned)(first->voice - 1), (unsigned)(p.staff - 1));
                    else
                        wrIndexCtor(w, base, p.track, p.bar - 1, 0, 0u, (unsigned)(p.staff - 1));
                    if (last)
                        wrIndexCtor(w, ext, p.track, p.chordBarEnd - 1, (int)last->beat, (unsigned)(last->voice - 1), (unsigned)(p.staff - 1));
                    else
                        wrIndexCtor(w, ext, p.track, p.chordBarEnd - 1, 0, 0u, (unsigned)(p.staff - 1));
                    if (!base.p || !ext.p) {
                        if (base.p) wrIndexDtor(w, base);
                        if (ext.p) wrIndexDtor(w, ext);
                        writeError = "index_ctor_failed";
                        break;
                    }
                    // explicit multi-selection range with distinct base/extent Index8 handles
                    wrRangeCtor2(w, range, base, ext, 1u, 0);
                    wrScoreUnsetChords(w, range);
                    wrRangeDtor(w, range);
                    wrIndexDtor(w, ext);
                    wrIndexDtor(w, base);
                } else {
                    Handle8 idx, range;
                    wrIndexCtor(w, idx, p.track, p.bar - 1, p.beat, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                    if (!idx.p) { writeError = "index_ctor_failed"; break; }
                    wrRangeCtor(w, range, idx, 0, 0);
                    wrScoreUnsetChord(w, range);
                    wrRangeDtor(w, range);
                    wrIndexDtor(w, idx);
                }
            } else if ((p.kind >= 10 && p.kind <= 15) || p.kind == 20 || (p.kind >= 21 && p.kind <= 24)) { // task-53/56/63/B-001 ops
                // RangeNoteIterator resolves the note via ScoreModelIndex::note() ->
                // Beat::findNoteWithMidiAndString, so set NoteMidi/NoteString on the index.
                bool fxNoteLevel = (p.kind == 20) && isFxNoteOpToken(p.op);
                if (fxNoteLevel || (p.kind >= 10 && p.kind <= 15 && !(p.kind == 15 && p.tech.scope == "beat")))
                    wrIndexSetNote(w, idx, (uint32_t)p.origMidi, (uint32_t)p.origString);
                Handle8 range;
                // SetNoteTied/SetBeatTied (single-selection path) operate on the current
                // ScoreCursor note/beat; point the cursor at the target note first, then
                // call the undoable command on a plain single-selection range.
                if (p.kind == 15 && p.tech.scope == "beat") {
                    const BeatSample *tbb = findBeatSample(*cur, p.track, p.staff, p.bar, p.voice, p.beat);
                    if (tbb && tbb->beatPtr) {
                        uintptr_t nvp = 0;
                        VecRaw nbv;
                        if (safeCallPtr(w.gpcoreBase + RVA_BEAT_NOTES, (const void *)tbb->beatPtr, nvp) &&
                            nvp >= 0x10000 && readVecRaw(nvp, nbv) && (nbv.end - nbv.begin) % 16 == 0) {
                            size_t ncnt = (size_t)((nbv.end - nbv.begin) / 16);
                            size_t idxNote = 0x7fffffff;
                            if (p.tech.scope == "beat") {
                                if (ncnt > 0) idxNote = 0;
                            } else if (p.note >= 0 && (size_t)p.note < ncnt) {
                                idxNote = (size_t)p.note;
                            }
                            if (idxNote < ncnt) {
                                uint64_t pair[2] = {0, 0};
                                if (safeCopy(pair, (const void *)(nbv.begin + (uint64_t)idxNote * 16), 16)) {
                                    try {
                                        wrCursorSelectRange(w, idx, idx);
                                        wrCursorSelectNote(w, pair, 0);
                                    } catch (...) {}
                                }
                            }
                        }
                    }
                }
                if (p.kind == 15 && p.tech.scope != "beat") {
                    // task-63 A1 legal path: destination (cursor note) + single-selection
                    // range (modes=0). GP8's SetNoteTied has no explicit source/dest args:
                    // it ties the cursor-selected destination to the previous same-locator
                    // note. Selecting the source (or modes=1) would tie the wrong direction
                    // / iterate the whole chord.
                    const BeatSample *db0 = findBeatSample(*cur, p.tech.toTrack, p.tech.toStaff,
                                                           p.tech.toBar, p.tech.toVoice, p.tech.toBeat);
                    uint64_t dpair[2] = {0, 0};
                    bool havePair = beatNotePair(db0, p.tech.toNote, dpair);
                    uintptr_t dstN = (uintptr_t)dpair[0];
                    Handle8 dstIdx;
                    wrIndexCtor(w, dstIdx, p.tech.toTrack, p.tech.toBar - 1, p.tech.toBeat,
                                (unsigned)(p.tech.toVoice - 1), (unsigned)(p.tech.toStaff - 1));
                    if (dstIdx.p && dstN)
                        ((void (__cdecl *)(void *, void *))(w.gpcoreBase + RVA_NOTE_BUILDMODELINDEX))((void *)dstN, &dstIdx);
                    if (dstIdx.p) {
                        wrRangeCtor(w, range, dstIdx, 0, 0); // single-selection range at destination
                        if (havePair) {
                            try {
                                wrCursorSelectRange(w, dstIdx, dstIdx);
                                wrCursorSelectNote(w, dpair, 0);
                            } catch (...) {}
                        }
                    } else {
                        wrRangeCtor(w, range, idx, 0, 0);
                    }
                    wrIndexDtor(w, dstIdx);
                } else if (p.kind == 10 && (p.tech.expectBendType == 3 || p.tech.expectBendType == 4) && p.beat > 0) {
                    // hold/release bend lives on the tieDestination note; GP8's bend redo skips
                    // a leading tieDestination note, so cover the previous (tieOrigin) beat too.
                    Handle8 idxp;
                    wrIndexCtor(w, idxp, p.track, p.bar - 1, p.beat - 1, (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                    if (idxp.p) {
                        wrIndexSetNote(w, idxp, (uint32_t)p.origMidi, (uint32_t)p.origString);
                        wrRangeCtor2(w, range, idxp, idx, 1u, 0);
                    } else {
                        wrRangeCtor(w, range, idx, 0, 0);
                    }
                    wrIndexDtor(w, idxp);
                } else if (p.kind == 24) {
                    // B-001 tuplet v0.1: multi-beat single-voice range [beat .. beat+beat_count-1], modes=1 (multi-selection)
                    Handle8 idxLast;
                    wrIndexCtor(w, idxLast, p.track, p.bar - 1, p.beat + p.tech.tupletBeatCount - 1,
                                (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                    if (idxLast.p) {
                        wrRangeCtor2(w, range, idx, idxLast, 1u, 0);
                    } else {
                        wrRangeCtor(w, range, idx, 0, 0);
                    }
                    wrIndexDtor(w, idxLast);
                } else if (p.kind == 20 && isPatternOpToken(p.op) && p.tech.patternBeatCount > 1) {
                    Handle8 idxLast;
                    wrIndexCtor(w, idxLast, p.track, p.bar - 1, p.beat + p.tech.patternBeatCount - 1,
                                (unsigned)(p.voice - 1), (unsigned)(p.staff - 1));
                    if (idxLast.p) {
                        wrRangeCtor2(w, range, idx, idxLast, 1u, 0);
                    } else {
                        wrRangeCtor(w, range, idx, 0, 0);
                    }
                    wrIndexDtor(w, idxLast);
                } else {
                    wrRangeCtor(w, range, idx, 0, 0);
                }
                if (p.kind == 10) {
                    wrSetBend(w, range, p.tech.enabled, p.tech.bendVals, p.tech.mergeable);
                } else if (p.kind == 11) {
                    if (!p.tech.enabled || p.tech.slideFlags.empty())
                        wrUnsetSlide(w, range);
                    else {
                        for (size_t k = 0; k < p.tech.slideFlags.size(); ++k)
                            wrSetSlide(w, range, true, p.tech.slideFlags[k], p.tech.stringNo, p.tech.fret);
                    }
                } else if (p.kind == 12) {
                    wrSetHopo(w, range, p.tech.enabled, p.tech.preview);
                } else if (p.kind == 13) {
                    wrSetPalmMute(w, range, p.tech.enabled, p.tech.mergeable);
                } else if (p.kind == 14) {
                    wrSetDead(w, range, p.tech.enabled, p.tech.stringNo, p.tech.fret);
                } else if (p.kind == 15) {
                    if (p.tech.scope == "beat")
                        wrSetBeatTied(w, range, p.tech.tied);
                    else
                        wrSetNoteTied(w, range, p.tech.tied);
                } else if (p.kind == 20) {
                    bool en = p.tech.enabled;
                    int iv = p.tech.intVal;
                    if (p.op == "let_ring") wrFxNoteBool(w, RVA_SCORE_SET_NOTE_LETRING, range, en);
                    else if (p.op == "tapping_right") wrFxNoteBool(w, RVA_SCORE_SET_NOTE_TAPPING_RIGHT, range, en);
                    else if (p.op == "tapping_left") wrFxNoteBool(w, RVA_SCORE_SET_NOTE_TAPPING_LEFT, range, en);
                    else if (p.op == "ornament") wrFxNoteInt(w, RVA_SCORE_SET_NOTE_ORNAMENT, range, en, en ? iv : 0);
                    else if (p.op == "vibrato") wrFxNoteInt(w, RVA_SCORE_SET_NOTE_VIBRATO, range, en, en ? iv : 0);
                    else if (p.op == "pick_scrape") {
                        if (!en) wrUnsetSlide(w, range);
                        else wrSetSlide(w, range, true, p.tech.mode == "down" ? 0x40 : 0x80, -1, -1);
                    }
                    else if (p.op == "pick_stroke") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_PICKSTROKE, range, en, en ? iv : 0);
                    else if (p.op == "golpe") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_GOLPE, range, en, en ? iv : 0);
                    else if (p.op == "fadding") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_FADDING, range, en, en ? iv : 0);
                    else if (p.op == "wah") wrFxBeatInt(w, RVA_SCORE_SET_WAH, range, en, en ? iv : 0);
                    else if (p.op == "slashed") wrFxBeatBool(w, RVA_SCORE_SET_BEAT_SLASHED, range, en);
                    else if (p.op == "timer") wrFxBeatBool(w, RVA_SCORE_SET_BEAT_TIMER, range, en);
                    // BassAttack enum: 0=Slapped, 1=Popped, 2=None (verified: 1 produced popped; 2 clears both).
                    else if (p.op == "slap") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_BASSATTACK, range, en, en ? 0 : 2);
                    else if (p.op == "pop") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_BASSATTACK, range, en, en ? 1 : 2);
                    else if (p.op == "wide_vibrato") wrFxBeatInt(w, RVA_SCORE_SET_BEAT_VIBRATO, range, en, en ? iv : 0);
                    else if (p.op == "beat_legato") wrFxBeatBool(w, RVA_SCORE_SET_BEAT_LEGATO, range, en);
                    else if (p.op == "arpeggio") wrFxArpeggio(w, RVA_SCORE_SET_BEAT_ARPEGGIO, range, en, en ? iv : 0, p.tech.speed, (float)p.tech.delay);
                    else if (p.op == "brush") wrFxArpeggio(w, RVA_SCORE_SET_BRUSH, range, en, en ? iv : 0, p.tech.speed, (float)p.tech.delay);
                    else if (p.op == "rasgueado") wrFxRasgueado(w, range, en ? iv : 0);
                    else if (p.op == "harmonic") {
                        if (!en) wrUnsetHarmonic(w, range);
                        else {
                            int fe = wrHarmonicFretFromFloat(w, p.tech.harmonicFret);
                            if (iv == 0) wrSetNaturalHarmonic(w, range, true, fe);
                            else wrSetArtificialHarmonic(w, range, true, iv, fe);
                        }
                    }
                    else if (p.op == "tremolo_picking") wrSetBeatTremolo(w, range, en, 1, en ? iv : 16);
                    else if (p.op == "trill") {
                        int tm = p.origMidi - p.origFret + p.tech.trillFret;
                        if (tm < 0) tm = 0;
                        wrSetNoteTrill(w, range, en, en ? (uint32_t)tm : 0u, en ? (uint32_t)p.tech.trillSpeed : 16u);
                    }
                    else if (p.op == "whammy") wrSetBeatWhammy(w, range, en, p.tech.bendVals);
                    else if (p.op == "dead_slapped") wrSetBeatDeadSlapped(w, range, en);
                    else if (p.op == "pick_stroke_pattern") wrSetPatternVec(w, RVA_SCORE_SET_PICKSTROKE_PATTERN, range, p.tech.patternVals, en);
                    else if (p.op == "pick_stroke_default_pattern") wrSetPickStrokeDefaultPattern(w, range, iv, en);
                    else if (p.op == "arpeggio_pattern") wrSetPatternVec(w, RVA_SCORE_SET_ARPEGGIO_PATTERN, range, p.tech.patternVals, en);
                    else if (p.op == "brush_pattern") wrSetPatternVec(w, RVA_SCORE_SET_BRUSH_PATTERN, range, p.tech.patternVals, en);
                    else if (p.op == "golpe_pattern") wrSetPatternVec(w, RVA_SCORE_SET_GOLPE_PATTERN, range, p.tech.patternVals, en);
                    else if (p.op == "wah_pattern") wrSetPatternVec(w, RVA_SCORE_SET_WAH_PATTERN, range, p.tech.patternVals, en);
                    else if (p.op == "bass_attack_pattern") wrSetPatternVec(w, RVA_SCORE_SET_BASSATTACK_PATTERN, range, p.tech.patternVals, en);
                } else if (p.kind == 21) {
                    wrSetBeatDynamic(w, range, p.tech.dynamicVal, false);
                } else if (p.kind == 22) {
                    if (p.tech.text.empty()) wrUnsetFreeText(w, range);
                    else wrSetBeatFreeText(w, range, p.tech.text, false);
                } else if (p.kind == 23) {
                    int gt = 0;
                    if (p.tech.enabled) {
                        std::string m = p.tech.mode;
                        gt = (m == "on_beat" || m == "onbeat") ? 1 : 2;
                    }
                    wrSetBeatGraceNotes(w, range, p.tech.enabled, gt);
                } else if (p.kind == 24) {
                    wrSetBeatTuplet(w, range, true, (uint8_t)p.tech.tupletNum, (uint8_t)p.tech.tupletDen, p.tech.tupletLevel);
                }
                wrRangeDtor(w, range);
                wrIndexDtor(w, idx);
            } else {
                writeError = "unsupported_edit_kind";
                break;
            }
        }
        if (macroOpen) {
            bool okCommit = writeError.empty();
            macroOpen = false; // endMacroCommand can throw inside redo; do not call it twice
            g_macroGuard.phase = 2; // endMacroCommand pops the macro before redo
            wrEndMacro(w, okCommit, okCommit);
            g_macroGuard.phase = 3; // macro popped; a later SEH must NOT call endMacroCommand again
            if (okCommit) {
                unsigned ucAfterMacro = wrUndoCount(w);
                if (ucAfterMacro != undoCountStart + g_tx.structureUndoSteps + 1) {
                    writeError = "content_undo_count_mismatch";
                    // If the macro did push at least one undo step, account it so the
                    // rollback also removes the content macro (fail-closed bookkeeping).
                    if (ucAfterMacro > undoCountStart + g_tx.structureUndoSteps)
                        g_tx.contentCommitted = 1;
                } else {
                    g_tx.contentCommitted = 1;
                    g_tx.phase = 3; // content committed; post-write readback follows
                }
            }
        } else if (g_tx.structureUndoSteps > 0) {
            g_tx.phase = 3;
        }
#ifdef GP8M25_TEST_ONLY
        for (size_t i = 0; i < plans.size(); ++i) {
            if (plans[i].kind == 98) {
                // test-only: SEH AFTER endMacroCommand(true,true) popped the macro
                Handle8 bad;
                wrIndexCtor(w, bad, 9999, plans[i].bar - 1, plans[i].beat,
                            (unsigned)(plans[i].voice - 1), (unsigned)(plans[i].staff - 1));
                if (bad.p)
                    wrSetFret(w, bad, (unsigned)plans[i].newString, plans[i].newFret, -3);
                wrIndexDtor(w, bad);
            }
        }
#endif
        g_macroGuard.phase = 0; // normal completion: nothing left for SEH recovery
    } catch (const std::exception &ex) {
        int phase = g_macroGuard.phase;
        if (macroOpen || phase == 1) {
            // Only discard when the macro is still open (phase 1); phase 2 means
            // endMacroCommand was already invoked and must not be called twice.
            macroOpen = false;
            if (phase == 1) {
                try { g_macroGuard.phase = 2; wrEndMacro(w, false, false); } catch (...) {}
            }
        }
        g_macroGuard.phase = 0;
        if (phase == 2) {
            // endMacroCommand threw after the macro was popped; writes may have committed.
            // Do not pretend a clean rollback: record uncertain, skip rollback (same as SEH phase 2).
            g_tx.uncertain = true;
            g_tx.active = false;
            g_tx.phase = 0;
            rec.completed = true;
            rec.inFlight = false;
            rec.uncertain = true;
            rec.failed = true;
            rec.outcome = "uncertain";
            rec.undoSteps = 0;
            unsigned uc = 0;
            try { uc = wrUndoCount(w); } catch (...) {}
            rec.undoCountAfter = uc;
            rec.undoCountBefore = uc;
            recordRequestProgress(req.requestId, rec);
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"content_exception_uncertain\",\"detail\":";
            appendJsonString(o, ex.what());
            o += ",\"phase\":2,\"transactionState\":\"uncertain\",\"writesCommitted\":true,"
                 "\"rollback_skipped\":true,\"uncertain\":true,\"note\":\"endMacroCommand threw after the macro was popped; "
                 "writes may have committed. Inspect the score/stack and retry with a new request_id\"}";
            return o;
        }
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"write_exception\",\"detail\":";
        appendJsonString(o, ex.what());
        o += ",\"phase\":";
        o += std::to_string((long)phase);
        o += ",\"backup_level\":";
        appendJsonString(o, bk.level);
        o += ",\"backup_path\":";
        appendJsonString(o, bk.path);
        return withRollback(o);
    } catch (...) {
        int phase = g_macroGuard.phase;
        if (macroOpen || phase == 1) {
            macroOpen = false;
            if (phase == 1) {
                try { g_macroGuard.phase = 2; wrEndMacro(w, false, false); } catch (...) {}
            }
        }
        g_macroGuard.phase = 0;
        if (phase == 2) {
            g_tx.uncertain = true;
            g_tx.active = false;
            g_tx.phase = 0;
            rec.completed = true;
            rec.inFlight = false;
            rec.uncertain = true;
            rec.failed = true;
            rec.outcome = "uncertain";
            rec.undoSteps = 0;
            unsigned uc = 0;
            try { uc = wrUndoCount(w); } catch (...) {}
            rec.undoCountAfter = uc;
            rec.undoCountBefore = uc;
            recordRequestProgress(req.requestId, rec);
            return "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"content_exception_uncertain\","
                   "\"phase\":2,\"transactionState\":\"uncertain\",\"writesCommitted\":true,"
                   "\"rollback_skipped\":true,\"uncertain\":true,\"note\":\"unknown C++ exception after endMacroCommand \""
                   "popped the macro; writes may have committed\"}";
        }
        return withRollback(errorJson("apply_edits", "write_exception", "unknown C++ exception"));
    }
    if (!writeError.empty()) {
        g_macroGuard.phase = 0;
        return withRollback(errorJson("apply_edits", "write_error", writeError));
    }

    // 7) Re-read and verify (fail closed if the post snapshot cannot be built).
    double msExecute = qpcMs(tExec0, qpcNow());
    int64_t tAfter0 = qpcNow();
    bool afterUsedPartial = false;
    std::shared_ptr<Snapshot> after = canPartial
        ? makePartialSnapshot(*before, partialFilter, true, &afterUsedPartial)
        : makeSnapshot();
    double msAfterSnap = qpcMs(tAfter0, qpcNow());
    int64_t tVerify0 = qpcNow();
    if (!after || !after->ok) {
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"post_snapshot_failed\",\"rootError\":";
        appendJsonString(o, after ? after->error : "null_snapshot");
        o += ",\"note\":\"post-write readback failed; rolling back all steps added by this request\",\"backup_path\":";
        appendJsonString(o, bk.path);
        o += "}";
        return withRollback(o);
    }
    unsigned undoAfter = wrUndoCount(w);
    unsigned redoAfter = wrRedoCount(w);
    {
        unsigned committedSteps = g_tx.structureUndoSteps + g_tx.contentCommitted;
        if (undoAfter != undoCountStart + committedSteps) {
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"undo_steps_mismatch\",\"undo_count_before\":" +
                            std::to_string((unsigned long)undoCountStart) + ",\"undo_count_after\":" +
                            std::to_string((unsigned long)undoAfter) + ",\"steps_expected\":" +
                            std::to_string((unsigned long)committedSteps) + ",\"structure_committed\":" +
                            std::to_string((unsigned long)g_tx.structureUndoSteps) + ",\"content_committed\":" +
                            std::to_string((unsigned long)g_tx.contentCommitted) + "}";
            return withRollback(o);
        }
    }
    ChangeSink sink;
    diffSnapshots(*before, *after, sink);

    // P1-3: fail-closed scope check. Every change reported by the semantic diff must
    // lie inside the request's target_scope. Any out-of-scope/document-scope change
    // (or a truncated diff that cannot be fully checked) rolls the whole request back.
    {
        // task-60: O(staffBars + beats) semantic hash per (track,staff,bar,voice) and for
        // document-global fields. The 3000-entry diff response cap is irrelevant here; normal
        // in-scope changes never trigger out_of_scope_check_incomplete.
        std::map<std::tuple<int, int, int, int>, uint64_t> hb, ha;
        uint64_t gb = buildBarSemanticHashes(*before, hb);
        uint64_t ga = buildBarSemanticHashes(*after, ha);
        auto failOut = [&](const char *changeType, const char *field, int track, int staff,
                           int bar, int voice) -> std::string {
            std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"out_of_scope_change\",\"changeType\":";
            appendJsonString(o, changeType);
            o += ",\"field\":";
            appendJsonString(o, field);
            o += ",\"location\":{\"track\":" + std::to_string(track) +
                 ",\"staff\":" + std::to_string(staff) +
                 ",\"bar\":" + std::to_string(bar) +
                 ",\"voice\":" + std::to_string(voice) + ",\"beat\":-1}";
            o += ",\"targetScope\":{\"tracks\":";
            if (req.allTracks) o += "\"all\""; else {
                o += "[";
                for (size_t t = 0; t < req.tracks.size(); ++t) { if (t) o += ","; o += std::to_string(req.tracks[t]); }
                o += "]";
            }
            o += ",\"barFrom\":" + std::to_string(req.barFrom) + ",\"barTo\":" + std::to_string(req.barTo) + "}";
            o += ",\"note\":\"a per-bar/document semantic hash changed outside target_scope; rolling back\"}";
            return withRollback(o);
        };
        if (gb != ga)
            return failOut("document_semantic_hash", "documentSemantic", -1, -1, -1, -1);
        std::set<std::tuple<int, int, int, int>> keys;
        for (auto &kv : hb) keys.insert(kv.first);
        for (auto &kv : ha) keys.insert(kv.first);
        std::vector<std::tuple<int, int, int, int>> outKeys;
        for (auto &key : keys) {
            auto ib = hb.find(key), ia = ha.find(key);
            bool same = (ib != hb.end() && ia != ha.end() && ib->second == ia->second);
            if (same)
                continue;
            int track = std::get<0>(key), staff = std::get<1>(key);
            int bar = std::get<2>(key), voice = std::get<3>(key);
            bool inScope = true;
            if (track == -1) {
                // Bar-level semantic hash: scoped by bar range only.
                if (bar < req.barFrom || bar > req.barTo) inScope = false;
            } else if (staff == 0 && voice == 0 && bar == 1) {
                // Track-level lyrics key (track, staff=0, bar=1, voice=0): scoped by track only;
                // set_lyrics bar_offset range is already validated in scopeAllows().
                if (!req.allTracks && std::find(req.tracks.begin(), req.tracks.end(), track) == req.tracks.end())
                    inScope = false;
            } else {
                if (!req.allTracks && std::find(req.tracks.begin(), req.tracks.end(), track) == req.tracks.end())
                    inScope = false;
                if (!req.allStaffs && std::find(req.staffs.begin(), req.staffs.end(), staff) == req.staffs.end())
                    inScope = false;
                if (bar < req.barFrom || bar > req.barTo)
                    inScope = false;
                if (!req.allVoices && std::find(req.voices.begin(), req.voices.end(), voice) == req.voices.end())
                    inScope = false;
            }
            if (!inScope) outKeys.push_back(key);
        }
        if (!outKeys.empty()) {
            // task-63 A3: GP8 setBeatDynamic propagates a dynamic to tied continuation
            // beats in later bars. Allow a change outside target_scope ONLY when the
            // difference is exclusively dynamicRaw (all other semantics equal).
            std::map<std::tuple<int, int, int, int>, uint64_t> hb2, ha2;
            buildBarSemanticHashes(*before, hb2, true);
            buildBarSemanticHashes(*after, ha2, true);
            for (auto &key : outKeys) {
                auto ib2 = hb2.find(key), ia2 = ha2.find(key);
                bool sameNoDyn = (ib2 != hb2.end() && ia2 != ha2.end() && ib2->second == ia2->second);
                if (!sameNoDyn)
                    return failOut("bar_semantic_hash", "barSemanticHash", std::get<0>(key), std::get<1>(key),
                                   std::get<2>(key), std::get<3>(key));
            }
        }
    }

    int appliedCount = 0;
    int noopCount = 0;
    int verifyFailIndex = -1;
    for (size_t i = 0; i < plans.size(); ++i) {
        EditPlan &p = plans[i];
        if (p.kind == 9) {
            p.result = "internal";
            continue; // internal SetBeatDynamic guard: not a user edit
        }
        if (p.noop) {
            p.result = "noop";
            noopCount++;
            continue;
        }
        // ---- Batch 2-B1/B2 post-write verification (bar-level fields + note accent + tempo + lyrics)
        if (p.kind == 30 || p.kind == 31 || p.kind == 32 || p.kind == 33 || p.kind == 34 ||
            p.kind == 35 || p.kind == 36 || p.kind == 37 || p.kind == 38) {
            bool ok = false;
            if (p.kind == 30) {
                if (p.bar >= 1 && (size_t)p.bar <= after->barMeta.size()) {
                    const BarMeta &bm = after->barMeta[(size_t)p.bar - 1];
                    ok = true;
                    if (p.w1HasStart && bm.repeatStart != p.w1Start) ok = false;
                    if (p.w1HasEnd) {
                        if (bm.repeatEnd != p.w1End) ok = false;
                        if (p.w1End && (int)bm.repeatCount != p.w1Count) ok = false;
                    }
                    for (size_t b = 0; ok && b < after->barMeta.size(); ++b) {
                        if ((int)b == p.bar - 1) continue;
                        if (after->barMeta[b].repeatStart != cur->barMeta[b].repeatStart ||
                            after->barMeta[b].repeatEnd != cur->barMeta[b].repeatEnd)
                            ok = false;
                    }
                }
            } else if (p.kind == 31) {
                ok = true;
                int last = p.w1BarEnd > p.bar ? p.w1BarEnd : p.bar;
                for (int b = 1; ok && b <= (int)after->barMeta.size(); ++b) {
                    const BarMeta &abm = after->barMeta[(size_t)b - 1];
                    if (b >= p.bar && b <= last) {
                        if ((int)(abm.alternateEndingMask & 0xFF) != p.w1AltMask) ok = false;
                    } else if ((abm.alternateEndingMask & 0xFF) !=
                               (cur->barMeta[(size_t)b - 1].alternateEndingMask & 0xFF)) {
                        ok = false;
                    }
                }
            } else if (p.kind == 32) {
                if (p.bar >= 1 && (size_t)p.bar <= after->barMeta.size()) {
                    const std::vector<int> &got = after->barMeta[(size_t)p.bar - 1].directions;
                    if (p.w1DirectionClear) {
                        ok = true;
                        int last = p.w1BarEnd > p.bar ? p.w1BarEnd : p.bar;
                        for (int b = p.bar; ok && b <= last; ++b) {
                            if ((size_t)b > after->barMeta.size() || !after->barMeta[(size_t)b - 1].directions.empty())
                                ok = false;
                        }
                    } else if (p.w1DirectionMark >= 0) {
                        ok = std::find(got.begin(), got.end(), p.w1DirectionMark) != got.end();
                        if (ok) {
                            for (size_t b = 0; b < after->barMeta.size(); ++b) {
                                if ((int)b == p.bar - 1) continue;
                                const std::vector<int> &o = after->barMeta[b].directions;
                                if (std::find(o.begin(), o.end(), p.w1DirectionMark) != o.end()) { ok = false; break; }
                            }
                        }
                    } else {
                        std::vector<int> want = p.w1DirectionMarks;
                        std::vector<int> g2 = got;
                        std::sort(want.begin(), want.end());
                        std::sort(g2.begin(), g2.end());
                        ok = (want == g2);
                        if (ok) {
                            for (size_t b = 0; ok && b < after->barMeta.size(); ++b) {
                                if ((int)b == p.bar - 1) continue;
                                const std::vector<int> &o = after->barMeta[b].directions;
                                for (size_t k = 0; k < want.size(); ++k)
                                    if (std::find(o.begin(), o.end(), want[k]) != o.end()) { ok = false; break; }
                            }
                        }
                    }
                }
            } else if (p.kind == 33) {
                const BeatSample *ab2 = findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat);
                if (ab2) {
                    const NoteSample *tn = nullptr;
                    for (size_t k = 0; k < ab2->notes.size(); ++k) {
                        if ((int)ab2->notes[k].stringNo == p.origString && ab2->notes[k].fret == p.origFret) {
                            tn = &ab2->notes[k];
                            break;
                        }
                    }
                    if (tn && tn->accentFlagsOk && tn->antiAccentOk)
                        ok = ((int)(tn->accentFlags & 0x1F) == p.w1ExpAccent) &&
                             ((int)tn->antiAccent == p.w1ExpAnti);
                }
            } else if (p.kind == 34) {
                ok = true;
                int last = p.w1BarEnd > p.bar ? p.w1BarEnd : p.bar;
                for (int b = 1; ok && b <= (int)after->barMeta.size(); ++b) {
                    if (b >= p.bar && b <= last) {
                        if ((int)after->barMeta[(size_t)b - 1].tripletFeelRaw != p.w1Feel) ok = false;
                    } else if ((int)after->barMeta[(size_t)b - 1].tripletFeelRaw !=
                               (int)cur->barMeta[(size_t)b - 1].tripletFeelRaw) {
                        ok = false;
                    }
                }
            } else if (p.kind == 35) {
                bool foundAfter = false;
                ok = true;
                for (size_t ti = 0; ti < after->tempoAutomations.size(); ++ti) {
                    const TempoAutomationSample &t = after->tempoAutomations[ti];
                    if (t.barIndex == (uint32_t)(p.bar - 1) &&
                        fabs((double)t.position - (double)p.tempoPos) <= 1e-4) {
                        foundAfter = true;
                        if (p.tempoAction == 0) {
                            if (fabs((double)t.value - (double)p.tempoBpm) > 1e-3) ok = false;
                            if (t.unit != p.tempoUnit) ok = false;
                            if (t.linear != p.tempoLinear) ok = false;
                            if (t.visible != p.tempoVisible) ok = false;
                        }
                    }
                }
                if (p.tempoAction == 1 && foundAfter) ok = false;
                if (p.tempoAction == 0 && !foundAfter) ok = false;
                if (ok) {
                    bool dok2 = false;
                    std::string d2 = automationOtherDigest(w.gpcoreBase, ci.score, dok2);
                    if (!dok2 || d2 != p.tempoOtherDigest) ok = false;
                }
            } else if (p.kind == 36) { // set_lyrics
                ok = false;
                if (p.track >= 0 && (size_t)p.track < after->tracks.size()) {
                    const TrackLyricsSample &al = after->tracks[(size_t)p.track].lyrics;
                    if (al.ok) {
                        if (p.lyricOpKind == 1 || p.lyricOpKind == 2) {
                            ok = (al.text[p.lyricLine] == p.lyricExpText) &&
                                 ((int)al.offset[p.lyricLine] == p.lyricExpOffset);
                        } else if (p.lyricOpKind == 3) {
                            ok = (al.dispatched == (p.lyricVisible != 0));
                        } else {
                            ok = true;
                            for (int li = 0; li < 5; ++li)
                                if (!al.text[li].empty()) ok = false;
                        }
                    }
                }
            } else if (p.kind == 37) { // set_chord
                const BeatSample *ab = findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat);
                ok = false;
                if (ab && ab->chordOk && !ab->chordId.empty() && ab->chordResolved) {
                    ok = (ab->chordName == p.chordName);
                    if (ok && p.chordHasFrets) {
                        if (ab->chordBaseFret != (uint32_t)p.chordBaseFret) ok = false;
                        if ((int)ab->chordStringCount != (int)p.chordStringCount) ok = false;
                        if (ab->chordFrets.size() != p.chordFrets.size()) ok = false;
                        for (size_t k = 0; ok && k < p.chordFrets.size(); ++k) {
                            int want = p.chordFrets[k];
                            if (want < 0) want = -1;
                            if ((int)ab->chordFrets[k] != want) ok = false;
                        }
                        if (ab->chordShowDiagram != p.chordShowDiagram) ok = false;
                        if (ab->chordShowName != p.chordShowName) ok = false;
                        if (ab->chordShowFingering != p.chordShowFingering) ok = false;
                    } else if (ok) {
                        // name-only / typed without frets: empty diagram with showDiagram=false
                        if (ab->chordShowDiagram) ok = false;
                    }
                    // Hard guard: EXISTING notes must be preserved bit-for-bit (voice 1 beat).
                    // An empty/rest beat (preNotes==0) may natively get notes generated by GP8
                    // when a non-empty diagram has showDiagram=true (documented quirk).
                    if (ok && p.chordPreNotes > 0) {
                        if ((int)ab->notes.size() != p.chordPreNotes) {
                            ok = false;
                        } else {
                            for (size_t k = 0; ok && k < ab->notes.size(); ++k) {
                                const NoteSample &nn = ab->notes[k];
                                std::string sig = std::to_string((long)nn.midi) + ":" +
                                                  std::to_string((unsigned long)nn.stringNo) + ":" +
                                                  std::to_string((long)nn.fret);
                                if (sig != p.chordPreNoteSigs[k]) ok = false;
                            }
                        }
                    }
                }
            } else { // kind 38 (unset_chord)
                ok = false;
                if (p.chordRangeUnset) {
                    ok = true;
                    for (size_t k = 0; ok && k < after->beats.size(); ++k) {
                        const BeatSample &b = after->beats[k];
                        if ((int)b.track != p.track || (int)b.staff != p.staff) continue;
                        if ((int)b.bar >= p.bar && (int)b.bar <= p.chordBarEnd) {
                            if (b.chordOk && !b.chordId.empty()) ok = false;
                        }
                    }
                } else {
                    const BeatSample *ab = findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat);
                    ok = (ab && ab->chordOk && ab->chordId.empty());
                }
            }
            p.applied = ok;
            p.result = ok ? "applied" : "not_applied";
            if (ok) appliedCount++;
            else if (verifyFailIndex < 0) verifyFailIndex = (int)i;
            continue;
        }
        const BeatSample *ab = findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat);
        const BeatSample *cb = findBeatSample(*cur, p.track, p.staff, p.bar, p.voice, p.beat);
        bool ok = false;
        if (ab) {
            if (p.kind == 7) {
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if (ab->notes[k].instrumentArticulationOk &&
                        ab->notes[k].instrumentArticulation == p.artIndex &&
                        ab->notes[k].midi == p.artEndMidi)
                        ok = true;
                }
                if (ok && cb && cb->ottaviaOk && ab->ottaviaOk && cb->ottaviaRaw != ab->ottaviaRaw) ok = false;
            } else if (p.kind == 8) {
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if (ab->notes[k].midi == p.newMidi && (int)ab->notes[k].stringNo == p.newString &&
                        ab->notes[k].fret == p.newFret) {
                        if (p.accidental != -3 && (!ab->notes[k].accidentalOk || ab->notes[k].accidental != p.accidental))
                            continue;
                        ok = true;
                    }
                }
                if (ok && cb && cb->ottaviaOk && ab->ottaviaOk && cb->ottaviaRaw != ab->ottaviaRaw) ok = false;
            } else if (p.kind == 25) {
                size_t laterAdded = 0;
                for (size_t k = i + 1; k < plans.size(); ++k) {
                    const EditPlan &qp = plans[k];
                    if ((qp.kind == 2 || qp.kind == 7 || qp.kind == 8) && !qp.noop &&
                        qp.track == p.track && qp.staff == p.staff && qp.bar == p.bar &&
                        qp.voice == p.voice && qp.beat == p.beat)
                        laterAdded++;
                }
                ok = (ab->notes.size() == laterAdded);
            } else if (p.kind == 26) {
                bool reAdded = false;
                for (size_t k = i + 1; k < plans.size(); ++k) {
                    const EditPlan &qp = plans[k];
                    if (qp.kind == 7 && !qp.noop &&
                        qp.track == p.track && qp.staff == p.staff && qp.bar == p.bar &&
                        qp.voice == p.voice && qp.beat == p.beat && qp.artIndex == p.artIndex) {
                        reAdded = true;
                        break;
                    }
                }
                if (reAdded) {
                    ok = true;
                } else {
                    ok = true;
                    for (size_t k = 0; k < ab->notes.size(); ++k) {
                        if (ab->notes[k].midi == p.origMidi && (int)ab->notes[k].stringNo == p.origString &&
                            ab->notes[k].instrumentArticulation == p.artIndex) {
                            ok = false;
                            break;
                        }
                    }
                }
            } else if (p.kind == 0 || p.kind == 2) {
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if (ab->notes[k].stringNo == (uint32_t)p.newString && ab->notes[k].fret == p.newFret) {
                        if (p.kind == 2 && p.addDead)
                            ok = ab->notes[k].deadOk && ab->notes[k].dead;
                        else
                            ok = true;
                    }
                }
            } else if (p.kind == 1) {
                ok = true;
                for (size_t k = 0; k < ab->notes.size(); ++k)
                    if (ab->notes[k].stringNo == (uint32_t)p.origString && ab->notes[k].fret == p.origFret) ok = false;
            } else if (p.kind == 4) {
                ok = ((int)ab->rhythmValue == p.newRhythmValue);
            } else if (p.kind == 5) {
                ok = ((int)ab->dots == p.newDots);
            } else if (p.kind == 6) {
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if (ab->notes[k].stringNo == (uint32_t)p.newString && ab->notes[k].fret == p.newFret) {
                        ok = !ab->notes[k].tieOrigin && !ab->notes[k].tieDestination;
                    }
                }
            } else if ((p.kind >= 10 && p.kind <= 15) || p.kind == 20 || (p.kind >= 21 && p.kind <= 24)) {
                // task-53/56 notation effect verification against the target note (or beat)
                const NoteSample *tn = nullptr;
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if ((int)ab->notes[k].stringNo == p.origString && ab->notes[k].fret == p.origFret) {
                        tn = &ab->notes[k];
                        break;
                    }
                }
                if (p.kind == 10) {
                    if (tn) {
                        ok = tn->bendedOk && (tn->bended == p.tech.enabled);
                        if (ok && p.tech.enabled) {
                            if (!tn->bendValuesOk) ok = false;
                            else {
                                float want[7] = {p.tech.bendVals[0], p.tech.bendVals[1], p.tech.bendVals[2],
                                                 p.tech.bendVals[3], p.tech.bendVals[4], p.tech.bendVals[5], p.tech.bendVals[6]};
                                float got[7] = {tn->bendOriginValue, tn->bendMiddleValue, tn->bendDestValue,
                                                tn->bendOriginOffset, tn->bendMiddleOffset1, tn->bendMiddleOffset2, tn->bendDestOffset};
                                for (int z = 0; z < 7; ++z) {
                                    float d = want[z] - got[z];
                                    if (d < 0) d = -d;
                                    if (d > 0.01f) ok = false;
                                }
                                if (ok && p.tech.expectBendType >= 0 && tn->bendTypeOk &&
                                    tn->bendType != p.tech.expectBendType)
                                    ok = false;
                            }
                        }
                    }
                } else if (p.kind == 11) {
                    uint32_t wantFlags = 0;
                    for (size_t k = 0; k < p.tech.slideFlags.size(); ++k) wantFlags |= (uint32_t)p.tech.slideFlags[k];
                    if (!p.tech.enabled) wantFlags = 0;
                    if (tn) ok = tn->slideFlagsOk && tn->slideFlags == wantFlags;
                } else if (p.kind == 12) {
                    if (tn) ok = tn->hopoOk && (tn->hopoOrigin == p.tech.enabled);
                } else if (p.kind == 13) {
                    if (tn) ok = tn->palmMutedOk && (tn->palmMuted == p.tech.enabled);
                } else if (p.kind == 14) {
                    if (tn) ok = tn->deadOk && (tn->dead == p.tech.enabled);
                } else if (p.kind == 15) {
                    if (p.tech.scope == "beat") {
                        ok = true;
                        for (size_t k = 0; k < ab->notes.size(); ++k)
                            if (ab->notes[k].tieOrigin != p.tech.tied) ok = false;
                    } else if (tn && p.tech.hasTo) {
                        const BeatSample *dbA = findBeatSample(*after, p.tech.toTrack, p.tech.toStaff,
                                                                p.tech.toBar, p.tech.toVoice, p.tech.toBeat);
                        const BeatSample *dbB = findBeatSample(*cur, p.tech.toTrack, p.tech.toStaff,
                                                                p.tech.toBar, p.tech.toVoice, p.tech.toBeat);
                        const NoteSample *dnA = nullptr;
                        if (dbA) {
                            if (p.tech.toNote >= 0 && (size_t)p.tech.toNote < dbA->notes.size())
                                dnA = &dbA->notes[(size_t)p.tech.toNote];
                            else {
                                for (size_t k = 0; k < dbA->notes.size(); ++k)
                                    if (dbA->notes[k].stringNo == (uint32_t)p.tech.toString &&
                                        dbA->notes[k].fret == p.tech.toFret) { dnA = &dbA->notes[k]; break; }
                            }
                        }
                        bool sizesOk = cb && ab && cb->notes.size() == ab->notes.size();
                        if (sizesOk && dbA && dbB) sizesOk = dbA->notes.size() == dbB->notes.size();
                        // A note-level tie must never clone notes anywhere in the document.
                        if (p.tech.tied && after->totalNotes != cur->totalNotes) sizesOk = false;
                        // Never touch tie flags of OTHER notes in the source/destination beats
                        // (chord-note isolation: e.g. D4 tie must not alter F#4), while exempting
                        // sibling notes explicitly targeted by another tie op in the same batch.
                        auto isTargetedByOtherTie = [&](int tr, int st, int br, int vc, int bt, uint32_t sNo, int fr) -> bool {
                            for (size_t q = 0; q < plans.size(); ++q) {
                                if (q == i) continue;
                                const EditPlan &qp = plans[q];
                                if (qp.kind != 15 || qp.noop || qp.tech.scope == "beat") continue;
                                if (qp.track == tr && qp.staff == st && qp.bar == br && qp.voice == vc && qp.beat == bt &&
                                    qp.origString == (int)sNo && qp.origFret == fr)
                                    return true;
                                if (qp.tech.hasTo && qp.tech.toTrack == tr && qp.tech.toStaff == st &&
                                    qp.tech.toBar == br && qp.tech.toVoice == vc && qp.tech.toBeat == bt &&
                                    qp.tech.toString == (int)sNo && qp.tech.toFret == fr)
                                    return true;
                            }
                            return false;
                        };
                        if (sizesOk && cb && ab) {
                            for (size_t k = 0; k < cb->notes.size(); ++k) {
                                const NoteSample &bn = cb->notes[k];
                                if ((int)bn.stringNo == p.origString && bn.fret == p.origFret) continue;
                                if (isTargetedByOtherTie(p.track, p.staff, p.bar, p.voice, p.beat, bn.stringNo, bn.fret)) continue;
                                const NoteSample *an = nullptr;
                                for (size_t z = 0; z < ab->notes.size(); ++z)
                                    if (ab->notes[z].stringNo == bn.stringNo && ab->notes[z].fret == bn.fret &&
                                        ab->notes[z].midi == bn.midi) { an = &ab->notes[z]; break; }
                                if (!an || an->tieOrigin != bn.tieOrigin || an->tieDestination != bn.tieDestination)
                                    sizesOk = false;
                            }
                        }
                        if (sizesOk && dbB && dbA) {
                            for (size_t k = 0; k < dbB->notes.size(); ++k) {
                                const NoteSample &bn = dbB->notes[k];
                                if ((int)bn.stringNo == p.tech.toString && bn.fret == p.tech.toFret) continue;
                                if (isTargetedByOtherTie(p.tech.toTrack, p.tech.toStaff, p.tech.toBar, p.tech.toVoice, p.tech.toBeat, bn.stringNo, bn.fret)) continue;
                                const NoteSample *an = nullptr;
                                for (size_t z = 0; z < dbA->notes.size(); ++z)
                                    if (dbA->notes[z].stringNo == bn.stringNo && dbA->notes[z].fret == bn.fret &&
                                        dbA->notes[z].midi == bn.midi) { an = &dbA->notes[z]; break; }
                                if (!an || an->tieOrigin != bn.tieOrigin || an->tieDestination != bn.tieDestination)
                                    sizesOk = false;
                            }
                        }
                        if (p.tech.tied)
                            ok = tn->tieOrigin && dnA && dnA->tieDestination && sizesOk;
                        else
                            ok = !tn->tieOrigin && (!dnA || !dnA->tieDestination) && sizesOk;
                    } else {
                        ok = false;
                    }
                } else if (p.kind == 20) {
                    bool en = p.tech.enabled;
                    int iv = p.tech.intVal;
                    bool noteLevel = isFxNoteOpToken(p.op);
                    if (noteLevel) {
                        if (tn) {
                            if (p.op == "let_ring") ok = tn->letRingOk && (tn->letRing == en);
                            else if (p.op == "tapping_right") ok = tn->tappedOk && (tn->tapped == en);
                            else if (p.op == "tapping_left") ok = tn->leftHandTappedOk && (tn->leftHandTapped == en);
                            else if (p.op == "ornament") ok = tn->ornamentOk && tn->ornamentDerivedOk &&
                                (en ? (tn->ornament == iv && tn->hasOrnament) : (tn->ornament == 0 && !tn->hasOrnament));
                            else if (p.op == "vibrato") ok = tn->vibratoOk && tn->vibratoDerivedOk &&
                                (en ? (tn->vibrato == iv && tn->hasVibrato) : (tn->vibrato == 0 && !tn->hasVibrato));
                            else if (p.op == "pick_scrape") {
                                uint32_t want = en ? (p.tech.mode == "down" ? 0x40u : 0x80u) : 0u;
                                ok = tn->slideFlagsOk && ((tn->slideFlags & 0xC0u) == want);
                            }
                            else if (p.op == "harmonic") ok = tn->harmonicOk && (tn->isHarmonic == en) && (!en || tn->harmonicType == iv);
                            else if (p.op == "trill") {
                                int tm = p.origMidi - p.origFret + p.tech.trillFret;
                                if (tm < 0) tm = 0;
                                ok = tn->trillOk && (tn->isTrilled == en) && (!en || tn->trillMidi == (uint32_t)tm);
                            }
                        }
                    } else if (ab) {
                        if (p.op == "pick_stroke") ok = ab->pickStrokeOk && ab->pickStrokedOk &&
                            (ab->pickStroked == en) && (!en || ab->pickStroke == iv);
                        else if (p.op == "golpe") ok = ab->golpeOk && ab->hasGolpeOk &&
                            (ab->hasGolpe == en) && (!en || ab->golpe == iv);
                        else if (p.op == "fadding") ok = ab->faddingOk && ab->hasFaddingOk &&
                            (ab->hasFadding == en) && (!en || ab->fadding == iv);
                        else if (p.op == "wah") ok = ab->wahOk && ab->hasWahOk &&
                            (ab->hasWah == en) && (!en || ab->wah == iv);
                        else if (p.op == "slashed") ok = ab->slashedOk && (ab->slashed == en);
                        else if (p.op == "timer") ok = ab->hasTimerOk && (ab->hasTimer == en);
                        else if (p.op == "slap") ok = ab->slappedOk && (ab->slapped == en);
                        else if (p.op == "pop") ok = ab->poppedOk && (ab->popped == en);
                        else if (p.op == "wide_vibrato") ok = ab->wideVibratoOk && ab->hasWideVibratoOk &&
                            (ab->hasWideVibrato == en) && (!en || ab->wideVibrato == iv);
                        else if (p.op == "beat_legato") ok = ab->legatoOk && (ab->legatoOrigin == en);
                        else if (p.op == "arpeggio") ok = ab->hasArpeggioOk && (ab->hasArpeggio == en);
                        else if (p.op == "brush") ok = ab->isBrushedOk && (ab->isBrushed == en);
                        else if (p.op == "rasgueado") ok = ab->hasRasgueadoOk && (ab->hasRasgueado == en);
                        else if (p.op == "tremolo_picking") ok = ab->tremoloOk && (ab->hasTremolo == en);
                        else if (p.op == "whammy") ok = ab->whammyOk && (ab->hasWhammyBar == en);
                        else if (p.op == "dead_slapped") ok = ab->deadOk && (ab->deadSlapped == en);
                        else if (isPatternOpToken(p.op)) {
                            ok = true;
                            for (int g = 0; g < p.tech.patternBeatCount; ++g) {
                                if (!findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat + g)) {
                                    ok = false; break;
                                }
                            }
                        }
                    }
                } else if (p.kind == 21) {
                    ok = ab && ab->dynamicOk && ab->dynamicRaw == p.tech.dynamicVal;
                } else if (p.kind == 22) {
                    bool wantHas = !p.tech.text.empty();
                    ok = ab && ab->hasFreeText == wantHas && ab->freeText == p.tech.text;
                } else if (p.kind == 23) {
                    int want = 0;
                    if (p.tech.enabled) {
                        std::string m = p.tech.mode;
                        want = (m == "on_beat" || m == "onbeat") ? 1 : 2;
                    }
                    ok = ab && ab->graceTypeOk && ab->graceType == want;
                } else if (p.kind == 24) {
                    // B-001 postcheck: direct bytes +0x08/+0x09 == (num,den), +0x0a/+0x0b == (0,0),
                    // exact duration, rhythmName, note/rest count, and bar/voice total == S_expected.
                    ok = true;
                    for (int g = 0; g < p.tech.tupletBeatCount; ++g) {
                        const BeatSample *gab = findBeatSample(*after, p.track, p.staff, p.bar, p.voice, p.beat + g);
                        const BeatSample *gcb = findBeatSample(*cur, p.track, p.staff, p.bar, p.voice, p.beat + g);
                        if (!gab || !gcb) { ok = false; break; }
                        BeatTupletBytes tb = readBeatTupletBytesDirect(w.gpcoreBase, gab->beatPtr);
                        if (!tb.ok || tb.pNum != (uint8_t)p.tech.tupletNum || tb.pDen != (uint8_t)p.tech.tupletDen ||
                            tb.sNum != 0 || tb.sDen != 0 || tb.secActive) { ok = false; break; }
                        if (!gab->hasTuplet || gab->tupletNum != (uint8_t)p.tech.tupletNum ||
                            gab->tupletDen != (uint8_t)p.tech.tupletDen || gab->hasSecondaryTuplet) { ok = false; break; }
                        Rat64 expDur = Rat64(gcb->durationNum, gcb->durationDen) * Rat64(p.tech.tupletDen, p.tech.tupletNum);
                        if (Rat64(gab->durationNum, gab->durationDen) != expDur) { ok = false; break; }
                        if (gab->rhythmName != gcb->rhythmName) { ok = false; break; }
                        if (gab->rest != gcb->rest || gab->notes.size() != gcb->notes.size()) { ok = false; break; }
                    }
                    if (ok) {
                        Rat64 sumAfter(0, 1);
                        for (size_t k = 0; k < after->beats.size(); ++k) {
                            const BeatSample &sb = after->beats[k];
                            if ((int)sb.track == p.track && (int)sb.staff == p.staff &&
                                (int)sb.bar == p.bar && (int)sb.voice == p.voice)
                                sumAfter = sumAfter + Rat64(sb.durationNum, sb.durationDen);
                        }
                        Rat64 sExp(p.tech.tupletExpectedNum, p.tech.tupletExpectedDen);
                        if (sumAfter != sExp) ok = false;
                    }
                }
            } else { // kind 3: set_note to another string
                bool hasNew = false, hasOld = false;
                for (size_t k = 0; k < ab->notes.size(); ++k) {
                    if (ab->notes[k].stringNo == (uint32_t)p.newString && ab->notes[k].fret == p.newFret) hasNew = true;
                    if (ab->notes[k].stringNo == (uint32_t)p.origString && ab->notes[k].fret == p.origFret) hasOld = true;
                }
                ok = hasNew && !hasOld;
            }
            if (ok && cb) {
                // P1-2/P1-3: fail-closed hidden-field preservation for every target Beat.
                bool dynOverride = (p.kind == 21);
                if (!dynOverride) {
                    for (size_t q = 0; q < plans.size(); ++q) {
                        const EditPlan &sp = plans[q];
                        if (sp.kind == 21 && sp.track == p.track && sp.staff == p.staff &&
                            sp.bar == p.bar && sp.voice == p.voice && sp.beat == p.beat) { dynOverride = true; break; }
                    }
                }
                if (!dynOverride && cb->dynamicOk && ab->dynamicOk && cb->dynamicRaw != ab->dynamicRaw) ok = false;
                if (cb->ottaviaOk && ab->ottaviaOk && cb->ottaviaRaw != ab->ottaviaRaw) ok = false;
                if (cb->soundIndexOk && ab->soundIndexOk && cb->soundIndex != ab->soundIndex) ok = false;
                if (!(p.kind == 20 && p.op == "beat_legato") && cb->legatoOk && ab->legatoOk &&
                    (cb->legatoOrigin != ab->legatoOrigin || cb->legatoDestination != ab->legatoDestination))
                    ok = false;
                // Note: beat-level dead/deadSlapped are derived from rest/note state in GP8
                // (a rest Beat reports dead=true, a Beat with a note reports dead=false), so
                // they are intentionally NOT compared here.
            }
        }
        p.applied = ok;
        p.result = ok ? "applied" : "not_applied";
        if (ok) appliedCount++;
        else if (verifyFailIndex < 0) verifyFailIndex = (int)i;
    }

    if (verifyFailIndex >= 0) {
        // Never leave a half-applied request behind: roll back everything this
        // request added (content macro + structure commands).
        const EditPlan &fp = plans[(size_t)verifyFailIndex];
        std::string vdetail = "edit[" + std::to_string(verifyFailIndex) + "] op=" + fp.op +
                              " track=" + std::to_string(fp.track) +
                              " staff=" + std::to_string(fp.staff) +
                              " bar=" + std::to_string(fp.bar) +
                              " voice=" + std::to_string(fp.voice) +
                              " beat=" + std::to_string(fp.beat);
        if (fp.kind == 15 && fp.tech.toBar != fp.bar)
            vdetail += " (cross-bar tie to bar=" + std::to_string(fp.tech.toBar) +
                       " beat=" + std::to_string(fp.tech.toBeat) +
                       "; hint: split cross-bar tie into its own Pass-2 batch)";
        std::string o = "{\"ok\":false,\"cmd\":\"apply_edits\",\"error\":\"verification_failed\",\"detail\":";
        appendJsonString(o, vdetail);
        o += ",\"firstBadEditIndex\":" +
             std::to_string(verifyFailIndex) + ",\"applied_count\":" + std::to_string(appliedCount) +
             ",\"structure_applied\":" + std::to_string(structureApplied);
        if (fp.kind != 9) {
            const BeatSample *fab = findBeatSample(*after, fp.track, fp.staff, fp.bar, fp.voice, fp.beat);
            const BeatSample *fcb = findBeatSample(*cur, fp.track, fp.staff, fp.bar, fp.voice, fp.beat);
            o += ",\"op\":";
            appendJsonString(o, fp.op);
            o += ",\"kind\":" + std::to_string(fp.kind);
            o += ",\"cb\":";
            o += fcb ? ("{\"dyn\":" + jsonOptInt(fcb->dynamicOk, fcb->dynamicRaw) +
                        ",\"ott\":" + jsonOptInt(fcb->ottaviaOk, fcb->ottaviaRaw) +
                        ",\"sound\":" + jsonOptInt(fcb->soundIndexOk, fcb->soundIndex) +
                        ",\"legato\":" + (fcb->legatoOk ? (fcb->legatoOrigin || fcb->legatoDestination ? "true" : "false") : "null") +
                        ",\"dead\":" + (fcb->deadOk ? (fcb->dead ? "true" : "false") : "null") + "}") : std::string("null");
            if (fp.kind == 15) {
                const BeatSample *dbg = fab;
                const NoteSample *sn = nullptr;
                if (dbg) for (size_t k = 0; k < dbg->notes.size(); ++k)
                    if ((int)dbg->notes[k].stringNo == fp.origString && dbg->notes[k].fret == fp.origFret) { sn = &dbg->notes[k]; break; }
                const BeatSample *ddb = findBeatSample(*after, fp.tech.toTrack, fp.tech.toStaff,
                                                        fp.tech.toBar, fp.tech.toVoice, fp.tech.toBeat);
                const NoteSample *dn = nullptr;
                if (ddb) {
                    if (fp.tech.toNote >= 0 && (size_t)fp.tech.toNote < ddb->notes.size())
                        dn = &ddb->notes[(size_t)fp.tech.toNote];
                    else for (size_t k = 0; k < ddb->notes.size(); ++k)
                        if (ddb->notes[k].stringNo == (uint32_t)fp.tech.toString && ddb->notes[k].fret == fp.tech.toFret) { dn = &ddb->notes[k]; break; }
                }
                o += ",\"tieActual\":{\"srcOrigin\":" + std::string(sn && sn->tieOrigin ? "true" : "false") +
                     ",\"srcDest\":" + std::string(sn && sn->tieDestination ? "true" : "false") +
                     ",\"dstOrigin\":" + std::string(dn && dn->tieOrigin ? "true" : "false") +
                     ",\"dstDest\":" + std::string(dn && dn->tieDestination ? "true" : "false") +
                     ",\"totalNotes\":" + std::to_string((unsigned long long)after->totalNotes) + "}";
            }
            o += ",\"ab\":";
            o += fab ? ("{\"dyn\":" + jsonOptInt(fab->dynamicOk, fab->dynamicRaw) +
                        ",\"ott\":" + jsonOptInt(fab->ottaviaOk, fab->ottaviaRaw) +
                        ",\"sound\":" + jsonOptInt(fab->soundIndexOk, fab->soundIndex) +
                        ",\"legato\":" + (fab->legatoOk ? (fab->legatoOrigin || fab->legatoDestination ? "true" : "false") : "null") +
                        ",\"dead\":" + (fab->deadOk ? (fab->dead ? "true" : "false") : "null") +
                        ",\"notes\":" + std::to_string((unsigned long long)fab->notes.size()) + "}") : std::string("null");
        }
        o += "}";
        return withRollback(o);
    }

    // F11: restore the cursor's nextInsert* template values (createBeat/setBeatRhythm
    // read or mutate them) and verify the restoration.
    CursorState cursorWrites, cursorAfterRestore;
    std::string cdWrites, cdAfter;
    bool cWritesOk = captureCursorState(w, cursorWrites, cdWrites);
    bool cursorRestored = false;
    if (cursorCaptured) {
        std::string cdRestore;
        try { cursorRestored = restoreCursorState(w, cursorBefore, cdRestore); } catch (...) {}
        captureCursorState(w, cursorAfterRestore, cdAfter);
    }
    bool cursorMatch = cursorCaptured && cursorRestored && cursorStateSame(cursorBefore, cursorAfterRestore);

    // 8) Build the response.
    double msVerify = qpcMs(tVerify0, qpcNow());
    int64_t tSer0 = qpcNow();
    unsigned stepsAdded = g_tx.structureUndoSteps + g_tx.contentCommitted;
    unsigned contentSteps = (commandCount > 0) ? 1u : 0u;
    unsigned structureSteps = g_tx.structureUndoSteps;
    rec.undoSteps = stepsAdded;
    rec.undoCountAfter = undoAfter;
    rec.revisionAfter = after->revision;
    rec.completed = true;
    rec.inFlight = false;
    rec.uncertain = false;
    rec.failed = false;
    rec.outcome = "committed";
    recordRequestProgress(req.requestId, rec);

    bool effBeforeOk = cursorCaptured && cursorBefore.effectiveSoundOk;
    bool effAfterOk = cursorCaptured && cursorAfterRestore.effectiveSoundOk;
    bool effSame = effBeforeOk && effAfterOk && cursorBefore.effectiveSound == cursorAfterRestore.effectiveSound;
    unsigned undoRemaining = maximumUndo > undoAfter ? (maximumUndo - undoAfter) : 0;
    const bool compactResp = (req.responseMode == "compact");

    std::string o = "{\"ok\":true,\"cmd\":\"apply_edits\"";
    if (compactResp) {
        o += ",\"response_mode\":\"compact\"";
    } else {
        o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
        appendJsonString(o, kDllVersion);
    }
    o += ",\"pid\":" + std::to_string((unsigned long)GetCurrentProcessId());
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"requestId\":";
    appendJsonString(o, req.requestId);
    o += ",\"undoPolicy\":";
    appendJsonString(o, req.undoPolicy);
    o += ",\"applied_count\":" + std::to_string(appliedCount);
    o += ",\"noop_count\":" + std::to_string(noopCount);
    o += ",\"structure_applied\":" + std::to_string(structureApplied);
    o += ",\"structure_ops_total\":" + std::to_string((unsigned long long)effStructOps.size());
    o += ",\"structure_waves\":" + std::to_string((unsigned long long)waves.size());
    o += ",\"total_applied\":" + std::to_string(appliedCount + structureApplied);
    if (!compactResp) {
        o += ",\"structure_commands\":" + std::to_string((unsigned long long)g_tx.structureCommands);
        o += ",\"structure_wave_steps\":" + std::to_string((unsigned long)structureSteps);
        o += ",\"structure_sound_effective\":";
        if (hasStructureCreate)
            o += structureSoundKnown ? std::to_string((unsigned long)structureSoundEffective) : std::string("null");
        else
            o += "null";
        o += ",\"structure_sound_policy\":\"create_beat requires effective nextInsertSound()==0 (selection-dependent; otherwise fail-closed)\"";
        o += ",\"hidden_fields_in_revision\":true";
        o += ",\"content_macro_commands\":" + std::to_string((unsigned long long)commandCount);
        o += ",\"phases\":[{\"name\":\"structure\",\"ops\":" + std::to_string(structureApplied) +
             ",\"waves\":" + std::to_string((unsigned long long)waves.size()) +
             ",\"undo_steps_added\":" + std::to_string(structureSteps) +
             "},{\"name\":\"content\",\"edits\":" + std::to_string(appliedCount) +
             ",\"undo_steps_added\":" + std::to_string(contentSteps) + "}]";
        o += ",\"cursor\":{\"captured\":";
        o += cursorCaptured ? "true" : "false";
        o += ",\"restored\":";
        o += cursorRestored ? "true" : "false";
        o += ",\"matches_before\":";
        o += cursorMatch ? "true" : "false";
        o += ",\"raw_matches_before\":";
        o += cursorMatch ? "true" : "false";
        o += ",\"effective_sound_before\":";
        o += effBeforeOk ? std::to_string((unsigned long)cursorBefore.effectiveSound) : std::string("null");
        o += ",\"effective_sound_after\":";
        o += effAfterOk ? std::to_string((unsigned long)cursorAfterRestore.effectiveSound) : std::string("null");
        o += ",\"effective_sound_matches\":";
        o += effSame ? "true" : "false";
        o += ",\"selection_restored\":false";
        o += ",\"defaults_applied\":";
        o += cursorCaptured ? "true" : "false";
        o += ",\"before\":";
        o += cursorStateJson(cursorBefore);
        o += ",\"after_writes\":";
        o += cWritesOk ? cursorStateJson(cursorWrites) : std::string("null");
        o += ",\"after_restore\":";
        o += cursorCaptured ? cursorStateJson(cursorAfterRestore) : std::string("null");
        o += "}";
    } else {
        o += ",\"cursor_summary\":{\"captured\":";
        o += cursorCaptured ? "true" : "false";
        o += ",\"restored\":";
        o += cursorRestored ? "true" : "false";
        o += ",\"matches_before\":";
        o += cursorMatch ? "true" : "false";
        o += ",\"effective_sound_matches\":";
        o += effSame ? "true" : "false";
        o += "}";
    }
    o += ",\"before_revision\":";
    appendJsonString(o, before->revision);
    o += ",\"new_revision\":";
    appendJsonString(o, after->revision);
    o += ",\"revision_changed\":";
    o += (before->revision != after->revision) ? "true" : "false";
    o += ",\"undo_steps_added\":" + std::to_string((unsigned long)stepsAdded);
    o += ",\"undo_steps_planned\":" + std::to_string((unsigned long)plannedMax);
    o += ",\"undo_steps_expected\":" + std::to_string((long long)structureSteps + (long long)contentSteps);
    o += ",\"undo_count_before\":" + std::to_string((unsigned long)undoCountStart);
    o += ",\"undo_count\":" + std::to_string((unsigned long)undoAfter);
    o += ",\"maximum_undo\":" + std::to_string((unsigned long)maximumUndo);
    o += ",\"undo_remaining\":" + std::to_string((unsigned long)undoRemaining);
    o += ",\"undo_low_warning\":" + std::string(undoRemaining <= 10 ? "true" : "false");
    o += ",\"transaction_state\":\"committed\"";
    o += ",\"redo_count\":" + std::to_string((unsigned long)redoAfter);
    o += ",\"undo_available\":";
    o += wrUndoAvailable(w) ? "true" : "false";
    o += ",\"redo_available\":";
    o += wrRedoAvailable(w) ? "true" : "false";
    o += ",\"after_snap_mode\":";
    o += afterUsedPartial ? "\"partial\"" : "\"full\"";
    if (!compactResp) {
        o += ",\"normalized_side_effects\":{\"filtered_empty_placeholder_beats_before\":";
        o += std::to_string((unsigned long)before->filteredEmptyPlaceholderBeats);
        o += ",\"filtered_empty_placeholder_beats_after\":";
        o += std::to_string((unsigned long)after->filteredEmptyPlaceholderBeats);
        o += "}";
    }
    o += ",\"backup_id\":";
    appendJsonString(o, bk.id);
    o += ",\"backup_level\":";
    appendJsonString(o, bk.level);
    o += ",\"backup_path\":";
    appendJsonString(o, bk.path);
    if (!bk.sha256.empty()) {
        o += ",\"backup_sha256\":";
        appendJsonString(o, bk.sha256);
    }
    if (compactResp) {
        size_t userEditCount = 0;
        for (size_t i = 0; i < plans.size(); ++i)
            if (plans[i].kind != 9) userEditCount++;
        o += ",\"diff_summary\":{\"changeCount\":" + std::to_string((unsigned long long)sink.items.size()) +
             ",\"totalChanges\":" + std::to_string((unsigned long long)sink.total) +
             ",\"truncated\":" + (sink.truncated ? "true" : "false") + "}";
        o += ",\"edit_results_count\":" + std::to_string((unsigned long long)userEditCount);
    } else {
        o += ",\"backup_detail\":";
        appendJsonString(o, bk.detail);
        o += ",\"before_after_diff\":{\"changeCount\":" + std::to_string((unsigned long long)sink.items.size()) +
             ",\"totalChanges\":" + std::to_string((unsigned long long)sink.total) +
             ",\"truncated\":" + (sink.truncated ? "true" : "false") + ",\"changes\":[";
        for (size_t i = 0; i < sink.items.size(); ++i) {
            if (i) o += ",";
            o += changeToJson(sink.items[i]);
        }
        o += "]},\"readback\":[";
        bool firstRb = true;
        for (size_t i = 0; i < plans.size(); ++i) {
            const BeatSample *ab = findBeatSample(*after, plans[i].track, plans[i].staff, plans[i].bar, plans[i].voice, plans[i].beat);
            if (!ab) continue;
            bool dup = false;
            for (size_t k = 0; k < i; ++k) {
                if (plans[k].track == plans[i].track && plans[k].staff == plans[i].staff &&
                    plans[k].bar == plans[i].bar && plans[k].voice == plans[i].voice && plans[k].beat == plans[i].beat)
                    dup = true;
            }
            if (dup) continue;
            if (!firstRb) o += ",";
            firstRb = false;
            o += beatReadbackJson(*after, *ab);
        }
        o += "],\"edit_results\":[";
        bool firstEr = true;
        for (size_t i = 0; i < plans.size(); ++i) {
            const EditPlan &p = plans[i];
            if (p.kind == 9)
                continue; // internal dynamic guard, not a user edit
            if (!firstEr) o += ",";
            firstEr = false;
            o += "{\"index\":" + std::to_string(p.editIndex);
            o += ",\"op\":";
            appendJsonString(o, p.op);
            o += ",\"location\":{\"track\":" + std::to_string(p.track) + ",\"staff\":" + std::to_string(p.staff) +
                 ",\"bar\":" + std::to_string(p.bar) + ",\"voice\":" + std::to_string(p.voice) +
                 ",\"beat\":" + std::to_string(p.beat) + ",\"note\":" + std::to_string(p.note) + "}";
            o += ",\"string\":" + std::to_string(p.newString);
            o += ",\"fret\":" + std::to_string(p.newFret);
            if (p.kind == 4) o += ",\"rhythmValue\":" + std::to_string(p.newRhythmValue);
            if (p.kind == 5) o += ",\"dots\":" + std::to_string(p.newDots);
            if (p.kind == 7 || p.kind == 8) o += ",\"midi\":" + std::to_string(p.newMidi);
            if (p.kind == 7) {
                o += ",\"articulation\":" + std::to_string(p.artIndex);
                o += ",\"element\":" + std::to_string((unsigned long)p.artElement);
                o += ",\"resultingMidi\":" + std::to_string(p.artEndMidi);
            }
            if (p.kind == 8) o += ",\"accidental\":" + std::to_string(p.accidental);
            if (p.kind >= 10 && p.kind <= 15) {
                o += ",\"technique\":true";
                o += ",\"enabled\":";
                o += p.tech.enabled ? "true" : "false";
                if (p.kind == 10) {
                    o += ",\"mode\":";
                    appendJsonString(o, p.tech.hasMode ? p.tech.mode : std::string("bend"));
                    o += ",\"semitones\":" + std::to_string(p.tech.hasSemitones ? p.tech.semitones : 1.0);
                    o += ",\"points\":" + std::to_string((unsigned long long)p.tech.points.size());
                } else if (p.kind == 11) {
                    o += ",\"types\":[";
                    for (size_t z = 0; z < p.tech.types.size(); ++z) {
                        if (z) o += ",";
                        appendJsonString(o, p.tech.types[z]);
                    }
                    o += "]";
                } else if (p.kind == 12) {
                    o += ",\"preview\":";
                    o += p.tech.preview ? "true" : "false";
                } else if (p.kind == 15) {
                    o += ",\"tied\":";
                    o += p.tech.tied ? "true" : "false";
                    o += ",\"scope\":";
                    appendJsonString(o, p.tech.scope.empty() ? std::string("note") : p.tech.scope);
                }
            }
            if (p.origMidi >= 0) {
                o += ",\"before\":{\"midi\":" + std::to_string(p.origMidi) + ",\"string\":" +
                     std::to_string(p.origString) + ",\"fret\":" + std::to_string(p.origFret) + "}";
            }
            o += ",\"result\":";
            appendJsonString(o, p.result);
            o += "}";
        }
        o += "]";
    }
    {
        double msSerialize = qpcMs(tSer0, qpcNow());
        double msTotal = qpcMs(tTotal0, qpcNow());
        char tbuf[256];
        sprintf_s(tbuf, sizeof(tbuf),
                  ",\"timing_ms\":{\"before_snap\":%.1f,\"backup\":%.1f,\"execute\":%.1f,"
                  "\"after_snap\":%.1f,\"verify\":%.1f,\"serialize\":%.1f,\"total\":%.1f}",
                  msBeforeSnap, msBackup, msExecute, msAfterSnap, msVerify, msSerialize, msTotal);
        o += tbuf;
    }
    o += ",\"warnings\":[";
    bool firstW = true;
    auto addWarn = [&](const std::string &wmsg) {
        if (!firstW) o += ",";
        firstW = false;
        appendJsonString(o, wmsg);
    };
    if (bk.level != "full_file")
        addWarn("backup_level=" + bk.level + ": backup is the on-disk .gp only; dirty state is not verified and "
                "unsaved in-memory edits are not included");
    int internalCount = 0;
    for (size_t i = 0; i < plans.size(); ++i)
        if (plans[i].kind == 9) internalCount++;
    if (appliedCount != (int)(plans.size() - noopCount - internalCount))
        addWarn("some_edits_not_applied: inspect edit_results and before_after_diff");
    if (!req.structureOps.empty() && bk.level != "full_file")
        addWarn("structure_write_backup=disk_file_only: the backup is the last saved .gp, not the in-memory state; "
                "the undo stack is the primary rollback for this structural request");
    if (req.undoPolicy == "two_phase" && req.structureOps.size() >= 69)
        addWarn("structure_ops_ge69_consider_two_phase_waves: request has >=69 structure commands; "
                "two_phase consumes one undo slot per op, consider two_phase_waves to group cross-bar ops");
    if (!cursorCaptured)
        addWarn("cursor_not_captured: nextInsert* template values could not be read before the write; "
                "cursor isolation was not verified for this request");
    else if (!cursorMatch)
        addWarn("cursor_restore_failed: cursor nextInsert* values after the write differ from the pre-write snapshot "
                "even after restoration");
    // task-50: bar_duration_mismatch warning only (never rejects the write)
    if (after) {
        for (size_t i = 0; i < after->barDurationChecks.size(); ++i) {
            const BarDurationCheck &c = after->barDurationChecks[i];
            if (!c.mismatch)
                continue;
            bool tIn = req.allTracks;
            if (!tIn) {
                for (size_t k = 0; k < req.tracks.size(); ++k)
                    if (req.tracks[k] == (int)c.track) { tIn = true; break; }
            }
            if (!tIn || (int)c.bar < req.barFrom || (int)c.bar > req.barTo)
                continue;
            bool sIn = req.allStaffs;
            if (!sIn) {
                for (size_t k = 0; k < req.staffs.size(); ++k)
                    if (req.staffs[k] == (int)c.staff) { sIn = true; break; }
            }
            if (!sIn)
                continue;
            bool vIn = req.allVoices;
            if (!vIn) {
                for (size_t k = 0; k < req.voices.size(); ++k)
                    if (req.voices[k] == (int)c.voice) { vIn = true; break; }
            }
            if (!vIn)
                continue;
            addWarn("bar_duration_mismatch: bar=" + std::to_string((unsigned long)c.bar) +
                    " track=" + std::to_string((unsigned long)c.track) +
                    " staff=" + std::to_string((unsigned long)c.staff) +
                    " voice=" + std::to_string((unsigned long)c.voice) +
                    " durationSum=" + std::to_string((long long)c.sumNum) + "/" + std::to_string((long long)c.sumDen) +
                    " theory=" + std::to_string((long long)c.theoryNum) + "/" + std::to_string((long long)c.theoryDen) +
                    " reason=" + c.reason);
        }
    }
    o += "]}";

    if (cursorCaptured) {
        cursorStateReset(w, cursorBefore);
        cursorStateReset(w, cursorWrites);
        cursorStateReset(w, cursorAfterRestore);
    }
    g_macroGuard.phase = 0;
    g_tx.phase = 0;
    g_tx.active = false;
    cacheApplyResult(req.requestId, req.rawKey, curDoc, before->revision, after->revision, "committed", o);
    return o;
}

// ------------------------------------------------------------ undo/redo/state/backup

static std::string doStackOp(const std::string &docId, const char *cmdName, int mode,
                             int steps = 1, const std::string &undoRequestId = std::string())
{
    // mode: 0 = undo, 1 = redo, 2 = state only.
    // mode 0 with undoRequestId: whole-request rollback via the apply_edits request record
    // (undoes exactly the recorded number of steps if the CommandStack still matches).
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson(cmdName, "no_active_document", ci.error);
    if (ci.viewCount > 1 && !ci.viewCurrent)
        return errorJson(cmdName, "no_active_document", "no_current_document_view");
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (curDoc != docId) {
        std::string o = "{\"ok\":false,\"cmd\":";
        appendJsonString(o, cmdName);
        o += ",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, docId);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, curDoc);
        o += "}";
        return o;
    }
    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson(cmdName, "write_ctx_failed", werr);

    if (mode == 2) {
        int32_t md = readMacroDepth((uintptr_t)w.commandStack);
        bool suspectBefore = g_stackSuspect;
        if (g_stackSuspect && md == 0) g_stackSuspect = false; // explicit operator stack check clears the gate
        std::string o = "{\"ok\":true,\"cmd\":";
        appendJsonString(o, cmdName);
        o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
        appendJsonString(o, kDllVersion);
        o += ",\"documentId\":";
        appendJsonString(o, curDoc);
        o += ",\"undoCount\":" + std::to_string((unsigned long)wrUndoCount(w));
        o += ",\"redoCount\":" + std::to_string((unsigned long)wrRedoCount(w));
        o += ",\"maximumUndo\":" + std::to_string((unsigned long)wrMaximumUndo(w));
        o += ",\"undoAvailable\":";
        o += wrUndoAvailable(w) ? "true" : "false";
        o += ",\"redoAvailable\":";
        o += wrRedoAvailable(w) ? "true" : "false";
        o += ",\"macroDepth\":" + std::to_string((long)md);
        o += ",\"stackSuspectBefore\":";
        o += suspectBefore ? "true" : "false";
        o += ",\"stackSuspectAfter\":";
        o += g_stackSuspect ? "true" : "false";
        o += "}";
        return o;
    }
    if (g_stackSuspect)
        return errorJson(cmdName, "stack_state_suspect",
                         "a previous SEH recovery could not prove a clean macro stack; call gp8_stack_state "
                         "(macroDepth must be 0) before writing again");

    bool useRequest = (mode == 0 && !undoRequestId.empty());
    unsigned requested = 0;
    RequestUndoRecord rec;
    {
        unsigned avail = (mode == 0) ? wrUndoCount(w) : wrRedoCount(w);
        bool can = (mode == 0) ? wrUndoAvailable(w) : wrRedoAvailable(w);
        if (useRequest) {
            if (!findRequestRecord(undoRequestId, rec)) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"unknown_request\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"undoCount\":" + std::to_string((unsigned long)avail) + "}";
                return o;
            }
            if (rec.docId != curDoc) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"document_id_mismatch\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"recordDocumentId\":";
                appendJsonString(o, rec.docId);
                o += ",\"currentDocumentId\":";
                appendJsonString(o, curDoc);
                o += "}";
                return o;
            }
            if (rec.inFlight) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"request_in_flight\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"note\":\"request is still in flight; do not undo/retry blindly\"}";
                return o;
            }
            if (rec.uncertain) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"request_uncertain\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"outcome\":";
                appendJsonString(o, rec.outcome);
                o += ",\"undo_steps_recorded\":" + std::to_string((unsigned long)rec.undoSteps);
                o += ",\"note\":\"this request ended in an uncertain transaction state; inspect the score/stack "
                     "and roll back manually with gp8_undo {steps:N} if needed\"}";
                return o;
            }
            if (rec.failed && rec.undoSteps == 0) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"nothing_to_undo\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"outcome\":";
                appendJsonString(o, rec.outcome);
                o += ",\"note\":\"this request was already rolled back or rejected\"}";
                return o;
            }
            if (rec.undoHistoryInvalidated)
                return errorJson(cmdName, "undo_conflict", "request predates a clear_undo operation");
            // Stale-revision guard must run BEFORE the stack-depth conflict check: a later
            // write (B) both moves the revision and adds an undo step, and callers expect
            // undo_revision_mismatch for that case (B stays intact, nothing is undone).
            if (!rec.revisionAfter.empty()) {
                std::shared_ptr<Snapshot> revSnap = makeSnapshot();
                if (revSnap && revSnap->ok && revSnap->revision != rec.revisionAfter) {
                    std::string o = "{\"ok\":false,\"cmd\":";
                    appendJsonString(o, cmdName);
                    o += ",\"error\":\"undo_revision_mismatch\",\"request_id\":";
                    appendJsonString(o, undoRequestId);
                    o += ",\"recordedRevisionAfter\":";
                    appendJsonString(o, rec.revisionAfter);
                    o += ",\"currentRevision\":";
                    appendJsonString(o, revSnap->revision);
                    o += ",\"note\":\"document revision changed after this request; refusing whole-request rollback to avoid undoing later edits\"}";
                    return o;
                }
            }
            unsigned expected = rec.undoCountBefore + rec.undoSteps;
            if (avail != expected) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"undo_conflict\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += ",\"undo_count_before\":" + std::to_string((unsigned long)rec.undoCountBefore);
                o += ",\"undo_steps_recorded\":" + std::to_string((unsigned long)rec.undoSteps);
                o += ",\"undo_count_expected\":" + std::to_string((unsigned long)expected);
                o += ",\"undo_count_now\":" + std::to_string((unsigned long)avail);
                o += ",\"note\":\"CommandStack changed after this request; refusing whole-request rollback\"}";
                return o;
            }
            requested = rec.undoSteps;
            if (requested == 0) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":\"nothing_to_undo\",\"request_id\":";
                appendJsonString(o, undoRequestId);
                o += "}";
                return o;
            }
        } else {
            if (steps < 1) steps = 1;
            requested = (unsigned)steps;
            if (!can || requested > avail) {
                std::string o = "{\"ok\":false,\"cmd\":";
                appendJsonString(o, cmdName);
                o += ",\"error\":";
                appendJsonString(o, mode == 0 ? "insufficient_undo_steps" : "insufficient_redo_steps");
                o += ",\"requested_steps\":" + std::to_string(requested);
                o += ",\"available\":" + std::to_string((unsigned long)avail);
                o += "}";
                return o;
            }
        }
    }

    std::shared_ptr<Snapshot> before = makeSnapshot();
    if (!before || !before->ok)
        return errorJson(cmdName, "snapshot_failed", before ? before->error : "null_snapshot");
    // Lightweight stale-revision guard on the request_id rollback path: if the document
    // revision moved after this request committed (e.g. a human edit landed on top), the
    // stack-depth check alone can be fooled; refuse instead of undoing later edits.
    if (useRequest && !rec.revisionAfter.empty() && before->revision != rec.revisionAfter) {
        std::string o = "{\"ok\":false,\"cmd\":";
        appendJsonString(o, cmdName);
        o += ",\"error\":\"undo_revision_mismatch\",\"request_id\":";
        appendJsonString(o, undoRequestId);
        o += ",\"recordedRevisionAfter\":";
        appendJsonString(o, rec.revisionAfter);
        o += ",\"currentRevision\":";
        appendJsonString(o, before->revision);
        o += ",\"note\":\"document revision changed after this request; refusing whole-request rollback to avoid undoing later edits\"}";
        return o;
    }
    // F11 extension: CommandStack undo/redo restores a model snapshot that includes the
    // cursor's nextInsert* template values captured when a command was initialized
    // (e.g. the rest beat's dynamic we set for the content write). Preserve the user's
    // pre-undo/redo raw template values across undo/redo as well.
    CursorState stackCursor;
    std::string stackCursorDet;
    bool stackCursorOk = captureCursorState(w, stackCursor, stackCursorDet);
    unsigned undoBefore = wrUndoCount(w);
    unsigned redoBefore = wrRedoCount(w);
    unsigned done = 0;
    std::string loopErr;
    for (unsigned k = 0; k < requested; ++k) {
        bool can = (mode == 0) ? wrUndoAvailable(w) : wrRedoAvailable(w);
        if (!can) {
            loopErr = "stack_unavailable_after_" + std::to_string(done);
            break;
        }
        try {
            if (mode == 0) wrUndo(w); else wrRedo(w);
            done++;
        } catch (const std::exception &ex) {
            loopErr = std::string("stack_exception: ") + ex.what();
            break;
        } catch (...) {
            loopErr = "stack_exception: unknown";
            break;
        }
    }
    bool stackCursorRestored = false;
    if (stackCursorOk) {
        std::string d;
        try { stackCursorRestored = restoreCursorState(w, stackCursor, d); } catch (...) {}
        cursorStateReset(w, stackCursor);
    }
    std::shared_ptr<Snapshot> after = makeSnapshot();
    if (!after || !after->ok)
        return errorJson(cmdName, "post_snapshot_failed", after ? after->error : "null_snapshot");
    ChangeSink sink;
    diffSnapshots(*before, *after, sink);
    unsigned undoAfter = wrUndoCount(w);
    unsigned redoAfter = wrRedoCount(w);
    if (!loopErr.empty() && done < requested) {
        if (useRequest) {
            rec.undoSteps = requested - done;
            rec.undoCountAfter = undoAfter;
            rec.undoCountBefore = undoAfter + rec.undoSteps;
            rec.completed = true;
            rec.inFlight = false;
            rec.uncertain = true;
            rec.failed = true;
            rec.outcome = "uncertain";
            recordRequestProgress(undoRequestId, rec);
        }
        std::string o = "{\"ok\":false,\"cmd\":";
        appendJsonString(o, cmdName);
        o += ",\"error\":";
        appendJsonString(o, mode == 0 ? "partial_undo" : "partial_redo");
        o += ",\"requested_steps\":" + std::to_string(requested);
        o += ",\"steps_done\":" + std::to_string(done);
        o += ",\"detail\":";
        appendJsonString(o, loopErr);
        o += ",\"before_revision\":";
        appendJsonString(o, before->revision);
        o += ",\"new_revision\":";
        appendJsonString(o, after->revision);
        o += ",\"undoCount\":" + std::to_string((unsigned long)undoAfter);
        o += ",\"redoCount\":" + std::to_string((unsigned long)redoAfter);
        o += "}";
        return o;
    }
    if (useRequest)
        eraseRequestRecord(undoRequestId);
    std::string o = "{\"ok\":true,\"cmd\":";
    appendJsonString(o, cmdName);
    o += ",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"mode\":";
    appendJsonString(o, mode == 0 ? "undo" : "redo");
    o += ",\"requested_steps\":" + std::to_string(requested);
    o += ",\"steps_done\":" + std::to_string(done);
    if (useRequest) {
        o += ",\"request_id\":";
        appendJsonString(o, undoRequestId);
    }
    o += ",\"before_revision\":";
    appendJsonString(o, before->revision);
    o += ",\"new_revision\":";
    appendJsonString(o, after->revision);
    o += ",\"revision_changed\":";
    o += (before->revision != after->revision) ? "true" : "false";
    o += ",\"undoCountBefore\":" + std::to_string((unsigned long)undoBefore);
    o += ",\"redoCountBefore\":" + std::to_string((unsigned long)redoBefore);
    o += ",\"undoCount\":" + std::to_string((unsigned long)undoAfter);
    o += ",\"redoCount\":" + std::to_string((unsigned long)redoAfter);
    o += ",\"undo_steps_delta\":" + std::to_string((long long)undoAfter - (long long)undoBefore);
    o += ",\"redo_steps_delta\":" + std::to_string((long long)redoAfter - (long long)redoBefore);
    o += ",\"cursor_restored\":";
    o += (stackCursorOk && stackCursorRestored) ? "true" : "false";
    o += ",\"undoAvailable\":";
    o += wrUndoAvailable(w) ? "true" : "false";
    o += ",\"redoAvailable\":";
    o += wrRedoAvailable(w) ? "true" : "false";
    o += ",\"changeCount\":" + std::to_string((unsigned long long)sink.items.size());
    o += ",\"totalChanges\":" + std::to_string((unsigned long long)sink.total);
    o += ",\"changes\":[";
    for (size_t i = 0; i < sink.items.size(); ++i) {
        if (i) o += ",";
        o += changeToJson(sink.items[i]);
    }
    o += "]}";
    return o;
}

static std::string doBackup(const std::string &docId)
{
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("backup", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (curDoc != docId) {
        std::string o = "{\"ok\":false,\"cmd\":\"backup\",\"error\":\"document_id_mismatch\",\"requestedDocumentId\":";
        appendJsonString(o, docId);
        o += ",\"currentDocumentId\":";
        appendJsonString(o, curDoc);
        o += "}";
        return o;
    }
    std::shared_ptr<Snapshot> snap = makeSnapshot();
    if (!snap || !snap->ok)
        return errorJson("backup", "snapshot_failed", snap ? snap->error : "null_snapshot");
    BackupInfo bk = makeBackupFile(snap->path, curDoc, ci.idoc);
    std::string o = "{\"ok\":";
    o += bk.ok ? "true" : "false";
    o += ",\"cmd\":\"backup\",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"revision\":";
    appendJsonString(o, snap->revision);
    o += ",\"backup_id\":";
    appendJsonString(o, bk.id);
    o += ",\"backup_level\":";
    appendJsonString(o, bk.level);
    o += ",\"backup_path\":";
    appendJsonString(o, bk.path);
    o += ",\"backup_detail\":";
    appendJsonString(o, bk.detail);
    o += ",\"backup_size\":" + std::to_string((unsigned long long)bk.size);
    o += ",\"backup_sha256\":";
    appendJsonString(o, bk.sha256);
    if (!bk.ok) {
        o += ",\"error\":\"backup_failed\"";
    }
    o += "}";
    return o;
}

#ifdef GP8M25_TEST_ONLY
// Test-only macro experiments (Gp8HandM25-test.dll only). These can crash the
// process on purpose; run them on a throwaway copy, never in production.
static std::string buildTestMacro(const std::string &arg, int kind)
{
    // kind 0 = discard: <track> <staff> <bar> <voice> <beat> <string> <fret>
    // kind 1 = partial: <mode> <track> <staff> <bar> <voice> <beat> <string> <fret>
    // kind 2 = dep:     <mode> <track> <staff> <bar> <voice> <beat> <string> <fret>
    const char *cmdName = kind == 0 ? "test_macro_discard" : (kind == 1 ? "test_macro_partial" : "test_macro_dep");
    std::vector<std::string> t = splitTokens(arg);
    size_t need = (kind == 0) ? 7 : 8;
    if (t.size() < need)
        return errorJson(cmdName, "missing_argument", "see m2-report macro experiment table");
    std::string mode;
    size_t off = 0;
    if (kind != 0) { mode = lowerCopy(t[0]); off = 1; }
    int v[7];
    for (int i = 0; i < 7; ++i) {
        if (!parseExactInt(t[off + (size_t)i], v[i]))
            return errorJson(cmdName, "invalid_integer");
    }
    int track = v[0], staff = v[1], bar = v[2], voice = v[3], beat = v[4], stringNo = v[5], fret = v[6];
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson(cmdName, "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson(cmdName, "write_ctx_failed", werr);
    std::shared_ptr<Snapshot> before = makeSnapshot();
    if (!before || !before->ok)
        return errorJson(cmdName, "snapshot_failed", before ? before->error : "null_snapshot");
    unsigned undoBefore = wrUndoCount(w);
    unsigned redoBefore = wrRedoCount(w);
    std::string caught;
    bool macroOpen = false;
    try {
        wrBeginMacro(w);
        macroOpen = true;
        Handle8 idx;
        wrIndexCtor(w, idx, track, bar - 1, beat, (unsigned)(voice - 1), (unsigned)(staff - 1));
        if (kind == 0) {
            if (idx.p) wrSetFret(w, idx, (unsigned)stringNo, fret, -3);
            wrIndexDtor(w, idx);
            macroOpen = false;
            wrEndMacro(w, false, false);
        } else if (kind == 1) {
            if (idx.p) wrSetFret(w, idx, (unsigned)stringNo, fret, -3);
            wrIndexDtor(w, idx);
            if (mode == "zero_bars") {
                wrCreateBars(w, 0, 0);
            } else if (mode == "bad_index_commit" || mode == "bad_index_discard") {
                Handle8 bad;
                wrIndexCtor(w, bad, 9999, bar - 1, beat, (unsigned)(voice - 1), (unsigned)(staff - 1));
                try {
                    if (bad.p) wrSetFret(w, bad, (unsigned)stringNo, fret, -3);
                } catch (const std::exception &ex) {
                    caught = std::string("bad_b_cpp_exception:") + ex.what();
                } catch (...) {
                    caught = "bad_b_cpp_exception:...";
                }
                wrIndexDtor(w, bad);
            } else {
                caught = "unknown_partial_mode";
            }
            bool commit = (mode != "bad_index_discard");
            macroOpen = false;
            wrEndMacro(w, commit, commit);
        } else if (kind == 2) {
            Handle8 range;
            range.p = nullptr;
            if (idx.p) wrRangeCtor(w, range, idx, 0, 0);
            RhythmBuf rv;
            wrRhythmCtor(w, rv);
            if (mode == "create_beat_then_note") {
                if (idx.p) {
                    wrCreateBeat(w, range, rv);
                    wrSetStringedNote(w, range, true, stringNo, fret, -3, rv);
                }
            } else if (mode == "create_bars_then_note") {
                unsigned newBar0 = before->globalBarCount; // 0-based index of the appended bar
                wrCreateBars(w, newBar0, 1);
                Handle8 idx2;
                idx2.p = nullptr;
                wrIndexCtor(w, idx2, track, (int)newBar0, 0, (unsigned)(voice - 1), (unsigned)(staff - 1));
                Handle8 range2;
                range2.p = nullptr;
                if (idx2.p) wrRangeCtor(w, range2, idx2, 0, 0);
                if (idx2.p) wrSetStringedNote(w, range2, true, stringNo, fret, -3, rv);
                wrRangeDtor(w, range2);
                wrIndexDtor(w, idx2);
            } else {
                caught = "unknown_dep_mode";
            }
            wrRhythmDtor(w, rv);
            wrRangeDtor(w, range);
            wrIndexDtor(w, idx);
            macroOpen = false;
            wrEndMacro(w, true, true);
        }
    } catch (const std::exception &ex) {
        caught = std::string("cpp_exception:") + ex.what();
        if (macroOpen) { macroOpen = false; try { wrEndMacro(w, false, false); } catch (...) {} }
    } catch (...) {
        caught = "cpp_exception:...";
        if (macroOpen) { macroOpen = false; try { wrEndMacro(w, false, false); } catch (...) {} }
    }
    std::shared_ptr<Snapshot> after = makeSnapshot();
    std::string o = "{\"ok\":true,\"cmd\":";
    appendJsonString(o, cmdName);
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"mode\":";
    appendJsonString(o, mode);
    o += ",\"before_revision\":";
    appendJsonString(o, before->revision);
    o += ",\"after_revision\":";
    appendJsonString(o, (after && after->ok) ? after->revision : std::string(""));
    o += ",\"revision_changed\":";
    o += (after && after->ok && after->revision != before->revision) ? "true" : "false";
    o += ",\"snapshot_ok_after\":";
    o += (after && after->ok) ? "true" : "false";
    o += ",\"beatCountBefore\":" + std::to_string((unsigned long long)before->totalBeats);
    o += ",\"beatCountAfter\":" + std::to_string((unsigned long long)(after && after->ok ? after->totalBeats : 0));
    o += ",\"undoCountBefore\":" + std::to_string((unsigned long)undoBefore);
    o += ",\"undoCountAfter\":" + std::to_string((unsigned long)wrUndoCount(w));
    o += ",\"redoCountAfter\":" + std::to_string((unsigned long)wrRedoCount(w));
    o += ",\"caught\":";
    appendJsonString(o, caught);
    if (after && after->ok) {
        ChangeSink sink;
        diffSnapshots(*before, *after, sink);
        o += ",\"changeCount\":" + std::to_string((unsigned long long)sink.items.size());
        o += ",\"changes\":[";
        for (size_t i = 0; i < sink.items.size(); ++i) {
            if (i) o += ",";
            o += changeToJson(sink.items[i]);
        }
        o += "]";
    }
    o += "}";
    return o;
}

// Test-only: read CommandStack internals to observe whether a failed macro
// experiment left the macro stack open. CommandStack+0x58 is the macro depth
// per ghidra-gpcore-api.md §3.2; mode "clear" calls endMacroCommand(false,false).
static std::string buildTestStackDebug(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    std::string mode = t.empty() ? std::string("state") : lowerCopy(t[0]);
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("test_stack_debug", "no_active_document", ci.error);
    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("test_stack_debug", "write_ctx_failed", werr);
    int32_t depthBefore = -1;
    readI32((uintptr_t)w.commandStack + 0x58, depthBefore);
    std::string caught;
    if (mode == "clear" && depthBefore > 0) {
        try {
            wrEndMacro(w, false, false);
        } catch (const std::exception &ex) {
            caught = ex.what();
        } catch (...) {
            caught = "unknown";
        }
    }
    int32_t depthAfter = -1;
    readI32((uintptr_t)w.commandStack + 0x58, depthAfter);
    std::string o = "{\"ok\":true,\"cmd\":\"test_stack_debug\",\"mode\":";
    appendJsonString(o, mode);
    o += ",\"macroDepthBefore\":" + std::to_string((long)depthBefore);
    o += ",\"macroDepthAfter\":" + std::to_string((long)depthAfter);
    o += ",\"undoCount\":" + std::to_string((unsigned long)wrUndoCount(w));
    o += ",\"redoCount\":" + std::to_string((unsigned long)wrRedoCount(w));
    o += ",\"caught\":";
    appendJsonString(o, caught);
    o += "}";
    return o;
}

// Test-only: set raw ScoreCursor nextInsert* template values (dynamic raw may be 0,
// which is the "automatic" sentinel that the public getter would normalize).
static std::string testSetCursor(const std::string &arg)
{
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() < 4)
        return errorJson("test_cursor_set", "invalid_argument",
                         "usage: test_cursor_set <dynamicRaw> <ottaviaRaw> <soundRaw> <rhythmName> [dots]");
    int dyn = 0, ot = 0, snd = 0, dots = 0;
    if (!parseExactInt(t[0], dyn) || dyn < 0 || dyn > 20)
        return errorJson("test_cursor_set", "invalid_argument", "dynamicRaw must be 0..20");
    if (!parseExactInt(t[1], ot) || ot < 0 || ot > 100)
        return errorJson("test_cursor_set", "invalid_argument", "ottaviaRaw must be 0..100");
    if (!parseExactInt(t[2], snd) || snd < 0 || snd > 1000000)
        return errorJson("test_cursor_set", "invalid_argument", "soundRaw must be 0..1000000");
    std::string rn = lowerCopy(t[3]);
    bool rnOk = false;
    int val = rhythmValueForName(rn, rnOk);
    if (!rnOk)
        return errorJson("test_cursor_set", "invalid_argument", "unknown rhythm name");
    if (t.size() >= 5 && (!parseExactInt(t[4], dots) || dots < 0 || dots > 3))
        return errorJson("test_cursor_set", "invalid_argument", "dots must be 0..3");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("test_cursor_set", "no_active_document", ci.error);
    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("test_cursor_set", "write_ctx_failed", werr);
    uintptr_t cursorThis = scoreCursorAddr(w);
    if (cursorThis == 0)
        return errorJson("test_cursor_set", "cursor_unavailable", "no score cursor");
    alignas(8) unsigned char nd[0x40];
    memset(nd, 0, sizeof(nd));
    ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_NOTE_DYNAMIC_CTOR))(nd, dyn);
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_DYNAMIC))(
        (void *)cursorThis, (const void *)nd);
    ((void (__cdecl *)(void *))(w.gpcoreBase + RVA_NOTE_DYNAMIC_DTOR))(nd);
    ((void (__cdecl *)(void *, int))(w.gpcoreBase + RVA_CURSOR_SET_OTTAVIA))((void *)cursorThis, ot);
    ((void (__cdecl *)(void *, uint32_t))(w.gpcoreBase + RVA_CURSOR_SET_SOUND))((void *)cursorThis, (uint32_t)snd);
    RhythmBuf rv;
    wrRhythmCtor4(w, rv, val, dots, 0, 0);
    ((void (__cdecl *)(void *, const void *))(w.gpcoreBase + RVA_CURSOR_SET_RHYTHM))(
        (void *)cursorThis, (const void *)&rv);
    wrRhythmDtor(w, rv);
    std::string o = "{\"ok\":true,\"cmd\":\"test_cursor_set\",\"dynamicRaw\":" + std::to_string((long)dyn);
    o += ",\"ottaviaRaw\":" + std::to_string((long)ot);
    o += ",\"soundRaw\":" + std::to_string((long)snd);
    o += ",\"rhythm\":"; appendJsonString(o, rn);
    o += ",\"dots\":" + std::to_string((long)dots) + "}";
    return o;
}
#endif

// ---------------------------------------------------------- F17 version gate
// Locks GuitarPro.exe version 8.1.5.31 + known GPCore.dll hash (exe hash is
// recorded as exeHashMatched for diagnostics without blocking patched/custom
// 8.1.5.31 launchers). On version or GPCore mismatch every non-diagnostic
// command is refused with version_mismatch (zero model access, zero writes);
// only ping/version_gate remain available. The test build may simulate a
// mismatch via env GP8M25_TEST_FORCE_VERSION_MISMATCH=exe|gpcore|1.
struct VersionGateInfo {
    bool ok = false;
    bool exeHashMatched = false;
    std::string exePath, exeVersion, exeSha256;
    std::string gpcorePath, gpcoreSha256;
    std::string detail;
};
static VersionGateInfo g_vg;
static std::once_flag g_vgOnce;

static std::string sha256FileHex(const std::wstring &path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return std::string();
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        CloseHandle(h);
        return hex;
    }
    DWORD objLen = 0, cbData = 0, hashLen = 0;
    BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof(objLen), &cbData, 0);
    BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen, sizeof(hashLen), &cbData, 0);
    std::vector<unsigned char> obj(objLen > 0 ? objLen : 1);
    std::vector<unsigned char> digest(hashLen > 0 ? hashLen : 32);
    if (BCryptCreateHash(alg, &hash, obj.data(), (ULONG)obj.size(), nullptr, 0, 0) == 0) {
        std::vector<unsigned char> buf(1 << 20);
        DWORD got = 0;
        bool readOk = true;
        while (ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr) && got > 0) {
            if (BCryptHashData(hash, buf.data(), got, 0) != 0) { readOk = false; break; }
        }
        if (readOk && BCryptFinishHash(hash, digest.data(), (ULONG)digest.size(), 0) == 0) {
            static const char *hx = "0123456789ABCDEF";
            for (size_t i = 0; i < digest.size(); ++i) {
                hex.push_back(hx[digest[i] >> 4]);
                hex.push_back(hx[digest[i] & 0xf]);
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(h);
    return hex;
}

static std::string fileVersionOf(const std::wstring &path)
{
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size)
        return std::string();
    std::vector<unsigned char> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data()))
        return std::string();
    struct Lang { WORD lang; WORD cp; };
    Lang *lang = nullptr;
    UINT langLen = 0;
    std::string ver;
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (LPVOID *)&lang, &langLen) &&
        langLen >= sizeof(Lang) && lang) {
        wchar_t sub[128];
        swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\FileVersion", lang->lang, lang->cp);
        wchar_t *vs = nullptr;
        UINT vlen = 0;
        if (VerQueryValueW(buf.data(), sub, (LPVOID *)&vs, &vlen) && vs && vlen > 1) {
            int n = WideCharToMultiByte(CP_UTF8, 0, vs, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                std::string tmp((size_t)n - 1, '\0');
                WideCharToMultiByte(CP_UTF8, 0, vs, -1, &tmp[0], n, nullptr, nullptr);
                ver = tmp;
            }
        }
    }
    return ver;
}

static void initVersionGate()
{
    std::call_once(g_vgOnce, []() {
        static const char *kWantVersion = "8.1.5.31";
        static const char *kWantExeSha = "CFBF59D7705305675EEEF0CB95061D92C773779C4DEADA51732C2832A4FCD192";
        static const char *kWantCoreSha = "5C3EE41D14164164B479E3A6E93B5C2BFEF89C41E65DCF38AC72A35F75D2B8F0";
        wchar_t exePath[1024] = {0};
        DWORD n = GetModuleFileNameW(nullptr, exePath, 1024);
        if (n > 0) {
            g_vg.exePath = wideToUtf8(std::wstring(exePath, n).c_str());
            g_vg.exeVersion = fileVersionOf(exePath);
            g_vg.exeSha256 = sha256FileHex(exePath);
        }
        HMODULE hm = GetModuleHandleW(L"GPCore.dll");
        wchar_t corePath[1024] = {0};
        if (hm && GetModuleFileNameW(hm, corePath, 1024) > 0) {
            g_vg.gpcorePath = wideToUtf8(corePath);
            g_vg.gpcoreSha256 = sha256FileHex(corePath);
        }
        bool exeVerOk = (g_vg.exeVersion == kWantVersion);
        g_vg.exeHashMatched = (g_vg.exeSha256 == kWantExeSha);
        bool coreOk = (g_vg.gpcoreSha256 == kWantCoreSha);
#ifdef GP8M25_TEST_ONLY
        char force[64] = {0};
        DWORD fn = GetEnvironmentVariableA("GP8M25_TEST_FORCE_VERSION_MISMATCH", force, sizeof(force));
        if (fn > 0 && fn < sizeof(force)) {
            std::string f(force);
            if (f == "1" || f == "exe")
                exeVerOk = false;
            else if (f == "gpcore")
                coreOk = false;
        }
#endif
        g_vg.ok = exeVerOk && coreOk;
        g_vg.detail = g_vg.ok
                          ? (g_vg.exeHashMatched ? "version_and_hash_ok" : "version_and_gpcore_ok_exe_hash_relaxed")
                          : (std::string("version_mismatch: ") + (!exeVerOk ? "GuitarPro.exe version mismatch; " : "") +
                             (!coreOk ? "GPCore.dll hash mismatch" : ""));
        logf("version_gate: ok=%d exeVersion=%s exeHashMatched=%d exeSha=%s gpcoreSha=%s detail=%s",
             g_vg.ok ? 1 : 0, g_vg.exeVersion.c_str(), g_vg.exeHashMatched ? 1 : 0,
             g_vg.exeSha256.c_str(), g_vg.gpcoreSha256.c_str(), g_vg.detail.c_str());
    });
}

static std::string versionGateJson(const char *cmdName)
{
    initVersionGate();
    std::string o = "{\"ok\":true,\"cmd\":";
    appendJsonString(o, cmdName);
    o += ",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"versionGateOk\":";
    o += g_vg.ok ? "true" : "false";
    o += ",\"exeHashMatched\":";
    o += g_vg.exeHashMatched ? "true" : "false";
    o += ",\"expectedVersion\":\"8.1.5.31\"";
    o += ",\"exePath\":";
    appendJsonString(o, g_vg.exePath);
    o += ",\"exeVersion\":";
    appendJsonString(o, g_vg.exeVersion);
    o += ",\"exeSha256\":";
    appendJsonString(o, g_vg.exeSha256);
    o += ",\"gpcorePath\":";
    appendJsonString(o, g_vg.gpcorePath);
    o += ",\"gpcoreSha256\":";
    appendJsonString(o, g_vg.gpcoreSha256);
    o += ",\"detail\":";
    appendJsonString(o, g_vg.detail);
    o += "}";
    return o;
}

#include "slices/gp8_documents.inl"

// The mix reader and save/doc_state handlers share the same status fields.
static void appendMixStatus(std::string &o, const ChainInfo &ci, uintptr_t gb,
                            const std::string &revision, bool includeMaximum);

#include "slices/gp8_mix_rse.inl"
#include "slices/gp8_save_undo.inl"
#include "slices/gp8_stylesheet.inl"
#include "slices/gp8_ui_window.inl"
struct GpTrackOpaque {};

static bool safeCallScoreTrackShared(uintptr_t fn, const void *score, void *sretSp, uint32_t idx)
{
    __try {
        using Fn = void *(__fastcall *)(const void *, void *, uint32_t);
        ((Fn)fn)(score, sretSp, idx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeCallCreateTrack(uintptr_t fn, void *score, uint32_t index, const void *seedSpRef,
                                uint32_t defaultBarCount, bool clearBars, bool applyDefaultBarCount,
                                bool multiRest, uint32_t viewType)
{
    __try {
        using Fn = void (__fastcall *)(void *, uint32_t, const void *, uint32_t, bool, bool, bool, uint32_t);
        ((Fn)fn)(score, index, seedSpRef, defaultBarCount, clearBars, applyDefaultBarCount, multiRest, viewType);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool safeReleaseSharedTrack(void *spBuf)
{
    __try {
        reinterpret_cast<std::shared_ptr<GpTrackOpaque> *>(spBuf)->~shared_ptr();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static size_t readTrackSoundsCount(uintptr_t gb, uintptr_t trackPtr, bool &okOut)
{
    uintptr_t first = 0;
    size_t count = SIZE_MAX;
    okOut = readTrackSoundPtr(gb, trackPtr, 0, first, &count) || count == 0;
    return okOut ? count : 0;
}

struct ViewsSnap {
    bool ok = false;
    uint32_t viewCount = 0;
    int activeIdx = -1;
    int32_t activeId = -1;
    std::string json = "[]";
    bool multiTrackViewsMatchTrackCount = true;
    bool singleTrackViewsValid = true;
    uint32_t multiTrackViewCount = 0;
    uint32_t singleTrackViewCount = 0;
};

static ViewsSnap captureScoreViews(uintptr_t gb, uintptr_t score, size_t expectedTrackCount)
{
    ViewsSnap vs;
    uintptr_t svc = 0;
    if (!safeCallPtr(gb + RVA_SCORE_VIEWS, (const void *)score, svc) || svc < 0x10000)
        return vs;
    uint32_t vCount = 0;
    if (!safeCallU32(gb + RVA_SVC_VIEWCOUNT, (const void *)svc, vCount) || vCount > 1024)
        return vs;
    uintptr_t activeView = 0;
    safeCallPtr(gb + RVA_SVC_ACTIVEVIEW, (const void *)svc, activeView);
    vs.ok = true;
    vs.viewCount = vCount;
    std::string arr = "[";
    for (uint32_t i = 0; i < vCount; ++i) {
        if (i > 0) arr += ",";
        uintptr_t sv = 0;
        bool svOk = safeCallPtrU32(gb + RVA_SVC_VIEW, (const void *)svc, i, sv) && sv >= 0x10000;
        int32_t vid = -1;
        uint32_t tvgCount = 0, visCount = 0;
        bool isMulti = false;
        std::string vname;
        bool isActive = (svOk && activeView >= 0x10000 && sv == activeView);
        if (svOk) {
            safeCallI32(gb + RVA_SCOREVIEW_ID, (const void *)sv, vid);
            safeCallBool(gb + RVA_SCOREVIEW_ISMULTITRACK, (const void *)sv, isMulti);
            uintptr_t namePtr = 0;
            if (safeCallPtr(gb + RVA_SCOREVIEW_NAME, (const void *)sv, namePtr) && namePtr >= 0x10000)
                readMsvcString(namePtr, vname);
            safeCallU32(gb + RVA_SCOREVIEW_TVG_COUNT, (const void *)sv, tvgCount);
            safeCallU32(gb + RVA_SCOREVIEW_VISIBLE_TVG_CNT, (const void *)sv, visCount);
        }
        if (isActive) { vs.activeIdx = (int)i; vs.activeId = vid; }
        if (isMulti) {
            ++vs.multiTrackViewCount;
            if ((size_t)tvgCount != expectedTrackCount)
                vs.multiTrackViewsMatchTrackCount = false;
        } else {
            ++vs.singleTrackViewCount;
            if (tvgCount != 1)
                vs.singleTrackViewsValid = false;
        }
        arr += "{\"index\":" + std::to_string(i);
        arr += ",\"id\":" + std::to_string(vid);
        arr += ",\"name\":"; appendJsonString(arr, vname);
        arr += ",\"is_multi_track\":"; arr += isMulti ? "true" : "false";
        arr += ",\"is_active\":"; arr += isActive ? "true" : "false";
        arr += ",\"trackViewGroupCount\":" + std::to_string(tvgCount);
        arr += ",\"track_view_group_count\":" + std::to_string(tvgCount);
        arr += ",\"visible_count\":" + std::to_string(visCount);
        arr += ",\"track_indices\":[";
        if (svOk && tvgCount <= 512) {
            for (uint32_t g = 0; g < tvgCount; ++g) {
                if (g > 0) arr += ",";
                uintptr_t tvg = 0;
                uint32_t trIdx = g;
                if (safeCallPtrU32(gb + RVA_SCOREVIEW_TVG, (const void *)sv, g, tvg) && tvg >= 0x10000)
                    safeCallU32(gb + RVA_TVG_TRACKINDEX, (const void *)tvg, trIdx);
                arr += std::to_string(trIdx);
            }
        }
        arr += "]}";
    }
    arr += "]";
    vs.json = arr;
    return vs;
}

static std::string addTrackSeedJson(const std::string &arg)
{
    // add_track <doc> <seed_track> <index|-> <default_bar_count> <clear_bars:0|1>
    //           <apply_default_bar_count:0|1> <multi_rest:0|1> <view_type> <allow_non_blank_seed:0|1>
    std::vector<std::string> t = splitTokens(arg);
    if (t.size() != 9)
        return errorJson("add_track", "invalid_argument",
                         "usage: add_track <doc> <seed_track> <index|-> <default_bar_count> <clear_bars> "
                         "<apply_default_bar_count> <multi_rest> <view_type> <allow_non_blank_seed>");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("add_track", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    if (t[0] != curDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"document_id_mismatch\",\"writes\":0,\"requestedDocumentId\":";
        appendJsonString(o, t[0]); o += ",\"currentDocumentId\":"; appendJsonString(o, curDoc); o += "}";
        return o;
    }
    if (g_stackSuspect)
        return errorJson("add_track", "stack_state_suspect",
                         "prior SEH left macro stack suspect; call stack_state to verify before writing");

    int seedTrack = -1, insertIdx = -1, defaultBarCount = 4, clearBarsInt = 0;
    int applyDefaultInt = 0, multiRestInt = 0, viewType = 0, allowNonBlankInt = 1;
    if (!parseExactInt(t[1], seedTrack) || seedTrack < 0)
        return errorJson("add_track", "invalid_seed_track", "seed_track must be a non-negative integer");
    bool hasExplicitIdx = (t[2] != "-");
    if (hasExplicitIdx && (!parseExactInt(t[2], insertIdx) || insertIdx < 0))
        return errorJson("add_track", "invalid_index", "index must be a non-negative integer or '-'");
    if (!parseExactInt(t[3], defaultBarCount) || defaultBarCount < 1 || defaultBarCount > 64)
        return errorJson("add_track", "invalid_default_bar_count", "default_bar_count must be 1..64");
    if (!parseExactInt(t[4], clearBarsInt) || (clearBarsInt != 0 && clearBarsInt != 1))
        return errorJson("add_track", "invalid_clear_bars", "clear_bars must be 0 or 1");
    if (!parseExactInt(t[5], applyDefaultInt) || (applyDefaultInt != 0 && applyDefaultInt != 1))
        return errorJson("add_track", "invalid_apply_default_bar_count", "apply_default_bar_count must be 0 or 1");
    if (!parseExactInt(t[6], multiRestInt) || (multiRestInt != 0 && multiRestInt != 1))
        return errorJson("add_track", "invalid_multi_rest", "multi_rest must be 0 or 1");
    if (!parseExactInt(t[7], viewType) || viewType < 0 || viewType > 16)
        return errorJson("add_track", "invalid_view_type", "view_type must be 0..16");
    if (!parseExactInt(t[8], allowNonBlankInt) || (allowNonBlankInt != 0 && allowNonBlankInt != 1))
        return errorJson("add_track", "invalid_allow_non_blank_seed", "allow_non_blank_seed must be 0 or 1");

    if (clearBarsInt != 1) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"clear_bars_required\",\"writes\":0,"
                        "\"detail\":\"CU-001 P0 requires clear_bars=true (fail-closed)\",\"documentId\":";
        appendJsonString(o, curDoc); o += "}";
        return o;
    }

    uintptr_t gb = moduleBase(L"GPCore.dll");
    if (gb < 0x10000)
        return errorJson("add_track", "gpcore_missing", "GPCore.dll not loaded");

    WriteCtx w;
    std::string werr;
    if (!makeWriteCtx(ci, w, werr))
        return errorJson("add_track", "write_ctx_failed", werr);
    int32_t macroDepth = readMacroDepth((uintptr_t)w.commandStack);
    if (macroDepth > 0)
        return errorJson("add_track", "macro_in_progress", "cannot add track while a CommandStack macro is open");

    uint32_t undoBefore = (uint32_t)wrUndoCount(w);
    uint32_t maxUndo = (uint32_t)wrMaximumUndo(w);
    if (maxUndo > 0 && (undoBefore + 1) > maxUndo) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"undo_capacity_insufficient\",\"writes\":0,"
                        "\"undo_count\":" + std::to_string(undoBefore) +
                        ",\"maximum_undo\":" + std::to_string(maxUndo) + "}";
        return o;
    }

    std::shared_ptr<Snapshot> before = makeSnapshot();
    if (!before || !before->ok)
        return errorJson("add_track", "pre_snapshot_failed", before ? before->error : "null");

    const size_t trackCountBefore = before->tracks.size();
    if ((size_t)seedTrack >= trackCountBefore) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"seed_track_out_of_range\",\"writes\":0,"
                        "\"seed_track\":" + std::to_string(seedTrack) +
                        ",\"track_count\":" + std::to_string(trackCountBefore) + "}";
        return o;
    }
    if (!hasExplicitIdx)
        insertIdx = (int)trackCountBefore;
    if ((size_t)insertIdx > trackCountBefore) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"track_index_out_of_range\",\"writes\":0,"
                        "\"index\":" + std::to_string(insertIdx) +
                        ",\"track_count\":" + std::to_string(trackCountBefore) + "}";
        return o;
    }

    const TrackMeta &seedMeta = before->tracks[(size_t)seedTrack];
    if (seedMeta.staffCount == 0)
        return errorJson("add_track", "seed_track_no_staves", "seed track has staffCount == 0");
    bool seedSoundsOk = false;
    size_t seedSoundsCount = readTrackSoundsCount(gb, (uintptr_t)seedMeta.rawPtr, seedSoundsOk);
    if (!seedSoundsOk || seedSoundsCount == 0)
        return errorJson("add_track", "seed_track_no_sounds", "seed track has no sounds / RSE chain");
    bool seedWasBlank = (seedMeta.beatCount == 0 && seedMeta.noteCount == 0);
    if (!seedWasBlank && allowNonBlankInt == 0) {
        std::string o = "{\"ok\":false,\"cmd\":\"add_track\",\"error\":\"seed_track_not_blank\",\"writes\":0,"
                        "\"seed_track\":" + std::to_string(seedTrack) +
                        ",\"seed_beat_count\":" + std::to_string((unsigned long long)seedMeta.beatCount) +
                        ",\"seed_note_count\":" + std::to_string((unsigned long long)seedMeta.noteCount) +
                        ",\"detail\":\"seed track has existing beats/notes and allow_non_blank_seed=false\"}";
        return o;
    }

    ViewsSnap viewsBefore = captureScoreViews(gb, ci.score, trackCountBefore);
    bool dirtyBeforeOk = false;
    bool dirtyBefore = readDocDirtyFlag(ci, dirtyBeforeOk);

    // Full-file in-memory backup before mutating score structure.
    BackupInfo bk = makeBackupFile(before->path, curDoc, ci.idoc);
    if (!bk.ok || bk.level != "full_file")
        return errorJson("add_track", "backup_full_required_for_add_track",
                         bk.ok ? ("backup level was " + bk.level) : bk.detail);

    // Acquire refcounted shared_ptr<Track> via Score::track(seedTrack) (0x386510)
    // and invoke Score::createTrack (0x1DEFF0); always release our local shared_ptr.
    alignas(std::shared_ptr<GpTrackOpaque>) unsigned char spBuf[sizeof(std::shared_ptr<GpTrackOpaque>)] = {0};
    if (!safeCallScoreTrackShared(gb + RVA_SCORE_TRACK_AT, (const void *)ci.score, spBuf, (uint32_t)seedTrack))
        return errorJson("add_track", "seed_track_fetch_seh", "Score::track(seedIndex) raised SEH");

    uintptr_t spPtr = 0, spRep = 0;
    readU64((uintptr_t)spBuf, spPtr);
    readU64((uintptr_t)spBuf + 8, spRep);
    if (spPtr < 0x10000 || spRep < 0x10000) {
        safeReleaseSharedTrack(spBuf);
        return errorJson("add_track", "seed_track_null", "Score::track(seedIndex) returned empty shared_ptr");
    }

    bool createOk = safeCallCreateTrack(
        gb + RVA_SCORE_CREATE_TRACK,
        (void *)ci.score,
        (uint32_t)insertIdx,
        (const void *)spBuf,
        (uint32_t)defaultBarCount,
        true,
        applyDefaultInt != 0,
        multiRestInt != 0,
        (uint32_t)viewType);

    bool relOk = safeReleaseSharedTrack(spBuf);
    if (!createOk) {
        g_stackSuspect = true;
        return errorJson("add_track", "create_track_seh", "Score::createTrack raised SEH; stack marked suspect");
    }

    std::shared_ptr<Snapshot> after = makeSnapshot();
    if (!after || !after->ok)
        return errorJson("add_track", "post_snapshot_failed", after ? after->error : "null");

    const size_t trackCountAfter = after->tracks.size();
    ViewsSnap viewsAfter = captureScoreViews(gb, ci.score, trackCountAfter);
    uint32_t undoAfter = (uint32_t)wrUndoCount(w);
    int undoAdded = (int)undoAfter - (int)undoBefore;
    bool dirtyAfterOk = false;
    bool dirtyAfter = readDocDirtyFlag(ci, dirtyAfterOk);

    size_t seedPostIdx = ((size_t)insertIdx <= (size_t)seedTrack) ? (size_t)seedTrack + 1 : (size_t)seedTrack;
    bool countAddedOk = (trackCountAfter == trackCountBefore + 1);
    bool newTrackClearOk = false;
    bool newTrackStaffOk = false;
    size_t newTrackSoundsCount = 0;
    bool seedUntouchedOk = false;
    if (countAddedOk && (size_t)insertIdx < trackCountAfter && seedPostIdx < trackCountAfter) {
        const TrackMeta &nt = after->tracks[(size_t)insertIdx];
        newTrackClearOk = (nt.beatCount == 0 && nt.noteCount == 0);
        newTrackStaffOk = (nt.staffCount == seedMeta.staffCount);
        bool nso = false;
        newTrackSoundsCount = readTrackSoundsCount(gb, (uintptr_t)nt.rawPtr, nso);
        const TrackMeta &stAfter = after->tracks[seedPostIdx];
        seedUntouchedOk = (stAfter.beatCount == seedMeta.beatCount &&
                           stAfter.noteCount == seedMeta.noteCount &&
                           stAfter.staffCount == seedMeta.staffCount &&
                           stAfter.name == seedMeta.name);
    }

    bool postOk = countAddedOk && newTrackClearOk && newTrackStaffOk && seedUntouchedOk && relOk;

    std::string o = "{\"ok\":"; o += postOk ? "true" : "false";
    o += ",\"cmd\":\"add_track\",\"dll\":\"Gp8HandM25\",\"dllVersion\":";
    appendJsonString(o, kDllVersion);
    o += ",\"documentId\":"; appendJsonString(o, curDoc);
    o += ",\"seed_track\":" + std::to_string(seedTrack);
    o += ",\"seed_track_after_index\":" + std::to_string((unsigned long long)seedPostIdx);
    o += ",\"new_track_index\":" + std::to_string(insertIdx);
    o += ",\"clear_bars\":true";
    o += ",\"default_bar_count\":" + std::to_string(defaultBarCount);
    o += ",\"apply_default_bar_count\":"; o += (applyDefaultInt != 0) ? "true" : "false";
    o += ",\"multi_rest\":"; o += (multiRestInt != 0) ? "true" : "false";
    o += ",\"view_type\":" + std::to_string(viewType);
    o += ",\"seed_was_blank\":"; o += seedWasBlank ? "true" : "false";
    o += ",\"seed_sounds_count\":" + std::to_string((unsigned long long)seedSoundsCount);
    o += ",\"seed_untouched\":"; o += seedUntouchedOk ? "true" : "false";
    o += ",\"shared_ptr_released\":"; o += relOk ? "true" : "false";
    o += ",\"track_count_before\":" + std::to_string((unsigned long long)trackCountBefore);
    o += ",\"track_count_after\":" + std::to_string((unsigned long long)trackCountAfter);
    o += ",\"view_count_before\":" + std::to_string(viewsBefore.viewCount);
    o += ",\"view_count_after\":" + std::to_string(viewsAfter.viewCount);
    o += ",\"active_view_id_before\":" + std::to_string(viewsBefore.activeId);
    o += ",\"active_view_id_after\":" + std::to_string(viewsAfter.activeId);
    o += ",\"multi_track_views_ok\":"; o += viewsAfter.multiTrackViewsMatchTrackCount ? "true" : "false";
    o += ",\"single_track_views_ok\":"; o += viewsAfter.singleTrackViewsValid ? "true" : "false";
    o += ",\"views_before\":" + viewsBefore.json;
    o += ",\"views_after\":" + viewsAfter.json;
    if ((size_t)insertIdx < trackCountAfter) {
        const TrackMeta &nt = after->tracks[(size_t)insertIdx];
        o += ",\"new_track\":{\"index\":" + std::to_string(insertIdx);
        o += ",\"name\":"; appendJsonString(o, nt.name);
        o += ",\"shortName\":"; appendJsonString(o, nt.shortName);
        o += ",\"staffCount\":" + std::to_string(nt.staffCount);
        o += ",\"beatCount\":" + std::to_string((unsigned long long)nt.beatCount);
        o += ",\"noteCount\":" + std::to_string((unsigned long long)nt.noteCount);
        o += ",\"soundsCount\":" + std::to_string((unsigned long long)newTrackSoundsCount);
        o += "}";
    }
    o += ",\"before_revision\":"; appendJsonString(o, before->revision);
    o += ",\"new_revision\":"; appendJsonString(o, after->revision);
    o += ",\"revision_changed\":"; o += (before->revision != after->revision) ? "true" : "false";
    o += ",\"undo_count_before\":" + std::to_string(undoBefore);
    o += ",\"undo_count\":" + std::to_string(undoAfter);
    o += ",\"undoStepsAdded\":" + std::to_string(undoAdded);
    o += ",\"undo_steps_added\":" + std::to_string(undoAdded);
    o += ",\"dirty_before\":"; o += dirtyBefore ? "true" : "false";
    o += ",\"dirty_after\":"; o += dirtyAfter ? "true" : "false";
    o += ",\"backup_id\":"; appendJsonString(o, bk.id);
    o += ",\"backup_level\":"; appendJsonString(o, bk.level);
    o += ",\"backup_path\":"; appendJsonString(o, bk.path);
    o += ",\"backup_sha256\":"; appendJsonString(o, bk.sha256);
    o += ",\"warnings\":[";
    bool firstWarn = true;
    if (!seedWasBlank) {
        appendJsonString(o, "seed_track_non_blank_cleared: seed track had beats/notes; clearBars=true clears cloned bars only (Track-level automations/EffectChain are cloned from seed)");
        firstWarn = false;
    }
    if (!viewsAfter.multiTrackViewsMatchTrackCount || !viewsAfter.singleTrackViewsValid) {
        if (!firstWarn) o += ",";
        appendJsonString(o, "score_views_invariant_warning: check views_after trackViewGroupCount across multi-track and single-track views");
        firstWarn = false;
    }
    o += "]";
    if (!postOk)
        o += ",\"error\":\"add_track_postcheck_failed\"";
    o += ",\"note\":\"Score::createTrack 0x1DEFF0 using same-document shared_ptr<Track> from Score::track 0x386510; 1 CommandStack undo step; RSE audibility still requires manual listen check\"}";
    return o;
}

static std::string testSaveToFileJson(const std::string &path)
{
#ifdef GP8M25_TEST_ONLY
    if (path.empty())
        return errorJson("test_save_to_file", "invalid_argument", "usage: test_save_to_file <full_path>");
    ChainInfo ci;
    if (!resolveChain(ci))
        return errorJson("test_save_to_file", "no_active_document", ci.error);
    std::string curDoc = ensureDocumentId(ci.view, ci.idoc, ci.score);
    QObject *docObj = reinterpret_cast<QObject *>(ci.idoc);
    QString qp = QString::fromUtf8(path.c_str());
    bool invoked = QMetaObject::invokeMethod(docObj, "saveToFile", Qt::DirectConnection,
                                             Q_ARG(QString, qp));
    std::string o = "{\"ok\":";
    o += invoked ? "true" : "false";
    o += ",\"cmd\":\"test_save_to_file\",\"invoked\":";
    o += invoked ? "true" : "false";
    o += ",\"documentId\":";
    appendJsonString(o, curDoc);
    o += ",\"path\":";
    appendJsonString(o, path);
    o += "}";
    return o;
#else
    (void)path;
    return errorJson("test_save_to_file", "unknown_cmd", "test-only command");
#endif
}

// ----------------------------------------------------- score_summary projections
// Work from the same Snapshot as the legacy response. No full JSON round-trip
// for compact requests, and lint always sees every voice, even past the cap.
static void appendCompactSummaryTrack(std::string &o, const TrackMeta &t)
{
    o += "{\"index\":" + std::to_string(t.index) + ",\"name\":";
    appendJsonString(o, t.name);
    o += ",\"shortName\":";
    appendJsonString(o, t.shortName);
    o += ",\"volume\":" + std::to_string(t.volume) + ",\"pan\":" + std::to_string(t.pan);
    o += ",\"staffCount\":" + std::to_string(t.staffCount) + ",\"staffBarCounts\":[";
    for (size_t i = 0; i < t.staffBarCounts.size(); ++i) {
        if (i) o += ',';
        o += std::to_string(t.staffBarCounts[i]);
    }
    o += "],\"beatCount\":" + std::to_string(t.beatCount) + ",\"noteCount\":" + std::to_string(t.noteCount);
    o += ",\"instrumentType\":" + jsonOptInt(t.instrumentTypeOk, t.instrumentType);
    o += ",\"stringed\":" + jsonBool(t.stringed) + ",\"tuningSupported\":" + jsonBool(t.tuningSupported);
    o += ",\"stringCount\":";
    o += t.staffTunings.empty() ? "null" : std::to_string(t.staffTunings.front().stringCount);
    if (!t.staffTunings.empty()) o += ",\"tuning\":" + tuningToJson(t.staffTunings.front(), 1);
    if (t.staffCount > 1) {
        o += ",\"tunings\":[";
        for (size_t i = 0; i < t.staffTunings.size(); ++i) {
            if (i) o += ',';
            o += tuningToJson(t.staffTunings[i], (int)i + 1);
        }
        o += ']';
    }
    if (t.lyrics.ok) {
        unsigned lines = 0;
        for (const auto &line : t.lyrics.text) if (!line.empty()) ++lines;
        if (lines) o += ",\"lyricsLineCount\":" + std::to_string(lines);
    }
    o += '}';
}

static bool sameSummarySignature(const BarMeta &a, const BarMeta &b)
{
    return a.timeOk == b.timeOk && (!a.timeOk || (a.timeNum == b.timeNum && a.timeDen == b.timeDen)) &&
           a.keyOk == b.keyOk && (!a.keyOk || (a.keyAccidental == b.keyAccidental && a.keyMajor == b.keyMajor)) &&
           a.hasTripletFeel == b.hasTripletFeel && (!a.hasTripletFeel || a.tripletFeel == b.tripletFeel);
}

static void appendCompactMasterBars(std::string &o, const Snapshot &s)
{
    o += ",\"masterBarCount\":" + std::to_string(s.globalBarCount) + ",\"masterBarChanges\":[";
    // readTempoAutomations sorts by bar and position. Walk it once instead
    // of rescanning the whole tempo list for each bar.
    size_t tempo = 0;
    const size_t bars = std::min<size_t>(s.globalBarCount, s.barMeta.size());
    for (size_t i = 0; i < bars; ++i) {
        const BarMeta &b = s.barMeta[i];
        const size_t start = tempo;
        while (tempo < s.tempoAutomations.size() && s.tempoAutomations[tempo].barIndex == i) ++tempo;
        const bool event = b.repeatStart || b.repeatEnd || b.repeatCount || (b.alternateEndingMask & 0xffu) ||
                           !b.directions.empty() || b.hasSection || b.hasAnacrusis || b.hasFreeTime || start != tempo;
        if (i && !event && sameSummarySignature(b, s.barMeta[i - 1])) continue;
        if (i) o += ',';
        o += "{\"bar\":" + std::to_string(i + 1);
        if (b.timeOk)
            o += ",\"timeSignature\":\"" + std::to_string(b.timeNum) + "/" + std::to_string(b.timeDen) + "\"";
        if (b.keyOk) {
            const int n = std::clamp(b.keyAccidental, -32, 32);
            o += ",\"keySignature\":{\"text\":\"";
            o += b.keyMajor ? 'M' : 'm';
            o.append((size_t)std::abs(n), n < 0 ? 'b' : '#');
            o += "\",\"accidentalCount\":" + std::to_string(b.keyAccidental) +
                 ",\"isMajor\":" + jsonBool(b.keyMajor) + "}";
        }
        if (b.hasTripletFeel && !b.tripletFeel.empty() && b.tripletFeel != "None") {
            o += ",\"tripletFeel\":";
            appendJsonString(o, b.tripletFeel);
        }
        if (b.repeatStart) o += ",\"repeatStart\":true";
        if (b.repeatEnd) o += ",\"repeatEnd\":true";
        if (b.hasAnacrusis) o += ",\"hasAnacrusis\":true";
        if (b.hasFreeTime) o += ",\"hasFreeTime\":true";
        if (b.repeatCount) o += ",\"repeatCount\":" + std::to_string(b.repeatCount);
        if (b.alternateEndingMask & 0xffu) {
            o += ",\"alternateEndings\":[";
            bool first = true;
            for (unsigned e = 0; e < 8; ++e) {
                if (!(b.alternateEndingMask & (1u << e))) continue;
                if (!first) o += ',';
                first = false;
                o += std::to_string(e + 1);
            }
            o += ']';
        }
        if (!b.directions.empty()) {
            o += ",\"directions\":[";
            for (size_t k = 0; k < b.directions.size(); ++k) {
                if (k) o += ',';
                o += std::to_string(b.directions[k]);
            }
            o += ']';
        }
        if (b.hasSection) {
            o += ",\"section\":{";
            if (!b.sectionLetter.empty()) {
                o += "\"letter\":";
                appendJsonString(o, b.sectionLetter);
            }
            if (!b.sectionText.empty()) {
                if (!b.sectionLetter.empty()) o += ',';
                o += "\"text\":";
                appendJsonString(o, b.sectionText);
            }
            o += '}';
        }
        if (start != tempo) {
            o += ",\"tempoChangesInBar\":[";
            for (size_t k = start; k < tempo; ++k) {
                if (k != start) o += ',';
                o += tempoAutomationJson(s.tempoAutomations[k]);
            }
            o += ']';
        }
        o += '}';
    }
    o += ']';
}

static std::string compactSummaryJson(const Snapshot &s)
{
    std::string o;
    o.reserve(2048 + 384 * s.tracks.size());
    o += "{\"ok\":true,\"cmd\":\"score_summary\",\"compact\":true,\"pid\":";
    o += std::to_string(GetCurrentProcessId());
    o += ",\"documentId\":";
    appendJsonString(o, s.documentId);
    o += ",\"revision\":";
    appendJsonString(o, s.revision);
    o += ",\"title\":";
    appendJsonString(o, s.title);
    o += ",\"path\":";
    appendJsonString(o, s.path);
    o += ",\"globalBarCount\":" + std::to_string(s.globalBarCount) + ",\"staves\":" + std::to_string(s.totalStaves);
    o += ",\"counts\":{\"tracks\":" + std::to_string(s.tracks.size()) + ",\"staffBars\":" + std::to_string(s.totalStaffBars);
    o += ",\"beats\":" + std::to_string(s.totalBeats) + ",\"notes\":" + std::to_string(s.totalNotes) + "}";
    o += ",\"tempoOk\":" + jsonBool(s.tempoOk) + ",\"tempoAutomations\":[";
    for (size_t i = 0; i < s.tempoAutomations.size(); ++i) {
        if (i) o += ',';
        o += tempoAutomationJson(s.tempoAutomations[i]);
    }
    o += "],\"sections\":[";
    bool first = true;
    for (const auto &b : s.barMeta) {
        if (!b.sectionOk || !b.hasSection) continue;
        if (!first) o += ',';
        first = false;
        o += "{\"bar\":" + std::to_string(b.bar) + ",\"letter\":";
        appendJsonString(o, b.sectionLetter);
        o += ",\"text\":";
        appendJsonString(o, b.sectionText);
        o += '}';
    }
    o += "],\"barDurationMismatch\":{";
    size_t count = 0;
    for (const auto &c : s.barDurationChecks) {
        if (!c.mismatch || ++count > 20) continue;
        o += count == 1 ? "\"issues\":[" : ",";
        o += barDurationCheckJson(c);
    }
    if (count) o += "],";
    o += "\"count\":" + std::to_string(count);
    if (count > 20) o += ",\"issues_truncated\":true";
    o += '}';
    appendCompactMasterBars(o, s);
    o += ",\"tracks\":[";
    for (size_t i = 0; i < s.tracks.size(); ++i) {
        if (i) o += ',';
        appendCompactSummaryTrack(o, s.tracks[i]);
    }
    o += "]}";
    return o;
}

static bool summaryTextBlank(const std::string &text)
{
    return text.empty() || QString::fromUtf8(text.data(), (int)text.size()).trimmed().isEmpty();
}

static std::string scoreLintJson(const Snapshot &s)
{
    std::string warnings;
    unsigned warningCount = 0;
    auto warn = [&](const char *code) {
        if (warningCount++) warnings += ',';
        warnings += "{\"code\":\"";
        warnings += code;
        warnings += '"';
    };
    auto warnBars = [&](const char *code, const std::set<uint32_t> &bars) {
        if (bars.empty()) return;
        warn(code);
        warnings += ",\"count\":" + std::to_string(bars.size()) + ",\"sampleBars\":[";
        unsigned sample = 0;
        for (uint32_t bar : bars) {
            if (sample == 10) break;
            if (sample++) warnings += ',';
            warnings += std::to_string(bar);
        }
        warnings += "]}";
    };
    if (summaryTextBlank(s.title)) {
        warn("empty_title");
        warnings += ",\"message\":\"The score has no title.\"}";
    }
    std::set<uint32_t> mismatchBars, emptySections;
    bool shortFirst = false;
    for (const auto &c : s.barDurationChecks) {
        if (!c.mismatch || c.bar == 0) continue;
        mismatchBars.insert(c.bar);
        // buildSnapshot has already compared the reduced rational durations.
        if (c.bar == 1 && c.reason == "duration_sum_short_of_theory") shortFirst = true;
    }
    warnBars("bar_duration_mismatch", mismatchBars);
    if (shortFirst && !s.barMeta.empty() && !s.barMeta.front().hasAnacrusis) {
        warn("anacrusis_suspected");
        warnings += ",\"bar\":1,\"message\":\"Bar 1 is short. Check whether it is a pickup bar.\"}";
    }
    if (s.globalBarCount && s.globalBarCount <= s.barMeta.size() && s.barMeta[s.globalBarCount - 1].hasFermata) {
        warn("fermata_in_last_bar");
        warnings += ",\"bar\":" + std::to_string(s.globalBarCount) +
                    ",\"message\":\"Check the fermata beat position to avoid a mid-bar playback pause.\"}";
    }
    for (const auto &b : s.barMeta) {
        if (b.hasSection && summaryTextBlank(b.sectionLetter) && summaryTextBlank(b.sectionText))
            emptySections.insert(b.bar);
    }
    warnBars("empty_section_labels", emptySections);
    return "{\"ok\":" + jsonBool(warningCount == 0) + ",\"warningCount\":" + std::to_string(warningCount) +
           ",\"warnings\":[" + warnings + "]}";
}

static std::string scoreSummaryJson(const std::string &arg)
{
    const auto tokens = splitTokens(arg);
    std::string wantDoc;
    bool compact = false, lint = false;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto &token = tokens[i];
        if (token == "compact" && !compact) compact = true;
        else if (token == "lint" && !lint) lint = true;
        else if (i == 0) {
            if (token != "-") wantDoc = token;
        } else {
            return errorJson("score_summary", "invalid_argument", "usage: score_summary [doc|-] [compact] [lint]");
        }
    }

    const auto s = makeSnapshot();
    if (!wantDoc.empty() && s->documentId != wantDoc) {
        std::string o = "{\"ok\":false,\"cmd\":\"score_summary\",\"error\":\"document_id_mismatch\",\"expected\":";
        appendJsonString(o, wantDoc);
        o += ",\"actual\":";
        appendJsonString(o, s->documentId);
        o += "}";
        return o;
    }
    if (!s->ok || (!compact && !lint)) return summaryJson(*s, "score_summary");
    std::string o = compact ? compactSummaryJson(*s) : summaryJson(*s, "score_summary");
    if (lint) {
        o.pop_back(); // Both serializers return a closed JSON object.
        o += ",\"lint\":";
        o += scoreLintJson(*s);
        o += '}';
    }
    return o;
}

static std::string handleCommand(const std::string &raw)
{
    std::string line = raw;
    while (!line.empty() &&
           (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
        line.pop_back();
    size_t b = 0;
    while (b < line.size() && (line[b] == ' ' || line[b] == '\t'))
        ++b;
    line.erase(0, b);
    if (line.empty())
        return "{\"ok\":false,\"error\":\"empty_cmd\"}";
    if (line.size() > kMaxRequestFrame)
        return "{\"ok\":false,\"error\":\"request_too_large\",\"limit_bytes\":" +
               std::to_string((unsigned long long)kMaxRequestFrame) + "}";

    std::string cmd, arg;
    size_t sp = line.find_first_of(" \t");
    if (sp == std::string::npos) {
        cmd = line;
    } else {
        cmd = line.substr(0, sp);
        arg = line.substr(sp + 1);
        while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t'))
            arg.erase(0, 1);
    }
    for (size_t i = 0; i < cmd.size(); ++i)
        cmd[i] = (char)tolower((unsigned char)cmd[i]);

    {
        std::string logArg = arg.size() > 240 ? arg.substr(0, 240) + "..." : arg;
        logf("pipe: cmd=%s arg=%s", cmd.c_str(), logArg.c_str());
    }

    initVersionGate();
    if (cmd == "version_gate")
        return versionGateJson("version_gate");
    if (!g_vg.ok && cmd != "ping") {
        std::string o = "{\"ok\":false,\"cmd\":";
        appendJsonString(o, cmd);
        o += ",\"error\":\"version_mismatch\",\"expectedVersion\":\"8.1.5.31\",\"detail\":";
        appendJsonString(o, g_vg.detail);
        o += ",\"exeVersion\":";
        appendJsonString(o, g_vg.exeVersion);
        o += ",\"gpcoreSha256\":";
        appendJsonString(o, g_vg.gpcoreSha256);
        o += ",\"writes\":0,\"note\":\"GP8/GPCore version/hash gate failed; refusing model access and writes\"}";
        return o;
    }
    if (cmd == "ping") {
        return std::string("{\"ok\":true,\"cmd\":\"ping\",\"pong\":true,\"dll\":\"Gp8HandM25\",\"dllVersion\":") +
               jsonStrOrNull(true, kDllVersion) +
               ",\"pid\":" + std::to_string((unsigned long)GetCurrentProcessId()) +
               ",\"guiReady\":" + (g_guiReady.load() ? "true" : "false") +
               ",\"versionGateOk\":" + (g_vg.ok ? "true" : "false") + "}";
    }
    if (cmd == "help") {
        return "{\"ok\":true,\"cmd\":\"help\",\"dll\":\"Gp8HandM25\",\"dllVersion\":\"" + std::string(kDllVersion) + "\","
               "\"commands\":[\"ping\",\"list_windows\",\"dump_tree [depth]\",\"score_chain\",\"score_summary [doc|-] [compact] [lint]\","
               "\"read_bars <tracks|all> <bar_from> <bar_to> [document_id]\","
               "\"get_changes <document_id> <since_revision>\","
               "\"list_documents [compact]\",\"activate_document <document_id>\",\"close_document <document_id> [discard]\","
               "\"save <document_id> [force] [clear_undo] [compact]\","
               "\"doc_state [doc|-] [lite] [mix|mix=<track>] [mix_compact] [tabs|tabs_compact] [compact]\","
               "\"mix_state [doc|-] [track|-] [compact]\",\"set_stylesheet <doc> <f1> <f2> <f3> <f4> <f5> [compact]\","
               "\"apply_edits <doc> <expected_rev> <request_id> <undo_policy> <tracksSpec> <barFrom-barTo> "
               "<staffsSpec> <voicesSpec> <editsSpec>\","
               "\"undo <document_id>\",\"redo <document_id>\",\"stack_state <document_id>\",\"backup <document_id>\","
               "\"help\"],"
               "\"limits\":{\"maxRequestBytes\":4194304,\"maxResponseBytes\":16777216}}";
    }
    if (cmd == "list_windows") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([]() { return buildListWindows(); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "dump_actions") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([]() { return buildDumpActions(); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "dump_tree") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        int depth = 2;
        if (!arg.empty())
            depth = parseClampedInt(arg, 2, 0, 8);
        return dispatchToGui([depth]() { return buildDumpTree(depth); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "score_chain") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([]() { return buildScoreChain(); }, kGuiDiagTimeoutMs * 2);
    }
    if (cmd == "track_meta") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setTrackMetaJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "channelstrip_param") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setChannelStripParamJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "effect_param") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setEffectParameterJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "master_volpan") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setMasterVolPanJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "effect_bypass") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setEffectBypassJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "list_soundbanks") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return listSoundbanksJson(arg); }, kGuiReadTimeoutMs);
    }
    if (cmd == "set_track_sound") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setTrackSoundJson(arg); }, kGuiDiagTimeoutMs * 2);
    }
    if (cmd == "export_wav") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return exportWavJson(arg); }, 240000);
    }
    if (cmd == "ui_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return getUiStateJson(arg); }, kGuiReadTimeoutMs);
    }
    if (cmd == "set_stylesheet") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setStylesheetJson(arg); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "set_track_visibility") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setTrackVisibilityJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "set_track_playback_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setTrackPlaybackStateJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "set_view_zoom") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return setViewZoomJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "transport_control") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return transportControlJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "add_track") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return addTrackSeedJson(arg); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "save") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return saveDocumentJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "list_documents") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return listDocumentsJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "activate_document") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return activateDocumentJson(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "close_document") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return closeDocumentJson(arg); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "mix_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        if (arg.find("compact") != std::string::npos) mixEffectNames();
        return dispatchToGui([arg]() { return getMixStateJson(arg); }, kGuiReadTimeoutMs);
    }
    if (cmd == "doc_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        if (arg.find("mix_compact") != std::string::npos) mixEffectNames();
        return dispatchToGui([arg]() { return docStateJson(arg); }, kGuiReadTimeoutMs);
    }
#ifdef GP8M25_TEST_ONLY
    if (cmd == "test_save_to_file") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return testSaveToFileJson(arg); }, 60000);
    }
#endif
    if (cmd == "score_summary") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return scoreSummaryJson(arg); }, kGuiReadTimeoutMs);
    }
    if (cmd == "cursor_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([]() { return getCursorStateJson(); }, kGuiReadTimeoutMs);
    }
    if (cmd == "read_bars") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        std::vector<std::string> t = splitTokens(arg);
        if (t.size() < 3)
            return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"missing_argument\","
                   "\"usage\":\"read_bars <tracks|all> <bar_from> <bar_to> [document_id]\"}";
        ReadBarsParams p;
        if (t[0] == "all") {
            p.allTracks = true;
        } else {
            p.allTracks = false;
            size_t pos = 0;
            while (pos <= t[0].size()) {
                size_t comma = t[0].find(',', pos);
                std::string piece = t[0].substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                int v = 0;
                if (!parseExactInt(piece, v) || v < 0 || v > 10000)
                    return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"invalid_track_list\",\"tracks\":\"" +
                           jsonEscape(t[0]) + "\"}";
                if (p.tracks.size() >= 256)
                    return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"too_many_tracks\"}";
                p.tracks.push_back(v);
                if (comma == std::string::npos)
                    break;
                pos = comma + 1;
            }
            if (p.tracks.empty())
                return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"invalid_track_list\"}";
        }
        if (!parseExactInt(t[1], p.barFrom) || !parseExactInt(t[2], p.barTo))
            return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"invalid_bar_range\"}";
        if (p.barFrom < 1 || p.barTo < p.barFrom || p.barTo > 100000)
            return "{\"ok\":false,\"cmd\":\"read_bars\",\"error\":\"invalid_bar_range\"}";
        if (t.size() > 3)
            p.documentId = t[3];
        return dispatchToGui([p]() { return readBarsJson(p); }, kGuiReadTimeoutMs);
    }
    if (cmd == "get_changes") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        std::vector<std::string> t = splitTokens(arg);
        if (t.size() < 2)
            return "{\"ok\":false,\"cmd\":\"get_changes\",\"error\":\"missing_argument\","
                   "\"usage\":\"get_changes <document_id> <since_revision>\"}";
        std::string docId = t[0];
        std::string since = t[1];
        return dispatchToGui([docId, since]() { return getChangesJson(docId, since); }, kGuiReadTimeoutMs);
    }
    if (cmd == "apply_edits") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        ApplyReq req;
        std::string perr;
        if (!parseApplyEdits(arg, req, perr))
            return errorJson("apply_edits", "invalid_request", perr);
        return dispatchToGui([req]() { return doApplyEdits(req); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "undo" || cmd == "redo" || cmd == "stack_state") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        std::vector<std::string> t = splitTokens(arg);
        if (t.empty())
            return errorJson(cmd.c_str(), "missing_argument", "usage: " + cmd + " <document_id>");
        std::string docId = t[0];
        int mode = cmd == "undo" ? 0 : (cmd == "redo" ? 1 : 2);
        int steps = 1;
        std::string undoReqId;
        if (t.size() > 1) {
            if (mode == 2)
                return errorJson(cmd.c_str(), "unexpected_argument", "usage: stack_state <document_id>");
            if (t.size() == 3 && t[1] == "steps") {
                if (!parseExactInt(t[2], steps) || steps < 1 || steps > 200)
                    return errorJson(cmd.c_str(), "invalid_steps", "steps must be an integer in 1..200");
            } else if (t.size() == 3 && t[1] == "request" && mode == 0) {
                undoReqId = t[2];
                if (undoReqId.empty() || undoReqId.size() > 128)
                    return errorJson(cmd.c_str(), "invalid_request_id", "request_id must be 1..128 chars");
            } else {
                return errorJson(cmd.c_str(), "unexpected_argument",
                                 "usage: undo <document_id> | undo <document_id> steps <N> | "
                                 "undo <document_id> request <request_id> | redo <document_id> [steps <N>]");
            }
        }
        std::string cname = cmd;
        return dispatchToGui([docId, cname, mode, steps, undoReqId]() {
            return doStackOp(docId, cname.c_str(), mode, steps, undoReqId);
        }, g_guiWriteTimeoutMs);
    }
    if (cmd == "backup") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        std::vector<std::string> t = splitTokens(arg);
        if (t.empty())
            return errorJson("backup", "missing_argument", "usage: backup <document_id>");
        std::string docId = t[0];
        return dispatchToGui([docId]() { return doBackup(docId); }, g_guiWriteTimeoutMs);
    }
#ifdef GP8M25_TEST_ONLY
    if (cmd == "test_cursor_set") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return testSetCursor(arg); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "test_set_gui_timeout") {
        std::vector<std::string> t = splitTokens(arg);
        int ms = 0;
        if (t.empty() || !parseExactInt(t[0], ms) || ms < 300 || ms > 60000)
            return "{\"ok\":false,\"error\":\"invalid_argument\",\"usage\":\"test_set_gui_timeout <ms 300..60000>\"}";
        g_guiWriteTimeoutMs = ms;
        std::string o = "{\"ok\":true,\"cmd\":\"test_set_gui_timeout\",\"guiWriteTimeoutMs\":" + std::to_string((long)ms) + "}";
        return o;
    }
    if (cmd == "test_get_gui_timeout") {
        return "{\"ok\":true,\"cmd\":\"test_get_gui_timeout\",\"guiWriteTimeoutMs\":" +
               std::to_string((long)g_guiWriteTimeoutMs) + "}";
    }
    if (cmd == "test_mutate_note") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return buildTestMutateNote(arg); }, kGuiDiagTimeoutMs);
    }
    if (cmd == "test_macro_discard") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return buildTestMacro(arg, 0); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "test_macro_partial") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return buildTestMacro(arg, 1); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "test_macro_dep") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return buildTestMacro(arg, 2); }, g_guiWriteTimeoutMs);
    }
    if (cmd == "test_stack_debug") {
        if (!g_guiReady.load())
            return "{\"ok\":false,\"error\":\"gui_not_ready\"}";
        return dispatchToGui([arg]() { return buildTestStackDebug(arg); }, g_guiWriteTimeoutMs);
    }
#endif
    return "{\"ok\":false,\"error\":\"unknown_cmd\",\"cmd\":\"" + jsonEscape(cmd) + "\"}";
}

// ------------------------------------------------------------- pipe server
// Serial, overlapped I/O with bounded waits. Idle read timeout protects GP8
// from a stalled client; bounded writes protect the server from a client that
// stops reading a large response.

static int pipeReadChunk(HANDLE h, HANDLE ev, char *buf, DWORD cap, DWORD &got, DWORD timeoutMs)
{
    got = 0;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD n = 0;
    BOOL ok = ReadFile(h, buf, cap, &n, &ov);
    if (ok) {
        got = n;
        return 1;
    }
    DWORD e = GetLastError();
    if (e != ERROR_IO_PENDING) {
        if (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED)
            return 0;
        SetLastError(e);
        return -1;
    }
    DWORD w = WaitForSingleObject(ev, timeoutMs);
    if (w == WAIT_OBJECT_0) {
        if (GetOverlappedResult(h, &ov, &n, FALSE)) {
            got = n;
            return 1;
        }
        e = GetLastError();
        if (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED)
            return 0;
        SetLastError(e);
        return -1;
    }
    // Timeout: cancel and wait for completion before the stack OVERLAPPED dies.
    CancelIoEx(h, &ov);
    WaitForSingleObject(ev, INFINITE);
    DWORD dummy = 0;
    GetOverlappedResult(h, &ov, &dummy, FALSE);
    return -2;
}

static void drainAfterError(HANDLE h, HANDLE ev)
{
    for (int i = 0; i < 40; ++i) {
        char tmp[16384];
        DWORD got = 0;
        int r = pipeReadChunk(h, ev, tmp, sizeof(tmp), got, 500);
        if (r <= 0)
            break;
    }
}

static bool pipeWriteChunk(HANDLE h, HANDLE ev, const char *data, DWORD len,
                           DWORD &written, DWORD timeoutMs)
{
    written = 0;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD n = 0;
    BOOL ok = WriteFile(h, data, len, &n, &ov);
    if (ok) {
        written = n;
        return true;
    }
    DWORD e = GetLastError();
    if (e != ERROR_IO_PENDING)
        return false;
    DWORD w = WaitForSingleObject(ev, timeoutMs);
    if (w == WAIT_OBJECT_0) {
        if (GetOverlappedResult(h, &ov, &n, FALSE)) {
            written = n;
            return true;
        }
        return false;
    }
    CancelIoEx(h, &ov);
    WaitForSingleObject(ev, INFINITE);
    DWORD dummy = 0;
    GetOverlappedResult(h, &ov, &dummy, FALSE);
    return false;
}

static bool pipeWriteAll(HANDLE h, HANDLE ev, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        DWORD chunk = (DWORD)((len - off) > (1u << 20) ? (1u << 20) : (len - off));
        DWORD wr = 0;
        if (!pipeWriteChunk(h, ev, data + off, chunk, wr, kPipeWriteTimeoutMs) || wr == 0)
            return false;
        off += wr;
    }
    return true;
}

static std::string frameTooLargeError(const char *error, size_t limit, size_t attempted)
{
    std::string o = "{\"ok\":false,\"error\":\"";
    o += error;
    o += "\",\"limit_bytes\":" + std::to_string((unsigned long long)limit);
    o += ",\"attempted_bytes\":" + std::to_string((unsigned long long)attempted) + "}";
    return o;
}

// DisconnectNamedPipe discards unread outbound data. After reporting a frame
// error, keep draining inbound bytes (so a client still writing does not block)
// until it closes or a short grace period expires, giving it time to read the
// error before the connection is torn down.
static void drainAfterError(HANDLE h, HANDLE ev);

static DWORD WINAPI pipeServerProc(LPVOID)
{
    wchar_t pipeName[128];
    swprintf_s(pipeName, L"\\\\.\\pipe\\gp8_hand_%lu", (unsigned long)GetCurrentProcessId());
    logf("pipe: server start name=\\\\.\\pipe\\gp8_hand_%lu limits req=%llu resp=%llu",
         (unsigned long)GetCurrentProcessId(), (unsigned long long)kMaxRequestFrame,
         (unsigned long long)kMaxResponseFrame);
    for (;;) {
        HANDLE h = CreateNamedPipeW(
            pipeName,
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, 1 << 16, 1 << 16, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            logf("pipe: CreateNamedPipe failed err=%lu", (unsigned long)GetLastError());
            Sleep(500);
            continue;
        }
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ev) {
            logf("pipe: CreateEvent failed err=%lu", (unsigned long)GetLastError());
            CloseHandle(h);
            Sleep(200);
            continue;
        }
        bool connected = false;
        {
            OVERLAPPED ov;
            memset(&ov, 0, sizeof(ov));
            ov.hEvent = ev;
            ResetEvent(ev);
            BOOL ok = ConnectNamedPipe(h, &ov);
            if (ok) {
                connected = true;
            } else {
                DWORD e = GetLastError();
                if (e == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (e == ERROR_IO_PENDING) {
                    if (WaitForSingleObject(ev, INFINITE) == WAIT_OBJECT_0) {
                        DWORD dummy = 0;
                        if (GetOverlappedResult(h, &ov, &dummy, FALSE))
                            connected = true;
                        else
                            logf("pipe: ConnectNamedPipe completion failed err=%lu",
                                 (unsigned long)GetLastError());
                    }
                } else {
                    logf("pipe: ConnectNamedPipe failed err=%lu", (unsigned long)e);
                }
            }
        }
        if (!connected) {
            CloseHandle(ev);
            CloseHandle(h);
            continue;
        }
        logf("pipe: client connected");
        std::string buf;
        bool closeConn = false;
        while (!closeConn) {
            char tmp[16384];
            DWORD got = 0;
            int r = pipeReadChunk(h, ev, tmp, sizeof(tmp), got, kPipeReadIdleTimeoutMs);
            if (r == 0) {
                logf("pipe: client disconnected (EOF)");
                break;
            }
            if (r == -2) {
                logf("pipe: idle read timeout (%lu ms); closing connection",
                     (unsigned long)kPipeReadIdleTimeoutMs);
                break;
            }
            if (r < 0) {
                logf("pipe: read failed err=%lu", (unsigned long)GetLastError());
                break;
            }
            buf.append(tmp, (size_t)got);
            for (;;) {
                size_t pos = buf.find('\n');
                if (pos == std::string::npos) {
                    if (buf.size() > kMaxRequestFrame) {
                        std::string resp = frameTooLargeError("request_too_large", kMaxRequestFrame, buf.size());
                        resp.push_back('\n');
                        pipeWriteAll(h, ev, resp.data(), resp.size());
                        drainAfterError(h, ev);
                        closeConn = true;
                        logf("pipe: request frame exceeded %llu bytes; connection closed",
                             (unsigned long long)kMaxRequestFrame);
                    }
                    break;
                }
                if (pos > kMaxRequestFrame) {
                    std::string resp = frameTooLargeError("request_too_large", kMaxRequestFrame, pos);
                    resp.push_back('\n');
                    pipeWriteAll(h, ev, resp.data(), resp.size());
                    drainAfterError(h, ev);
                    closeConn = true;
                    logf("pipe: request line exceeded %llu bytes; connection closed",
                         (unsigned long long)kMaxRequestFrame);
                    break;
                }
                std::string one = buf.substr(0, pos);
                buf.erase(0, pos + 1);
                std::string resp = handleCommand(one);
                if (resp.size() > kMaxResponseFrame) {
                    resp = frameTooLargeError("response_too_large", kMaxResponseFrame, resp.size());
                    logf("pipe: response frame exceeded %llu bytes; returned response_too_large",
                         (unsigned long long)kMaxResponseFrame);
                }
                resp.push_back('\n');
                if (!pipeWriteAll(h, ev, resp.data(), resp.size())) {
                    logf("pipe: write failed or timed out err=%lu; closing connection",
                         (unsigned long)GetLastError());
                    closeConn = true;
                    break;
                }
            }
        }
        DisconnectNamedPipe(h);
        CloseHandle(ev);
        CloseHandle(h);
        logf("pipe: connection closed");
    }
    return 0;
}

// ----------------------------------------------------------------- worker

static void guiBootstrap()
{
    logf("gui: bootstrap on GUI thread (g_guiReady=%d)", (int)g_guiReady.load());
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        logf("gui: QCoreApplication::instance() is null in bootstrap");
        return;
    }
    logf("gui: app class=%s", classNameOf(app).c_str());
    logf("gui: exeBase=%p gpcoreBase=%p", (const void *)moduleBase(nullptr),
         (const void *)moduleBase(L"GPCore.dll"));
    ViewSearch vs = searchDocumentViews();
    logf("gui: documentViews count=%d windowTitle=%s", vs.count, mainWindowTitle().c_str());
    g_guiReady.store(true);
    logf("gui: guiReady=1");
}

static DWORD WINAPI workerProc(LPVOID)
{
    while (!g_dllReady.load())
        Sleep(0);
    logf("worker: start (waiting for QCoreApplication::instance)");
    const ULONGLONG deadline = GetTickCount64() + 180000ULL;
    bool announced = false;
    for (;;) {
        QCoreApplication *app = QCoreApplication::instance();
        if (app) {
            logf("worker: QCoreApplication::instance()=0x%p", (const void *)app);
            bool ok = QMetaObject::invokeMethod(app, []() { guiBootstrap(); }, Qt::QueuedConnection);
            logf("worker: queued gui bootstrap ok=%d", ok ? 1 : 0);
            if (!g_pipeStarted.exchange(true)) {
                // Refuse to share the pipe name with a different handler DLL
                // (v0 Gp8Hand.dll also uses gp8_hand_<pid>).
                wchar_t pipeName[128];
                swprintf_s(pipeName, L"\\\\.\\pipe\\gp8_hand_%lu", (unsigned long)GetCurrentProcessId());
                if (WaitNamedPipeW(pipeName, 0)) {
                    logf("worker: pipe name already in use by another handler; not starting pipe server");
                    g_pipeStarted.store(false);
                    return 0;
                }
                HANDLE ph = CreateThread(nullptr, 0, pipeServerProc, nullptr, 0, nullptr);
                if (ph) {
                    CloseHandle(ph);
                } else {
                    logf("worker: pipe thread CreateThread failed err=%lu", (unsigned long)GetLastError());
                    g_pipeStarted.store(false);
                }
            }
            return 0;
        }
        if (GetTickCount64() > deadline) {
            logf("worker: timeout waiting for QCoreApplication::instance()");
            return 1;
        }
        if (!announced) {
            logf("worker: instance() null, polling...");
            announced = true;
        }
        Sleep(25);
    }
}

// ------------------------------------------------------------------ entry

static HANDLE g_instanceMutex = nullptr;

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        // Duplicate-injection guard: only one copy of this DLL per process.
        wchar_t mtxName[128];
        swprintf_s(mtxName, L"Local\\gp8_m25_handler_%lu", (unsigned long)GetCurrentProcessId());
        g_instanceMutex = CreateMutexW(nullptr, FALSE, mtxName);
        if (g_instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(g_instanceMutex);
            g_instanceMutex = nullptr;
            return FALSE;
        }
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_PIN,
                           (LPCWSTR)&DllMain, &pinned);
        HANDLE h = CreateThread(nullptr, 0, workerProc, nullptr, 0, nullptr);
        if (!h)
            return FALSE;
        CloseHandle(h);
        g_dllReady.store(true);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_instanceMutex) {
            CloseHandle(g_instanceMutex);
            g_instanceMutex = nullptr;
        }
    }
    return TRUE;
}

extern "C" __declspec(dllexport) unsigned int Gp8HandAbiVersion()
{
#ifdef GP8M25_TEST_ONLY
    return 0x00041001u; // M25 task-56 effects-batch2 test-only build
#else
    return 0x00041000u; // M25 task-56 effects-batch2 production build
#endif
}

extern "C" __declspec(dllexport) const char *Gp8HandM25VersionString()
{
    return kDllVersion;
}
