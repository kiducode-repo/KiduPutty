/* WiX finish-page actions. Both programs use the same escaped key names. */
#include "putty.h"
#include "session-import.h"
#include <msiquery.h>

static const wchar_t source_path[] = L"Software\\SimonTatham\\PuTTY\\Sessions";
static const wchar_t target_path[] = L"" PUTTY_REG_POS "\\Sessions";

/* Copy a profile's values only, without copying subkeys or permissions. */
static LONG copy_values(HKEY source, HKEY target)
{
    DWORD max_name, max_data;
    LONG rc = RegQueryInfoKeyW(source, NULL, NULL, NULL, NULL, NULL, NULL,
                               NULL, &max_name, &max_data, NULL, NULL);
    if (rc != ERROR_SUCCESS)
        return rc;

    wchar_t *name = malloc((max_name + 1) * sizeof(*name));
    BYTE *data = malloc(max_data ? max_data : 1);
    if (!name || !data) {
        free(name);
        free(data);
        return ERROR_OUTOFMEMORY;
    }
    for (DWORD i = 0; ; i++) {
        DWORD nchars = max_name + 1, size = max_data, type;
        rc = RegEnumValueW(source, i, name, &nchars, NULL, &type, data, &size);
        if (rc == ERROR_NO_MORE_ITEMS) {
            rc = ERROR_SUCCESS;
            break;
        }
        if (rc != ERROR_SUCCESS)
            break;
        rc = RegSetValueExW(target, name, 0, type, data, size);
        if (rc != ERROR_SUCCESS)
            break;
    }
    SecureZeroMemory(data, max_data);
    free(data);
    free(name);
    return rc;
}

static LONG copy_profile(HKEY source, HKEY target, const wchar_t *name)
{
    HKEY src, dest;
    LONG rc = RegOpenKeyExW(source, name, 0, KEY_QUERY_VALUE, &src);
    if (rc != ERROR_SUCCESS)
        return rc;

    /* Check disposition atomically. A matching session may have been
     * created since the installer checked for PuTTY. */
    DWORD disposition;
    rc = RegCreateKeyExW(target, name, 0, NULL, 0, KEY_SET_VALUE, NULL,
                         &dest, &disposition);
    if (rc == ERROR_SUCCESS) {
        if (disposition == REG_CREATED_NEW_KEY) {
            rc = copy_values(src, dest);
            if (rc != ERROR_SUCCESS)
                RegDeleteKeyW(target, name);
        }
        RegCloseKey(dest);
    }
    RegCloseKey(src);
    return rc;
}

/* With copy=false this is a read-only probe for the finish page. */
static LONG scan_sessions(HKEY user, bool copy, bool *found)
{
    HKEY source, target = NULL;
    *found = false;
    LONG rc = RegOpenKeyExW(user, source_path, 0, KEY_ENUMERATE_SUB_KEYS,
                            &source);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND)
        return ERROR_SUCCESS;
    if (rc != ERROR_SUCCESS)
        return rc;

    LONG result = ERROR_SUCCESS;
    for (DWORD i = 0; ; i++) {
        wchar_t name[256]; /* Maximum key name length plus terminator. */
        DWORD length = lenof(name);
        rc = RegEnumKeyExW(source, i, name, &length, NULL, NULL, NULL, NULL);
        if (rc == ERROR_NO_MORE_ITEMS)
            break;
        if (rc != ERROR_SUCCESS) {
            result = rc;
            break;
        }
        if (!_wcsicmp(name, L"Default%20Settings") ||
            !_wcsicmp(name, L"Default Settings"))
            continue;
        *found = true;
        if (!copy)
            break;
        if (!target) {
            rc = RegCreateKeyExW(user, target_path, 0, NULL, 0,
                                 KEY_CREATE_SUB_KEY, NULL, &target, NULL);
            if (rc != ERROR_SUCCESS) {
                result = rc;
                break;
            }
        }
        rc = copy_profile(source, target, name);
        if (rc != ERROR_SUCCESS)
            result = rc;
    }
    if (target)
        RegCloseKey(target);
    RegCloseKey(source);
    return result;
}

/* Resolve the interactive user's hive under MSI impersonation. */
LONG kidu_user_sessions(bool copy, bool *found)
{
    HKEY user;
    LONG rc = RegOpenCurrentUser(KEY_READ | (copy ? KEY_WRITE : 0), &user);
    if (rc == ERROR_SUCCESS) {
        rc = scan_sessions(user, copy, found);
        RegCloseKey(user);
    }
    return rc;
}

UINT WINAPI FindPuTTYSessions(MSIHANDLE install)
{
    bool found = false;
    kidu_user_sessions(false, &found);
    return MsiSetPropertyW(install, L"KiduHasSessions", found ? L"1" : L"");
}

UINT WINAPI CopyPuTTYSessions(MSIHANDLE install)
{
    bool found;
    LONG rc = kidu_user_sessions(true, &found);
    /* Installation is complete. Allow retrying or deselecting the option
     * in the same dialog if a profile could not be copied. */
    return MsiSetPropertyW(install, L"KiduCopyFailed",
                           rc == ERROR_SUCCESS ? L"" : L"1");
}

/* A cancellation returned directly from InitializeEmbeddedUI is treated
 * as a failed UI load. Return it from the first UI sequence action. */
UINT WINAPI CancelKiduSetup(MSIHANDLE install)
{
    return ERROR_INSTALL_USEREXIT;
}
