// Per-user installer and uninstaller. The payload files are embedded as resources (see installer.rc).
// BloodClip-Setup.exe [/S] [/DESKTOP] [/DIR=path]   Uninstall.exe [/S]   Neither touches clips or settings.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <string>
typedef std::wstring W;
static const wchar_t *UK = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\BloodClip", *VERSION = L"1.2.0";
static const wchar_t *FILES[] = {L"BloodClip.exe", L"bloodcap.dll", L"assets\\logo.rgba", L"README.md", L"LICENSES.txt", L"assets\\sounds\\saved.wav", L"assets\\sounds\\failed.wav", L"assets\\sounds\\started.wav", L"assets\\sounds\\paused.wav", L"assets\\sounds\\mic.wav"};
static const int N = sizeof FILES / sizeof *FILES;
static W folder(REFKNOWNFOLDERID id) { PWSTR p = 0; W r; if (SUCCEEDED(SHGetKnownFolderPath(id, 0, 0, &p))) r = p; CoTaskMemFree(p); return r; }
static bool quiet;

static bool write_new(int id, const W &path) { // <file>.new first, so a failed upgrade leaves the old version whole
    HRSRC r = FindResourceW(0, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA); if (!r) return false; DWORD n = SizeofResource(0, r), w = 0;
    HANDLE f = CreateFileW((path + L".new").c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); if (f == INVALID_HANDLE_VALUE) return false;
    bool ok = WriteFile(f, LockResource(LoadResource(0, r)), n, &w, 0) && w == n; CloseHandle(f); return ok;
}
static void link(const W &at, const W &exe) {
    IShellLinkW *l = 0; IPersistFile *f = 0; if (FAILED(CoCreateInstance(CLSID_ShellLink, 0, CLSCTX_ALL, IID_IShellLinkW, (void **)&l))) return;
    l->SetPath(exe.c_str()); l->SetWorkingDirectory(exe.substr(0, exe.rfind(L'\\')).c_str()); l->SetIconLocation(exe.c_str(), 0); l->SetDescription(L"Save the last moments of your game");
    if (SUCCEEDED(l->QueryInterface(IID_IPersistFile, (void **)&f))) { f->Save(at.c_str(), TRUE); f->Release(); } l->Release();
}
static bool stop_running() { // ask a running copy to exit through its own tray command
    HWND h = FindWindowW(L"BloodClipMsg", 0); if (!h) return true; DWORD pid; GetWindowThreadProcessId(h, &pid); HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, 0, pid);
    PostMessageW(h, WM_COMMAND, 105, 0); bool ok = !p || WaitForSingleObject(p, 10000) == WAIT_OBJECT_0;
    if (!ok) { TerminateProcess(p, 1); ok = WaitForSingleObject(p, 3000) == WAIT_OBJECT_0; } // 1.0 could not exit while hidden in the tray
    if (p) CloseHandle(p); return ok;
}
static void sets(HKEY k, const wchar_t *n, const W &v) { RegSetValueExW(k, n, 0, REG_SZ, (BYTE *)v.c_str(), (DWORD)(v.size() + 1) * 2); }

