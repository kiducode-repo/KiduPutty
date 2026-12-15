#include "putty.h"
#include "kidutheme.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

#ifndef UISF_HIDEFOCUS
#define UISF_HIDEFOCUS 0x1
#endif
#ifndef UISF_HIDEACCEL
#define UISF_HIDEACCEL 0x2
#endif
#ifndef WM_QUERYUISTATE
#define WM_QUERYUISTATE 0x0129
#endif

static const char *const PROP_CAPTION_PROC = "KiduCaptionProc";
static const char *const PROP_ACCENT_PROC  = "KiduAccentProc";
static const char *const PROP_PUSHBTN_PROC = "KiduPushBtnProc";
static const char *const PROP_BTN_HOVER    = "KiduBtnHover";
static const char *const PROP_BTN_PRESSED  = "KiduBtnPressed";
static const char *const PROP_LB_TABS      = "KiduLbTabs";

struct kidu_lb_tabs {
    int count;
    int px[1];
};

typedef HRESULT (WINAPI *t_DwmSetWindowAttribute)(
    HWND, DWORD, LPCVOID, DWORD);
typedef HRESULT (WINAPI *t_SetWindowTheme)(
    HWND, LPCWSTR, LPCWSTR);
static t_DwmSetWindowAttribute p_DwmSetWindowAttribute = NULL;
static t_SetWindowTheme p_SetWindowTheme = NULL;
static bool apis_loaded = false;

static void ensure_theme_apis(void)
{
    if (apis_loaded)
        return;
    apis_loaded = true;

    HMODULE dwm = load_system32_dll("dwmapi.dll");
    if (dwm)
        p_DwmSetWindowAttribute = (t_DwmSetWindowAttribute)
            GetProcAddress(dwm, "DwmSetWindowAttribute");

    HMODULE uxt = load_system32_dll("uxtheme.dll");
    if (uxt) {
        p_SetWindowTheme = (t_SetWindowTheme)
            GetProcAddress(uxt, "SetWindowTheme");
    }
}

HBRUSH kidutheme_panel_brush(void)
{
    static HBRUSH br = NULL;
    if (!br)
        br = CreateSolidBrush(KIDU_BG_PANEL);
    return br;
}

static HBRUSH kidutheme_surface_brush(void)
{
    static HBRUSH br = NULL;
    if (!br)
        br = CreateSolidBrush(KIDU_BG_SURFACE);
    return br;
}

static void apply_dwm_dark_frame(HWND hwnd)
{
    ensure_theme_apis();
    if (!p_DwmSetWindowAttribute)
        return;

    BOOL dark = TRUE;
    if (FAILED(p_DwmSetWindowAttribute(
                   hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark)))) {
        p_DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }

    COLORREF caption = KIDU_BG_CANVAS;
    COLORREF text = KIDU_TEXT_PRIMARY;
    COLORREF border = KIDU_WINDOW_BORDER;
    p_DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR,
                            &caption, sizeof(caption));
    p_DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
    p_DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

struct excl_siblings_ctx {
    HWND groupbox;
    HDC hdc;
    RECT bounds;
};

static BOOL CALLBACK exclude_siblings_cb(HWND sib, LPARAM lParam)
{
    struct excl_siblings_ctx *ctx = (struct excl_siblings_ctx *)lParam;
    if (sib == ctx->groupbox || !IsWindowVisible(sib))
        return TRUE;

    char cls[32];
    if (GetClassNameA(sib, cls, sizeof(cls)) && !_stricmp(cls, "BUTTON")) {
        LONG_PTR style = GetWindowLongPtr(sib, GWL_STYLE);
        if ((style & BS_TYPEMASK) == BS_GROUPBOX)
            return TRUE;
    }

    RECT sr;
    if (!GetWindowRect(sib, &sr))
        return TRUE;
    MapWindowPoints(HWND_DESKTOP, ctx->groupbox, (LPPOINT)&sr, 2);
    RECT inter;
    if (IntersectRect(&inter, &sr, &ctx->bounds)) {
        ExcludeClipRect(ctx->hdc, inter.left, inter.top,
                        inter.right, inter.bottom);
    }
    return TRUE;
}

