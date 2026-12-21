#pragma once
// Companion-only adapter for the LunaHost C ABI shipped with LunaTranslator
// 12.1.4.1 (NativeImpl/LunaHook/LunaHost/LunaHostDll.cpp). The DLL owns its
// callback threads for the life of this one-game Windows companion.
namespace luna {
struct Thread {
    DWORD pid;
    uint64_t address, context, split;
};
static_assert(sizeof(Thread) == 32 && offsetof(Thread, address) == 8);

struct Events {
    SRWLOCK lock = SRWLOCK_INIT;
    std::deque<std::string> lines;
    size_t bytes = 0;
    bool overflow = false;
    DWORD pid = 0;
    volatile LONG connected = 0, engine = 0;

    void push(std::string line) {
        line += '\n';
        AcquireSRWLockExclusive(&lock);
        if (lines.size() >= 512 || line.size() > 32768 || bytes + line.size() > 1024*1024)
            overflow = true;
        else {
            bytes += line.size();
            lines.push_back(std::move(line));
        }
        ReleaseSRWLockExclusive(&lock);
    }

    bool drain(SOCKET socket) {
        std::deque<std::string> batch;
        AcquireSRWLockExclusive(&lock);
        batch.swap(lines);
        bytes = 0;
        const bool full = overflow;
        ReleaseSRWLockExclusive(&lock);
        if (full) throw std::runtime_error("Too much text for the inspector. Try a longer flush delay.");
        for (const auto &line : batch) if (!sendAll(socket, line)) return false;
        return true;
    }
};
// No stop/unload API. Callbacks can run during shutdown, so their state must
// outlive C++ global destructors. Only the main thread touches the socket.
Events &events() {
    static auto *queue = new Events;
    return *queue;
}

std::string utf8(const wchar_t *text, int limit) {
    if (!text) return {};
    const int size = int(wcsnlen(text, limit));
    std::string result(size * 3, 0);
    result.resize(WideCharToMultiByte(CP_UTF8, 0, text, size, result.data(), int(result.size()), nullptr, nullptr));
    return result;
}

std::string quote(const std::string &text) {
    std::string out = "\"";
    for (unsigned char ch : text) {
        if (ch < 32) {
            char escaped[7];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", unsigned(ch));
            out += escaped;
        } else {
            if (ch == '"' || ch == '\\') out += '\\';
            out += char(ch);
        }
    }
    return out + '"';
}

std::string hex(uint64_t n) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%llx", static_cast<unsigned long long>(n));
    return buf;
}
std::string event(const char *type, DWORD pid) {
    return "{\"event\":" + quote(type) + ",\"pid\":" + std::to_string(pid);
}
std::string stream(const char *type, Thread t) {
    const auto key = std::to_string(t.pid) + ':' + hex(t.address) + ':' + hex(t.context) + ':' + hex(t.split);
    return event(type, t.pid) + ",\"key\":" + quote(key);
}
void connected(DWORD pid) {
    if (pid != events().pid) return;
    events().push(event("connected", pid) + "}");
    InterlockedExchange(&events().connected, 1);
}
void disconnected(DWORD pid) {
    if (pid != events().pid) return;
    InterlockedExchange(&events().connected, 0);
    events().push(event("disconnected", pid) + "}");
}
void created(const wchar_t *code, const char *name, Thread t, bool) {
    if (t.pid != events().pid) return;
    std::string label = name ? std::string(name, strnlen(name, 256)) : "";
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label.data(), int(label.size()), nullptr, 0))
        label.clear();
    events().push(stream("thread", t) + ",\"ctx\":" + quote(hex(t.context)) +
        ",\"ctx2\":" + quote(hex(t.split)) + ",\"name\":" + quote(label) +
        ",\"hookcode\":" + quote(utf8(code, 512)) + "}");
}
void removed(const wchar_t *, const char *, Thread t) {
    if (t.pid == events().pid) events().push(stream("thread_removed", t) + "}");
}
void output(const wchar_t *, const char *, Thread t, const wchar_t *line) {
    if (t.pid == events().pid)
        events().push(stream("text", t) + ",\"text\":" + quote(utf8(line, 4096)) + "}");
}
void info(int kind, const wchar_t *) {
    if (kind == 4) InterlockedExchange(&events().engine, 1); // HOSTINFO::EngineType
}
void inserted(DWORD, uint64_t, const wchar_t *) {}
void embed(const wchar_t *, Thread) {}
wchar_t *translate(const wchar_t *) { return nullptr; }
void emulator(const wchar_t *, const wchar_t *, const wchar_t *) {}

using Start = void (*)(decltype(&connected), decltype(&disconnected), decltype(&created),
    decltype(&removed), decltype(&output), decltype(&info), decltype(&inserted),
    decltype(&embed), decltype(&translate), decltype(&emulator));

