/*
 * config.c - the Windows-specific parts of the PuTTY configuration
 * box.
 */

#include <assert.h>
#include <stdlib.h>

#include "putty.h"
#include "dialog.h"
#include "storage.h"

static void about_handler(dlgcontrol *ctrl, dlgparam *dlg,
                          void *data, int event)
{
    HWND *hwndp = (HWND *)ctrl->context.p;

    if (event == EVENT_ACTION) {
        modal_about_box(*hwndp);
    }
}

static void help_handler(dlgcontrol *ctrl, dlgparam *dlg,
                         void *data, int event)
{
    HWND *hwndp = (HWND *)ctrl->context.p;

    if (event == EVENT_ACTION) {
        show_help(*hwndp);
    }
}

static void variable_pitch_handler(dlgcontrol *ctrl, dlgparam *dlg,
                                   void *data, int event)
{
    if (event == EVENT_REFRESH) {
        dlg_checkbox_set(ctrl, dlg, !dlg_get_fixed_pitch_flag(dlg));
    } else if (event == EVENT_VALCHANGE) {
        dlg_set_fixed_pitch_flag(dlg, !dlg_checkbox_get(ctrl, dlg));
    }
}

#ifdef KIDU_MCP
/* All actions use the helper beside this executable, independent of PATH. */
static wchar_t *mcp_helper_path(void)
{
    wchar_t *path = snewn(32768, wchar_t);
    DWORD length = GetModuleFileNameW(NULL, path, 32768);
    if (length && length < 32768) {
        wchar_t *leaf = wcsrchr(path, L'\\');
        if (leaf) {
            leaf[1] = 0;
            wchar_t *helper = dupwcscat(path, L"kiduputty-mcp.exe");
            sfree(path);
            return helper;
        }
    }
    sfree(path);
    return NULL;
}

static DWORD mcp_command(const wchar_t *args)
{
    DWORD result = 2;
    wchar_t *path = mcp_helper_path();
    if (!path)
        return result;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    wchar_t *cmd = dupwcscat(L"kiduputty-mcp.exe ", args);
    if (CreateProcessW(path, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                       NULL, NULL, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 8000) == WAIT_OBJECT_0)
            GetExitCodeProcess(pi.hProcess, &result);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    sfree(cmd);
    sfree(path);
    return result;
}

enum mcp_format {
    MCP_JSON, MCP_TOML, MCP_VSCODE, MCP_ZED, MCP_OPENCODE, MCP_CONTINUE, MCP_PATH
};
static const struct {
    const char *agent, *destination;
    enum mcp_format format;
} mcp_clients[] = {
    { "Antigravity IDE", "MCP Servers > Manage > View raw config", MCP_JSON },
    { "Codex", "Add this table to ~/.codex/config.toml", MCP_TOML },
    { "Claude Code", "Merge into the project's .mcp.json", MCP_JSON },
    { "Claude Desktop", "Settings > Developer > Edit Config", MCP_JSON },
    { "Cursor", "Merge into .cursor/mcp.json", MCP_JSON },
    { "Gemini CLI", "Merge into ~/.gemini/settings.json", MCP_JSON },
    { "VS Code / GitHub Copilot", "Merge into .vscode/mcp.json", MCP_VSCODE },
    { "Windsurf", "MCP Servers > View raw config", MCP_JSON },
    { "Cline", "Merge into cline_mcp_settings.json", MCP_JSON },
    { "Zed", "Merge into Zed settings.json", MCP_ZED },
    { "OpenCode v2", "Merge into opencode.jsonc", MCP_OPENCODE },
    { "Continue", "Save as .continue/mcpServers/kiduputty.yaml", MCP_CONTINUE },
    { "Other local stdio client", "Paste into Command. Leave arguments empty.", MCP_PATH },
};