static LRESULT CALLBACK groupbox_proc(HWND ctl, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC orig = (WNDPROC)GetPropA(ctl, PROP_CAPTION_PROC);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)orig);
        RemovePropA(ctl, PROP_CAPTION_PROC);
        return CallWindowProc(orig, ctl, msg, wp, lp);
    }
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(ctl, &ps);
        RECT rc;
        GetClientRect(ctl, &rc);

        HFONT font = (HFONT)SendMessage(ctl, WM_GETFONT, 0, 0);
        HFONT oldf = font ? (HFONT)SelectObject(dc, font) : NULL;

        int len = GetWindowTextLengthW(ctl);
        wchar_t *text = len > 0 ? calloc((size_t)len + 1, sizeof(*text)) : NULL;
        if (text)
            GetWindowTextW(ctl, text, len + 1);

        RECT measured = {0};
        if (text && len > 0)
            DrawTextW(dc, text, len, &measured, DT_SINGLELINE | DT_CALCRECT);
        int text_h = measured.bottom > 0 ? measured.bottom : 14;

        RECT box = rc;
        if (text && len > 0)
            box.top += text_h / 2;

        int saved = SaveDC(dc);
        {
            HWND parent = GetParent(ctl);
            if (parent) {
                struct excl_siblings_ctx ctx;
                ctx.groupbox = ctl;
                ctx.hdc = dc;
                ctx.bounds = rc;
                EnumChildWindows(parent, exclude_siblings_cb, (LPARAM)&ctx);
            }
        }

        if (text && len > 0) {
            int pad_l = MulDiv(8, GetDeviceCaps(dc, LOGPIXELSX), 96);
            RECT label_excl = { rc.left + pad_l - 3, rc.top,
                                min(rc.right - 6, rc.left + pad_l + measured.right + 4),
                                rc.top + text_h + 1 };
            ExcludeClipRect(dc, label_excl.left, label_excl.top,
                            label_excl.right, label_excl.bottom);
        }

        HPEN pen = CreatePen(PS_SOLID, 1, KIDU_BORDER);
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, box.left, box.top, box.right, box.bottom, 4, 4);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(pen);

        RestoreDC(dc, saved);

        if (text && len > 0) {
            int pad_l = MulDiv(8, GetDeviceCaps(dc, LOGPIXELSX), 96);
            RECT trc = { rc.left + pad_l, rc.top,
                         min(rc.right - 6, rc.left + pad_l + measured.right + 4),
                         rc.top + text_h };
            FillRect(dc, &trc, kidutheme_panel_brush());
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, IsWindowEnabled(ctl) ? KIDU_TEXT_SECONDARY
                                                  : KIDU_TEXT_DISABLED);
            DrawTextW(dc, text, len, &trc,
                      DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        }

        free(text);
        if (oldf)
            SelectObject(dc, oldf);
        EndPaint(ctl, &ps);
        return 0;
    }
    return CallWindowProc(orig, ctl, msg, wp, lp);
}

/* The themed BUTTON class draws radio/checkbox captions with system text colour
 * even after WM_CTLCOLORBTN. Leave the glyph, layout and input to Windows. */
static LRESULT CALLBACK caption_proc(HWND ctl, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC orig = (WNDPROC)GetPropA(ctl, PROP_CAPTION_PROC);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)orig);
        RemovePropA(ctl, PROP_CAPTION_PROC);
    }
    LRESULT result = CallWindowProc(orig, ctl, msg, wp, lp);
    if (msg != WM_PAINT && msg != WM_PRINTCLIENT)
        return result;

    int length = GetWindowTextLengthW(ctl);
    if (!length)
        return result;
    wchar_t *text = calloc((size_t)length + 1, sizeof(*text));
    if (!text)
        return result;
    HDC dc = msg == WM_PRINTCLIENT ? (HDC)wp : GetDC(ctl);
    if (!dc) {
        free(text);
        return result;
    }
    int saved = SaveDC(dc);
    GetWindowTextW(ctl, text, length + 1);
    HFONT font = (HFONT)SendMessage(ctl, WM_GETFONT, 0, 0);
    if (font)
        SelectObject(dc, font);

    RECT rc, measured = {0};
    GetClientRect(ctl, &rc);
    UINT format = DT_SINGLELINE | DT_VCENTER;
    UINT state = (UINT)SendMessage(ctl, WM_QUERYUISTATE, 0, 0);
    if (state & UISF_HIDEACCEL)
        format |= DT_HIDEPREFIX;
    DrawTextW(dc, text, -1, &measured, format | DT_CALCRECT);
    rc.left += MulDiv(16, GetDeviceCaps(dc, LOGPIXELSX), 96);

    FillRect(dc, &rc, kidutheme_panel_brush());
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, !IsWindowEnabled(ctl) ? KIDU_TEXT_DISABLED
                                           : KIDU_TEXT_PRIMARY);
    DrawTextW(dc, text, -1, &rc, format);
    if (GetFocus() == ctl && !(state & UISF_HIDEFOCUS)) {
        rc.right = min(rc.right, rc.left + measured.right + 2);
        HPEN fpen = CreatePen(PS_DOT, 1, KIDU_ACCENT_SOFT);
        COLORREF oldbk = SetBkColor(dc, KIDU_BG_PANEL);
        HGDIOBJ fob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        HGDIOBJ fop = SelectObject(dc, fpen);
        Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
        SetBkColor(dc, oldbk);
        SelectObject(dc, fob);
        SelectObject(dc, fop);
        DeleteObject(fpen);
    }
    RestoreDC(dc, saved);
    free(text);
    if (msg == WM_PAINT)
        ReleaseDC(ctl, dc);
    return result;
}