template<class Fn> Fn load(HMODULE dll, const char *name) {
    const auto fn = GetProcAddress(dll, name);
    if (!fn) throw std::runtime_error("Unsupported LunaHost version. Repair the text tools.");
    return reinterpret_cast<Fn>(fn);
}

struct Host {
    HMODULE dll;
    Start start = load<Start>(dll, "Luna_Start");
    void (*settings)(int,int,int,int,bool) = load<decltype(settings)>(dll,"Luna_Settings");
    void (*connect)(DWORD) = load<decltype(connect)>(dll,"Luna_ConnectProcess");
    bool (*needsHook)(DWORD) = load<decltype(needsHook)>(dll,"Luna_CheckIfNeedInject");
    void (*detach)(DWORD) = load<decltype(detach)>(dll,"Luna_DetachProcess");
    void (*pc)(DWORD,int) = load<decltype(pc)>(dll,"Luna_InsertPCHooks");
    void (*insert)(DWORD,const wchar_t *) = load<decltype(insert)>(dll,"Luna_InsertHookCode");
    int flush = 150, codepage = 932;
    void apply() { settings(flush, codepage, 3000, 100000, false); }
    void generic() { pc(events().pid, 0); pc(events().pid, 1); }
    bool command(const std::string &line) {
        if (helperCommand(line, std::to_string(events().pid)).empty()) return false;
        if (line == "pchooks") { generic(); return true; }
        if (line.rfind("insert ", 0) == 0) {
            std::wstring code(line.size(), 0);
            const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data()+7,
                                                  int(line.size()-7), code.data(), int(code.size()));
            if (!count || count > 512) return false;
            insert(events().pid, code.c_str());
            return true;
        }
        if (line.rfind("flush ", 0) == 0) flush = std::stoi(line.substr(6));
        else codepage = std::stoi(line.substr(9));
        apply();
        return true;
    }
};

// Use only the bundled LunaTranslator helper for the launcher's verified
// game and matching, catalog-verified engine. No process or path from the UI.
void startGameHook(const Target &game, const std::wstring &dir) {
    const auto bits = game.bits == 32 ? L"32"s : L"64"s;
    const auto helper = dir + L"\\LunaSubprocess" + bits + L".exe";
    const auto engine = dir + L"\\LunaHook" + bits + L".dll";
    auto command = L"\"" + helper + L"\" dllinject " + std::to_wstring(game.pid) + L" \"" + engine + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (WaitForSingleObject(game.process.get(), 0) != WAIT_TIMEOUT ||
        !CreateProcessW(helper.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, dir.c_str(), &startup, &process))
        throw std::runtime_error("LunaTranslator could not start its game helper.");
    Handle child(process.hProcess), thread(process.hThread);
    if (WaitForSingleObject(child.get(), 8000) != WAIT_OBJECT_0) {
        TerminateProcess(child.get(), 1);
        throw std::runtime_error("LunaTranslator game helper timed out.");
    }
}

void run(SOCKET socket, const Target &game, const std::wstring &dir) {
    auto dll = LoadLibraryExW((dir + L"\\LunaHost64.dll").c_str(), nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) throw std::runtime_error("Could not load the approved LunaHost library.");
    Host host{dll};
    auto &queue = events();
    queue.pid = game.pid;
    if (!sendAll(socket, event("target", game.pid) + ",\"controls\":true}\n")) return;
    host.start(connected, disconnected, created, removed, output, info, inserted, embed, translate, emulator);
    host.apply();
    queue.push("{\"event\":\"ready\",\"flushMs\":150,\"codepage\":932}");
    host.connect(game.pid);
    struct Detach {
        Host &host;
        ~Detach() { host.detach(events().pid); }
    } detach{host};
    if (host.needsHook(game.pid)) startGameHook(game, dir);
    const auto deadline = GetTickCount64() + 8000;
    ULONGLONG fallback = 0;
    std::string pending;
    while (WaitForSingleObject(game.process.get(), 10) == WAIT_TIMEOUT) {
        if (!queue.drain(socket)) return;
        if (socketReadable(socket) && !readControls(socket, pending,
            [&](const std::string &cmd) { return host.command(cmd); })) return;
        const auto now = GetTickCount64();
        if (!fallback && InterlockedCompareExchange(&queue.connected, 0, 0))
            fallback = now + 1500;
        if (!fallback && now >= deadline)
            throw std::runtime_error("LunaHost did not connect. Retry with the compatibility backend.");
        if (fallback && now >= fallback) {
            if (!InterlockedCompareExchange(&queue.engine, 0, 0)) host.generic();
            fallback = ~ULONGLONG(0);
        }
    }
    queue.drain(socket);
}
} // namespace luna
