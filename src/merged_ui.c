#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "merged_ui.h"
#include "audio_controls.h"
#include "audio_output.h"
#include "../vendor/optical/src/fader.h"

enum {
    TAB_OPTICAL = 6200, TAB_OPERATORS, TAB_SOUND,
    LANE_FIRST = 6210, SLOT_FIRST = 6220,
    OPERATOR_COMBO = 6230, SLOT_ENABLE, SLOT_EARLIER, SLOT_LATER,
    AXIS_FIRST = 6240, SOUND_GROUP = 6250, SOUND_MUTE, SOUND_RESET,
    ROUTES_RESET, SOUND_FIRST = 6300, UI_REFRESH = 71,
    PAGE_OPTICAL, PAGE_OPERATORS, PAGE_SOUND,
    MAX_ORIGINAL_CONTROLS = 64, PANEL_HEIGHT = 888, TAB_HEIGHT = 29
};

#define OA_SURFACE RGB(18,20,27)
#define OA_CARD RGB(27,30,39)
#define OA_LINE RGB(52,57,70)
#define OA_PRIMARY RGB(235,236,244)
#define OA_MUTED RGB(172,179,196)
#define OA_ACCENT RGB(171,133,242)
#define OA_GOLD RGB(255,221,138)
#define OA_GREEN RGB(144,216,178)

static const wchar_t page_class[] = L"OpticalAudio.Controls.v1";
static const wchar_t combined_title[] = L"Optical Audio  |  Six views, operator routes and sound";

typedef struct { unsigned first, count; } ControlGroup;
static struct {
    KnobWindow *window;
    WNDPROC original_proc, canvas_proc;
    HWND tabs[3], pages[2], originals[MAX_ORIGINAL_CONTROLS];
    int original_visible[MAX_ORIGINAL_CONTROLS];
    unsigned original_count;
    HWND lanes[3], slots[CHAIN_MAX], op_combo, enable, earlier, later, axes[3];
    HWND group_combo, mute, sound_reset, route_reset, sound[SOUND_CONTROL_COUNT];
    OAAudioControls controls;
    OAAudioOutputView output;
    ControlGroup groups[SOUND_CONTROL_COUNT];
    unsigned group_count, group, lane, slot[3];
    int page, preview;
} ui;