static LRESULT CALLBACK pushbtn_proc(HWND ctl, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC orig = (WNDPROC)GetPropA(ctl, PROP_PUSHBTN_PROC);
    switch (msg) {
      case WM_MOUSEMOVE:
        if (!GetPropA(ctl, PROP_BTN_HOVER)) {
            SetPropA(ctl, PROP_BTN_HOVER, (HANDLE)1);
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = ctl;
            tme.dwHoverTime = 0;
            TrackMouseEvent(&tme);
            InvalidateRect(ctl, NULL, FALSE);
        }
        break;
      case WM_MOUSELEAVE:
        RemovePropA(ctl, PROP_BTN_HOVER);
        InvalidateRect(ctl, NULL, FALSE);
        break;
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(ctl, &ps);
        RECT rc;
        GetClientRect(ctl, &rc);

        FillRect(dc, &rc, kidutheme_panel_brush());

        LONG_PTR style = GetWindowLongPtr(ctl, GWL_STYLE);
        bool is_default = ((style & BS_TYPEMASK) == BS_DEFPUSHBUTTON);
        bool enabled = IsWindowEnabled(ctl);
        bool hover = (GetPropA(ctl, PROP_BTN_HOVER) != NULL);
        bool pressed = (GetPropA(ctl, PROP_BTN_PRESSED) != NULL) ||
                       ((SendMessage(ctl, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0);
        bool focused = (GetFocus() == ctl);

        COLORREF bg, border, fg;
        if (!enabled) {
            bg = is_default ? KIDU_ACCENT_DISABLED : KIDU_BG_SURFACE;
            border = KIDU_BORDER_SUBTLE;
            fg = KIDU_TEXT_DISABLED;
        } else if (is_default) {
            bg = pressed ? KIDU_ACCENT_PRESSED
                         : (hover ? KIDU_ACCENT_SOFT : KIDU_ACCENT);
            border = KIDU_ACCENT;
            fg = KIDU_TEXT_ON_ACCENT;
        } else {
            bg = pressed ? KIDU_BG_SURFACE
                         : (hover ? KIDU_BG_BUTTON_HOVER : KIDU_BG_BUTTON);
            border = focused ? KIDU_ACCENT
                             : (hover ? RGB(66, 76, 92) : KIDU_BORDER);
            fg = KIDU_TEXT_PRIMARY;
        }

        HBRUSH fill = CreateSolidBrush(bg);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ ob = SelectObject(dc, fill);
        HGDIOBJ op = SelectObject(dc, pen);
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 4, 4);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(fill);
        DeleteObject(pen);

        if (focused && enabled) {
            UINT uistate = (UINT)SendMessage(GetParent(ctl),
                                             WM_QUERYUISTATE, 0, 0);
            if (!(uistate & UISF_HIDEFOCUS)) {
                RECT frc = rc;
                InflateRect(&frc, -3, -3);
                HPEN fpen = CreatePen(
                    PS_DOT, 1,
                    is_default ? KIDU_TEXT_ON_ACCENT : KIDU_ACCENT_SOFT);
                COLORREF oldbk = SetBkColor(dc, bg);
                HGDIOBJ fob = SelectObject(dc, GetStockObject(NULL_BRUSH));
                HGDIOBJ fop = SelectObject(dc, fpen);
                Rectangle(dc, frc.left, frc.top, frc.right, frc.bottom);
                SetBkColor(dc, oldbk);
                SelectObject(dc, fob);
                SelectObject(dc, fop);
                DeleteObject(fpen);
            }
        }

        int len = GetWindowTextLengthW(ctl);
        wchar_t *text = len > 0 ? calloc((size_t)len + 1, sizeof(*text)) : NULL;
        if (text) {
            GetWindowTextW(ctl, text, len + 1);
            HFONT font = (HFONT)SendMessage(ctl, WM_GETFONT, 0, 0);
            HFONT oldf = font ? (HFONT)SelectObject(dc, font) : NULL;
            UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
            UINT uistate = (UINT)SendMessage(GetParent(ctl),
                                             WM_QUERYUISTATE, 0, 0);
            if (uistate & UISF_HIDEACCEL)
                format |= DT_HIDEPREFIX;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, fg);
            DrawTextW(dc, text, len, &rc, format);
            if (oldf)
                SelectObject(dc, oldf);
            free(text);
        }

        EndPaint(ctl, &ps);
        return 0;
      }
      case WM_NCDESTROY:
        RemovePropA(ctl, PROP_BTN_HOVER);
        RemovePropA(ctl, PROP_BTN_PRESSED);
        RemovePropA(ctl, PROP_PUSHBTN_PROC);
        SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)orig);
        return CallWindowProc(orig, ctl, msg, wp, lp);
    }

    if (msg == WM_LBUTTONDOWN)
        SetPropA(ctl, PROP_BTN_PRESSED, (HANDLE)1);
    else if (msg == WM_LBUTTONUP || msg == WM_CAPTURECHANGED)
        RemovePropA(ctl, PROP_BTN_PRESSED);

    LRESULT res = CallWindowProc(orig, ctl, msg, wp, lp);
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_CAPTURECHANGED || msg == WM_SETFOCUS ||
        msg == WM_KILLFOCUS || msg == WM_ENABLE ||
        msg == BM_SETSTYLE || msg == BM_SETSTATE ||
        msg == WM_SETTEXT || msg == WM_KEYDOWN || msg == WM_KEYUP) {
        InvalidateRect(ctl, NULL, FALSE);
    }
    return res;
}

static int clamp_u8(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

/* Recolour blue Windows 11 toggle glyph accents into emerald green. */
static void tint_native_accent(HDC dc, const RECT *rc)
{
    int width = rc->right - rc->left, height = rc->bottom - rc->top;
    if (width <= 0 || height <= 0)
        return;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC mem = CreateCompatibleDC(dc);
    if (!mem)
        return;
    void *pixels;
    HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, width, height, dc, rc->left, rc->top, SRCCOPY)) {
            GdiFlush();
            uint32_t *p = pixels;
            bool changed = false;
            for (size_t i = 0, n = (size_t)width * height; i < n; i++) {
                int r = (p[i] >> 16) & 255, g = (p[i] >> 8) & 255;
                int b = p[i] & 255;
                if (b > r + 24 && b > g + 8) {
                    int chroma = b - r;
                    int nr = clamp_u8(r + (chroma * 2) / 5);
                    int ng = clamp_u8(r + (chroma * 9) / 10);
                    int nb = clamp_u8(r + chroma / 2);
                    p[i] = (nr << 16) | (ng << 8) | nb;
                    changed = true;
                }
            }
            if (changed)
                BitBlt(dc, rc->left, rc->top, width, height, mem, 0, 0, SRCCOPY);
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
}

