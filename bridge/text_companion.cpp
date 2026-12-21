// Windows-only companion of one supervised umu launch.
#define _WIN32_WINNT 0x0602
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <array>
#include <string>
#include <stdexcept>
#include <memory>
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <cstdint>
#include <cstdio>

namespace {
struct Close { void operator()(void *h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); } };
using Handle = std::unique_ptr<void, Close>;
using namespace std::string_literals;

std::wstring env(const wchar_t *key) {
    std::wstring value(32768, 0);
    DWORD n = GetEnvironmentVariableW(key, value.data(), DWORD(value.size()));
    if (!n || n >= value.size()) throw std::runtime_error("Incomplete hook session configuration.");
    value.resize(n);
    return value;
}
std::string ascii(const std::wstring &v) { return std::string(v.begin(), v.end()); }

bool sendAll(SOCKET socket, const std::string &line) {
    size_t offset = 0;
    while (offset < line.size()) {
        int n = send(socket, line.data() + offset, int(line.size() - offset), 0);
        if (n <= 0) return false;
        offset += n;
    }
    return true;
}
SOCKET inspector() {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return INVALID_SOCKET;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<u_short>(std::stoi(env(L"NOVELTY_TEXT_PORT"))));
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    DWORD timeout = 500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
    auto expected = ascii(env(L"NOVELTY_TEXT_REPLY")) + "\n";
    if (connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) ||
        !sendAll(s, "{\"event\":\"hello\",\"token\":\"" + ascii(env(L"NOVELTY_TEXT_TOKEN")) + "\"}\n")) {
        closesocket(s); return INVALID_SOCKET;
    }
    std::string reply(expected.size(), 0);
    size_t offset = 0;
    while (offset < reply.size()) {
        int n = recv(s, reply.data()+offset, int(reply.size()-offset), 0);
        if (n <= 0) break;
        offset += n;
    }
    if (reply != expected) { closesocket(s); return INVALID_SOCKET; }
    return s;
}
bool socketReadable(SOCKET s) {
    fd_set set;
    FD_ZERO(&set); FD_SET(s, &set);
    timeval zero{};
    return select(0, &set, nullptr, nullptr, &zero) != 0;
}
// The private inspector socket accepts only settings and text hook requests.
// Never forward arbitrary JSON or allow the client to supply a process ID.
std::string helperCommand(const std::string &line, const std::string &pid) {
    if (line == "pchooks") return "{\"cmd\":\"pchooks\",\"pid\":" + pid + "}\n";
    if (line.rfind("insert ", 0) == 0 && line.size() > 7) {
        std::string code;
        for (unsigned char ch : line.substr(7)) {
            if (ch < 32 || ch == 127) return {};
            if (ch == '"' || ch == '\\') code += '\\';
            code += char(ch);
        }
        return "{\"cmd\":\"insert\",\"pid\":" + pid + ",\"code\":\"" + code + "\"}\n";
    }
    const auto space = line.find(' ');
    if (space == std::string::npos) return {};
    const auto cmd = line.substr(0, space), number = line.substr(space + 1);
    if ((cmd != "flush" && cmd != "codepage") || number.empty() || number.size() > 5 ||
        number.front() == '0' || number.find_first_not_of("0123456789") != std::string::npos ||
        std::stoi(number) > (cmd == "flush" ? 1500 : 65535)) return {};
    return "{\"cmd\":\"" + cmd + "\",\"" + (cmd == "flush" ? "ms" : "codepage") + "\":" + number + "}\n";
}