static wchar_t *mcp_snippet(enum mcp_format format)
{
    wchar_t *path = mcp_helper_path();
    if (!path || format == MCP_PATH)
        return path;

    /* Windows file names exclude quotes and control characters. Escape
     * separators in JSON, TOML and YAML double-quoted strings. */
    wchar_t *escaped = snewn(2*wcslen(path) + 1, wchar_t), *out = escaped;
    for (const wchar_t *p = path; *p; p++) {
        if (*p == L'\\')
            *out++ = L'\\';
        *out++ = *p;
    }
    *out = 0;
    wchar_t *snippet;
    if (format == MCP_TOML) {
        snippet = dupwcscat(L"[mcp_servers.kiduputty]\r\ncommand = \"", escaped, L"\"");
    } else if (format == MCP_CONTINUE) {
        snippet = dupwcscat(L"name: KiduPuTTY\r\nversion: 1.0.0\r\nschema: v1\r\n"
                            L"mcpServers:\r\n  - name: kiduputty\r\n    command: \"",
                            escaped, L"\"");
    } else if (format == MCP_OPENCODE) {
        snippet = dupwcscat(L"{ \"mcp\": { \"servers\": {\r\n"
                            L"  \"kiduputty\": { \"type\": \"local\",\r\n"
                            L"    \"command\": [\"", escaped, L"\"] }\r\n} } }");
    } else {
        const wchar_t *key = format == MCP_VSCODE ? L"servers" :
                             format == MCP_ZED ? L"context_servers" : L"mcpServers";
        snippet = dupwcscat(L"{ \"", key, L"\": {\r\n  \"kiduputty\": {\r\n",
                            format == MCP_VSCODE ? L"    \"type\": \"stdio\",\r\n" : L"",
                            L"    \"command\": \"", escaped, L"\"\r\n  }\r\n} }");
    }
    sfree(escaped);
    sfree(path);
    return snippet;
}

struct mcp_client_panel {
    dlgcontrol *agent, *destination, *preview, *copy;
    int selected;
};

static void mcp_client_handler(dlgcontrol *ctrl, dlgparam *dlg, void *data, int event)
{
    struct mcp_client_panel *panel = ctrl->context.p;
    if (ctrl == panel->agent && event == EVENT_REFRESH) {
        dlg_listbox_clear(ctrl, dlg);
        for (size_t i = 0; i < lenof(mcp_clients); i++)
            dlg_listbox_add(ctrl, dlg, mcp_clients[i].agent);
        dlg_listbox_select(ctrl, dlg, panel->selected);
    } else if (ctrl == panel->agent && event == EVENT_SELCHANGE) {
        int index = dlg_listbox_index(ctrl, dlg);
        if (index < 0 || index >= lenof(mcp_clients))
            return;
        panel->selected = index;
    } else if (ctrl == panel->copy && event == EVENT_ACTION) {
        HWND edit = dlg_text_hwnd(panel->preview, dlg);
        if (!GetWindowTextLengthW(edit)) {
            dlg_error_msg(dlg, "Could not locate the KiduPuTTY helper path.");
            return;
        }
        SendMessage(edit, EM_SETSEL, 0, -1);
        DWORD before = GetClipboardSequenceNumber();
        SendMessage(edit, WM_COPY, 0, 0);
        SendMessage(edit, EM_SETSEL, 0, 0);
        if (GetClipboardSequenceNumber() == before)
            dlg_error_msg(dlg, "Could not copy the configuration. Try again.");
        else
            dlg_label_change(ctrl, dlg, "Copied");
        return;
    } else {
        return;
    }
    dlg_text_set(panel->destination, dlg, mcp_clients[panel->selected].destination);
    wchar_t *text = mcp_snippet(mcp_clients[panel->selected].format);
    SetWindowTextW(dlg_text_hwnd(panel->preview, dlg), text ? text : L"");
    sfree(text);
    dlg_label_change(panel->copy, dlg, "Copy to clipboard");
}

static void mcp_mode_handler(dlgcontrol *ctrl, dlgparam *dlg, void *data, int event)
{
    static const wchar_t *const modes[] = {
        L"--configure 0", L"--configure 1", L"--configure 2", L"--configure 3"
    };
    if (event == EVENT_VALCHANGE) {
        int index = dlg_radiobutton_get(ctrl, dlg);
        if (index >= 0 && index < lenof(modes) && mcp_command(modes[index]))
            dlg_error_msg(dlg, "Could not apply the MCP startup mode. Check that "
                          "kiduputty-mcp.exe is installed beside KiduPuTTY.");
    }
    if (event == EVENT_REFRESH || event == EVENT_VALCHANGE) {
        DWORD mode = 0;
        HKEY key = open_regkey_ro(HKEY_CURRENT_USER, PUTTY_REG_POS "\\MCP");
        if (key) {
            get_reg_dword(key, "StartupMode", &mode);
            close_regkey(key);
        }
        dlg_radiobutton_set(ctrl, dlg, mode < lenof(modes) ? mode : 0);
    }
}