/* Replace native COLOR_HIGHLIGHT blue selection bars and DrawFocusRect orange/red
 * XOR dots inside LISTBOX / EDIT / COMBOBOX / ComboLBox with emerald tones while
 * preserving ClearType-antialiased white text edges cleanly. */
static void recolor_highlight_region(HDC dc, const RECT *rc, bool entire_selected)
{
    int width = rc->right - rc->left, height = rc->bottom - rc->top;
    if (width <= 0 || height <= 0)
        return;

    COLORREF hl = GetSysColor(COLOR_HIGHLIGHT);
    int hr = GetRValue(hl), hg = GetGValue(hl), hb = GetBValue(hl);

    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC mem = CreateCompatibleDC(dc);
    if (!mem)
        return;
    void *pixels;
    HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, width, height, dc, rc->left, rc->top, SRCCOPY)) {
            GdiFlush();
            uint32_t *p = pixels;
            size_t n = (size_t)width * height;

            bool has_hl = false;
            if (entire_selected) {
                for (size_t i = 0; i < n; i++) {
                    int r = (p[i] >> 16) & 255, g = (p[i] >> 8) & 255;
                    int b = p[i] & 255;
                    if (b > r + 40 && b > g + 20) {
                        has_hl = true;
                        break;
                    }
                }
            }

            if (!entire_selected || has_hl) {
                const int bg_r = GetRValue(KIDU_ACCENT_TINT);
                const int bg_g = GetGValue(KIDU_ACCENT_TINT);
                const int bg_b = GetBValue(KIDU_ACCENT_TINT);
                const int fg_r = GetRValue(KIDU_TEXT_PRIMARY);
                const int fg_g = GetGValue(KIDU_TEXT_PRIMARY);
                const int fg_b = GetBValue(KIDU_TEXT_PRIMARY);
                const int acc_r = GetRValue(KIDU_ACCENT);
                const int acc_g = GetGValue(KIDU_ACCENT);
                const int acc_b = GetBValue(KIDU_ACCENT);
                bool changed = false;

                for (size_t i = 0; i < n; i++) {
                    int r = (p[i] >> 16) & 255, g = (p[i] >> 8) & 255;
                    int b = p[i] & 255;

                    /* Orange/red DrawFocusRect XOR over blue selection background */
                    if (r > g + 40 && r > b + 60) {
                        p[i] = (acc_r << 16) | (acc_g << 8) | acc_b;
                        changed = true;
                        continue;
                    }

                    bool match_pixel = entire_selected;
                    if (!match_pixel) {
                        match_pixel =
                            (hb > hr + 25 && b >= hb - 20 &&
                             ((b > r + 30 && b > g + 10) ||
                              (r > g + 35 && b >= hb - 20)));
                    }

                    if (match_pixel) {
                        int ar = hr < 255 ? ((r - hr) * 255) / (255 - hr) : 0;
                        int ag = hg < 255 ? ((g - hg) * 255) / (255 - hg) : 0;
                        int ab = hb < 255 ? ((b - hb) * 255) / (255 - hb) : 0;
                        ar = clamp_u8(ar);
                        ag = clamp_u8(ag);
                        ab = clamp_u8(ab);
                        int cov = (ar + ag + ab) / 3;
                        int nr = bg_r + ((fg_r - bg_r) * cov) / 255;
                        int ng = bg_g + ((fg_g - bg_g) * cov) / 255;
                        int nb = bg_b + ((fg_b - bg_b) * cov) / 255;
                        p[i] = (nr << 16) | (ng << 8) | nb;
                        changed = true;
                    }
                }
                if (changed)
                    BitBlt(dc, rc->left, rc->top, width, height, mem, 0, 0, SRCCOPY);
            }
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
}

static int measure_list_item_height(HWND hwnd, HWND ctl, UINT ctl_type)
{
    HWND target = (ctl && IsWindow(ctl)) ? ctl : hwnd;
    HDC dc = GetDC(target);
    int height = 18;
    if (dc) {
        int dpi = GetDeviceCaps(dc, LOGPIXELSY);
        HFONT font = ctl ? (HFONT)SendMessage(ctl, WM_GETFONT, 0, 0) : NULL;
        if (!font)
            font = (HFONT)SendMessage(hwnd, WM_GETFONT, 0, 0);
        HFONT oldf = font ? (HFONT)SelectObject(dc, font) : NULL;
        TEXTMETRICA tm;
        if (GetTextMetricsA(dc, &tm)) {
            int pad = ctl_type == ODT_COMBOBOX ? 4 : 2;
            height = tm.tmHeight + MulDiv(pad, dpi, 96);
        }
        if (oldf)
            SelectObject(dc, oldf);
        ReleaseDC(target, dc);
    }
    return height > 12 ? height : 12;
}

static void draw_dotted_focus(HDC dc, const RECT *rc, COLORREF col)
{
    if (rc->right - rc->left < 2 || rc->bottom - rc->top < 2)
        return;
    LOGBRUSH lb = { BS_SOLID, col, 0 };
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_ALTERNATE, 1, &lb, 0, NULL);
    if (!pen)
        pen = CreatePen(PS_DOT, 1, col);
    if (!pen)
        return;
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    HGDIOBJ op = SelectObject(dc, pen);
    SetBkMode(dc, TRANSPARENT);
    Rectangle(dc, rc->left, rc->top, rc->right, rc->bottom);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
}

