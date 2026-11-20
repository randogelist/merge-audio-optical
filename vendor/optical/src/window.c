#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "window.h"
#include "fader.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <wchar.h>

static const wchar_t main_class[]=L"Ccd32Adaptive400Desk";
static const wchar_t canvas_class[]=L"Ccd32Adaptive400Canvas";
static const wchar_t scout_caption[]=L"QFT512 | Six-core CCD scout";
static const wchar_t viewer_caption[]=L"QFT512 six-view renderer  |  32 MiB CCD  |  6 operator cores  |  400 CPU FPS target";
/* Button order matches the view identifiers carried by the renderer. */
typedef struct {
    const wchar_t *button;
    const wchar_t *title;
    const wchar_t *legend;
    const wchar_t *algebra[4];
} ViewText;

static const ViewText view_text[]={
    [VIEW_QFT]={L"QFT",L"QFT holonomy",L"Hue = phase   \u00b7   Brightness = magnitude",
        {L"w = K / (1 + |K|)",L"s = 1 + conj(w[i]) w[j]",
         L"H = \u220f (s / |s|) over 4 links",L"Pixel = color(w[SW] H)"}},
    [VIEW_MF08]={L"MF08",L"MF08 Newton basins",L"Gold real  \u00b7  Cyan +Im  \u00b7  Violet \u2212Im",
        {L"a = 4 / W* \u2248 0.00312",L"P = x\u00b2(x \u2212 a) \u2212 (1 \u2212 a)",
         L"P\u2032 = x(3x \u2212 2a)",L"x \u2190 x \u2212 P / P\u2032"}},
    [VIEW_GR]={L"GR cubic",L"GR cubic escape",L"White escaped r > 22  \u00b7  Black survived 64",
        {L"z\u2080 = (50/9) zQFT",L"F = z + (z\u00b3 + conj z)/40",
         L"X = x[1+(1 + x\u00b2 \u2212 3y\u00b2)/40]",L"Y = y[1+(3x\u00b2 \u2212 y\u00b2 \u2212 1)/40]"}},
    [VIEW_PH07]={L"PH07",L"PH07 helical interference",L"Brighter = higher I   \u00b7   t = elapsed laps",
        {L"X = x \u2212 Dx,   Y = y \u2212 Dy",L"c = cos[\u03c0(X \u2212 Y)]",
         L"H = cos[\u03c0(X + Y) \u2212 \u03c0t/4]",L"I = [1 + 4c(c + H)] / 9"}},
    [VIEW_HALLEY]={L"Halley",L"MF08 Halley basins",L"Gold real  \u00b7  Cyan +Im  \u00b7  Violet \u2212Im",
        {L"P = z\u00b2(z \u2212 a) \u2212 (1 \u2212 a)",L"D = 3z\u00b2\u22122az,  E = 6z\u22122a",
         L"J = 2D\u00b2 \u2212 PE",L"z \u2190 z \u2212 2PD / J"}},
    [VIEW_BERRY]={L"Berry",L"Signed Berry curvature",L"Amber +  \u00b7  Cyan \u2212  \u00b7  Slate zero",
        {L"w = K / (1 + |K|)",L"s = 1 + conj(w[i]) w[j]",
         L"H = \u220f s over 4 links",L"B = arg(H) / h\u00b2,   h = 0.01"}}
};
_Static_assert(VIEW_QFT==0 && VIEW_MF08==1 && VIEW_GR==2 && VIEW_PH07==3 &&
               VIEW_HALLEY==4 && VIEW_BERRY==5 && VIEW_COUNT==6,
               "view button identifiers follow observation indices");

static const LoopSpec initial_presets[]={{0,100,0,0},{90,100,0,0},{0,50,50,0}};
#define SURFACE RGB(18,20,27)
#define CARD RGB(27,30,39)
#define LINE RGB(52,57,70)
#define MUTED RGB(172,179,196)
#define PRIMARY RGB(235,236,244)
#define ACCENT RGB(171,133,242)
#define GOLD RGB(255,221,138)

static int dip(const KnobWindow *w,int value) {return MulDiv(value,w->dpi,96);}
static void close_request(KnobWindow *w) {w->quit=1;ShowWindow(w->hwnd,SW_HIDE);}

enum { DESK_HEIGHT=888, GRAPH_TOP=432, GRAPH_BOTTOM=575,
       NORMAL_SPEED_STOP=6, FASTEST_SPEED_STOP=8 };
_Static_assert((1u<<NORMAL_SPEED_STOP)==LOOP_PHASE_PER_EDGE,"1x advances one loop edge");

static void update_graph(KnobWindow *w)
{
    RECT r={w->panel_x,dip(w,GRAPH_TOP),w->panel_x+w->panel_width,dip(w,GRAPH_BOTTOM)};
    InvalidateRect(w->hwnd,&r,FALSE);
}

static void new_orbit(KnobWindow *w)
{
    if (++w->revision==0) ++w->revision;
    w->step_requests=0;
    update_graph(w);
}

static void reset_loop(KnobWindow *w)
{
    for (int i=0;i<3;++i) w->saved[i]=initial_presets[i];
    w->preset=0;
    w->spec=w->saved[0];
    w->revision=1;
    w->playing=1;
    w->step_requests=0;
}

