#ifndef WINVER
#define WINVER 0x0A00
#endif
#include "fader.h"

#include <stdlib.h>
#include <wchar.h>
#include <windowsx.h>

static const wchar_t control_class[] = L"XY400.OperatorFader";
static ATOM control_atom;
enum { SET_VALUE = WM_USER + 1, SET_BACKGROUND, SET_READOUT, SET_SCALE };

typedef struct {
    const wchar_t *label, *format;
    int minimum, maximum, display_offset;
} Scale;

static const Scale operator_scale = {L"Operator", L"%d / 10", 0, 9, 1};
static const Scale axis_scales[] = {
    {L"X shift", L"%d px", 0, 7, 0},
    {L"Y shift", L"%d px", 0, 7, 0},
    {L"Coefficient gain", L"%d\u00D7", 1, 8, 0}
};

typedef struct {
    const Scale *scale;
    int value;
} Selection;

typedef struct {
    Selection selection;
    Scale scale;
    wchar_t name[96], readout[80];
    int wheel_remainder;
    HFONT font, fallback;
    UINT font_dpi, scale_dpi;
    COLORREF background;
} Fader;

typedef struct {
    RECT bounds;
    int left, right, row_top;
    UINT dpi;
} Layout;

static int pixels(int dips, UINT dpi)
{
    return MulDiv(dips, (int)dpi, 96);
}

static Layout layout(HWND hwnd,const Fader *f)
{
    Layout l = {0};
    l.dpi = f->scale_dpi ? f->scale_dpi : GetDpiForWindow(hwnd);
    if (!l.dpi) l.dpi = 96;
    GetClientRect(hwnd, &l.bounds);
    int inset = pixels(8, l.dpi);
    int min_width = 2 * inset;
    l.left = l.bounds.right < min_width ? l.bounds.right / 2 : inset;
    l.right = l.bounds.right - l.left;
    int extra = l.bounds.bottom - pixels(38, l.dpi);
    l.row_top = extra > 0 ? extra / 2 : 0;
    return l;
}