static bool handle_draw_item(LPDRAWITEMSTRUCT di)
{
    if (!di || (di->CtlType != ODT_LISTBOX && di->CtlType != ODT_COMBOBOX))
        return false;

    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    bool selected = (di->itemState & ODS_SELECTED) != 0;
    bool disabled = (di->itemState & ODS_DISABLED) != 0;
    bool focused = (di->itemState & ODS_FOCUS) != 0 &&
                   !(di->itemState & ODS_NOFOCUSRECT);

    COLORREF bg = selected && !disabled ? KIDU_ACCENT_TINT : KIDU_BG_SURFACE;
    COLORREF fg = disabled ? KIDU_TEXT_DISABLED : KIDU_TEXT_PRIMARY;

    HBRUSH bg_br = CreateSolidBrush(bg);
    if (bg_br) {
        FillRect(dc, &rc, bg_br);
        DeleteObject(bg_br);
    }

    if (di->itemID != (UINT)-1) {
        UINT len_msg = di->CtlType == ODT_COMBOBOX ? CB_GETLBTEXTLEN
                                                   : LB_GETTEXTLEN;
        UINT txt_msg = di->CtlType == ODT_COMBOBOX ? CB_GETLBTEXT : LB_GETTEXT;
        LRESULT tlen = SendMessage(di->hwndItem, len_msg,
                                   (WPARAM)di->itemID, 0);
        if (tlen != LB_ERR && tlen > 0) {
            char *buf = (char *)malloc((size_t)tlen + 1);
            if (buf) {
                LRESULT got = SendMessage(di->hwndItem, txt_msg,
                                          (WPARAM)di->itemID, (LPARAM)buf);
                if (got != LB_ERR) {
                    buf[tlen] = '\0';
                    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
                    int pad_x = MulDiv(4, dpi, 96);
                    RECT trc = rc;
                    trc.left += pad_x;
                    trc.right -= pad_x;

                    HFONT f = (HFONT)SendMessage(di->hwndItem, WM_GETFONT,
                                                 0, 0);
                    HFONT oldf = f ? (HFONT)SelectObject(dc, f) : NULL;
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, fg);

                    struct kidu_lb_tabs *tabs =
                        di->CtlType == ODT_LISTBOX
                        ? (struct kidu_lb_tabs *)GetPropA(di->hwndItem,
                                                          PROP_LB_TABS)
                        : NULL;
                    if (tabs && tabs->count > 0) {
                        TEXTMETRICA tm;
                        int y = trc.top;
                        if (GetTextMetricsA(dc, &tm)) {
                            int cy = (trc.bottom - trc.top) - tm.tmHeight;
                            if (cy > 0)
                                y = trc.top + cy / 2;
                        }
                        int saved = SaveDC(dc);
                        IntersectClipRect(dc, trc.left, trc.top,
                                          trc.right, trc.bottom);
                        TabbedTextOutA(dc, trc.left, y, buf, (int)got,
                                       tabs->count, tabs->px, trc.left);
                        RestoreDC(dc, saved);
                    } else {
                        DrawTextA(dc, buf, (int)got, &trc,
                                  DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                                  DT_NOPREFIX | DT_END_ELLIPSIS);
                    }

                    if (oldf)
                        SelectObject(dc, oldf);
                }
                free(buf);
            }
        }
    }

    if (focused && !disabled) {
        RECT frc = rc;
        if (di->CtlType == ODT_COMBOBOX && !(di->itemState & ODS_COMBOBOXEDIT))
            InflateRect(&frc, -1, -1);
        draw_dotted_focus(dc, &frc, KIDU_ACCENT);
    }
    return true;
}