static void enable_controls(KnobWindow *w)
{
    for (int id=CONTROL_PRESET_A;id<=CONTROL_VIEW_BERRY;++id) {
        HWND child=GetDlgItem(w->hwnd,id);
        int enabled=!w->probe_locked && (id!=CONTROL_STEP || !w->playing);
        if (!!IsWindowEnabled(child)!=enabled) EnableWindow(child,enabled);
    }
}

static void update_model(KnobWindow *w)
{
    wchar_t text[40];
    fader_set(w->angle_slider,w->spec.angle_deg);
    swprintf(text,40,L"%d\u00b0",w->spec.angle_deg);
    fader_readout(w->angle_slider,text);
    fader_set(w->radius_slider,w->spec.radius100);
    swprintf(text,40,L"%.2f",w->spec.radius100/100.);
    fader_readout(w->radius_slider,text);
    fader_set(w->start_re_slider,w->spec.start_re100);
    swprintf(text,40,L"%+.2f",w->spec.start_re100/100.);
    fader_readout(w->start_re_slider,text);
    fader_set(w->start_im_slider,w->spec.start_im100);
    swprintf(text,40,L"%+.2f",w->spec.start_im100/100.);
    fader_readout(w->start_im_slider,text);
}

static void update_spectrum(KnobWindow *w)
{
    wchar_t text[32];
    const Spectrum s=w->spectrum;
    SendMessageW(w->mapping_combo,CB_SETCURSEL,(WPARAM)s.mapping,0);
    fader_set(w->hue_slider,s.hue_degrees);
    swprintf(text,32,L"%d\u00b0",s.hue_degrees);
    fader_readout(w->hue_slider,text);
    fader_set(w->saturation_slider,s.saturation_pct);
    swprintf(text,32,L"%d%%",s.saturation_pct);
    fader_readout(w->saturation_slider,text);
    fader_set(w->exposure_slider,s.exposure_tenths);
    swprintf(text,32,L"%+.1f EV",s.exposure_tenths/10.);
    fader_readout(w->exposure_slider,text);
    fader_set(w->contrast_slider,s.contrast_pct);
    swprintf(text,32,L"%d%%",s.contrast_pct);
    fader_readout(w->contrast_slider,text);
}

static void set_speed_stop(KnobWindow *w,int stop)
{
    if (stop<0 || stop>FASTEST_SPEED_STOP) return;
    w->speed_units=1u<<stop;
    wchar_t text[24];
    if (stop<NORMAL_SPEED_STOP)
        swprintf(text,24,L"1/%u\u00d7",1u<<(NORMAL_SPEED_STOP-stop));
    else
        swprintf(text,24,L"%u\u00d7",1u<<(stop-NORMAL_SPEED_STOP));
    fader_readout(w->speed_slider,text);
}

static void apply_speed(KnobWindow *w,unsigned speed_units)
{
    for (int stop=0;stop<=FASTEST_SPEED_STOP;++stop) {
        if ((1u<<stop)==speed_units) {
            fader_set(w->speed_slider,stop);
            set_speed_stop(w,stop);
            return;
        }
    }
}

static void select_preset(KnobWindow *w,int index)
{
    if (index==w->preset) return;
    InvalidateRect(w->presets[w->preset],NULL,FALSE);
    w->preset=index;
    w->spec=w->saved[index];
    update_model(w);
    InvalidateRect(w->presets[index],NULL,FALSE);
    new_orbit(w);
}

static void update_view(KnobWindow *w)
{
    for (int id=CONTROL_VIEW_QFT;id<=CONTROL_VIEW_BERRY;++id)
        InvalidateRect(GetDlgItem(w->hwnd,id),NULL,FALSE);
    RECT header={w->panel_x,0,w->panel_x+w->panel_width,dip(w,75)};
    InvalidateRect(w->hwnd,&header,FALSE);
    update_graph(w);
}

static void handle_button(KnobWindow *w,int id)
{
    if (id>=CONTROL_VIEW_QFT && id<=CONTROL_VIEW_BERRY) {
        int view=id-CONTROL_VIEW_QFT;
        if (w->view!=view) {
            w->view=view;
            update_view(w);
        }
    } else if (id>=CONTROL_PRESET_A && id<=CONTROL_PRESET_C) {
        select_preset(w,id-CONTROL_PRESET_A);
    } else if (id==CONTROL_PLAY) {
        w->playing=!w->playing;
        w->step_requests=0;
        SetWindowTextW(w->play_button,w->playing?L"Pause":L"Resume");
        EnableWindow(w->step_button,!w->playing);
        InvalidateRect(w->play_button,NULL,FALSE);
        InvalidateRect(w->step_button,NULL,FALSE);
    } else if (id==CONTROL_STEP && !w->playing) {
        if (w->step_requests<UINT_MAX) ++w->step_requests;
    } else if (id==CONTROL_RESET_COLORS) {
        w->spectrum=spectrum_default();
        update_spectrum(w);
    } else if (id==CONTROL_RESTART) {
        new_orbit(w);
    }
}

static void fill(HDC dc,RECT rect,COLORREF color)
{
    SetDCBrushColor(dc,color);
    FillRect(dc,&rect,(HBRUSH)GetStockObject(DC_BRUSH));
}

static void rounded(HDC dc,RECT r,COLORREF bg,COLORREF line,int radius)
{
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,bg);
    SetDCPenColor(dc,line);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,radius,radius);
}