// A native task dialog. Returns the button id; `check` receives the checkbox.
static int ask(const W &head, const W &body, const wchar_t *yes, const wchar_t *no, const wchar_t *box = 0, BOOL *check = 0, PCWSTR icon = 0) {
    if (quiet) return IDOK; TASKDIALOG_BUTTON b[2] = {{IDOK, yes}, {IDCANCEL, no}}; TASKDIALOGCONFIG c{}; c.cbSize = sizeof c; c.hInstance = GetModuleHandleW(0); c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    c.pszWindowTitle = L"BloodClip"; c.pszMainInstruction = head.c_str(); c.pszContent = body.c_str(); c.pButtons = b; c.cButtons = no ? 2 : 1; c.nDefaultButton = IDOK; c.pszVerificationText = box; c.pszMainIcon = icon ? icon : MAKEINTRESOURCEW(1);
    int r = 0; if (FAILED(TaskDialogIndirect(&c, &r, 0, check))) r = MessageBoxW(0, (head + L"\n\n" + body).c_str(), L"BloodClip", (no ? MB_OKCANCEL : MB_OK) | MB_ICONINFORMATION); return r;
}
static int uninstall(const W &me) {
    W dir = me.substr(0, me.rfind(L'\\'));
    if (ask(L"Remove BloodClip?", L"Your clips and settings stay on this PC.", L"Remove", L"Cancel") != IDOK) return 1;
    if (!stop_running()) { ask(L"BloodClip is still running", L"Quit it from the tray and run this again.", L"Close", 0, 0, 0, TD_WARNING_ICON); return 2; }
    for (auto f : FILES) DeleteFileW((dir + L"\\" + f).c_str()); RemoveDirectoryW((dir + L"\\assets\\sounds").c_str()); RemoveDirectoryW((dir + L"\\assets").c_str());
    DeleteFileW((folder(FOLDERID_Programs) + L"\\BloodClip.lnk").c_str()); DeleteFileW((folder(FOLDERID_Desktop) + L"\\BloodClip.lnk").c_str()); RegDeleteKeyW(HKEY_CURRENT_USER, UK);
    HKEY k; if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k)) {
        wchar_t v[1024] = L""; DWORD n = sizeof v; if (!RegQueryValueExW(k, L"BloodClip", 0, 0, (BYTE *)v, &n) && W(v).find(dir) != W::npos) RegDeleteValueW(k, L"BloodClip"); RegCloseKey(k); }
    // A running exe cannot delete itself: move it to the temp folder, where Windows clears it at the next restart.
    wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t); W away = W(t) + L"BloodClip-uninstall-" + std::to_wstring(GetTickCount()) + L".exe"; if (MoveFileExW(me.c_str(), away.c_str(), 0)) MoveFileExW(away.c_str(), 0, MOVEFILE_DELAY_UNTIL_REBOOT);
    SetCurrentDirectoryW(t); RemoveDirectoryW(dir.c_str()); ask(L"BloodClip was removed", L"Your clips are still in their folder.", L"Close", 0); return 0;
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED); wchar_t me[MAX_PATH]; GetModuleFileNameW(0, me, MAX_PATH); W dir = folder(FOLDERID_LocalAppData) + L"\\Programs\\BloodClip"; BOOL desktop = FALSE; int argc; wchar_t **av = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) { W a = av[i]; if (a == L"/S") quiet = true; else if (a == L"/DESKTOP") desktop = TRUE; else if (a.compare(0, 5, L"/DIR=") == 0) dir = a.substr(5); }
    if (!FindResourceW(0, MAKEINTRESOURCEW(101), (LPCWSTR)RT_RCDATA)) return uninstall(me); // no payload: this copy is the uninstaller
    bool upgrade = GetFileAttributesW((dir + L"\\BloodClip.exe").c_str()) != INVALID_FILE_ATTRIBUTES; if (upgrade) desktop = desktop || GetFileAttributesW((folder(FOLDERID_Desktop) + L"\\BloodClip.lnk").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (ask(upgrade ? L"Update BloodClip to " + W(VERSION) : L"Install BloodClip " + W(VERSION), (upgrade ? W(L"Your clips and settings are kept. BloodClip restarts if it is open.\n\n") : W(L"Installs for your account only. No administrator rights needed.\n\n")) + dir, upgrade ? L"Update" : L"Install", L"Cancel", L"Add a desktop shortcut", &desktop) != IDOK) return 1;
    if (!stop_running()) { ask(L"BloodClip did not close", L"Quit it from the tray and run Setup again.", L"Close", 0, 0, 0, TD_WARNING_ICON); return 2; }
    SHCreateDirectoryExW(0, (dir + L"\\assets\\sounds").c_str(), 0); W exe = dir + L"\\BloodClip.exe"; bool ok = true;
    auto path = [&](int i) { return dir + L"\\" + (i < N ? FILES[i] : L"Uninstall.exe"); }; for (int i = 0; i <= N && ok; i++) ok = write_new(i < N ? 101 + i : 199, path(i));
    for (int i = 0; i <= N && ok; i++) ok = MoveFileExW((path(i) + L".new").c_str(), path(i).c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!ok) { for (int i = 0; i <= N; i++) DeleteFileW((path(i) + L".new").c_str()); ask(L"Some files could not be written", L"Check that the drive has free space and that no other program is using BloodClip's folder, then try again.", L"Close", 0, 0, 0, TD_ERROR_ICON); return 3; }
    link(folder(FOLDERID_Programs) + L"\\BloodClip.lnk", exe); if (desktop) link(folder(FOLDERID_Desktop) + L"\\BloodClip.lnk", exe);
    HKEY k; if (!RegCreateKeyExW(HKEY_CURRENT_USER, UK, 0, 0, 0, KEY_SET_VALUE, 0, &k, 0)) {
        sets(k, L"DisplayName", L"BloodClip"); sets(k, L"DisplayVersion", VERSION); sets(k, L"Publisher", L"BloodClip"); sets(k, L"DisplayIcon", exe); sets(k, L"InstallLocation", dir); sets(k, L"UninstallString", L"\"" + dir + L"\\Uninstall.exe\""); sets(k, L"QuietUninstallString", L"\"" + dir + L"\\Uninstall.exe\" /S");
        DWORD one = 1, kb = 5200; RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (BYTE *)&one, 4); RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (BYTE *)&one, 4); RegSetValueExW(k, L"EstimatedSize", 0, REG_DWORD, (BYTE *)&kb, 4); RegCloseKey(k); }
    if (!quiet && ask(upgrade ? L"BloodClip is up to date" : L"BloodClip is installed", L"Find it in the Start menu.", L"Open BloodClip", L"Close") == IDOK) ShellExecuteW(0, L"open", exe.c_str(), 0, dir.c_str(), SW_SHOWNORMAL);
    return 0;
}