static LRESULT CALLBACK accent_proc(HWND ctl, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC orig = (WNDPROC)GetPropA(ctl, PROP_ACCENT_PROC);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)orig);
        RemovePropA(ctl, PROP_ACCENT_PROC);
        struct kidu_lb_tabs *tabs =
            (struct kidu_lb_tabs *)RemovePropA(ctl, PROP_LB_TABS);
        free(tabs);
    }

    char cls[64];
    bool has_cls = GetClassNameA(ctl, cls, sizeof(cls)) != 0;
    bool is_edit = has_cls && !_stricmp(cls, "EDIT");

    /*
     * Native EDIT paints #0078D7 selections immediately via GetDC inside
     * CallWindowProc. Suppress redraw during selection-changing messages so
     * only our green-recolored WM_PAINT reaches the screen.
     */
    bool suppress_edit_redraw = false;
    if (is_edit) {
        if (msg == WM_LBUTTONDBLCLK || msg == WM_SETFOCUS ||
            msg == WM_KILLFOCUS || msg == EM_SETSEL ||
            (msg == WM_MOUSEMOVE && (wp & MK_LBUTTON)) ||
            (msg == WM_LBUTTONDOWN && (GetFocus() == ctl || (wp & MK_SHIFT)))) {
            suppress_edit_redraw = true;
        } else if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_CHAR) {
            DWORD s = 0, e = 0;
            CallWindowProc(orig, ctl, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
            suppress_edit_redraw =
                (s != e) || (GetKeyState(VK_SHIFT) < 0) ||
                (GetKeyState(VK_CONTROL) < 0);
        }
    }

    if (suppress_edit_redraw)
        CallWindowProc(orig, ctl, WM_SETREDRAW, FALSE, 0);

    RECT rc;
    bool paint = msg == WM_PAINT && GetUpdateRect(ctl, &rc, FALSE);
    LRESULT ret = CallWindowProc(orig, ctl, msg, wp, lp);

    if (suppress_edit_redraw) {
        CallWindowProc(orig, ctl, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(ctl, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    }

    if (msg == WM_PRINTCLIENT)
        paint = GetClientRect(ctl, &rc);
    if (paint && has_cls) {
        HDC dc = msg == WM_PRINTCLIENT ? (HDC)wp : GetDC(ctl);
        if (dc) {
            if (!_stricmp(cls, "BUTTON")) {
                RECT tint_rc = rc;
                int gw = MulDiv(16, GetDeviceCaps(dc, LOGPIXELSX), 96);
                if (tint_rc.right > gw)
                    tint_rc.right = gw;
                if (tint_rc.right > tint_rc.left)
                    tint_native_accent(dc, &tint_rc);
            } else if (is_edit) {
                DWORD s = 0, e = 0;
                SendMessage(ctl, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
                if (s != e)
                    recolor_highlight_region(dc, &rc, false);
            }
            if (msg == WM_PAINT)
                ReleaseDC(ctl, dc);
        }
    }
    /* The drop-down list is a separate WS_BORDER popup. Its selected row
     * is owner-drawn, but Windows paints its one-pixel non-client frame. */
    bool combo_popup = has_cls && !_stricmp(cls, "ComboLBox");
    bool print_frame = combo_popup && msg == WM_PRINT && (lp & PRF_NONCLIENT);
    if ((print_frame || msg == WM_NCPAINT || msg == WM_SETFOCUS ||
         msg == WM_KILLFOCUS || msg == WM_PAINT) &&
        (combo_popup || (GetWindowLongPtr(ctl, GWL_EXSTYLE) & WS_EX_CLIENTEDGE))) {
        HDC dc = print_frame ? (HDC)wp : GetWindowDC(ctl);
        if (dc) {
            RECT wr;
            GetWindowRect(ctl, &wr);
            RECT brc = { 0, 0, wr.right - wr.left, wr.bottom - wr.top };
            bool focused = (GetFocus() == ctl);

            bool is_tree = has_cls && !_stricmp(cls, WC_TREEVIEWA);
            COLORREF bcol = combo_popup ? KIDU_ACCENT : is_tree ? KIDU_BORDER
                                    : (focused ? KIDU_ACCENT : KIDU_BORDER);

            HPEN outer = CreatePen(PS_SOLID, 1, bcol);
            HPEN inner = CreatePen(PS_SOLID, 1, KIDU_BG_SURFACE);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            HGDIOBJ op = SelectObject(dc, outer);
            Rectangle(dc, brc.left, brc.top, brc.right, brc.bottom);
            if (!combo_popup) {
                SelectObject(dc, inner);
                InflateRect(&brc, -1, -1);
                Rectangle(dc, brc.left, brc.top, brc.right, brc.bottom);
            }
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(outer);
            DeleteObject(inner);
            if (!print_frame)
                ReleaseDC(ctl, dc);
        }
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == BM_SETCHECK ||
        msg == EM_SETSEL) {
        if (is_edit && !suppress_edit_redraw) {
            RedrawWindow(ctl, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
        } else if (!is_edit && has_cls && !_stricmp(cls, "BUTTON")) {
            InvalidateRect(ctl, NULL, FALSE);
        }
    }
    return ret;
}

static BOOL CALLBACK apply_control_colours(HWND ctl, LPARAM unused)
{
    (void)unused;
    char cls[64];
    if (!GetClassNameA(ctl, cls, sizeof(cls)))
        return TRUE;

    if (!_stricmp(cls, "ComboLBox") && p_DwmSetWindowAttribute) {
        COLORREF border = KIDU_ACCENT;
        p_DwmSetWindowAttribute(ctl, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }

    if (p_SetWindowTheme) {
        if (!_stricmp(cls, "COMBOBOX"))
            p_SetWindowTheme(ctl, L"DarkMode_CFD", NULL);
        else if (!_stricmp(cls, "BUTTON") || !_stricmp(cls, "EDIT") ||
                 !_stricmp(cls, "LISTBOX") || !_stricmp(cls, WC_TREEVIEWA))
            p_SetWindowTheme(ctl, L"DarkMode_Explorer", NULL);
    }
    if (!_stricmp(cls, "COMBOBOX")) {
        if (GetWindowLongPtr(ctl, GWL_STYLE) & CBS_OWNERDRAWFIXED) {
            int h = measure_list_item_height(GetParent(ctl), ctl, ODT_COMBOBOX);
            SendMessage(ctl, CB_SETITEMHEIGHT, 0, (LPARAM)h);
            int cur_sel_h = (int)SendMessage(ctl, CB_GETITEMHEIGHT,
                                             (WPARAM)-1, 0);
            if (cur_sel_h < h)
                SendMessage(ctl, CB_SETITEMHEIGHT, (WPARAM)-1, (LPARAM)h);
        }
        COMBOBOXINFO info = {0};
        info.cbSize = sizeof(info);
        if (GetComboBoxInfo(ctl, &info) && info.hwndList)
            apply_control_colours(info.hwndList, 0);
    } else if (!_stricmp(cls, "LISTBOX") &&
               (GetWindowLongPtr(ctl, GWL_STYLE) & LBS_OWNERDRAWFIXED)) {
        int h = measure_list_item_height(GetParent(ctl), ctl, ODT_LISTBOX);
        SendMessage(ctl, LB_SETITEMHEIGHT, 0, (LPARAM)h);
    }
    if (!_stricmp(cls, "BUTTON")) {
        int type = GetWindowLongPtr(ctl, GWL_STYLE) & BS_TYPEMASK;
        if ((type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) &&
            !GetPropA(ctl, PROP_PUSHBTN_PROC)) {
            WNDPROC orig = (WNDPROC)GetWindowLongPtr(ctl, GWLP_WNDPROC);
            if (SetPropA(ctl, PROP_PUSHBTN_PROC, (HANDLE)orig) &&
                !SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)pushbtn_proc))
                RemovePropA(ctl, PROP_PUSHBTN_PROC);
            return TRUE;
        }
        if (type == BS_GROUPBOX && !GetPropA(ctl, PROP_CAPTION_PROC)) {
            WNDPROC orig = (WNDPROC)GetWindowLongPtr(ctl, GWLP_WNDPROC);
            if (SetPropA(ctl, PROP_CAPTION_PROC, (HANDLE)orig) &&
                !SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)groupbox_proc))
                RemovePropA(ctl, PROP_CAPTION_PROC);
            return TRUE;
        }
        if ((type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON ||
             type == BS_CHECKBOX || type == BS_AUTOCHECKBOX ||
             type == BS_3STATE || type == BS_AUTO3STATE) &&
            !GetPropA(ctl, PROP_CAPTION_PROC)) {
            WNDPROC orig = (WNDPROC)GetWindowLongPtr(ctl, GWLP_WNDPROC);
            if (SetPropA(ctl, PROP_CAPTION_PROC, (HANDLE)orig) &&
                !SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)caption_proc))
                RemovePropA(ctl, PROP_CAPTION_PROC);
        }
    } else if (!_stricmp(cls, WC_TREEVIEWA)) {
        TreeView_SetBkColor(ctl, KIDU_BG_SURFACE);
        TreeView_SetTextColor(ctl, KIDU_TEXT_PRIMARY);
        TreeView_SetLineColor(ctl, KIDU_BORDER);
    } else if (!_stricmp(cls, PROGRESS_CLASSA)) {
        if (p_SetWindowTheme)
            p_SetWindowTheme(ctl, L"", L"");
        SendMessage(ctl, PBM_SETBKCOLOR, 0, KIDU_BG_SURFACE);
        SendMessage(ctl, PBM_SETBARCOLOR, 0, KIDU_ACCENT);
    }

    bool toggle_btn = !_stricmp(cls, "BUTTON") &&
        ((GetWindowLongPtr(ctl, GWL_STYLE) & BS_TYPEMASK) != BS_GROUPBOX) &&
        ((GetWindowLongPtr(ctl, GWL_STYLE) & BS_TYPEMASK) != BS_PUSHBUTTON) &&
        ((GetWindowLongPtr(ctl, GWL_STYLE) & BS_TYPEMASK) != BS_DEFPUSHBUTTON);
    if ((toggle_btn || !_stricmp(cls, "EDIT") ||
         !_stricmp(cls, "COMBOBOX") || !_stricmp(cls, "LISTBOX") ||
         !_stricmp(cls, "ComboLBox") || !_stricmp(cls, WC_TREEVIEWA)) &&
        !GetPropA(ctl, PROP_ACCENT_PROC)) {
        WNDPROC orig = (WNDPROC)GetWindowLongPtr(ctl, GWLP_WNDPROC);
        if (SetPropA(ctl, PROP_ACCENT_PROC, (HANDLE)orig) &&
            !SetWindowLongPtr(ctl, GWLP_WNDPROC, (LONG_PTR)accent_proc))
            RemovePropA(ctl, PROP_ACCENT_PROC);
    }
    return TRUE;
}

