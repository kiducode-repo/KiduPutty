/*
 * Windows Installer embedded UI. The installer still owns component
 * selection, elevation, file copying and rollback. Its session handle is
 * valid only during InitializeEmbeddedUI. Keep the actual dialog on its
 * own thread so it can repaint while the engine is busy.
 */
#define _WIN32_MSI 500
#include "putty.h"
#include "utils/kidutheme.h"
#include "session-import.h"
#include "setup-ids.h"
#include <commctrl.h>
#include <msiquery.h>
#include <shlobj.h>
#include <strsafe.h>
#include <wctype.h>

/* Keep the embedded UI independent of the terminal's runtime. */
HMODULE load_system32_dll(const char *name)
{
    return LoadLibraryExA(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

#ifndef INSTALLUILEVEL_UACONLY
#define INSTALLUILEVEL_UACONLY 0x200
#endif

enum { SETUP_PROGRESS = WM_APP + 1, SETUP_DONE };
enum operation { INSTALL, REPAIR, REMOVE };
enum page { OPTIONS, CONFIRM_REMOVE, WORKING, FINISHED };

static struct {
    HINSTANCE module;
    HWND window;
    HANDLE ready, thread;
    HFONT heading, brand;
    HICON logo;
    enum operation operation;
    enum page page;
    bool confirmed, success, has_sessions;
    LONG cancel;
    DWORD result;
    wchar_t product[40], component[40], version[64], path[MAX_PATH];
    wchar_t features[128];
} ui;

static struct {
    int id;
    const wchar_t *feature;
    bool selected;
} extras[] = {
    { IDC_DESKTOP, L"DesktopFeature", false },
    { IDC_ADD_PATH, L"PathFeature", false },
    { IDC_PPK, L"PPKFeature", false },
};

/* Embedded UI runs before MSI migrates features. Start with the choices
 * from the installed suite, respecting any explicit INSTALLDIR override. */
static void previous_installation(MSIHANDLE session)
{
    wchar_t upgrade[40], product[40];
    DWORD size = lenof(upgrade);
    if (MsiGetPropertyW(session, L"UpgradeCode", upgrade, &size) != ERROR_SUCCESS ||
        !size)
        return;

    for (DWORD i = 0; MsiEnumRelatedProductsW(upgrade, 0, i, product) ==
             ERROR_SUCCESS; i++) {
        wchar_t file[MAX_PATH];
        size = lenof(file);
        if (MsiGetComponentPathW(product, ui.component, file, &size) !=
                INSTALLSTATE_LOCAL)
            continue;
        wchar_t *leaf = wcsrchr(file, L'\\');
        if (leaf && !*ui.path) {
            *leaf = 0;
            StringCchCopyW(ui.path, lenof(ui.path), file);
        }
        for (size_t j = 0; j < lenof(extras); j++)
            extras[j].selected = MsiQueryFeatureStateW(
                product, extras[j].feature) == INSTALLSTATE_LOCAL;
        break;
    }
}

static void show(int id, bool visible)
{
    ShowWindow(GetDlgItem(ui.window, id), visible ? SW_SHOW : SW_HIDE);
}

static bool checked(int id)
{
    return IsDlgButtonChecked(ui.window, id) == BST_CHECKED;
}

static void set_text(int id, const wchar_t *text)
{
    SetDlgItemTextW(ui.window, id, text);
}

static void ready_page(void)
{
    bool install = ui.operation == INSTALL;
    ui.page = OPTIONS;
    set_text(IDC_HEADING, install ? L"Install KiduPuTTY" : L"Manage KiduPuTTY");
    set_text(IDC_DESCRIPTION, install ?
             L"Setup installs the full suite and adds Start menu shortcuts." :
             L"Repair the installed files or remove KiduPuTTY from this computer. "
             L"Your saved sessions will be kept.");
    set_text(IDOK, install ? L"&Install" : L"&Repair");
    for (int id = IDC_LOCATION; id <= IDC_PPK; id++)
        show(id, install);
    show(IDC_REMOVE, !install);
    show(IDC_PROGRESS, false);
    show(IDC_COPY, false);
    show(IDC_COPY_HINT, false);
    show(IDC_LAUNCH, false);
}

static void begin_install(void)
{
    if (ui.operation == INSTALL) {
        GetDlgItemTextW(ui.window, IDC_PATH, ui.path, lenof(ui.path));
        if (!iswalpha(ui.path[0]) || ui.path[1] != L':' ||
            ui.path[2] != L'\\' || !ui.path[3] ||
            wcspbrk(ui.path + 2, L":*?\"<>|/") ||
            wcslen(ui.path) > MAX_PATH - 32) {
            set_text(IDC_STATUS, L"Choose a valid local installation folder.");
            SetFocus(GetDlgItem(ui.window, IDC_PATH));
            return;
        }
        StringCchCopyW(ui.features, lenof(ui.features), L"FilesFeature");
        for (size_t i = 0; i < lenof(extras); i++) {
            if (checked(extras[i].id)) {
                StringCchCatW(ui.features, lenof(ui.features), L",");
                StringCchCatW(ui.features, lenof(ui.features), extras[i].feature);
            }
        }
    }
    ui.page = WORKING;
    set_text(IDC_HEADING, ui.operation == INSTALL ? L"Installing KiduPuTTY" :
             ui.operation == REMOVE ? L"Removing KiduPuTTY" : L"Repairing KiduPuTTY");
    set_text(IDC_DESCRIPTION, L"Please wait while Windows updates your installation.");
    set_text(IDC_STATUS, L"");
    for (int id = IDC_LOCATION; id <= IDC_PPK; id++)
        show(id, false);
    show(IDC_REMOVE, false);
    show(IDOK, false);
    show(IDC_PROGRESS, true);
    SetFocus(GetDlgItem(ui.window, IDCANCEL));
    ui.confirmed = true;
    SetEvent(ui.ready);
}

static void finish_page(DWORD result)
{
    ui.page = FINISHED;
    ui.success = result == ERROR_SUCCESS || result == ERROR_SUCCESS_REBOOT_REQUIRED;
    bool offer = ui.success && ui.operation == INSTALL;
    if (offer)
        kidu_user_sessions(false, &ui.has_sessions);
    set_text(IDC_HEADING,
        !ui.success ? (result == ERROR_INSTALL_USEREXIT ?
                       L"Setup cancelled" : L"Setup could not finish") :
        ui.operation == INSTALL ? L"KiduPuTTY is ready" :
        ui.operation == REPAIR ? L"KiduPuTTY repaired" : L"KiduPuTTY removed");
    set_text(IDC_DESCRIPTION,
        !ui.success ? L"Windows did not complete the requested changes." :
        result == ERROR_SUCCESS_REBOOT_REQUIRED ?
            L"Restart Windows to finish applying the changes." :
        offer ? L"You can open KiduPuTTY and the other tools from the Start menu." :
        L"Your saved sessions have been kept.");
    wchar_t status[80] = L"";
    if (!ui.success && result != ERROR_INSTALL_USEREXIT)
        StringCchPrintfW(status, lenof(status), L"Windows Installer error %lu.", result);
    set_text(IDC_STATUS, status);
    show(IDC_PROGRESS, false);
    show(IDCANCEL, false);
    show(IDC_COPY, offer && ui.has_sessions);
    show(IDC_COPY_HINT, offer && ui.has_sessions);
    if (offer && !ui.has_sessions) {
        RECT r;
        GetWindowRect(GetDlgItem(ui.window, IDC_COPY), &r);
        MapWindowPoints(NULL, ui.window, (POINT *)&r, 2);
        SetWindowPos(GetDlgItem(ui.window, IDC_LAUNCH), NULL, r.left, r.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    show(IDC_LAUNCH, offer);
    set_text(IDOK, L"&Finish");
    show(IDOK, true);
    SendMessage(ui.window, DM_SETDEFID, IDOK, 0);
    SetFocus(GetDlgItem(ui.window, IDOK));
    SetForegroundWindow(ui.window);
}

static void finish(void)
{
    if (ui.success && ui.operation == INSTALL) {
        bool found;
        if (checked(IDC_COPY) && kidu_user_sessions(true, &found) != ERROR_SUCCESS) {
            set_text(IDC_STATUS, L"Copy failed. Retry or clear the copy option to finish.");
            return;
        }
        if (checked(IDC_LAUNCH)) {
            wchar_t file[MAX_PATH];
            DWORD size = lenof(file);
            if (MsiGetComponentPathW(ui.product, ui.component, file, &size) !=
                    INSTALLSTATE_LOCAL ||
                (INT_PTR)ShellExecuteW(ui.window, L"open", file, NULL, NULL,
                                      SW_SHOWNORMAL) <= 32) {
                set_text(IDC_STATUS, L"Could not launch KiduPuTTY. Try the Start menu.");
                CheckDlgButton(ui.window, IDC_LAUNCH, BST_UNCHECKED);
                return;
            }
        }
    }
    EndDialog(ui.window, IDOK);
}

static int CALLBACK folder_init(HWND dlg, UINT msg, LPARAM lp, LPARAM data)
{
    if (msg == BFFM_INITIALIZED)
        SendMessageW(dlg, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static void browse(void)
{
    wchar_t path[MAX_PATH];
    GetDlgItemTextW(ui.window, IDC_PATH, path, lenof(path));
    BROWSEINFOW bi = {0};
    bi.hwndOwner = ui.window;
    bi.lpszTitle = L"Choose the KiduPuTTY installation folder";
    bi.ulFlags = BIF_NEWDIALOGSTYLE | BIF_RETURNONLYFSDIRS;
    bi.lpfn = folder_init;
    bi.lParam = (LPARAM)path;
    LPITEMIDLIST item = SHBrowseForFolderW(&bi);
    if (item) {
        if (SHGetPathFromIDListW(item, path))
            set_text(IDC_PATH, path);
        CoTaskMemFree(item);
    }
}

static HFONT title_font(int id, int percent)
{
    LOGFONTW f;
    HFONT base = (HFONT)SendMessage(ui.window, WM_GETFONT, 0, 0);
    GetObjectW(base, sizeof(f), &f);
    f.lfHeight = MulDiv(f.lfHeight, percent, 100);
    f.lfWeight = FW_SEMIBOLD;
    HFONT font = CreateFontIndirectW(&f);
    SendDlgItemMessage(ui.window, id, WM_SETFONT, (WPARAM)font, FALSE);
    return font;
}

static INT_PTR CALLBACK setup_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    INT_PTR result;
    switch (msg) {
      case WM_INITDIALOG: {
        ui.window = dlg;
        HICON icon = LoadIconW(ui.module, MAKEINTRESOURCEW(IDI_SETUP));
        SendMessage(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessage(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        RECT r;
        GetClientRect(GetDlgItem(dlg, IDC_LOGO), &r);
        int size = min(r.right, r.bottom);
        ui.logo = LoadImageW(ui.module, MAKEINTRESOURCEW(IDI_SETUP),
                             IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
        SendDlgItemMessage(dlg, IDC_LOGO, STM_SETICON, (WPARAM)ui.logo, 0);
        ui.brand = title_font(IDC_BRAND, 125);
        ui.heading = title_font(IDC_HEADING, 165);
        set_text(IDC_VERSION, ui.version);
        set_text(IDC_PATH, ui.path);
        for (size_t i = 0; i < lenof(extras); i++)
            CheckDlgButton(dlg, extras[i].id,
                           extras[i].selected ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessage(dlg, IDC_PATH, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        ready_page();
        kidutheme_apply_window(dlg);
        SetFocus(GetDlgItem(dlg, IDOK));
        return FALSE;
      }
      case WM_CTLCOLORSTATIC: {
        int id = GetDlgCtrlID((HWND)lp);
        if (id == IDC_VERSION || id == IDC_BRAND || id == IDC_STATUS ||
            id == IDC_DESCRIPTION || id == IDC_COPY_HINT) {
            SetBkColor((HDC)wp, KIDU_BG_PANEL);
            SetTextColor((HDC)wp, id == IDC_BRAND || id == IDC_STATUS ?
                         KIDU_ACCENT : KIDU_TEXT_SECONDARY);
            return (INT_PTR)kidutheme_panel_brush();
        }
        break;
      }
      case SETUP_PROGRESS:
        SendDlgItemMessage(dlg, IDC_PROGRESS, PBM_SETPOS, wp, 0);
        return TRUE;
      case SETUP_DONE:
        finish_page((DWORD)wp);
        return TRUE;
      case WM_COMMAND:
        switch (LOWORD(wp)) {
          case IDC_BROWSE:
            browse();
            return TRUE;
          case IDC_REMOVE:
            ui.operation = REMOVE;
            ui.page = CONFIRM_REMOVE;
            set_text(IDC_HEADING, L"Remove KiduPuTTY?");
            set_text(IDC_DESCRIPTION, L"Setup will remove the applications and shortcuts. "
                     L"Your saved sessions will be kept.");
            show(IDC_REMOVE, false);
            set_text(IDOK, L"&Remove");
            set_text(IDCANCEL, L"&Back");
            SetFocus(GetDlgItem(dlg, IDCANCEL));
            return TRUE;
          case IDOK:
            if (ui.page == FINISHED)
                finish();
            else if (ui.page != WORKING)
                begin_install();
            return TRUE;
          case IDCANCEL:
            if (ui.page == CONFIRM_REMOVE) {
                ui.operation = REPAIR;
                set_text(IDCANCEL, L"Cancel");
                ready_page();
                return TRUE;
            }
            SendMessage(dlg, WM_CLOSE, 0, 0);
            return TRUE;
        }
        break;
      case WM_CLOSE:
        if (ui.page == WORKING) {
            InterlockedExchange(&ui.cancel, 1);
            EnableWindow(GetDlgItem(dlg, IDCANCEL), FALSE);
            set_text(IDC_STATUS, L"Cancelling setup...");
        } else {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    if (kidutheme_handle_msg(dlg, msg, wp, lp, &result))
        return result;
    return FALSE;
}

static DWORD WINAPI setup_thread(LPVOID unused)
{
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);
    INT_PTR result = DialogBoxParamW(ui.module, MAKEINTRESOURCEW(IDD_SETUP),
                                     NULL, setup_proc, 0);
    DeleteObject(ui.heading);
    DeleteObject(ui.brand);
    if (ui.logo)
        DestroyIcon(ui.logo);
    if (SUCCEEDED(com))
        CoUninitialize();
    return result == -1 ? ERROR_INSTALL_FAILURE : ERROR_INSTALL_USEREXIT;
}

static bool has_property(MSIHANDLE session, const wchar_t *name)
{
    DWORD size = 1;
    wchar_t buf[1];
    return MsiGetPropertyW(session, name, buf, &size) == ERROR_MORE_DATA;
}

static void close_thread(void)
{
    WaitForSingleObject(ui.thread, INFINITE);
    CloseHandle(ui.thread);
    CloseHandle(ui.ready);
    ui.thread = NULL;
}

UINT WINAPI InitializeEmbeddedUI(MSIHANDLE session, LPCWSTR resources, DWORD *level)
{
    /* Explicit administrative, unattended and preconfigured operations
     * retain their native Windows Installer behaviour. */
    DWORD mode = *level & 0xf;
    wchar_t action[32] = L"";
    DWORD size = lenof(action);
    MsiGetPropertyW(session, L"ACTION", action, &size);
    if ((mode != INSTALLUILEVEL_FULL && mode != INSTALLUILEVEL_DEFAULT) ||
        (*action && _wcsicmp(action, L"INSTALL")) ||
        has_property(session, L"REMOVE") ||
        has_property(session, L"REINSTALL") || has_property(session, L"ADDLOCAL") ||
        has_property(session, L"PATCH"))
        return ERROR_SUCCESS;

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&ui, &ui.module);
    size = lenof(ui.product);
    MsiGetPropertyW(session, L"ProductCode", ui.product, &size);
    size = lenof(ui.component);
    MsiGetPropertyW(session, L"KiduTerminalComponent", ui.component, &size);
    wchar_t version[32] = L"";
    size = lenof(version);
    MsiGetPropertyW(session, L"ProductVersion", version, &size);
    StringCchPrintfW(ui.version, lenof(ui.version), L"Version %s", version);

    ui.operation = MsiQueryProductStateW(ui.product) == INSTALLSTATE_DEFAULT ?
        REPAIR : INSTALL;
    ui.result = ERROR_INSTALL_FAILURE;
    size = lenof(ui.path);
    if (MsiGetPropertyW(session, L"INSTALLDIR", ui.path, &size) != ERROR_SUCCESS)
        return ERROR_SUCCESS;
    if (ui.operation == INSTALL)
        previous_installation(session);
    if (!*ui.path) {
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL,
                                    SHGFP_TYPE_CURRENT, ui.path)))
            return ERROR_SUCCESS;
        StringCchCatW(ui.path, lenof(ui.path), L"\\KiduPuTTY");
    }

    ui.ready = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!ui.ready)
        return ERROR_SUCCESS;
    ui.thread = CreateThread(NULL, 0, setup_thread, NULL, 0, NULL);
    if (!ui.thread) {
        CloseHandle(ui.ready);
        return ERROR_SUCCESS;
    }
    HANDLE handles[] = {ui.ready, ui.thread};
    WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (!ui.confirmed) {
        DWORD exitcode;
        GetExitCodeThread(ui.thread, &exitcode);
        close_thread();
        if (exitcode == ERROR_INSTALL_USEREXIT &&
            MsiSetPropertyW(session, L"KiduSetupCancelled", L"1") != ERROR_SUCCESS)
            return ERROR_INSTALL_USEREXIT;
        return ERROR_SUCCESS;
    }

    UINT rc;
    if (ui.operation == INSTALL) {
        rc = MsiSetPropertyW(session, L"INSTALLDIR", ui.path);
        if (rc == ERROR_SUCCESS)
            rc = MsiSetPropertyW(session, L"ADDLOCAL", ui.features);
    } else if (ui.operation == REMOVE) {
        rc = MsiSetPropertyW(session, L"REMOVE", L"ALL");
    } else {
        rc = MsiSetPropertyW(session, L"REINSTALL", L"ALL");
        if (rc == ERROR_SUCCESS)
            rc = MsiSetPropertyW(session, L"REINSTALLMODE", L"omus");
    }
    if (rc != ERROR_SUCCESS) {
        PostMessage(ui.window, SETUP_DONE, rc, 0);
        close_thread();
        return ERROR_INSTALL_USEREXIT;
    }
    *level = INSTALLUILEVEL_NONE | INSTALLUILEVEL_UACONLY;
    return ERROR_SUCCESS;
}

int WINAPI EmbeddedUIHandler(UINT type, MSIHANDLE record)
{
    static int total, done, step;
    if (!ui.thread)
        return 0;
    switch (type & 0xff000000) {
      case INSTALLMESSAGE_INSTALLEND:
        /* Field 3 uses the MSI action return values from the log. */
        switch (MsiRecordGetInteger(record, 3)) {
          case 1: case 5: ui.result = ERROR_SUCCESS; break;
          case 2: ui.result = ERROR_INSTALL_USEREXIT; break;
          default: ui.result = ERROR_INSTALL_FAILURE; break;
        }
        break;
      case INSTALLMESSAGE_PROGRESS: {
        int n = MsiRecordGetInteger(record, 2);
        switch (MsiRecordGetInteger(record, 1)) {
          case 0: total = n; done = step = 0; break;
          case 1: step = MsiRecordGetInteger(record, 3) ? n : 0; break;
          case 2: done += n; break;
          case 3: total += n; break;
        }
        if (total > 0)
            PostMessage(ui.window, SETUP_PROGRESS,
                        min(100, MulDiv(done, 100, total)), 0);
        if (InterlockedExchange(&ui.cancel, 0))
            return IDCANCEL;
        break;
      }
      case INSTALLMESSAGE_ACTIONDATA:
        done += step;
        break;
      case INSTALLMESSAGE_ERROR:
      case INSTALLMESSAGE_WARNING:
      case INSTALLMESSAGE_USER: {
        wchar_t text[2048];
        DWORD size = lenof(text);
        if (MsiFormatRecordW(0, record, text, &size) == ERROR_SUCCESS)
            return MessageBoxW(ui.window, text, L"KiduPuTTY Setup", type & 0xfff);
        break;
      }
    }
    return 0;
}

DWORD WINAPI ShutdownEmbeddedUI(void)
{
    if (ui.thread) {
        PostMessage(ui.window, SETUP_DONE, ui.result, 0);
        close_thread();
    }
    return ERROR_SUCCESS;
}
