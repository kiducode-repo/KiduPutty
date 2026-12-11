#ifndef KIDUPUTTY_KIDUTHEME_H
#define KIDUPUTTY_KIDUTHEME_H

#include <windows.h>
#include <stdbool.h>

/* Shared colours: deep obsidian surfaces, neutral hierarchy, restrained green accent. */
#define KIDU_BG_CANVAS          RGB(12, 14, 17)
#define KIDU_BG_PANEL           RGB(17, 20, 25)
#define KIDU_BG_SURFACE         RGB(10, 12, 16)
#define KIDU_BG_BUTTON          RGB(26, 30, 38)
#define KIDU_BG_BUTTON_HOVER    RGB(35, 41, 51)
#define KIDU_BORDER             RGB(44, 50, 60)
#define KIDU_BORDER_SUBTLE      RGB(31, 36, 43)
#define KIDU_WINDOW_BORDER      RGB(44, 50, 60)

#define KIDU_TEXT_PRIMARY       RGB(237, 242, 255)
#define KIDU_TEXT_SECONDARY     RGB(196, 204, 216)
#define KIDU_TEXT_DISABLED      RGB(100, 110, 125)

#define KIDU_ACCENT             RGB(125, 223, 138)
#define KIDU_ACCENT_SOFT        RGB(189, 248, 188)
#define KIDU_ACCENT_TINT        RGB(16, 40, 24)
#define KIDU_ACCENT_PRESSED     RGB(102, 198, 115)
#define KIDU_ACCENT_DISABLED    RGB(28, 56, 35)
#define KIDU_TEXT_ON_ACCENT     RGB(5, 18, 9)

void kidutheme_apply_window(HWND hwnd);
void kidutheme_apply_children(HWND dlg);
void kidutheme_set_listbox_tabs(HWND ctl, int ntabs, const int *dlu_tabs);

HBRUSH kidutheme_panel_brush(void);

bool kidutheme_handle_msg(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                          INT_PTR *result);

#endif /* KIDUPUTTY_KIDUTHEME_H */