template<typename Apply>
bool readControls(SOCKET socket, std::string &pending, Apply apply) {
    char buffer[1024];
    const int n = recv(socket, buffer, sizeof(buffer), 0);
    if (n <= 0) return false;
    for (int i = 0; i < n; ++i) {
        if (buffer[i] != '\n') {
            if (pending.size() >= 2048) return false;
            pending += buffer[i];
            continue;
        }
        if (!apply(pending)) return false;
        pending.clear();
    }
    return true;
}
bool fileIdentity(const std::wstring &path, BY_HANDLE_FILE_INFORMATION &id) {
    Handle h(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, 0, nullptr));
    return h.get() != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h.get(), &id) &&
           (id.nFileIndexHigh || id.nFileIndexLow);
}
struct Target { Handle process; DWORD pid{}; int bits{}; };
Target target(const std::wstring &image, ULONGLONG earliest) {
    BY_HANDLE_FILE_INFORMATION expected{};
    if (!fileIdentity(image, expected)) throw std::runtime_error("Game executable is inaccessible inside Wine.");
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
    Target found;
    const auto basename = image.substr(image.find_last_of(L"\\/") + 1);
    if (!Process32FirstW(snapshot.get(), &entry)) return found;
    do {
        if (_wcsicmp(entry.szExeFile, basename.c_str())) continue;
        Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ProcessID));
        wchar_t path[32768]; DWORD n = DWORD(std::size(path)); BY_HANDLE_FILE_INFORMATION actual{};
        if (!h || !QueryFullProcessImageNameW(h.get(), 0, path, &n) || !fileIdentity({path, n}, actual)) continue;
        if (expected.dwVolumeSerialNumber != actual.dwVolumeSerialNumber ||
            expected.nFileIndexHigh != actual.nFileIndexHigh || expected.nFileIndexLow != actual.nFileIndexLow) continue;
        FILETIME created, end, kernel, user;
        if (!GetProcessTimes(h.get(), &created, &end, &kernel, &user)) continue;
        ULARGE_INTEGER when; when.LowPart = created.dwLowDateTime; when.HighPart = created.dwHighDateTime;
        if (when.QuadPart < earliest || found.process)
            throw std::runtime_error("Another copy of this executable is in the prefix. Close it and retry.");
        // Respect a protected process when the runner implements the Windows query.
        PROCESS_PROTECTION_LEVEL_INFORMATION protection{};
        if (GetProcessInformation(h.get(), ProcessProtectionLevelInfo, &protection, sizeof(protection)) &&
            protection.ProtectionLevel != PROTECTION_LEVEL_NONE)
            throw std::runtime_error("This game is a protected process.");
        BOOL wow = FALSE;
        if (!IsWow64Process(h.get(), &wow)) throw std::runtime_error("Cannot determine game architecture.");
        found = {std::move(h), entry.th32ProcessID, wow ? 32 : 64};
    } while (Process32NextW(snapshot.get(), &entry));
    return found;
}
#include "luna_host.h"