static void color_rect(HDC dc, int x1, int y1, int x2, int y2, COLORREF color)
{
    RECT r = {x1, y1, x2, y2};
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

static HFONT row_font(Fader *f, UINT dpi)
{
    if (f->font) return f->font;
    if (f->font_dpi != dpi) {
        if (f->fallback) DeleteObject(f->fallback);
        f->fallback = CreateFontW(-pixels(13, dpi), 0, 0, 0, FW_NORMAL, FALSE,
            FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        f->font_dpi = dpi;
    }
    return f->fallback ? f->fallback : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
}

static void draw(HWND hwnd, Fader *f, HDC dc, Layout l)
{
    int saved = SaveDC(dc);
    color_rect(dc, 0, 0, l.bounds.right, l.bounds.bottom, f->background);
    int enabled = IsWindowEnabled(hwnd);
    int focus = GetFocus() == hwnd;
    COLORREF label = enabled ? RGB(224,229,241) : RGB(116,124,146);
    COLORREF rail = enabled ? RGB(62,69,81) : RGB(36,39,51);
    SelectObject(dc, row_font(f, l.dpi));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, label);
    RECT title = {l.left, l.row_top, l.right, l.row_top + pixels(20, l.dpi)};
    wchar_t raw[24];
    const Scale *scale = f->selection.scale;
    swprintf(raw, sizeof raw / sizeof raw[0], scale->format, f->selection.value + scale->display_offset);
    const wchar_t *value=f->readout[0]?f->readout:raw;
    DrawTextW(dc, value, -1, &title, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SIZE label_space = {0,0};
    GetTextExtentPoint32W(dc, value, (int)wcslen(value), &label_space);
    title.right -= label_space.cx + pixels(8, l.dpi);
    if (title.right > title.left)
        DrawTextW(dc, scale->label, -1, &title, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    int top = l.row_top + pixels(25, l.dpi);
    int height = pixels(5, l.dpi);
    int center = l.left + MulDiv(f->selection.value - scale->minimum, l.right - l.left,
                                 scale->maximum - scale->minimum);
    color_rect(dc, l.left, top, l.right, top + height, rail);
    if (enabled) {
        color_rect(dc, l.left, top, center, top + height, RGB(171,133,242));
        int width = pixels(11, l.dpi), thumb_h = pixels(15, l.dpi);
        int x = center - width / 2, y = top - (thumb_h - height) / 2;
        COLORREF thumb = GetCapture() == hwnd ? RGB(255,221,138) : RGB(229,225,247);
        color_rect(dc, x, y, x + width, y + thumb_h, thumb);
    }
    if (enabled && focus) {
        RECT border = l.bounds;
        InflateRect(&border, -1, -1);
        SetTextColor(dc, RGB(171,133,242));
        SetBkColor(dc, f->background);
        DrawFocusRect(dc, &border);
    }
    if (saved) RestoreDC(dc, saved);
}

static void paint(HWND hwnd, Fader *f)
{
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(hwnd, &ps);
    Layout l = layout(hwnd,f);
    if (screen && l.bounds.right > 0 && l.bounds.bottom > 0) {
        HDC buffer = CreateCompatibleDC(screen);
        HBITMAP bmp = buffer ? CreateCompatibleBitmap(screen, l.bounds.right, l.bounds.bottom) : NULL;
        if (bmp) {
            HBITMAP old = (HBITMAP)SelectObject(buffer, bmp);
            draw(hwnd, f, buffer, l);
            BitBlt(screen, 0, 0, l.bounds.right, l.bounds.bottom, buffer, 0, 0, SRCCOPY);
            SelectObject(buffer, old);
            DeleteObject(bmp);
        } else {
            draw(hwnd, f, screen, l);
        }
        if (buffer) DeleteDC(buffer);
    }
    EndPaint(hwnd, &ps);
}

static void set_value(HWND hwnd, Fader *f, int value, int notify)
{
    const Scale *scale = f->selection.scale;
    if (value < scale->minimum) value = scale->minimum;
    if (value > scale->maximum) value = scale->maximum;
    if (value == f->selection.value) return;
    f->selection.value = value;
    InvalidateRect(hwnd, NULL, FALSE);
    if (notify)
        SendMessageW(GetParent(hwnd), FADER_CHANGED, (WPARAM)GetDlgCtrlID(hwnd), (LPARAM)value);
}

static void from_pointer(HWND hwnd, Fader *f, int x)
{
    Layout l = layout(hwnd,f);
    if (l.right <= l.left) return;
    if (x < l.left) x = l.left;
    if (x > l.right) x = l.right;
    const Scale *scale = f->selection.scale;
    set_value(hwnd, f, scale->minimum + MulDiv(x - l.left, scale->maximum - scale->minimum,
                                               l.right - l.left), 1);
}

static LRESULT CALLBACK fader_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Fader *f = (Fader *)GetWindowLongPtrW(hwnd, 0);
    if (msg == WM_NCCREATE) {
        f = calloc(1, sizeof *f);
        if (!f) return FALSE;
        f->selection = *(const Selection *)((CREATESTRUCTW *)lp)->lpCreateParams;
        f->scale = *f->selection.scale;
        lstrcpynW(f->name,f->scale.label,96);
        f->scale.label = f->name;
        f->selection.scale = &f->scale;
        f->background = RGB(27,30,39);
        SetWindowLongPtrW(hwnd, 0, (LONG_PTR)f);
    }
    if (!f) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: paint(hwnd, f); return 0;
    case WM_PRINTCLIENT:
        if (wp) draw(hwnd, f, (HDC)wp, layout(hwnd,f));
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    case WM_GETFONT: return (LRESULT)row_font(f, layout(hwnd,f).dpi);
    case WM_SETFONT:
        f->font = (HFONT)wp;
        if (LOWORD(lp)) InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case SET_VALUE:
        if (wp >= (WPARAM)f->selection.scale->minimum && wp <= (WPARAM)f->selection.scale->maximum)
            set_value(hwnd, f, (int)wp, 0);
        return 0;
    case SET_SCALE:
        f->scale_dpi=(UINT)wp;
        InvalidateRect(hwnd,NULL,FALSE);return 0;
    case SET_BACKGROUND:
        f->background = (COLORREF)wp;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case SET_READOUT:
        lstrcpynW(f->readout,(const wchar_t*)lp,80);
        InvalidateRect(hwnd,NULL,FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (IsWindowEnabled(hwnd)) {
            SetFocus(hwnd);
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            from_pointer(hwnd, f, GET_X_LPARAM(lp));
        }
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == hwnd) from_pointer(hwnd, f, GET_X_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd) {
            from_pointer(hwnd, f, GET_X_LPARAM(lp));
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (!IsWindowEnabled(hwnd)) return 0;
        f->wheel_remainder += GET_WHEEL_DELTA_WPARAM(wp);
        int steps = f->wheel_remainder / WHEEL_DELTA;
        f->wheel_remainder %= WHEEL_DELTA;
        set_value(hwnd, f, f->selection.value + steps, 1);
        return 0;
    }
    case WM_KEYDOWN:
        if (!IsWindowEnabled(hwnd)) return 0;
        switch (wp) {
        case VK_LEFT: case VK_DOWN: set_value(hwnd, f, f->selection.value - 1, 1); return 0;
        case VK_RIGHT: case VK_UP: set_value(hwnd, f, f->selection.value + 1, 1); return 0;
        case VK_HOME: set_value(hwnd, f, f->selection.scale->minimum, 1); return 0;
        case VK_END: set_value(hwnd, f, f->selection.scale->maximum, 1); return 0;
        }
        break;
    case WM_ENABLE:
    case WM_CANCELMODE:
        if (GetCapture() == hwnd && (msg == WM_CANCELMODE || !wp)) ReleaseCapture();
        f->wheel_remainder = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        break;
    case WM_CAPTURECHANGED:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_DPICHANGED_AFTERPARENT:
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        break;
    case WM_NCDESTROY:
        if (f->fallback) DeleteObject(f->fallback);
        SetWindowLongPtrW(hwnd, 0, 0);
        free(f);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int fader_register(HINSTANCE instance)
{
    if (control_atom) return 1;
    WNDCLASSEXW cls = {0};
    cls.cbSize = sizeof cls;
    cls.lpfnWndProc = fader_proc;
    cls.cbWndExtra = sizeof(Fader *);
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32649)); /* IDC_HAND */
    cls.lpszClassName = control_class;
    control_atom = RegisterClassExW(&cls);
    return control_atom != 0;
}

static HWND create(HWND parent, int control_id, const Scale *scale, int value)
{
    if (!parent || value < scale->minimum || value > scale->maximum) return NULL;
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(parent, GWLP_HINSTANCE);
    Selection initial = {scale,(int)value};
    return CreateWindowExW(0, control_class, scale->label, WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        0, 0, 0, 0, parent, (HMENU)(INT_PTR)control_id, instance, &initial);
}

HWND fader_create(HWND parent, int control_id, int initial_id)
{
    return create(parent, control_id, &operator_scale, initial_id);
}

HWND fader_create_range(HWND parent,int control_id,const wchar_t *label,int minimum,int maximum,int value)
{
    if(!label || minimum>=maximum) return NULL;
    const Scale scale={label,L"%d",minimum,maximum,0};
    return create(parent,control_id,&scale,value);
}

void fader_readout(HWND fader,const wchar_t *text)
{
    SendMessageW(fader,SET_READOUT,0,(LPARAM)(text?text:L""));
}

HWND fader_create_axis(HWND parent, int control_id, unsigned axis, unsigned value)
{
    if (axis >= sizeof axis_scales / sizeof axis_scales[0]) return NULL;
    return create(parent, control_id, &axis_scales[axis], value);
}

void fader_set(HWND fader, unsigned value)
{
    SendMessageW(fader, SET_VALUE, value, 0);
}

void fader_set_scale(HWND fader,unsigned dpi)
{
    SendMessageW(fader,SET_SCALE,dpi,0);
}

void fader_background(HWND fader, COLORREF color)
{
    SendMessageW(fader, SET_BACKGROUND, color, 0);
}

int fader_route_wheel(HWND parent, const MSG *message)
{
    if (message->message != WM_MOUSEWHEEL || !control_atom) return 0;
    POINT at = {GET_X_LPARAM(message->lParam), GET_Y_LPARAM(message->lParam)};
    HWND target = WindowFromPoint(at);
    if (target && IsChild(parent, target) && IsWindowEnabled(target) &&
        (ATOM)GetClassLongPtrW(target, GCW_ATOM) == control_atom) {
        SendMessageW(target, WM_MOUSEWHEEL, message->wParam, message->lParam);
        return 1;
    }
    /* Standard dispatch delivers wheel input to whichever child has focus.
       A focused fader should only act on wheel input over its own row. */
    if (message->hwnd && IsChild(parent, message->hwnd) &&
        (ATOM)GetClassLongPtrW(message->hwnd, GCW_ATOM) == control_atom) {
        if (target == parent || (target && IsChild(parent, target)))
            SendMessageW(parent, WM_MOUSEWHEEL, message->wParam, message->lParam);
        return 1;
    }
    return 0;
}