void kidutheme_set_listbox_tabs(HWND ctl, int ntabs, const int *dlu_tabs)
{
    if (!ctl || !IsWindow(ctl))
        return;

    struct kidu_lb_tabs *old =
        (struct kidu_lb_tabs *)RemovePropA(ctl, PROP_LB_TABS);
    free(old);

    if (ntabs <= 0 || !dlu_tabs)
        return;

    HWND parent = GetParent(ctl);
    struct kidu_lb_tabs *tabs = (struct kidu_lb_tabs *)malloc(
        sizeof(struct kidu_lb_tabs) + (size_t)(ntabs - 1) * sizeof(int));
    if (!tabs)
        return;

    tabs->count = ntabs;
    for (int i = 0; i < ntabs; i++) {
        RECT tr = { 0, 0, dlu_tabs[i], 0 };
        if (parent)
            MapDialogRect(parent, &tr);
        tabs->px[i] = tr.right;
    }
    if (!SetPropA(ctl, PROP_LB_TABS, (HANDLE)tabs))
        free(tabs);
}

void kidutheme_apply_children(HWND hwnd)
{
    ensure_theme_apis();
    EnumChildWindows(hwnd, apply_control_colours, 0);
}

void kidutheme_apply_window(HWND hwnd)
{
    apply_dwm_dark_frame(hwnd);
    if (p_SetWindowTheme &&
        (GetWindowLongPtr(hwnd, GWL_STYLE) & (WS_VSCROLL | WS_HSCROLL)))
        p_SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    kidutheme_apply_children(hwnd);
}