static void words(HDC dc,HFONT font,RECT r,COLORREF color,const wchar_t *text,UINT style)
{
    SelectObject(dc,font?font:GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&r,style|DT_NOPREFIX);
}

static void panel_card(KnobWindow *w,HDC dc,int top,int bottom,const wchar_t *heading)
{
    RECT r={w->panel_x,dip(w,top),w->panel_x+w->panel_width,dip(w,bottom)};
    rounded(dc,r,CARD,LINE,dip(w,12));
    r.left+=dip(w,14);r.top+=dip(w,8);r.bottom=r.top+dip(w,22);
    words(dc,w->label_font,r,PRIMARY,heading,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
}

static void dot(HDC dc,int x,int y,int r,COLORREF edge,COLORREF inside)
{
    SelectObject(dc,GetStockObject(DC_PEN));
    SelectObject(dc,GetStockObject(DC_BRUSH));
    SetDCPenColor(dc,edge);
    SetDCBrushColor(dc,inside);
    Ellipse(dc,x-r,y-r,x+r+1,y+r+1);
}

static void draw_contour(KnobWindow *w,HDC dc)
{
    LoopCoord nodes[LOOP_EDGES+1];
    /* Include the origin so that moving the start in the time plane remains visible. */
    double min_x=0,max_x=0,min_y=0,max_y=0;
    for (unsigned j=0;j<=LOOP_EDGES;j++) {
        nodes[j]=loop_position(w->spec,j);
        min_x=fmin(min_x,nodes[j].re); max_x=fmax(max_x,nodes[j].re);
        min_y=fmin(min_y,nodes[j].im); max_y=fmax(max_y,nodes[j].im);
    }
    int left=w->panel_x+dip(w,15),top=dip(w,GRAPH_TOP+36),side=dip(w,98);
    double scale=(side-2*dip(w,8))/fmax(.25,fmax(max_x-min_x,max_y-min_y));
    double ox=left+side*.5-.5*(min_x+max_x)*scale;
    double oy=top+side*.5+.5*(min_y+max_y)*scale;
    POINT points[LOOP_EDGES+1];
    for (unsigned j=0;j<=LOOP_EDGES;j++) {
        points[j].x=(LONG)lround(ox+nodes[j].re*scale);
        points[j].y=(LONG)lround(oy-nodes[j].im*scale);
    }
    RECT bounds={left,top,left+side,top+side};
    fill(dc,bounds,SURFACE);
    SelectObject(dc,GetStockObject(DC_PEN));
    SetDCPenColor(dc,LINE);
    int ax=(int)lround(ox),ay=(int)lround(oy);
    MoveToEx(dc,left,ay,NULL);LineTo(dc,left+side,ay);
    MoveToEx(dc,ax,top,NULL);LineTo(dc,ax,top+side);
    SetDCPenColor(dc,ACCENT);
    Polyline(dc,points,LOOP_EDGES+1);
    int r=dip(w,5);if (r<2) r=2;
    dot(dc,points[0].x,points[0].y,r,ACCENT,SURFACE);
    int current=w->shown_revision==w->revision && w->shown_phase<=LOOP_PHASE_PER_LAP;
    LoopCoord now={0};
    if (current) {
        now=loop_phase_position(w->spec,w->shown_phase);
        dot(dc,(int)lround(ox+now.re*scale),(int)lround(oy-now.im*scale),r-1,GOLD,GOLD);
    }

    RECT label={left+side+dip(w,12),top,w->panel_x+w->panel_width-dip(w,8),top+dip(w,24)};
    wchar_t text[80];
    if (w->probe_locked) {
        if (!w->last_side) {
            words(dc,w->text_font,label,MUTED,L"Awaiting first result",DT_LEFT|DT_SINGLELINE|DT_VCENTER);
            return;
        }
        swprintf(text,80,L"Last grid   %u \u00d7 %u",w->last_side,w->last_side);
        words(dc,w->text_font,label,ACCENT,text,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
        label.top+=dip(w,23);label.bottom+=dip(w,23);
        swprintf(text,80,L"CPU   %.2f fps",w->last_cpu_fps);
        words(dc,w->text_font,label,PRIMARY,text,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
        label.top+=dip(w,23);label.bottom+=dip(w,23);
        swprintf(text,80,L"GPU verified   %u/%u",w->last_verified,w->last_measured);
        words(dc,w->text_font,label,PRIMARY,text,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
        label.top+=dip(w,23);label.bottom+=dip(w,23);
        swprintf(text,80,L"Presents accepted   %u/%u",w->last_presented,w->last_measured);
        words(dc,w->text_font,label,PRIMARY,text,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
        return;
    }
    RECT now_label={left+side+dip(w,12),dip(w,GRAPH_TOP+8),
                    w->panel_x+w->panel_width-dip(w,14),dip(w,GRAPH_TOP+30)};
    if (current) swprintf(text,80,L"Now    %.2f %+.2fi",now.re,now.im);
    else wcscpy(text,L"Awaiting frame");
    words(dc,w->text_font,now_label,current?GOLD:MUTED,text,DT_RIGHT|DT_SINGLELINE|DT_VCENTER);

    label.bottom=label.top+dip(w,18);
    words(dc,w->label_font,label,ACCENT,L"Reduced algebra",DT_LEFT|DT_SINGLELINE|DT_VCENTER);
    for (int i=0;i<4;i++) {
        label.top=top+dip(w,22+18*i);
        label.bottom=top+dip(w,40+18*i);
        words(dc,w->text_font,label,PRIMARY,view_text[w->view].algebra[i],
              DT_LEFT|DT_SINGLELINE|DT_VCENTER);
    }
}

static void paint_panel(KnobWindow *w)
{
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(w->hwnd,&ps);
    int saved=SaveDC(dc);
    fill(dc,ps.rcPaint,SURFACE);
    RECT title={w->panel_x,dip(w,0),w->panel_x+w->panel_width,dip(w,29)};
    words(dc,w->title_font,title,PRIMARY,w->probe_locked?L"QFT512 benchmark":L"QFT512",
          DT_LEFT|DT_SINGLELINE|DT_VCENTER);
    if (!w->probe_locked)
        words(dc,w->text_font,title,ACCENT,view_text[w->view].title,DT_RIGHT|DT_SINGLELINE|DT_VCENTER);
    title.top=dip(w,56);title.bottom=dip(w,75);
    words(dc,w->text_font,title,MUTED,view_text[w->view].legend,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
    panel_card(w,dc,76,246,w->probe_locked?L"Loop parameters (locked)":L"Loop parameters");
    panel_card(w,dc,255,422,L"Color spectrum");
    panel_card(w,dc,GRAPH_TOP,GRAPH_BOTTOM,L"Time plane");
    draw_contour(w,dc);
    panel_card(w,dc,585,775,L"400 CPU FPS target   \u00b7   2.50 ms");
    panel_card(w,dc,785,878,w->probe_locked?L"Scout progress   \u00b7   Close to cancel":L"Current frame");
    RestoreDC(dc,saved);
    EndPaint(w->hwnd,&ps);
}

static int draw_button(KnobWindow *w,DRAWITEMSTRUCT *d)
{
    if (!d || d->CtlType!=ODT_BUTTON) return 0;
    UINT id=d->CtlID;
    int active=id==(UINT)(CONTROL_PRESET_A+w->preset) ||
               id==(UINT)(CONTROL_VIEW_QFT+w->view);
    int down=(d->itemState&ODS_SELECTED)!=0,disabled=(d->itemState&ODS_DISABLED)!=0;
    int saved=SaveDC(d->hDC);
    RECT r=d->rcItem;
    int view_button=id>=CONTROL_VIEW_QFT && id<=CONTROL_VIEW_BERRY;
    fill(d->hDC,r,view_button?SURFACE:CARD);
    COLORREF bg=active?ACCENT:(down?RGB(61,61,75):RGB(36,39,51));
    rounded(d->hDC,r,bg,active?ACCENT:LINE,dip(w,8));
    wchar_t name[64]={0};
    GetWindowTextW(d->hwndItem,name,64);
    words(d->hDC,w->text_font,r,active?SURFACE:(disabled?RGB(126,130,145):PRIMARY),
          name,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    if ((d->itemState&ODS_FOCUS) && !(d->itemState&ODS_NOFOCUSRECT)) {
        InflateRect(&r,-dip(w,3),-dip(w,3));
        SetTextColor(d->hDC,GOLD);
        DrawFocusRect(d->hDC,&r);
    }
    RestoreDC(d->hDC,saved);
    return 1;
}

static LRESULT CALLBACK main_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    KnobWindow *w=(KnobWindow *)GetWindowLongPtrW(hwnd,GWLP_USERDATA);
    if (msg==WM_NCCREATE) {
        w=(KnobWindow *)((CREATESTRUCTW *)lp)->lpCreateParams;
        w->hwnd=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,(LONG_PTR)w);
    }
    if (!w) return DefWindowProcW(hwnd,msg,wp,lp);
    switch (msg) {
    case WM_DPICHANGED: {
        /* The canvas and control layout keep their physical pixel sizes when
           dragged to a different monitor; only the nonclient metrics change. */
        RECT box={0};
        const RECT *suggested=(const RECT *)lp;
        if (suggested && GetClientRect(hwnd,&box) &&
            AdjustWindowRectExForDpi(&box,(DWORD)GetWindowLongPtrW(hwnd,GWL_STYLE),FALSE,
                                      (DWORD)GetWindowLongPtrW(hwnd,GWL_EXSTYLE),HIWORD(wp))) {
            SetWindowPos(hwnd,NULL,suggested->left,suggested->top,
                         box.right-box.left,box.bottom-box.top,SWP_NOACTIVATE|SWP_NOZORDER);
        }
        return 0;
    }
    case FADER_CHANGED: {
        if (w->probe_locked) return 0;
        int value=(int)lp;
        if (wp==CONTROL_LOOP_SPEED) {
            set_speed_stop(w,value);
            return 0;
        }
        if (wp>=CONTROL_HUE && wp<=CONTROL_CONTRAST) {
            switch (wp) {
            case CONTROL_HUE: w->spectrum.hue_degrees=value;break;
            case CONTROL_SATURATION: w->spectrum.saturation_pct=value;break;
            case CONTROL_EXPOSURE: w->spectrum.exposure_tenths=value;break;
            case CONTROL_CONTRAST: w->spectrum.contrast_pct=value;break;
            }
            update_spectrum(w);
            return 0;
        }
        LoopSpec changed=w->spec;
        switch (wp) {
        case CONTROL_ANGLE: changed.angle_deg=value;break;
        case CONTROL_RADIUS: changed.radius100=value;break;
        case CONTROL_START_RE: changed.start_re100=value;break;
        case CONTROL_START_IM: changed.start_im100=value;break;
        default: return 0;
        }
        if (loop_valid(changed) && !loop_same(changed,w->spec)) {
            w->spec=w->saved[w->preset]=changed;
            update_model(w);
            new_orbit(w);
        }
        return 0;
    }
    case WM_COMMAND:
        if (w->probe_locked) return 0;
        if (lp && (HWND)lp==w->mapping_combo && LOWORD(wp)==CONTROL_MAPPING) {
            switch (HIWORD(wp)) {
            case CBN_DROPDOWN:
                w->mapping_open=1;
                w->mapping_before_open=w->spectrum.mapping;
                break;
            case CBN_SELCHANGE: case CBN_SELENDOK: {
                LRESULT choice=SendMessageW(w->mapping_combo,CB_GETCURSEL,0,0);
                if (choice>=0 && choice<PALETTE_COUNT) w->spectrum.mapping=(PaletteMapping)choice;
                break;
            }
            case CBN_SELENDCANCEL:
                if (w->mapping_open) {
                    w->spectrum.mapping=w->mapping_before_open;
                    SendMessageW(w->mapping_combo,CB_SETCURSEL,(WPARAM)w->spectrum.mapping,0);
                }
                break;
            case CBN_CLOSEUP:
                w->mapping_open=0;
                break;
            }
            return 0;
        }
        if (lp && HIWORD(wp)==BN_CLICKED) {handle_button(w,LOWORD(wp));return 0;}
        break;
    case WM_DRAWITEM: return draw_button(w,(DRAWITEMSTRUCT *)lp);
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_panel(w);return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc=(HDC)wp;
        SetBkColor(dc,CARD);
        COLORREF color=(HWND)lp==w->detail_label?MUTED:PRIMARY;
        if ((HWND)lp==w->work_label && w->over_budget) color=GOLD;
        SetTextColor(dc,color);
        SetDCBrushColor(dc,CARD);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    case WM_SETFOCUS:
        if (!w->probe_locked && w->angle_slider) SetFocus(w->angle_slider);
        return 0;
    case WM_CLOSE: close_request(w);return 0;
    case WM_NCDESTROY:
        w->quit=1;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        break;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static LRESULT CALLBACK canvas_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    if (msg==WM_LBUTTONDOWN) {
        KnobWindow *w=(KnobWindow *)GetWindowLongPtrW(GetParent(hwnd),GWLP_USERDATA);
        if (w && !w->probe_locked && w->angle_slider) SetFocus(w->angle_slider);
        return 0;
    }
    if (msg==WM_PAINT) {
        PAINTSTRUCT ps;BeginPaint(hwnd,&ps);EndPaint(hwnd,&ps);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static HFONT font(KnobWindow *w,int size,int weight)
{
    return CreateFontW(-dip(w,size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                       DEFAULT_PITCH|FF_SWISS,L"Segoe UI");
}

static HWND make_button(KnobWindow *w,int left,int top,int width,int height,int id,const wchar_t *name)
{
    HWND child=CreateWindowExW(0,L"BUTTON",name,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
        left,dip(w,top),width,dip(w,height),w->hwnd,(HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
    if (child) SendMessageW(child,WM_SETFONT,(WPARAM)w->text_font,FALSE);
    return child;
}

/* Equal-width button rows absorb any rounding in their last pixel. */
static HWND panel_button(KnobWindow *w,int top,int index,int id,const wchar_t *name)
{
    int x=w->panel_x+dip(w,14),span=w->panel_width-2*dip(w,14)+dip(w,6);
    int left=x+index*span/3,width=(index+1)*span/3-index*span/3-dip(w,6);
    return make_button(w,left,top,width,32,id,name);
}

static HWND panel_mapping(KnobWindow *w)
{
    HWND label=CreateWindowExW(0,L"STATIC",L"Mapping",WS_CHILD|WS_VISIBLE|SS_CENTERIMAGE,
        w->panel_x+dip(w,14),dip(w,293),dip(w,74),dip(w,25),w->hwnd,NULL,
        GetModuleHandleW(NULL),NULL);
    if (!label) return NULL;
    SendMessageW(label,WM_SETFONT,(WPARAM)w->text_font,FALSE);
    HWND combo=CreateWindowExW(0,L"COMBOBOX",NULL,
        WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST|CBS_HASSTRINGS,
        w->panel_x+dip(w,90),dip(w,293),w->panel_width-dip(w,104),dip(w,172),
        w->hwnd,(HMENU)(INT_PTR)CONTROL_MAPPING,GetModuleHandleW(NULL),NULL);
    if (!combo) return NULL;
    SendMessageW(combo,WM_SETFONT,(WPARAM)w->text_font,FALSE);
    for (int i=0;i<PALETTE_COUNT;++i) {
        wchar_t name[32];
        if (!MultiByteToWideChar(CP_UTF8,0,palette_label((PaletteMapping)i),-1,name,32) ||
            SendMessageW(combo,CB_ADDSTRING,0,(LPARAM)name)!=i) return NULL;
    }
    return combo;
}

static HWND panel_fader(KnobWindow *w,const wchar_t *name,int top,int id,int min,int max,int value,int column)
{
    HWND f=fader_create_range(w->hwnd,id,name,min,max,value);
    if (f) {
        int x=w->panel_x+dip(w,8),width=w->panel_width-dip(w,16);
        if (column>=0) {
            int half=width/2;
            if (column==1) {x+=half;width-=half;} else width=half;
        }
        MoveWindow(f,x,dip(w,top),width,dip(w,44),FALSE);
        SendMessageW(f,WM_SETFONT,(WPARAM)w->text_font,FALSE);
        fader_background(f,CARD);
    }
    return f;
}

static HWND panel_text(KnobWindow *w,int top,int height)
{
    HWND text=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_LEFT|SS_NOPREFIX,
        w->panel_x+dip(w,14),dip(w,top),w->panel_width-dip(w,28),dip(w,height),
        w->hwnd,NULL,GetModuleHandleW(NULL),NULL);
    if (text) SendMessageW(text,WM_SETFONT,(WPARAM)w->text_font,FALSE);
    return text;
}

static void changed_text(HWND hwnd,const wchar_t *text)
{
    wchar_t old[192];
    GetWindowTextW(hwnd,old,192);
    if (wcscmp(text,old)) SetWindowTextW(hwnd,text);
}

void knob_scout_progress(KnobWindow *w,unsigned side,unsigned trial,unsigned best,
                         unsigned visited,unsigned domain,int exact)
{
    if (!w || !w->hwnd || w->quit) return;
    w->scout_side=side;
    wchar_t text[128];
    swprintf(text,128,L"%ls search   \u00b7   %u of %u sizes visited\r\nTesting %u \u00d7 %u   \u00b7   Trial %u",
             exact?L"Exact":L"Quick",visited,domain,side,side,trial);
    changed_text(w->status_label,text);
    if (best) swprintf(text,128,L"Best passing grid   %u \u00d7 %u",best,best);
    else wcscpy(text,L"Awaiting a passing grid");
    changed_text(w->detail_label,text);
}

void knob_scout_result(KnobWindow *w,unsigned side,double fps,unsigned measured,
                       unsigned verified,unsigned presented)
{
    if (!w || !w->hwnd || w->quit || !w->probe_locked) return;
    w->last_side=side;
    w->last_cpu_fps=fps;
    w->last_measured=measured;
    w->last_verified=verified;
    w->last_presented=presented;
    update_graph(w);
}

void knob_status(KnobWindow *w,unsigned displayed,unsigned computing,double last_ms,const wchar_t *stage,unsigned shown_phase)
{
    if (!w->hwnd || w->quit) return;
    if (w->shown_revision!=displayed || w->shown_phase!=shown_phase) {
        w->shown_revision=displayed;w->shown_phase=shown_phase;
        update_graph(w);
    }
    if (w->probe_locked) return;
    changed_text(w->status_label,stage?stage:L"");
    wchar_t rev[96];
    if (computing) swprintf(rev,96,L"Building #%u   \u00b7   Requested #%u",computing,w->revision);
    else if (displayed!=w->revision) swprintf(rev,96,L"Requested #%u",w->revision);
    else swprintf(rev,96,L"Revision #%u",displayed);
    (void)last_ms;
    changed_text(w->detail_label,rev);
}

void knob_performance(KnobWindow *w,unsigned side,unsigned m,double cpu_fps,
                      double gpu_fps,double work_ms,int over_budget)
{
    if (!w->hwnd || w->quit) return;
    wchar_t text[150];
    if (side) w->source_side=side;
    else side=w->source_side;
    if (side && isfinite(cpu_fps) && isfinite(gpu_fps) && cpu_fps>=0 && gpu_fps>=0)
        swprintf(text,150,L"CPU %.1f fps   \u00b7   GPU %.1f presents/s",cpu_fps,gpu_fps);
    else wcscpy(text,L"Waiting for cadence measurements");
    changed_text(w->rates_label,text);
    if (side && m)
        swprintf(text,150,L"Joint source %u \u00d7 %u   \u00b7   %u substep%ls/segment",side,side,m,m==1?L"":L"s");
    else if (side) swprintf(text,150,L"Joint source %u \u00d7 %u",side,side);
    else wcscpy(text,L"Preparing the joint source grid");
    changed_text(w->quality_label,text);
    w->over_budget=over_budget;
    if (side && isfinite(work_ms) && work_ms>=0)
        swprintf(text,150,L"Work %.3f ms   \u00b7   %ls",work_ms,over_budget?L"Over budget":L"Within budget");
    else text[0]=L'\0';
    changed_text(w->work_label,text);
}

int knob_open(KnobWindow *w)
{
    if (!w) return 0;
    *w=(KnobWindow){0};
    w->spectrum=spectrum_default();
    reset_loop(w);
    w->probe_locked=1;
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) &&
        GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext())!=DPI_AWARENESS_PER_MONITOR_AWARE) {
        fputs("WINDOW_ERROR=per_monitor_dpi_awareness_required\n",stderr);
        return 0;
    }
    HINSTANCE instance=GetModuleHandleW(NULL);
    WNDCLASSW c={0};
    c.lpfnWndProc=main_proc;c.hInstance=instance;
    c.hCursor=LoadCursorW(NULL,MAKEINTRESOURCEW(32512));c.lpszClassName=main_class;
    if (!RegisterClassW(&c) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return 0;
    c.lpfnWndProc=canvas_proc;c.lpszClassName=canvas_class;c.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);
    if ((!RegisterClassW(&c) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) || !fader_register(instance)) goto fail;
    POINT cursor={0};GetCursorPos(&cursor);
    MONITORINFO info={0};info.cbSize=sizeof(info);
    RECT work,trim={0};
    if (GetMonitorInfoW(MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY),&info)) work=info.rcWork;
    else if (!SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)) goto fail;
    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN;
    if (!AdjustWindowRectEx(&trim,style,FALSE,0)) goto fail;
    int frame_w=trim.right-trim.left,frame_h=trim.bottom-trim.top;
    int available_w=work.right-work.left-frame_w,available_h=work.bottom-work.top-frame_h;
    HDC dc=GetDC(NULL);w->dpi=dc?GetDeviceCaps(dc,LOGPIXELSY):96;
    if (dc) ReleaseDC(NULL,dc);
    if (w->dpi<72) w->dpi=96;
    /* On short displays scale the desk enough that every control stays in view. */
    if (dip(w,DESK_HEIGHT)>available_h) w->dpi=available_h*96/DESK_HEIGHT;
    if (dip(w,584)>available_w) w->dpi=available_w*96/584;
    if (w->dpi<=0) goto fail;
    w->text_font=font(w,14,FW_NORMAL);w->label_font=font(w,16,FW_SEMIBOLD);w->title_font=font(w,24,FW_SEMIBOLD);
    int pad=dip(w,14);
    w->panel_width=dip(w,344);
    int side=available_w-w->panel_width-3*pad;
    if (side>available_h-2*pad) side=available_h-2*pad;
    if (side>1080) side=1080;
    if (side<1) goto fail;
    w->canvas_side=side;w->panel_x=2*pad+side;
    int width=w->panel_x+w->panel_width+pad+frame_w;
    int client_h=side+2*pad>dip(w,DESK_HEIGHT)?side+2*pad:dip(w,DESK_HEIGHT);
    int height=client_h+frame_h;
    w->hwnd=CreateWindowExW(0,main_class,scout_caption,style,
        work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,
        width,height,NULL,NULL,instance,w);
    if (!w->hwnd) goto fail;
    w->canvas=CreateWindowExW(0,canvas_class,L"QFT portrait",WS_CHILD|WS_VISIBLE,
        pad,(client_h-side)/2,side,side,w->hwnd,NULL,instance,NULL);
    if (!w->canvas) goto fail;
    /* Give the longer GR cubic label extra room in the existing full-width row. */
    static const int view_edges[]={0,47,102,178,230,290,344};
    _Static_assert(sizeof(view_edges)/sizeof(view_edges[0])==VIEW_COUNT+1,
                   "view row needs a boundary for each selector");
    for (int i=0;i<VIEW_COUNT;i++) {
        int left=w->panel_x+dip(w,view_edges[i]);
        int right=w->panel_x+dip(w,view_edges[i+1]);
        if (i+1<VIEW_COUNT) right-=dip(w,3);
        if (!make_button(w,left,29,right-left,26,CONTROL_VIEW_QFT+i,view_text[i].button))
            goto fail;
    }
    for (int i=0;i<3;++i) {
        wchar_t caption[12];
        swprintf(caption,12,L"%lc",L'A'+i);
        w->presets[i]=panel_button(w,108,i,CONTROL_PRESET_A+i,caption);
        if (!w->presets[i]) goto fail;
    }
    w->angle_slider=panel_fader(w,L"Starting angle",144,CONTROL_ANGLE,-180,180,w->spec.angle_deg,0);
    w->radius_slider=panel_fader(w,L"Radius",144,CONTROL_RADIUS,0,250,w->spec.radius100,1);
    w->start_re_slider=panel_fader(w,L"Start real",190,CONTROL_START_RE,-100,100,w->spec.start_re100,0);
    w->start_im_slider=panel_fader(w,L"Start imaginary",190,CONTROL_START_IM,-100,100,w->spec.start_im100,1);
    w->mapping_combo=panel_mapping(w);
    w->hue_slider=panel_fader(w,L"Hue",327,CONTROL_HUE,-180,180,w->spectrum.hue_degrees,0);
    w->saturation_slider=panel_fader(w,L"Saturation",327,CONTROL_SATURATION,0,200,w->spectrum.saturation_pct,1);
    w->exposure_slider=panel_fader(w,L"Exposure",371,CONTROL_EXPOSURE,-20,20,w->spectrum.exposure_tenths,0);
    w->contrast_slider=panel_fader(w,L"Contrast",371,CONTROL_CONTRAST,0,200,w->spectrum.contrast_pct,1);
    HWND reset_colors=panel_button(w,258,2,CONTROL_RESET_COLORS,L"Reset colors");
    w->speed_slider=panel_fader(w,L"Loop speed",613,CONTROL_LOOP_SPEED,0,FASTEST_SPEED_STOP,NORMAL_SPEED_STOP,-1);
    w->play_button=panel_button(w,663,0,CONTROL_PLAY,L"Pause");
    w->step_button=panel_button(w,663,1,CONTROL_STEP,L"Step");
    HWND restart=panel_button(w,663,2,CONTROL_RESTART,L"Restart");
    w->rates_label=panel_text(w,701,22);
    w->quality_label=panel_text(w,725,22);
    w->work_label=panel_text(w,749,22);
    w->status_label=panel_text(w,812,40);w->detail_label=panel_text(w,854,22);
    if (!w->angle_slider||!w->radius_slider||!w->start_re_slider||!w->start_im_slider||
        !w->mapping_combo||!w->hue_slider||!w->saturation_slider||!w->exposure_slider||!w->contrast_slider||!reset_colors||
        !w->rates_label||!w->quality_label||!w->work_label||
        !w->speed_slider||!w->play_button||!w->step_button||!restart||
        !w->status_label||!w->detail_label) goto fail;
    enable_controls(w);
    update_model(w);
    update_spectrum(w);
    fader_mark_stops(w->speed_slider,NORMAL_SPEED_STOP);
    set_speed_stop(w,NORMAL_SPEED_STOP);
    knob_performance(w,0,0,-1,-1,-1,0);
    changed_text(w->status_label,L"Preparing the first run");
    ShowWindow(w->hwnd,SW_SHOWNORMAL);UpdateWindow(w->hwnd);
    return 1;
fail:
    knob_close(w);
    return 0;
}

void knob_begin_run(KnobWindow *w,unsigned side,unsigned speed_units,int benchmark)
{
    if (!w || !w->hwnd || w->quit) return;
    int mode_changed=w->probe_locked!=!!benchmark;
    int previous_preset=w->preset;
    w->probe_locked=!!benchmark;
    if (benchmark) w->view=VIEW_QFT;
    update_view(w);
    w->source_side=side;
    int retain=w->keep_ramp_controls && !benchmark;
    if (retain) new_orbit(w);
    else {
        reset_loop(w);
        update_model(w);
        apply_speed(w,speed_units);
    }
    changed_text(w->play_button,w->playing?L"Pause":L"Play");
    enable_controls(w);
    if (!retain && previous_preset) {
        InvalidateRect(w->presets[previous_preset],NULL,FALSE);
        InvalidateRect(w->presets[0],NULL,FALSE);
    }
    if (mode_changed) {
        changed_text(w->hwnd,benchmark?scout_caption:viewer_caption);
        RECT panel={w->panel_x,0,w->panel_x+w->panel_width,dip(w,DESK_HEIGHT)};
        InvalidateRect(w->hwnd,&panel,FALSE);
    }
    if (benchmark && w->scout_side!=side) {
        wchar_t text[64];
        swprintf(text,64,L"Testing %u \u00d7 %u",side,side);
        changed_text(w->status_label,text);
        changed_text(w->detail_label,L"Fixed benchmark settings");
    }
    if (!benchmark) {
        w->scout_side=0;
        w->last_side=0;
    }
    knob_status(w,0,0,-1,L"Seeding initial orbits",0);
    update_graph(w);
    knob_performance(w,side,0,-1,-1,-1,0);
}

void knob_pump(KnobWindow *w)
{
    MSG msg;
    for (unsigned i=0;i<96 && PeekMessageW(&msg,NULL,0,0,PM_REMOVE);++i) {
        /* An open dropdown owns Enter and Esc. Deliver them to its native
           handler before the window-level quit shortcut. */
        if (msg.message==WM_KEYDOWN && (msg.wParam==VK_RETURN || msg.wParam==VK_ESCAPE) &&
            w->mapping_combo && SendMessageW(w->mapping_combo,CB_GETDROPPEDSTATE,0,0)) {
            SendMessageW(w->mapping_combo,msg.message,msg.wParam,msg.lParam);
            continue;
        }
        if (msg.message==WM_QUIT || (msg.message==WM_KEYDOWN && msg.wParam==VK_ESCAPE)) {
            close_request(w);return;
        }
        if (fader_route_wheel(w->hwnd,&msg)) continue;
        if (msg.message==WM_KEYDOWN && msg.wParam==VK_TAB) {
            HWND focus=GetFocus();
            HWND next=GetNextDlgTabItem(w->hwnd,IsChild(w->hwnd,focus)?focus:NULL,GetKeyState(VK_SHIFT)<0);
            if (next) SetFocus(next);
            continue;
        }
        if (msg.message==WM_KEYDOWN && msg.wParam==VK_RETURN) {
            HWND focus=GetFocus();
            int id=GetDlgCtrlID(focus);
            if (id==CONTROL_MAPPING) {
                SendMessageW(focus,CB_SHOWDROPDOWN,TRUE,0);
                continue;
            }
            if ((id>=CONTROL_VIEW_QFT && id<=CONTROL_VIEW_BERRY) ||
                id==CONTROL_PLAY || id==CONTROL_STEP || id==CONTROL_RESTART || id==CONTROL_RESET_COLORS ||
                (id>=CONTROL_PRESET_A && id<=CONTROL_PRESET_C)) {
                SendMessageW(focus,BM_CLICK,0,0);
                continue;
            }
        }
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
}

void knob_close(KnobWindow *w)
{
    if (w->hwnd && IsWindow(w->hwnd)) DestroyWindow(w->hwnd);
    w->hwnd=NULL;w->canvas=NULL;
    if (w->text_font) DeleteObject(w->text_font);
    if (w->label_font) DeleteObject(w->label_font);
    if (w->title_font) DeleteObject(w->title_font);
    w->text_font=w->label_font=w->title_font=NULL;
    UnregisterClassW(main_class,GetModuleHandleW(NULL));
    UnregisterClassW(canvas_class,GetModuleHandleW(NULL));
}