static void mcp_action_handler(dlgcontrol *ctrl, dlgparam *dlg, void *data, int event)
{
    if (event != EVENT_ACTION)
        return;
    DWORD result = mcp_command(ctrl->context.i == 0 ? L"--start" :
                               ctrl->context.i == 1 ? L"--stop" : L"--status");
    if (ctrl->context.i == 2 && result < 2)
        message_box(NULL, result ? "The MCP server is stopped." : "The MCP server is running.",
                    "KiduPuTTY MCP", MB_OK, false, 0);
    else if (result)
        dlg_error_msg(dlg, "MCP operation failed. Check the startup mode and "
                      "that kiduputty-mcp.exe is installed beside KiduPuTTY.");
}
#endif

void win_setup_config_box(struct controlbox *b, HWND *hwndp, bool has_help,
                          bool midsession, int protocol)
{
    const struct BackendVtable *backvt;
    bool resize_forbidden = false;
    struct controlset *s;
    dlgcontrol *c;
    char *str;

#ifdef KIDU_MCP
    if (!strcmp(appname, "KiduPuTTY")) {
        const char *panel = "Session/MCP Server";
        ctrl_settitle(b, panel, "MCP server settings");
        s = ctrl_getset(b, panel, "startup", "Background server");
        ctrl_text(s, "Uses your Windows login. No API key required.",
                  HELPCTX(no_help));
        ctrl_radiobuttons(s, "Startup mode", 'm', 2, HELPCTX(no_help), mcp_mode_handler, I(0),
                          "Disabled", I(0), "Manual", I(1),
                          "When an agent connects", I(2), "At Windows sign-in", I(3));
        ctrl_columns(s, 3, 33, 33, 34);
        c = ctrl_pushbutton(s, "Start", 's', HELPCTX(no_help), mcp_action_handler, I(0));
        c->column = 0;
        c = ctrl_pushbutton(s, "Stop", 't', HELPCTX(no_help), mcp_action_handler, I(1));
        c->column = 1;
        c = ctrl_pushbutton(s, "Check status", NO_SHORTCUT, HELPCTX(no_help), mcp_action_handler, I(2));
        c->column = 2;
        s = ctrl_getset(b, panel, "clients", "Agent connection");
        struct mcp_client_panel *client = ctrl_alloc(b, sizeof(*client));
        client->selected = 0;
        client->agent = ctrl_droplist(s, "Agent", NO_SHORTCUT, 75,
                                      HELPCTX(no_help), mcp_client_handler, P(client));
        client->destination = ctrl_text(s, "", HELPCTX(no_help));
        client->preview = ctrl_text(s, "", HELPCTX(no_help));
        client->preview->text.viewlines = 6;
        client->copy = ctrl_pushbutton(s, "Copy to clipboard", NO_SHORTCUT,
                                       HELPCTX(no_help), mcp_client_handler, P(client));
    }
#endif

    if (!midsession) {
        /*
         * Add the About and Help buttons to the standard panel.
         */
        s = ctrl_getset(b, "", "", "");
        c = ctrl_pushbutton(s, "About", 'a', HELPCTX(no_help),
                            about_handler, P(hwndp));
        c->column = 0;
        if (has_help) {
            c = ctrl_pushbutton(s, "Help", 'h', HELPCTX(no_help),
                                help_handler, P(hwndp));
            c->column = 1;
        }
    }

    /*
     * Full-screen mode is a Windows peculiarity; hence
     * scrollbar_in_fullscreen is as well.
     */
    s = ctrl_getset(b, "Window", "scrollback",
                    "Control the scrollback in the window");
    ctrl_checkbox(s, "Display scrollbar in full screen mode", 'i',
                  HELPCTX(window_scrollback),
                  conf_checkbox_handler,
                  I(CONF_scrollbar_in_fullscreen));
    /*
     * Really this wants to go just after `Display scrollbar'. See
     * if we can find that control, and do some shuffling.
     */
    {
        int i;
        for (i = 0; i < s->ncontrols; i++) {
            c = s->ctrls[i];
            if (c->type == CTRL_CHECKBOX &&
                c->context.i == CONF_scrollbar) {
                /*
                 * Control i is the scrollbar checkbox.
                 * Control s->ncontrols-1 is the scrollbar-in-FS one.
                 */
                if (i < s->ncontrols-2) {
                    c = s->ctrls[s->ncontrols-1];
                    memmove(s->ctrls+i+2, s->ctrls+i+1,
                            (s->ncontrols-i-2)*sizeof(dlgcontrol *));
                    s->ctrls[i+1] = c;
                }
                break;
            }
        }
    }

    /*
     * Windows has the AltGr key, which has various Windows-
     * specific options.
     */
    s = ctrl_getset(b, "Terminal/Keyboard", "features",
                    "Enable extra keyboard features:");
    ctrl_checkbox(s, "AltGr acts as Compose key", 't',
                  HELPCTX(keyboard_compose),
                  conf_checkbox_handler, I(CONF_compose_key));
    ctrl_checkbox(s, "Control-Alt is different from AltGr", 'd',
                  HELPCTX(keyboard_ctrlalt),
                  conf_checkbox_handler, I(CONF_ctrlaltkeys));

    /*
     * Windows allows an arbitrary .WAV to be played as a bell, and
     * also the use of the PC speaker. For this we must search the
     * existing controlset for the radio-button set controlling the
     * `beep' option, and add extra buttons to it.
     *
     * Note that although this _looks_ like a hideous hack, it's
     * actually all above board. The well-defined interface to the
     * per-platform dialog box code is the _data structures_ `union
     * control', `struct controlset' and so on; so code like this
     * that reaches into those data structures and changes bits of
     * them is perfectly legitimate and crosses no boundaries. All
     * the ctrl_* routines that create most of the controls are
     * convenient shortcuts provided on the cross-platform side of
     * the interface, and template creation code is under no actual
     * obligation to use them.
     */
    s = ctrl_getset(b, "Terminal/Bell", "style", "Set the style of bell");
    {
        int i;
        for (i = 0; i < s->ncontrols; i++) {
            c = s->ctrls[i];
            if (c->type == CTRL_RADIO &&
                c->context.i == CONF_beep) {
                assert(c->handler == conf_radiobutton_handler);
                c->radio.nbuttons += 2;
                c->radio.buttons =
                    sresize(c->radio.buttons, c->radio.nbuttons, char *);
                c->radio.buttons[c->radio.nbuttons-1] =
                    dupstr("Play a custom sound file");
                c->radio.buttons[c->radio.nbuttons-2] =
                    dupstr("Beep using the PC speaker");
                c->radio.buttondata =
                    sresize(c->radio.buttondata, c->radio.nbuttons, intorptr);
                c->radio.buttondata[c->radio.nbuttons-1] = I(BELL_WAVEFILE);
                c->radio.buttondata[c->radio.nbuttons-2] = I(BELL_PCSPEAKER);
                if (c->radio.shortcuts) {
                    c->radio.shortcuts =
                        sresize(c->radio.shortcuts, c->radio.nbuttons, char);
                    c->radio.shortcuts[c->radio.nbuttons-1] = NO_SHORTCUT;
                    c->radio.shortcuts[c->radio.nbuttons-2] = NO_SHORTCUT;
                }
                break;
            }
        }
    }
    ctrl_filesel(s, "Custom sound file to play as a bell:", NO_SHORTCUT,
                 FILTER_SOUND_FILES, false, "Select bell sound file",
                 HELPCTX(bell_style),
                 conf_filesel_handler, I(CONF_bell_wavefile));

    /*
     * While we've got this box open, taskbar flashing on a bell is
     * also Windows-specific.
     */
    ctrl_radiobuttons(s, "Taskbar/caption indication on bell:", 'i', 3,
                      HELPCTX(bell_taskbar),
                      conf_radiobutton_handler,
                      I(CONF_beep_ind),
                      "Disabled", I(B_IND_DISABLED),
                      "Flashing", I(B_IND_FLASH),
                      "Steady", I(B_IND_STEADY));

    /*
     * The sunken-edge border is a Windows GUI feature.
     */
    s = ctrl_getset(b, "Window/Appearance", "border",
                    "Adjust the window border");
    ctrl_checkbox(s, "Sunken-edge border (slightly thicker)", 's',
                  HELPCTX(appearance_border),
                  conf_checkbox_handler, I(CONF_sunken_edge));

    /*
     * Configurable font quality settings for Windows.
     */
    s = ctrl_getset(b, "Window/Appearance", "font",
                    "Font settings");
    ctrl_checkbox(s, "Allow selection of variable-pitch fonts", NO_SHORTCUT,
                  HELPCTX(appearance_font), variable_pitch_handler, I(0));
    ctrl_radiobuttons(s, "Font quality:", 'q', 2,
                      HELPCTX(appearance_font),
                      conf_radiobutton_handler,
                      I(CONF_font_quality),
                      "Antialiased", I(FQ_ANTIALIASED),
                      "Non-Antialiased", I(FQ_NONANTIALIASED),
                      "ClearType", I(FQ_CLEARTYPE),
                      "Default", I(FQ_DEFAULT));

    /*
     * Cyrillic Lock is a horrid misfeature even on Windows, and
     * the least we can do is ensure it never makes it to any other
     * platform (at least unless someone fixes it!).
     */
    s = ctrl_getset(b, "Window/Translation", "tweaks", NULL);
    ctrl_checkbox(s, "Caps Lock acts as Cyrillic switch", 's',
                  HELPCTX(translation_cyrillic),
                  conf_checkbox_handler,
                  I(CONF_xlat_capslockcyr));

    /*
     * On Windows we can use but not enumerate translation tables
     * from the operating system. Briefly document this.
     */
    s = ctrl_getset(b, "Window/Translation", "trans",
                    "Character set translation on received data");
    ctrl_text(s, "(Codepages supported by Windows but not listed here, "
              "such as CP866 on many systems, can be entered manually)",
              HELPCTX(translation_codepage));

    /*
     * Windows has the weird OEM font mode, which gives us some
     * additional options when working with line-drawing
     * characters.
     */
    str = dupprintf("Adjust how %s displays line drawing characters", appname);
    s = ctrl_getset(b, "Window/Translation", "linedraw", str);
    sfree(str);
    {
        int i;
        for (i = 0; i < s->ncontrols; i++) {
            c = s->ctrls[i];
            if (c->type == CTRL_RADIO &&
                c->context.i == CONF_vtmode) {
                assert(c->handler == conf_radiobutton_handler);
                c->radio.nbuttons += 3;
                c->radio.buttons =
                    sresize(c->radio.buttons, c->radio.nbuttons, char *);
                c->radio.buttons[c->radio.nbuttons-3] =
                    dupstr("Font has XWindows encoding");
                c->radio.buttons[c->radio.nbuttons-2] =
                    dupstr("Use font in both ANSI and OEM modes");
                c->radio.buttons[c->radio.nbuttons-1] =
                    dupstr("Use font in OEM mode only");
                c->radio.buttondata =
                    sresize(c->radio.buttondata, c->radio.nbuttons, intorptr);
                c->radio.buttondata[c->radio.nbuttons-3] = I(VT_XWINDOWS);
                c->radio.buttondata[c->radio.nbuttons-2] = I(VT_OEMANSI);
                c->radio.buttondata[c->radio.nbuttons-1] = I(VT_OEMONLY);
                if (!c->radio.shortcuts) {
                    int j;
                    c->radio.shortcuts = snewn(c->radio.nbuttons, char);
                    for (j = 0; j < c->radio.nbuttons; j++)
                        c->radio.shortcuts[j] = NO_SHORTCUT;
                } else {
                    c->radio.shortcuts = sresize(c->radio.shortcuts,
                                                 c->radio.nbuttons, char);
                }
                c->radio.shortcuts[c->radio.nbuttons-3] = 'x';
                c->radio.shortcuts[c->radio.nbuttons-2] = 'b';
                c->radio.shortcuts[c->radio.nbuttons-1] = 'e';
                break;
            }
        }
    }

    /*
     * RTF paste is Windows-specific.
     */
    s = ctrl_getset(b, "Window/Selection/Copy", "format",
                    "Formatting of copied characters");
    ctrl_checkbox(s, "Copy to clipboard in RTF as well as plain text", 'f',
                  HELPCTX(copy_rtf),
                  conf_checkbox_handler, I(CONF_rtf_paste));

    /*
     * Windows often has no middle button, so we supply a selection
     * mode in which the more critical Paste action is available on
     * the right button instead.
     */
    s = ctrl_getset(b, "Window/Selection", "mouse",
                    "Control use of mouse");
    ctrl_radiobuttons(s, "Action of mouse buttons:", 'm', 1,
                      HELPCTX(selection_buttons),
                      conf_radiobutton_handler,
                      I(CONF_mouse_is_xterm),
                      "Windows (Middle extends, Right brings up menu)", I(2),
                      "Compromise (Middle extends, Right pastes)", I(0),
                      "xterm (Right extends, Middle pastes)", I(1));
    /*
     * This really ought to go at the _top_ of its box, not the
     * bottom, so we'll just do some shuffling now we've set it
     * up...
     */
    c = s->ctrls[s->ncontrols-1];      /* this should be the new control */
    memmove(s->ctrls+1, s->ctrls, (s->ncontrols-1)*sizeof(dlgcontrol *));
    s->ctrls[0] = c;

    /*
     * Logical palettes don't even make sense anywhere except Windows.
     */
    s = ctrl_getset(b, "Window/Colours", "general",
                    "General options for colour usage");
    ctrl_checkbox(s, "Attempt to use logical palettes", 'l',
                  HELPCTX(colours_logpal),
                  conf_checkbox_handler, I(CONF_try_palette));
    ctrl_checkbox(s, "Use system colours", 's',
                  HELPCTX(colours_system),
                  conf_checkbox_handler, I(CONF_system_colour));


    /*
     * Resize-by-changing-font is a Windows insanity.
     */

    backvt = backend_vt_from_proto(protocol);
    if (backvt)
        resize_forbidden = (backvt->flags & BACKEND_RESIZE_FORBIDDEN);
    if (!midsession || !resize_forbidden) {
        s = ctrl_getset(b, "Window", "size", "Set the size of the window");
        ctrl_radiobuttons(s, "When window is resized:", 'z', 1,
                          HELPCTX(window_resize),
                          conf_radiobutton_handler,
                          I(CONF_resize_action),
                          "Change the number of rows and columns", I(RESIZE_TERM),
                          "Change the size of the font", I(RESIZE_FONT),
                          "Change font size only when maximised", I(RESIZE_EITHER),
                          "Forbid resizing completely", I(RESIZE_DISABLED));
    }

    /*
     * Most of the Window/Behaviour stuff is there to mimic Windows
     * conventions which PuTTY can optionally disregard. Hence,
     * most of these options are Windows-specific.
     */
    s = ctrl_getset(b, "Window/Behaviour", "main", NULL);
    ctrl_checkbox(s, "Window closes on ALT-F4", '4',
                  HELPCTX(behaviour_altf4),
                  conf_checkbox_handler, I(CONF_alt_f4));
    ctrl_checkbox(s, "System menu appears on ALT-Space", 'y',
                  HELPCTX(behaviour_altspace),
                  conf_checkbox_handler, I(CONF_alt_space));
    ctrl_checkbox(s, "System menu appears on ALT alone", 'l',
                  HELPCTX(behaviour_altonly),
                  conf_checkbox_handler, I(CONF_alt_only));
    ctrl_checkbox(s, "Ensure window is always on top", 'e',
                  HELPCTX(behaviour_alwaysontop),
                  conf_checkbox_handler, I(CONF_alwaysontop));
    ctrl_checkbox(s, "Full screen on Alt-Enter", 'f',
                  HELPCTX(behaviour_altenter),
                  conf_checkbox_handler,
                  I(CONF_fullscreenonaltenter));
    /*
     * Option to disable the 'copy all to clipboard' menu item, which
     * has been known to be maliciously injected from outside the process.
     */
    ctrl_checkbox(s, "Enable the \"Copy All to Clipboard\" menut item",
                  NO_SHORTCUT, HELPCTX(behaviour_copyall),
                  conf_checkbox_handler, I(CONF_copyall));

    /*
     * Windows supports a local-command proxy.
     */
    if (!midsession) {
        int i;
        s = ctrl_getset(b, "Connection/Proxy", "basics", NULL);
        for (i = 0; i < s->ncontrols; i++) {
            c = s->ctrls[i];
            if (c->type == CTRL_LISTBOX &&
                c->handler == proxy_type_handler) {
                c->context.i |= PROXY_UI_FLAG_LOCAL;
                break;
            }
        }
    }

    /*
     * $XAUTHORITY is not reliable on Windows, so we provide a
     * means to override it.
     */
    if (!midsession && backend_vt_from_proto(PROT_SSH)) {
        s = ctrl_getset(b, "Connection/SSH/X11", "x11", "X11 forwarding");
        ctrl_filesel(s, "X authority file for local display", 't',
                     FILTER_ALL_FILES, false, "Select X authority file",
                     HELPCTX(ssh_tunnels_xauthority),
                     conf_filesel_handler, I(CONF_xauthfile));
    }
}