struct Pipe {
    Handle read, write;
    Pipe() {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE r, w;
        if (!CreatePipe(&r, &w, &sa, 8192)) throw std::runtime_error("Cannot open text helper pipes.");
        read.reset(r); write.reset(w);
    }
};
void attach(SOCKET s, const Target &game, const std::wstring &dir, Handle &job) {
    if (GetEnvironmentVariableW(L"NOVELTY_TEXT_PROVIDER", nullptr, 0) &&
        env(L"NOVELTY_TEXT_PROVIDER") == L"direct") {
        luna::run(s, game, dir);
        return;
    }
    Pipe input, output;
    if (!SetHandleInformation(input.write.get(), HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(output.read.get(), HANDLE_FLAG_INHERIT, 0))
        throw std::runtime_error("Cannot isolate text helper pipes.");
    job.reset(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error("Wine could not create a cleanup job for the text helper.");
    auto exe = dir + L"\\kimochi-hookd-x64.exe";
    auto command = L"\"" + exe + L"\" luna --dir \"" + env(L"NOVELTY_TEXT_ENGINE") + L"\"";
    // Only stdout carries events. Keep diagnostic writes out of the JSON pipe.
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle diagnostics(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (diagnostics.get() == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot redirect text helper diagnostics.");
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.read.get(); startup.hStdOutput = output.write.get();
    startup.hStdError = diagnostics.get();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, dir.c_str(), &startup, &pi))
        throw std::runtime_error("The verified Windows text helper could not start.");
    Handle child(pi.hProcess), thread(pi.hThread);
    // Keep the provider suspended until its descendants are covered by the job.
    if (!AssignProcessToJobObject(job.get(), child.get()) || ResumeThread(thread.get()) == DWORD(-1)) {
        TerminateProcess(child.get(), 1);
        throw std::runtime_error("Wine could not supervise the Windows text helper.");
    }
    input.read.reset(); output.write.reset();
    if (WaitForSingleObject(game.process.get(), 0) == WAIT_OBJECT_0) return;
    auto pid = std::to_string(game.pid);
    sendAll(s, "{\"event\":\"target\",\"controls\":true,\"pid\":" + pid + "}\n");
    auto request = "{\"cmd\":\"attach\",\"pid\":" + pid + ",\"bits\":" + std::to_string(game.bits) + ",\"pcHooks\":\"auto\"}\n";
    DWORD count = 0;
    if (!WriteFile(input.write.get(), request.data(), DWORD(request.size()), &count, nullptr) || count != request.size())
        throw std::runtime_error("Text helper did not accept the game.");
    HANDLE watched[]{game.process.get(), child.get()};
    ULONGLONG deadline = 0;
    std::string pending;
    for (;;) {
        auto state = deadline ? WaitForSingleObject(child.get(), 10) : WaitForMultipleObjects(2, watched, FALSE, 20);
        if (!deadline && state == WAIT_OBJECT_0) {
            input.write.reset(); // EOF asks the provider to detach and flush its last lines.
            deadline = GetTickCount64() + 500;
            continue;
        }
        if (deadline && GetTickCount64() >= deadline) break;
        if (state == WAIT_FAILED) throw std::runtime_error("Lost the game process handle.");
        if (!deadline && socketReadable(s) && !readControls(s, pending, [&](const std::string &line) {
            const auto cmd = helperCommand(line, pid);
            DWORD written = 0;
            return !cmd.empty() && WriteFile(input.write.get(), cmd.data(), DWORD(cmd.size()), &written, nullptr) &&
                   written == cmd.size();
        })) break;
        DWORD available = 0;
        if (PeekNamedPipe(output.read.get(), nullptr, 0, nullptr, &available, nullptr) && available) {
            char buffer[8192];
            if (!ReadFile(output.read.get(), buffer, std::min<DWORD>(available, sizeof(buffer)), &count, nullptr) ||
                !sendAll(s, std::string(buffer, count))) break;
        } else if (deadline && state == WAIT_OBJECT_0) break;
        else if (state == WAIT_OBJECT_0 + 1) throw std::runtime_error("Text helper exited before the game.");
    }
    input.write.reset(); // EOF requests detach. The job owns the provider and its bitness helper.
    if (!deadline) WaitForSingleObject(child.get(), 500);
}
}
int main() {
    SOCKET s = INVALID_SOCKET;
    Handle job;
    try {
        s = inspector();
        if (s == INVALID_SOCKET) return 1;
        auto image = env(L"NOVELTY_TEXT_IMAGE"), dir = env(L"NOVELTY_TEXT_TOOLS");
        auto confirmed = env(L"NOVELTY_TEXT_PRESENT");
        auto earliest = std::stoull(env(L"NOVELTY_TEXT_EARLIEST"));
        ULONGLONG waitMs = 10000;
        try {
            const auto configured = std::stoull(env(L"NOVELTY_TEXT_TIMEOUT_MS"));
            if (configured >= 1000 && configured <= 30000) waitMs = configured;
        } catch (...) {}
        auto start = GetTickCount64();
        do {
            if (socketReadable(s)) return 0;
            if (GetFileAttributesW(confirmed.c_str()) != INVALID_FILE_ATTRIBUTES) {
                auto game = target(image, earliest);
                if (game.process) {
                    attach(s, game, dir, job);
                    sendAll(s, "{\"event\":\"stopped\"}\n");
                    closesocket(s);
                    return 0;
                }
            }
            Sleep(40);
        } while (GetTickCount64() - start < waitMs);
        throw std::runtime_error("Could not identify the launched Windows game. Launchers that start a different executable require selecting the game executable.");
    } catch (const std::exception &e) {
        if (s != INVALID_SOCKET) {
            // All diagnostic messages are fixed English strings from this bridge.
            sendAll(s, "{\"event\":\"error\",\"text\":\""s + e.what() + "\"}\n");
            closesocket(s);
        }
        return 1;
    }
}