bool kidutheme_handle_msg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                          INT_PTR *result)
{
    switch (msg) {
      case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wParam, &rc, kidutheme_panel_brush());
        *result = TRUE;
        return true;
      }
      case WM_CTLCOLORDLG:
        *result = (INT_PTR)kidutheme_panel_brush();
        return true;
      case WM_CTLCOLORSTATIC:
      case WM_CTLCOLORBTN:
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORLISTBOX: {
        bool field = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX;
        if (msg == WM_CTLCOLORSTATIC && lParam) {
            char cls[32];
            if (GetClassNameA((HWND)lParam, cls, sizeof(cls)) &&
                !_stricmp(cls, "EDIT") &&
                (GetWindowLongPtr((HWND)lParam, GWL_EXSTYLE) & WS_EX_CLIENTEDGE))
                field = true;
        }
        SetBkColor((HDC)wParam, field ? KIDU_BG_SURFACE : KIDU_BG_PANEL);
        SetTextColor((HDC)wParam, IsWindowEnabled((HWND)lParam)
                                     ? KIDU_TEXT_PRIMARY
                                     : KIDU_TEXT_DISABLED);
        *result = (INT_PTR)(field ? kidutheme_surface_brush()
                                   : kidutheme_panel_brush());
        return true;
      }
      case WM_MEASUREITEM: {
        LPMEASUREITEMSTRUCT mi = (LPMEASUREITEMSTRUCT)lParam;
        if (mi && (mi->CtlType == ODT_LISTBOX || mi->CtlType == ODT_COMBOBOX)) {
            HWND ctl = GetDlgItem(hwnd, (int)mi->CtlID);
            mi->itemHeight = (UINT)measure_list_item_height(hwnd, ctl,
                                                            mi->CtlType);
            *result = TRUE;
            return true;
        }
        break;
      }
      case WM_DRAWITEM: {
        if (handle_draw_item((LPDRAWITEMSTRUCT)lParam)) {
            *result = TRUE;
            return true;
        }
        break;
      }
      case WM_NOTIFY: {
        LPNMHDR nm = (LPNMHDR)lParam;
        if (nm && nm->code == NM_CUSTOMDRAW) {
            char cls[64];
            if (GetClassNameA(nm->hwndFrom, cls, sizeof(cls)) &&
                !_stricmp(cls, WC_TREEVIEWA)) {
                LPNMTVCUSTOMDRAW tvcd = (LPNMTVCUSTOMDRAW)lParam;
                if (tvcd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                    *result = CDRF_NOTIFYITEMDRAW;
                    return true;
                }
                if (tvcd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    HTREEITEM hitem = (HTREEITEM)tvcd->nmcd.dwItemSpec;
                    HTREEITEM hsel = TreeView_GetSelection(nm->hwndFrom);
                    if ((tvcd->nmcd.uItemState & CDIS_SELECTED) ||
                        (hitem && hitem == hsel)) {
                        tvcd->clrText = KIDU_ACCENT_SOFT;
                        tvcd->clrTextBk = KIDU_ACCENT_TINT;
                        *result = CDRF_NOTIFYPOSTPAINT | CDRF_NEWFONT;
                    } else {
                        tvcd->clrText = KIDU_TEXT_SECONDARY;
                        tvcd->clrTextBk = KIDU_BG_SURFACE;
                        *result = CDRF_NEWFONT;
                    }
                    return true;
                }
                if (tvcd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) {
                    HTREEITEM hitem = (HTREEITEM)tvcd->nmcd.dwItemSpec;
                    HTREEITEM hsel = TreeView_GetSelection(nm->hwndFrom);
                    if (hitem && hitem == hsel) {
                        RECT trc;
                        if (TreeView_GetItemRect(nm->hwndFrom, hitem,
                                                 &trc, TRUE)) {
                            char buf[128];
                            TVITEMA tvi;
                            memset(&tvi, 0, sizeof(tvi));
                            tvi.mask = TVIF_TEXT;
                            tvi.hItem = hitem;
                            tvi.pszText = buf;
                            tvi.cchTextMax = sizeof(buf);
                            if (TreeView_GetItem(nm->hwndFrom, &tvi)) {
                                HDC dc = tvcd->nmcd.hdc;
                                RECT pill = trc;
                                InflateRect(&pill, 2, 0);
                                HBRUSH br = CreateSolidBrush(KIDU_ACCENT_TINT);
                                HPEN pen = CreatePen(PS_SOLID, 1,
                                                     RGB(43, 98, 61));
                                HGDIOBJ ob = SelectObject(dc, br);
                                HGDIOBJ op = SelectObject(dc, pen);
                                RoundRect(dc, pill.left, pill.top,
                                          pill.right, pill.bottom, 3, 3);
                                SelectObject(dc, ob);
                                SelectObject(dc, op);
                                DeleteObject(br);
                                DeleteObject(pen);

                                SetBkMode(dc, TRANSPARENT);
                                SetTextColor(dc, KIDU_ACCENT_SOFT);
                                HFONT tvfont = (HFONT)SendMessage(
                                    nm->hwndFrom, WM_GETFONT, 0, 0);
                                HFONT oldf = tvfont ? (HFONT)SelectObject(dc, tvfont)
                                                    : NULL;
                                DrawTextA(dc, buf, -1, &trc,
                                          DT_LEFT | DT_VCENTER |
                                          DT_SINGLELINE | DT_NOPREFIX);
                                if (oldf)
                                    SelectObject(dc, oldf);
                            }
                        }
                    }
                    *result = CDRF_DODEFAULT;
                    return true;
                }
            }
        }
        break;
      }
    }
    return false;
}