static int px(int value) { return MulDiv(value, ui.window->dpi, 96); }
static int page_width(void) { return ui.window->panel_width; }
static void utf8(const char *text, wchar_t *wide, int capacity)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, capacity)) wide[0] = 0;
}
static void fill(HDC dc, RECT rect, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
}
static void card(HDC dc, RECT rect)
{
    HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, OA_CARD);
    SetDCPenColor(dc, OA_LINE);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, px(10), px(10));
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}
static void text(HDC dc, HFONT font, RECT rect, COLORREF color,
                 const wchar_t *value, UINT flags)
{
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, value, -1, &rect, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}
static void line(HDC dc, int y, const wchar_t *value, COLORREF color)
{
    RECT r = {px(16), px(y), page_width() - px(16), px(y + 22)};
    text(dc, ui.window->text_font, r, color, value,
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}
static void paragraph(HDC dc, int y, int height, const wchar_t *value, COLORREF color)
{
    RECT r = {px(16), px(y), page_width() - px(16), px(y + height)};
    text(dc, ui.window->text_font, r, color, value, DT_LEFT | DT_WORDBREAK);
}
static void heading(HDC dc, int y, const wchar_t *value)
{
    RECT r = {px(16), px(y), page_width() - px(16), px(y + 29)};
    text(dc, ui.window->label_font, r, OA_PRIMARY, value,
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

static int output_enabled(void)
{
    oa_output_snapshot(&ui.output);
    return ui.output.enabled;
}
static int publish_controls(void)
{
    if (oa_output_update(&ui.controls)) return 1;
    oa_output_controls(&ui.controls);
    return 0;
}

static HWND make_button(HWND parent, int id, const wchar_t *label,
                        int x, int y, int width, int height)
{
    HWND control = CreateWindowExW(0, L"BUTTON", label,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        px(x), px(y), px(width), px(height), parent, (HMENU)(INT_PTR)id,
        GetModuleHandleW(NULL), NULL);
    if (control) SendMessageW(control, WM_SETFONT, (WPARAM)ui.window->text_font, FALSE);
    return control;
}
static HWND make_combo(HWND parent, int id, int y)
{
    HWND control = CreateWindowExW(0, L"COMBOBOX", NULL,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_HASSTRINGS,
        px(14), px(y), page_width() - px(28), px(248), parent,
        (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (control) SendMessageW(control, WM_SETFONT, (WPARAM)ui.window->text_font, FALSE);
    return control;
}
static HWND make_fader(HWND parent, int id, const wchar_t *label,
                        int y, int minimum, int maximum, int value)
{
    HWND control = fader_create_range(parent, id, label, minimum, maximum, value);
    if (control) {
        MoveWindow(control, px(8), px(y), page_width() - px(16), px(52), FALSE);
        SendMessageW(control, WM_SETFONT, (WPARAM)ui.window->text_font, FALSE);
        fader_background(control, OA_CARD);
    }
    return control;
}

static void update_mute(void)
{
    output_enabled();
    SetWindowTextW(ui.mute, ui.controls.muted ? L"Unmute" : L"Mute");
    EnableWindow(ui.mute, ui.output.enabled);
    InvalidateRect(ui.mute, NULL, FALSE);
}
static void update_sound(void)
{
    for (unsigned i = 0; i < SOUND_CONTROL_COUNT; ++i) {
        char label[80];
        wchar_t value[80];
        fader_set(ui.sound[i], (int)ui.controls.sound.value[i]);
        sound_format_value(i, ui.controls.sound.value[i], label, sizeof label);
        utf8(label, value, 80);
        fader_readout(ui.sound[i], value);
    }
    if (ui.group_count) {
        ControlGroup g = ui.groups[ui.group];
        for (unsigned i = 1; i < SOUND_CONTROL_COUNT; ++i) {
            int shown = i >= g.first && i < g.first + g.count;
            if (shown)
                MoveWindow(ui.sound[i], px(8), px(246 + 56 * (int)(i - g.first)),
                           page_width() - px(16), px(52), FALSE);
            ShowWindow(ui.sound[i], shown ? SW_SHOWNA : SW_HIDE);
        }
        SendMessageW(ui.group_combo, CB_SETCURSEL, ui.group, 0);
    }
    update_mute();
    InvalidateRect(ui.pages[1], NULL, FALSE);
}
static void update_operator(void)
{
    unsigned lane = ui.lane, slot = ui.slot[lane];
    const OAAudioSlot *current = &ui.controls.slots[lane][slot];
    BankPreset preset = current->remembered[current->selected];
    SendMessageW(ui.op_combo, CB_SETCURSEL, current->selected, 0);
    SetWindowTextW(ui.enable, current->enabled ? L"Bypass layer" : L"Enable layer");
    EnableWindow(ui.earlier, slot > 0);
    EnableWindow(ui.later, slot + 1 < CHAIN_MAX);
    unsigned values[3] = {preset.x_shift, preset.y_shift, preset.gain};
    for (unsigned i = 0; i < 3; ++i) {
        wchar_t value[32];
        fader_set(ui.axes[i], (int)values[i]);
        swprintf(value, 32, i == 2 ? L"%u\u00d7" : L"%u / 7", values[i]);
        fader_readout(ui.axes[i], value);
    }
    for (unsigned i = 0; i < 3; ++i) {
        wchar_t label[48];
        swprintf(label, 48, L"%u  \u00b7  %ls", i + 1,
                 ui.controls.slots[lane][i].enabled ? L"On" : L"Off");
        SetWindowTextW(ui.slots[i], label);
        InvalidateRect(ui.slots[i], NULL, FALSE);
        InvalidateRect(ui.lanes[i], NULL, FALSE);
    }
    InvalidateRect(ui.enable, NULL, FALSE);
    InvalidateRect(ui.earlier, NULL, FALSE);
    InvalidateRect(ui.later, NULL, FALSE);
    InvalidateRect(ui.pages[0], NULL, FALSE);
}

static void show_page(int page, int focus)
{
    if (!ui.window || page < PAGE_OPTICAL || page > PAGE_SOUND) return;
    ui.page = page;
    for (unsigned i = 0; i < ui.original_count; ++i)
        ShowWindow(ui.originals[i], page == PAGE_OPTICAL && ui.original_visible[i] ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.pages[0], page == PAGE_OPERATORS ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.pages[1], page == PAGE_SOUND ? SW_SHOWNA : SW_HIDE);
    for (unsigned i = 0; i < 3; ++i) InvalidateRect(ui.tabs[i], NULL, FALSE);
    if (page == PAGE_OPERATORS) update_operator();
    if (page == PAGE_SOUND) update_sound();
    if (focus) {
        HWND next = page == PAGE_OPTICAL ? ui.window->angle_slider :
                    page == PAGE_OPERATORS ? ui.lanes[ui.lane] : ui.sound[SOUND_VOLUME];
        if (IsWindowEnabled(next)) SetFocus(next);
    }
    RECT region = {ui.window->panel_x, 0,
                   ui.window->panel_x + ui.window->panel_width, px(PANEL_HEIGHT)};
    InvalidateRect(ui.window->hwnd, &region, FALSE);
}

static void paint_button(const DRAWITEMSTRUCT *item)
{
    unsigned id = item->CtlID;
    int selected = (id >= TAB_OPTICAL && id <= TAB_SOUND && (int)(id - TAB_OPTICAL) == ui.page - PAGE_OPTICAL) ||
                   (id >= LANE_FIRST && id < LANE_FIRST + 3 && id - LANE_FIRST == ui.lane) ||
                   (id >= SLOT_FIRST && id < SLOT_FIRST + CHAIN_MAX && id - SLOT_FIRST == ui.slot[ui.lane]);
    int disabled = (item->itemState & ODS_DISABLED) != 0;
    int pressed = (item->itemState & ODS_SELECTED) != 0;
    HDC dc = item->hDC;
    RECT r = item->rcItem;
    int saved = SaveDC(dc);
    fill(dc, r, OA_SURFACE);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, selected && !disabled ? OA_ACCENT : pressed ? RGB(61,61,75) : OA_CARD);
    SetDCPenColor(dc, selected && !disabled ? OA_ACCENT : OA_LINE);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, px(8), px(8));
    wchar_t caption[96];
    GetWindowTextW(item->hwndItem, caption, 96);
    text(dc, ui.window->text_font, r, disabled ? OA_MUTED : selected ? OA_SURFACE : OA_PRIMARY,
         caption, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (item->itemState & ODS_FOCUS) {
        InflateRect(&r, -px(3), -px(3));
        DrawFocusRect(dc, &r);
    }
    RestoreDC(dc, saved);
}

static void paint_operator(HDC dc)
{
    heading(dc, 12, L"Operator routes");
    line(dc, 43, L"Three lanes \u00b7 three layers per lane", OA_MUTED);
    card(dc, (RECT){px(7), px(120), page_width() - px(7), px(556)});
    wchar_t label[120];
    swprintf(label, 120, L"Lane %lc  \u00b7  Layer %u", L'A' + ui.lane, ui.slot[ui.lane] + 1);
    heading(dc, 128, label);
    line(dc, 207, L"Operator", OA_MUTED);
    line(dc, 349, L"Operator parameters", OA_MUTED);
    paragraph(dc, 574, 48, L"Each operator remembers its own X roll, Y roll and gain in this layer.", OA_MUTED);
    heading(dc, 690, L"Active route");
    int y = 725, count = 0;
    for (unsigned i = 0; i < CHAIN_MAX; ++i) {
        const OAAudioSlot *slot = &ui.controls.slots[ui.lane][i];
        if (!slot->enabled) continue;
        wchar_t name[64];
        utf8(bank_ops[slot->selected].name, name, 64);
        swprintf(label, 120, L"%u. %ls", i + 1, name);
        line(dc, y, label, OA_PRIMARY);
        y += 25;
        ++count;
    }
    if (!count) paragraph(dc, y, 48, L"All layers bypassed. The lane passes its input through.", OA_MUTED);
}

static void paint_sound(HDC dc)
{
    heading(dc, 12, L"Sound");
    line(dc, 43, L"48 kHz \u00b7 stereo PCM16", OA_MUTED);
    card(dc, (RECT){px(7), px(113), page_width() - px(7), px(170)});
    line(dc, 185, L"Sound controls", OA_MUTED);
    card(dc, (RECT){px(7), px(242), page_width() - px(7), px(472)});
    heading(dc, 501, L"Playback");
    card(dc, (RECT){px(7), px(540), page_width() - px(7), px(729)});
    const wchar_t *state = !ui.output.enabled ? L"Disabled by --audio-off" :
        ui.output.failed ? L"Audio error" : ui.output.muted ? L"Muted" :
        ui.output.running ? L"Playing" : L"Waiting for an optical image";
    line(dc, 552, state, ui.output.failed ? OA_GOLD : ui.output.running && !ui.output.muted ? OA_GREEN : OA_ACCENT);
    wchar_t label[160];
    swprintf(label, 160, L"Fresh blocks       %llu", (unsigned long long)ui.output.fresh);
    line(dc, 587, label, OA_PRIMARY);
    swprintf(label, 160, L"Held blocks        %llu", (unsigned long long)ui.output.held);
    line(dc, 614, label, OA_PRIMARY);
    swprintf(label, 160, L"Queue waiting      %u / 16", ui.output.pending);
    line(dc, 641, label, OA_PRIMARY);
    swprintf(label, 160, L"Dropped inputs     %llu", (unsigned long long)ui.output.dropped);
    line(dc, 668, label, ui.output.dropped ? OA_GOLD : OA_PRIMARY);
    utf8(ui.output.message, label, 160);
    paragraph(dc, 745, 66, label, OA_MUTED);
    line(dc, 821, L"Optical pause lets the current sound decay.", OA_MUTED);
}

static void sound_changed(unsigned id, unsigned value)
{
    if (oa_controls_sound(&ui.controls, id, value)) publish_controls();
    update_sound();
}
static void handle_operator_command(unsigned id, unsigned notification)
{
    unsigned lane = ui.lane, slot = ui.slot[lane];
    if (id >= LANE_FIRST && id < LANE_FIRST + 3 && notification == BN_CLICKED)
        ui.lane = id - LANE_FIRST;
    else if (id >= SLOT_FIRST && id < SLOT_FIRST + CHAIN_MAX && notification == BN_CLICKED)
        ui.slot[ui.lane] = id - SLOT_FIRST;
    else if (id == OPERATOR_COMBO && notification == CBN_SELCHANGE) {
        LRESULT selected = SendMessageW(ui.op_combo, CB_GETCURSEL, 0, 0);
        if (selected >= 0 && selected < BANK_COUNT &&
            oa_controls_select(&ui.controls, lane, slot, (unsigned)selected)) publish_controls();
    } else if (id == SLOT_ENABLE && notification == BN_CLICKED) {
        if (oa_controls_enable(&ui.controls, lane, slot, !ui.controls.slots[lane][slot].enabled))
            publish_controls();
    } else if (id == SLOT_EARLIER && notification == BN_CLICKED && slot > 0) {
        if (oa_controls_move(&ui.controls, lane, slot, slot - 1)) {
            --ui.slot[lane];
            publish_controls();
        }
    } else if (id == SLOT_LATER && notification == BN_CLICKED && slot + 1 < CHAIN_MAX) {
        if (oa_controls_move(&ui.controls, lane, slot, slot + 1)) {
            ++ui.slot[lane];
            publish_controls();
        }
    } else if (id == ROUTES_RESET && notification == BN_CLICKED) {
        OAAudioControls defaults;
        oa_controls_default(&defaults);
        memcpy(ui.controls.slots, defaults.slots, sizeof ui.controls.slots);
        publish_controls();
    }
    update_operator();
}
static void handle_sound_command(unsigned id, unsigned notification)
{
    if (id == SOUND_GROUP && notification == CBN_SELCHANGE) {
        LRESULT selected = SendMessageW(ui.group_combo, CB_GETCURSEL, 0, 0);
        if (selected >= 0 && (unsigned)selected < ui.group_count) ui.group = (unsigned)selected;
    } else if (id == SOUND_MUTE && notification == BN_CLICKED && output_enabled()) {
        ui.controls.muted = !ui.controls.muted;
        publish_controls();
    } else if (id == SOUND_RESET && notification == BN_CLICKED) {
        sound_default(&ui.controls.sound);
        publish_controls();
    }
    update_sound();
}

static LRESULT CALLBACK page_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                         (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
        return TRUE;
    }
    int page = (int)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        fill(dc, ps.rcPaint, OA_SURFACE);
        if (page == PAGE_OPERATORS) paint_operator(dc);
        else paint_sound(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DRAWITEM:
        paint_button((const DRAWITEMSTRUCT *)lp);
        return TRUE;
    case FADER_CHANGED:
        if (page == PAGE_SOUND && wp >= SOUND_FIRST && wp < SOUND_FIRST + SOUND_CONTROL_COUNT)
            sound_changed((unsigned)wp - SOUND_FIRST, (unsigned)lp);
        else if (page == PAGE_OPERATORS && wp >= AXIS_FIRST && wp < AXIS_FIRST + 3) {
            if (oa_controls_axis(&ui.controls, ui.lane, ui.slot[ui.lane],
                                 (unsigned)wp - AXIS_FIRST, (unsigned)lp)) publish_controls();
            update_operator();
        }
        return 0;
    case WM_COMMAND:
        if (page == PAGE_OPERATORS) handle_operator_command(LOWORD(wp), HIWORD(wp));
        else handle_sound_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_TIMER:
        if (wp == UI_REFRESH && page == PAGE_SOUND) {
            oa_output_snapshot(&ui.output);
            update_mute();
            if (IsWindowVisible(hwnd)) InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static LRESULT CALLBACK merged_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_COMMAND && LOWORD(wp) >= TAB_OPTICAL && LOWORD(wp) <= TAB_SOUND &&
        HIWORD(wp) == BN_CLICKED) {
        show_page(PAGE_OPTICAL + LOWORD(wp) - TAB_OPTICAL, 1);
        return 0;
    }
    if (message == WM_DRAWITEM && lp) {
        DRAWITEMSTRUCT *item = (DRAWITEMSTRUCT *)lp;
        if (item->CtlID >= TAB_OPTICAL && item->CtlID <= TAB_SOUND) {
            paint_button(item);
            return TRUE;
        }
    }
    return CallWindowProcW(ui.original_proc, hwnd, message, wp, lp);
}

static int build_operators(void)
{
    HWND page = ui.pages[0];
    for (unsigned i = 0; i < 3; ++i) {
        wchar_t label[24];
        swprintf(label, 24, L"Lane %lc", L'A' + i);
        ui.lanes[i] = make_button(page, LANE_FIRST + (int)i, label, 14 + 107*(int)i, 75, 102, 32);
        ui.slots[i] = make_button(page, SLOT_FIRST + (int)i, L"", 14 + 107*(int)i, 166, 102, 32);
        if (!ui.lanes[i] || !ui.slots[i]) return 0;
    }
    ui.op_combo = make_combo(page, OPERATOR_COMBO, 234);
    if (!ui.op_combo) return 0;
    for (unsigned i = 0; i < BANK_COUNT; ++i) {
        wchar_t name[96];
        utf8(bank_ops[i].name, name, 96);
        if (SendMessageW(ui.op_combo, CB_ADDSTRING, 0, (LPARAM)name) != (LRESULT)i) return 0;
    }
    ui.enable = make_button(page, SLOT_ENABLE, L"", 14, 277, 316, 32);
    ui.earlier = make_button(page, SLOT_EARLIER, L"Move earlier", 14, 316, 154, 30);
    ui.later = make_button(page, SLOT_LATER, L"Move later", 176, 316, 154, 30);
    ui.route_reset = make_button(page, ROUTES_RESET, L"Reset routes", 14, 632, 316, 34);
    static const wchar_t *const labels[] = {L"X roll", L"Y roll", L"Gain"};
    for (unsigned i = 0; i < 3; ++i) {
        ui.axes[i] = make_fader(page, AXIS_FIRST + (int)i, labels[i], 378 + 56*(int)i,
                                i == 2 ? 1 : 0, i == 2 ? 8 : 7, i == 2 ? 1 : 0);
        if (!ui.axes[i]) return 0;
    }
    return ui.enable && ui.earlier && ui.later && ui.route_reset;
}
static int build_sound(void)
{
    HWND page = ui.pages[1];
    ui.mute = make_button(page, SOUND_MUTE, L"Mute", 14, 75, 154, 32);
    ui.sound_reset = make_button(page, SOUND_RESET, L"Reset sound", 176, 75, 154, 32);
    ui.group_combo = make_combo(page, SOUND_GROUP, 212);
    if (!ui.mute || !ui.sound_reset || !ui.group_combo) return 0;
    for (unsigned i = 0; i < SOUND_CONTROL_COUNT; ++i) {
        wchar_t name[96];
        utf8(sound_controls[i].name, name, 96);
        ui.sound[i] = make_fader(page, SOUND_FIRST + (int)i, name, i ? 246 : 115,
                                (int)sound_controls[i].minimum, (int)sound_controls[i].maximum,
                                (int)ui.controls.sound.value[i]);
        if (!ui.sound[i]) return 0;
        if (i) ShowWindow(ui.sound[i], SW_HIDE);
    }
    /* Master volume stays visible; the remaining original groups each select
       their original controls. Names, ranges and formatting come from DSP. */
    for (unsigned i = 1; i < SOUND_CONTROL_COUNT;) {
        unsigned first = i;
        while (i < SOUND_CONTROL_COUNT && !strcmp(sound_controls[first].group, sound_controls[i].group)) ++i;
        ui.groups[ui.group_count] = (ControlGroup){first, i - first};
        wchar_t name[80];
        utf8(sound_controls[first].group, name, 80);
        if (SendMessageW(ui.group_combo, CB_ADDSTRING, 0, (LPARAM)name) != (LRESULT)ui.group_count) return 0;
        ++ui.group_count;
    }
    return SetTimer(page, UI_REFRESH, 200, NULL) != 0;
}

int oa_knob_open(KnobWindow *window)
{
    if (!knob_open(window)) return 0;
    memset(&ui, 0, sizeof ui);
    ui.window = window;
    oa_output_controls(&ui.controls);
    oa_output_snapshot(&ui.output);
    for (HWND child = GetWindow(window->hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (child == window->canvas) continue;
        if (ui.original_count == MAX_ORIGINAL_CONTROLS) goto fail;
        unsigned i = ui.original_count++;
        ui.originals[i] = child;
        ui.original_visible[i] = (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
    }
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = page_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    cls.lpszClassName = page_class;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) goto fail;
    ui.original_proc = (WNDPROC)SetWindowLongPtrW(window->hwnd, GWLP_WNDPROC, (LONG_PTR)merged_proc);
    if (!ui.original_proc) goto fail;
    static const wchar_t *const titles[] = {L"Optical", L"Operators", L"Sound"};
    for (unsigned i = 0; i < 3; ++i) {
        int left = window->panel_x + (int)i * window->panel_width / 3;
        int right = window->panel_x + (int)(i + 1) * window->panel_width / 3;
        ui.tabs[i] = make_button(window->hwnd, TAB_OPTICAL + (int)i, titles[i], 0, 0, 1, 27);
        if (!ui.tabs[i]) goto fail;
        MoveWindow(ui.tabs[i], left, 0, right - left - (i < 2 ? px(3) : 0), px(27), FALSE);
    }
    for (unsigned i = 0; i < 2; ++i) {
        ui.pages[i] = CreateWindowExW(WS_EX_CONTROLPARENT, page_class,
            i ? L"Sound controls" : L"Operator routes", WS_CHILD | WS_CLIPCHILDREN,
            window->panel_x, px(TAB_HEIGHT), window->panel_width, px(PANEL_HEIGHT - TAB_HEIGHT),
            window->hwnd, NULL, GetModuleHandleW(NULL), (void *)(INT_PTR)(PAGE_OPERATORS + (int)i));
        if (!ui.pages[i]) goto fail;
    }
    if (!build_operators() || !build_sound()) goto fail;
    update_operator();
    update_sound();
    show_page(PAGE_OPTICAL, 0);
    SetWindowTextW(window->hwnd, combined_title);
    RedrawWindow(window->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    return 1;
fail:
    oa_knob_close(window);
    return 0;
}

void oa_knob_begin_run(KnobWindow *window, unsigned side, unsigned speed_units, int benchmark)
{
    knob_begin_run(window, side, speed_units, benchmark);
    if (window && window->hwnd) SetWindowTextW(window->hwnd, combined_title);
}

static HWND open_dropdown(void)
{
    HWND choices[3] = {ui.window->mapping_combo, ui.op_combo, ui.group_combo};
    for (unsigned i = 0; i < 3; ++i)
        if (choices[i] && IsWindowVisible(choices[i]) &&
            SendMessageW(choices[i], CB_GETDROPPEDSTATE, 0, 0)) return choices[i];
    return NULL;
}

void oa_knob_pump(KnobWindow *window)
{
    if (!window || !window->hwnd) return;
    MSG message;
    for (unsigned i = 0; i < 96 && PeekMessageW(&message, NULL, 0, 0, PM_REMOVE); ++i) {
        if (message.message == WM_KEYDOWN && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE)) {
            HWND combo = open_dropdown();
            if (combo) {
                SendMessageW(combo, message.message, message.wParam, message.lParam);
                continue;
            }
        }
        if (message.message == WM_QUIT ||
            (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE)) {
            SendMessageW(window->hwnd, WM_CLOSE, 0, 0);
            return;
        }
        if (fader_route_wheel(window->hwnd, &message)) continue;
        if (message.message == WM_KEYDOWN && message.wParam == VK_TAB) {
            HWND focus = GetFocus();
            HWND next = GetNextDlgTabItem(window->hwnd,
                IsChild(window->hwnd, focus) ? focus : NULL, GetKeyState(VK_SHIFT) < 0);
            if (next) SetFocus(next);
            continue;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN) {
            HWND focus = GetFocus();
            wchar_t type[32];
            if (focus && IsChild(window->hwnd, focus) && IsWindowEnabled(focus) &&
                GetClassNameW(focus, type, 32)) {
                if (!_wcsicmp(type, L"COMBOBOX")) {
                    SendMessageW(focus, CB_SHOWDROPDOWN, TRUE, 0);
                    continue;
                }
                if (!_wcsicmp(type, L"BUTTON")) {
                    SendMessageW(focus, BM_CLICK, 0, 0);
                    continue;
                }
            }
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void oa_knob_close(KnobWindow *window)
{
    if (ui.window == window) {
        if (ui.pages[1]) KillTimer(ui.pages[1], UI_REFRESH);
        if (ui.canvas_proc && window->canvas && IsWindow(window->canvas))
            SetWindowLongPtrW(window->canvas, GWLP_WNDPROC, (LONG_PTR)ui.canvas_proc);
        if (ui.original_proc && window->hwnd && IsWindow(window->hwnd))
            SetWindowLongPtrW(window->hwnd, GWLP_WNDPROC, (LONG_PTR)ui.original_proc);
    }
    knob_close(window);
    UnregisterClassW(page_class, GetModuleHandleW(NULL));
    if (ui.window == window) memset(&ui, 0, sizeof ui);
}

/* This canvas exists only for external UI diagnostics. Ordinary execution
   keeps the original canvas procedure and original GPU presentation. */
static LRESULT CALLBACK preview_canvas_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message != WM_PAINT) return CallWindowProcW(ui.canvas_proc, hwnd, message, wp, lp);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT client;
    GetClientRect(hwnd, &client);
    fill(dc, client, RGB(12,14,20));
    int side = client.right < client.bottom ? client.right : client.bottom;
    side = side * 3 / 5;
    int x0 = (client.right - side) / 2, y0 = (client.bottom - side) / 2;
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
        unsigned shade = (unsigned)(28 + 3 * x + 23 * y);
        RECT cell = {x0 + x * side / 8, y0 + y * side / 8,
                     x0 + (x + 1) * side / 8 - 1, y0 + (y + 1) * side / 8 - 1};
        fill(dc, cell, RGB(shade, shade, shade));
    }
    RECT label = {px(20), y0 - px(64), client.right - px(20), y0 - px(30)};
    text(dc, ui.window->title_font, label, OA_PRIMARY, L"Interface preview",
         DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    label.top = y0 + side + px(22);
    label.bottom = label.top + px(30);
    text(dc, ui.window->text_font, label, OA_MUTED, L"Engines and playback device are not running",
         DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    EndPaint(hwnd, &ps);
    return 0;
}

static int capture_window(HWND window, const wchar_t *directory, const wchar_t *name)
{
    RECT rect;
    if (!GetWindowRect(window, &rect)) return 0;
    int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width < 1 || height < 1 || (uint64_t)width * (uint64_t)height > UINT32_MAX / 4u) return 0;
    BITMAPINFO info;
    memset(&info, 0, sizeof info);
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    info.bmiHeader.biSizeImage = (DWORD)((size_t)width * height * 4u);
    HDC source = GetWindowDC(window), memory = source ? CreateCompatibleDC(source) : NULL;
    void *pixels = NULL;
    HBITMAP bitmap = memory ? CreateDIBSection(source, &info, DIB_RGB_COLORS, &pixels, NULL, 0) : NULL;
    int ok = 0;
    if (bitmap) {
        HGDIOBJ old = SelectObject(memory, bitmap);
        if (BitBlt(memory, 0, 0, width, height, source, 0, 0, SRCCOPY | CAPTUREBLT)) {
            wchar_t path[1024];
            int count = swprintf(path, 1024, L"%ls\\%ls", directory, name);
            FILE *file = count > 0 && count < 1024 ? _wfopen(path, L"wb") : NULL;
            if (file) {
                BITMAPFILEHEADER header = {0};
                header.bfType = 0x4d42;
                header.bfOffBits = sizeof header + sizeof(BITMAPINFOHEADER);
                header.bfSize = header.bfOffBits + info.bmiHeader.biSizeImage;
                ok = fwrite(&header, sizeof header, 1, file) == 1 &&
                     fwrite(&info.bmiHeader, sizeof(BITMAPINFOHEADER), 1, file) == 1 &&
                     fwrite(pixels, info.bmiHeader.biSizeImage, 1, file) == 1;
                if (fclose(file)) ok = 0;
            }
        }
        SelectObject(memory, old);
        DeleteObject(bitmap);
    }
    if (memory) DeleteDC(memory);
    if (source) ReleaseDC(window, source);
    return ok;
}

static BOOL CALLBACK check_bounds(HWND child, LPARAM raw)
{
    int *valid = (int *)raw;
    if (!IsWindowVisible(child)) return TRUE;
    HWND parent = GetParent(child);
    RECT bounds, rect;
    if (!parent || !GetClientRect(parent, &bounds) || !GetWindowRect(child, &rect)) {
        *valid = 0;
        return FALSE;
    }
    MapWindowPoints(NULL, parent, (POINT *)&rect, 2);
    if (rect.left < -1 || rect.top < -1 || rect.right > bounds.right + 1 || rect.bottom > bounds.bottom + 1) {
        fprintf(stderr, "UI_CHECK_BOUNDS id=%d rect=%ld,%ld,%ld,%ld parent=%ld,%ld\n",
                GetDlgCtrlID(child), rect.left, rect.top, rect.right, rect.bottom, bounds.right, bounds.bottom);
        *valid = 0;
        return FALSE;
    }
    return TRUE;
}
static void settle(KnobWindow *window)
{
    for (unsigned i = 0; i < 8; ++i) oa_knob_pump(window);
    RedrawWindow(window->hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    GdiFlush();
}
static void select_combo(HWND page, HWND combo, unsigned id, unsigned value)
{
    SendMessageW(combo, CB_SETCURSEL, value, 0);
    SendMessageW(page, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), (LPARAM)combo);
}

int oa_ui_check(const char *output_directory)
{
    KnobWindow window = {0};
    OAAudioControls snapshot, previous, defaults;
    wchar_t directory[960];
    int result = 1;
    unsigned edits = 0;
#define UI_CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "UI_CHECK=FAIL LINE=%d CONDITION=%s\n", __LINE__, #condition); goto done; \
} } while (0)
    UI_CHECK(output_directory && *output_directory);
    UI_CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, output_directory, -1, directory, 960));
    UI_CHECK(CreateDirectoryW(directory, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
    UI_CHECK(oa_knob_open(&window));
    oa_knob_begin_run(&window, 1080, LOOP_PHASE_PER_EDGE, 0);
    SetWindowPos(window.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    ui.preview = 1;
    ui.canvas_proc = (WNDPROC)SetWindowLongPtrW(window.canvas, GWLP_WNDPROC, (LONG_PTR)preview_canvas_proc);
    UI_CHECK(ui.canvas_proc != NULL);

    SendMessageW(ui.tabs[2], BM_CLICK, 0, 0);
    UI_CHECK(ui.page == PAGE_SOUND);
    for (unsigned id = 0; id < SOUND_CONTROL_COUNT; ++id) {
        if (id) for (unsigned group = 0; group < ui.group_count; ++group) {
            ControlGroup g = ui.groups[group];
            if (id >= g.first && id < g.first + g.count) {
                select_combo(ui.pages[1], ui.group_combo, SOUND_GROUP, group);
                break;
            }
        }
        unsigned value = (sound_controls[id].initial + 37u) % 101u;
        SendMessageW(ui.pages[1], FADER_CHANGED, SOUND_FIRST + id, value);
        oa_output_controls(&snapshot);
        UI_CHECK(snapshot.sound.value[id] == value && IsWindowVisible(ui.sound[id]));
        ++edits;
    }
    oa_output_controls(&previous);
    UI_CHECK(IsWindowEnabled(ui.mute));
    SendMessageW(ui.mute, BM_CLICK, 0, 0);
    oa_output_controls(&snapshot);
    UI_CHECK(snapshot.muted != previous.muted);
    SendMessageW(ui.mute, BM_CLICK, 0, 0);
    oa_output_controls(&snapshot);
    UI_CHECK(snapshot.muted == previous.muted);

    SendMessageW(ui.tabs[1], BM_CLICK, 0, 0);
    UI_CHECK(ui.page == PAGE_OPERATORS);
    for (unsigned lane = 0; lane < 3; ++lane) {
        SendMessageW(ui.lanes[lane], BM_CLICK, 0, 0);
        for (unsigned slot = 0; slot < CHAIN_MAX; ++slot) {
            SendMessageW(ui.slots[slot], BM_CLICK, 0, 0);
            unsigned op = (lane * CHAIN_MAX + slot + 3u) % BANK_COUNT;
            select_combo(ui.pages[0], ui.op_combo, OPERATOR_COMBO, op);
            unsigned values[3] = {(lane + slot) % 8u, (lane + 2u*slot + 1u) % 8u, 2u + (lane + slot) % 7u};
            for (unsigned axis = 0; axis < 3; ++axis)
                SendMessageW(ui.pages[0], FADER_CHANGED, AXIS_FIRST + axis, values[axis]);
            oa_output_controls(&previous);
            SendMessageW(ui.enable, BM_CLICK, 0, 0);
            oa_output_controls(&snapshot);
            const OAAudioSlot *s = &snapshot.slots[lane][slot];
            UI_CHECK(s->selected == op && s->remembered[op].x_shift == values[0] &&
                     s->remembered[op].y_shift == values[1] && s->remembered[op].gain == values[2]);
            UI_CHECK(s->enabled != previous.slots[lane][slot].enabled);
            ++edits;
        }
    }
    oa_output_controls(&previous);
    SendMessageW(ui.earlier, BM_CLICK, 0, 0);
    oa_output_controls(&snapshot);
    UI_CHECK(ui.slot[2] == 1 && !memcmp(&snapshot.slots[2][1], &previous.slots[2][2], sizeof(OAAudioSlot)));
    SendMessageW(ui.later, BM_CLICK, 0, 0);
    oa_output_controls(&snapshot);
    UI_CHECK(ui.slot[2] == 2 && !memcmp(&snapshot, &previous, sizeof snapshot));

    SetFocus(ui.op_combo);
    SendMessageW(ui.op_combo, CB_SHOWDROPDOWN, TRUE, 0);
    UI_CHECK(SendMessageW(ui.op_combo, CB_GETDROPPEDSTATE, 0, 0));
    UI_CHECK(PostMessageW(ui.op_combo, WM_KEYDOWN, VK_ESCAPE, 0));
    settle(&window);
    UI_CHECK(!window.quit && !SendMessageW(ui.op_combo, CB_GETDROPPEDSTATE, 0, 0));
    SetFocus(ui.op_combo);
    UI_CHECK(PostMessageW(ui.op_combo, WM_KEYDOWN, VK_TAB, 0));
    settle(&window);
    UI_CHECK(GetFocus() != ui.op_combo && IsChild(window.hwnd, GetFocus()));
    SetFocus(ui.slots[0]);
    UI_CHECK(PostMessageW(ui.slots[0], WM_KEYDOWN, VK_RETURN, 0));
    settle(&window);
    UI_CHECK(ui.slot[ui.lane] == 0);

    SendMessageW(ui.tabs[0], BM_CLICK, 0, 0);
    UI_CHECK(ui.page == PAGE_OPTICAL);
    SendMessageW(GetDlgItem(window.hwnd, CONTROL_VIEW_BERRY), BM_CLICK, 0, 0);
    UI_CHECK(window.view == VIEW_BERRY);
    SendMessageW(window.play_button, BM_CLICK, 0, 0);
    UI_CHECK(!window.playing);
    SendMessageW(window.step_button, BM_CLICK, 0, 0);
    UI_CHECK(window.step_requests == 1);

    oa_controls_default(&defaults);
    UI_CHECK(oa_output_update(&defaults));
    ui.controls = defaults;
    ui.lane = ui.group = 0;
    memset(ui.slot, 0, sizeof ui.slot);
    update_operator();
    update_sound();
    oa_knob_begin_run(&window, 1080, LOOP_PHASE_PER_EDGE, 0);
    SendMessageW(GetDlgItem(window.hwnd, CONTROL_VIEW_QFT), BM_CLICK, 0, 0);
    static const wchar_t *const captures[] = {L"optical.bmp", L"operators.bmp", L"sound.bmp"};
    for (int page = PAGE_OPTICAL; page <= PAGE_SOUND; ++page) {
        show_page(page, 0);
        settle(&window);
        int bounds_ok = 1;
        EnumChildWindows(window.hwnd, check_bounds, (LPARAM)&bounds_ok);
        UI_CHECK(bounds_ok);
        UI_CHECK(capture_window(window.hwnd, directory, captures[page - PAGE_OPTICAL]));
    }
    oa_output_snapshot(&ui.output);
    UI_CHECK(!ui.output.running && !ui.output.presented && !ui.output.queued);
    printf("UI_CHECK=PASS SOUND_CONTROLS=%u LAYER_SLOTS=%u EDIT_GROUPS=%u CAPTURES=3 DEVICES_OPENED=0\n",
           (unsigned)SOUND_CONTROL_COUNT, 3u * CHAIN_MAX, edits);
    result = 0;
done:
    if (window.hwnd || ui.window == &window) oa_knob_close(&window);
    return result;
#undef UI_CHECK
}
