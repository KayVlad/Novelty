// A Windows fixture for checking extraction and post-exit save capture in Proton.
#include <windows.h>

int main(void) {
    CreateDirectoryW(L"savedata", NULL);
    HANDLE save = CreateFileW(L"savedata/slot.dat", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    FILETIME started;
    DWORD written = 0;
    GetSystemTimeAsFileTime(&started);
    if (save == INVALID_HANDLE_VALUE || !WriteFile(save, &started, sizeof(started), &written, NULL))
        return 1;
    CloseHandle(save);

    HDC dc = CreateCompatibleDC(NULL);
    for (unsigned i = 0; i < 55; ++i) {
        const wchar_t *text = i % 2 ? L"春の風が吹いた。" : L"月が海を照らす。";
        SIZE extent;
        TextOutW(dc, 0, 0, text, lstrlenW(text));
        GetTextExtentPoint32W(dc, text, lstrlenW(text), &extent);
        Sleep(200);
    }
    DeleteDC(dc);
    HANDLE done = CreateFileW(L"end.marker", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (done == INVALID_HANDLE_VALUE) return 1;
    CloseHandle(done);
    return 0;
}
