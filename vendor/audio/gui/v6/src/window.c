#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <wchar.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "engine_ui.h"
#include "fader.h"
#include "catalog.h"
#include "output.h"
#include "sound.h"

enum { FIRST_FADER = 100, RUN_BUTTON = 110, FIRST_AXIS = 120,
       OPERATORS_TAB = 140, SOUND_TAB, PLAY_BUTTON, GROUP_FIRST = 150, SOUND_FIRST = 220,
       FIRST_LAYER = 300, FIRST_TOGGLE = 330, FIRST_EARLIER = 340, FIRST_LATER = 350, FIRST_LANE = 360,
       LANES = 3, AXES = 3, REFRESH = 1, AUTOSTART = WM_APP + 63 };
enum { SMALL, BODY, LABEL, NAME, NUMBER, TITLE, FONT_COUNT };
#define SURFACE RGB(18,20,27)
#define CARD RGB(27,30,39)
#define LINE RGB(52,57,70)
#define MUTED RGB(162,169,188)
#define SUBTLE RGB(180,185,202)
#define PRIMARY RGB(235,236,244)
#define VIOLET RGB(188,157,244)
#define ACCENT RGB(171,133,242)
#define GOLD RGB(255,221,138)
#define GREEN RGB(144,216,178)

typedef struct {
    int left, right, head, nav, cards, meter, foot, width;
} Layout;
typedef struct {
    unsigned first, count;
    HWND button;
} SoundGroup;
static struct {
    HWND fader[LANES], axis[LANES][AXES], action, play, tabs[2], controls[SOUND_CONTROL_COUNT];
    HWND lane_tabs[LANES], layers[LANES][CHAIN_MAX], toggle[LANES], earlier[LANES], later[LANES];
    unsigned edit_layer[LANES];
    HFONT font[FONT_COUNT];
    EngineView view;
    OutputView output;
    SoundSettings sound;
    SoundGroup groups[SOUND_CONTROL_COUNT];
    unsigned group, group_count, page, lane;
    unsigned dpi, monitor_dpi;
    int closing, refit_on_restore;
} ui;

static int px(int n) { return MulDiv(n,(int)ui.dpi,96); }
static int dip(int n) { return MulDiv(n,96,(int)ui.dpi); }
static RECT box(int x,int y,int w,int h)
{
    RECT r={px(x),px(y),px(x+w),px(y+h)};
    return r;
}
static void fill(HDC dc, RECT r, COLORREF c)
{
    SetDCBrushColor(dc,c);
    FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
}
static void panel(HDC dc,RECT r,COLORREF color,COLORREF edge,int radius)
{
    HGDIOBJ b=SelectObject(dc,GetStockObject(DC_BRUSH));
    HGDIOBJ p=SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,color); SetDCPenColor(dc,edge);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,px(radius),px(radius));
    SelectObject(dc,p); SelectObject(dc,b);
}
static void txt(HDC dc,int id,COLORREF color,RECT r,const wchar_t *s,UINT align)
{
    HFONT prev=(HFONT)SelectObject(dc,ui.font[id]);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color);
    DrawTextW(dc,s,-1,&r,DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|align);
    SelectObject(dc,prev);
}
static void fonts(void)
{
    static const int sizes[]={12,14,13,20,25,30};
    static const int weights[]={FW_NORMAL,FW_NORMAL,FW_SEMIBOLD,FW_SEMIBOLD,FW_SEMIBOLD,FW_SEMIBOLD};
    for(int i=0;i<FONT_COUNT;i++){
        if(ui.font[i]) DeleteObject(ui.font[i]);
        ui.font[i]=CreateFontW(-px(sizes[i]),0,0,0,weights[i],FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
            DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
    }
}
enum { IDEAL_WIDTH=860, IDEAL_HEIGHT=480, MIN_LAYOUT_WIDTH=640, MIN_LAYOUT_HEIGHT=420 };
#define WINDOW_STYLE (WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN)

static unsigned content_dpi(HWND w)
{
    RECT r;
    GetClientRect(w,&r);
    unsigned dpi=ui.monitor_dpi;
    unsigned from_width=(unsigned)((int64_t)r.right*96/MIN_LAYOUT_WIDTH);
    unsigned from_height=(unsigned)((int64_t)r.bottom*96/MIN_LAYOUT_HEIGHT);
    if(from_width<dpi) dpi=from_width;
    if(from_height<dpi) dpi=from_height;
    return dpi?dpi:1;
}
static Layout layout(HWND w)
{
    RECT r; GetClientRect(w,&r);
    int width=dip(r.right), height=dip(r.bottom);
    Layout l={0};
    l.left=width<740?14:22;
    l.right=width-l.left; l.width=l.right-l.left;
    l.head=10; l.nav=53;
    l.cards=96+(height-MIN_LAYOUT_HEIGHT)/5;
    l.meter=height-99; l.foot=height-40;
    return l;
}
static void place(HWND h,RECT r)
{
    MoveWindow(h,r.left,r.top,r.right-r.left,r.bottom-r.top,TRUE);
}
static int split(Layout l)
{
    return l.left+(l.width<670?l.width/2:(l.width*48)/100);
}
static void utf8(const char *src,wchar_t *dest,int cap)
{
    if(!MultiByteToWideChar(CP_UTF8,0,src,-1,dest,cap)) dest[0]=0;
}
static void format_control(unsigned id)
{
    char value[80]; wchar_t converted[80],name[96],accessible[200];
    sound_format_value(id,ui.sound.value[id],value,sizeof value);
    utf8(value,converted,80);
    fader_readout(ui.controls[id],converted);
    utf8(sound_controls[id].name,name,96);
    swprintf(accessible,200,L"%ls, %ls",name,converted); SetWindowTextW(ui.controls[id],accessible);
}
static int group_y(Layout l) {return l.cards+61;}
static int controls_y(Layout l) {return l.cards+123;}

static void size_fader(HWND control)
{
    fader_set_scale(control,ui.dpi);
    SendMessageW(control,WM_SETFONT,(WPARAM)ui.font[BODY],TRUE);
}
static void update_content_scale(HWND w)
{
    unsigned dpi=content_dpi(w);
    if(dpi==ui.dpi && ui.font[BODY]) return;
    ui.dpi=dpi;
    fonts();
    for(unsigned i=0;i<LANES;i++){
        if(ui.fader[i]) size_fader(ui.fader[i]);
        for(unsigned a=0;a<AXES;a++) if(ui.axis[i][a]) size_fader(ui.axis[i][a]);
    }
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;i++) if(ui.controls[i]) size_fader(ui.controls[i]);
}
static void reflow(HWND w)
{
    update_content_scale(w);
    Layout l=layout(w);
    place(ui.action,box(l.right-105,l.head,105,36));
    place(ui.play,box(l.right-235,l.head,122,36));
    place(ui.tabs[0],box(l.left,l.nav,101,30));
    place(ui.tabs[1],box(l.left+107,l.nav,88,30));
    if(ui.page){
        int x=split(l);
        place(ui.controls[0],box(x,l.cards+4,l.right-x-12,44));
        for(unsigned g=0;g<ui.group_count;g++){
            int col=(int)(g%4),left=l.left+col*l.width/4,right=l.left+(col+1)*l.width/4;
            place(ui.groups[g].button,box(left,group_y(l)+(int)(g/4)*30,right-left-4,26));
        }
        SoundGroup group=ui.groups[ui.group];
        for(unsigned i=0;i<group.count;i++){
            int col=(int)(i%2),left=l.left+10+col*(l.width-20)/2;
            int right=l.left+10+(col+1)*(l.width-20)/2;
            place(ui.controls[group.first+i],box(left,controls_y(l)+1+(int)(i/2)*45,right-left,43));
        }
    } else {
        unsigned i=ui.lane;
        int x=split(l),y=l.cards;
        for(unsigned k=0;k<LANES;k++)
            place(ui.lane_tabs[k],box(l.right-228+(int)k*77,l.nav,74,30));
        place(ui.fader[i],box(x,y+6,l.right-x-14,49));
        for(unsigned k=0;k<CHAIN_MAX;k++)
            place(ui.layers[i][k],box(l.left+14+(int)k*78,y+66,73,30));
        int actions=l.right-311;
        place(ui.toggle[i],box(actions,y+66,104,30));
        place(ui.earlier[i],box(actions+109,y+66,91,30));
        place(ui.later[i],box(actions+205,y+66,91,30));
        for(unsigned a=0;a<AXES;a++){
            int inner=l.width-28,left=l.left+14+inner*(int)a/AXES;
            int right=l.left+14+inner*(int)(a+1)/AXES;
            place(ui.axis[i][a],box(left,y+151,right-left,47));
        }
    }
    InvalidateRect(w,NULL,FALSE);
}
static void show_page(HWND w,unsigned page,unsigned group)
{
    HWND old_focus=GetFocus();
    ui.page=page; ui.group=group;
    SoundGroup g=ui.groups[group];
    for(unsigned i=0;i<LANES;i++){
        int show=!page && i==ui.lane?SW_SHOWNA:SW_HIDE;
        ShowWindow(ui.lane_tabs[i],page?SW_HIDE:SW_SHOWNA);
        InvalidateRect(ui.lane_tabs[i],NULL,FALSE);
        ShowWindow(ui.fader[i],show);
        for(unsigned k=0;k<CHAIN_MAX;k++) ShowWindow(ui.layers[i][k],show);
        ShowWindow(ui.toggle[i],show);
        ShowWindow(ui.earlier[i],show);
        ShowWindow(ui.later[i],show);
        for(int a=0;a<AXES;a++) ShowWindow(ui.axis[i][a],show);
    }
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;i++){
        int visible=page && (i==0 || (i>=g.first && i<g.first+g.count));
        ShowWindow(ui.controls[i],visible?SW_SHOWNA:SW_HIDE);
    }
    for(unsigned i=0;i<ui.group_count;i++){
        ShowWindow(ui.groups[i].button,page?SW_SHOWNA:SW_HIDE);
        InvalidateRect(ui.groups[i].button,NULL,FALSE);
    }
    for(unsigned i=0;i<2;i++) InvalidateRect(ui.tabs[i],NULL,FALSE);
    reflow(w);
    if(old_focus && IsChild(w,old_focus) && !(GetWindowLongPtrW(old_focus,GWL_STYLE)&WS_VISIBLE))
        SetFocus(ui.tabs[page]);
}
static void grouped(uint64_t v,wchar_t out[32])
{
    wchar_t raw[32]; int n=swprintf(raw,32,L"%llu",(unsigned long long)v),k=0;
    for(int i=0;i<n;i++){
        if(i && (n-i)%3==0) out[k++]=0x2009;
        out[k++]=raw[i];
    }
    out[k]=0;
}
static const wchar_t *phase_label(EnginePhase p)
{
    switch(p){
    case ENGINE_IDLE: return L"Ready";
    case ENGINE_SCAN: return L"Self-test";
    case ENGINE_LIVE: return L"Running";
    case ENGINE_DRAINING: return L"Finishing";
    case ENGINE_DONE: return L"Stopped";
    case ENGINE_ERROR: return L"Run error";
    }
    return L"";
}
static int running(EnginePhase p)
{
    return p==ENGINE_SCAN || p==ENGINE_LIVE || p==ENGINE_DRAINING;
}
static void op_name(unsigned id,wchar_t out[40])
{
    if(id>=BANK_COUNT) { wcscpy(out,L"Unknown operator"); return; }
    MultiByteToWideChar(CP_UTF8,0,bank_ops[id].name,-1,out,40);
}
static ChainLayer edit_choice(unsigned lane)
{
    return ui.view.slots[lane][ui.edit_layer[lane]];
}
static int layer_on(unsigned lane,unsigned slot)
{
    return (ui.view.enabled_mask[lane] & (1u<<slot))!=0;
}
static void name_fader(unsigned lane,unsigned id)
{
    wchar_t name[40], label[100];
    op_name(id,name);
    swprintf(label,100,L"Lane %lc, layer %u, operator %u of 10, %ls",
             (wchar_t)(L'A'+lane),ui.edit_layer[lane]+1,id+1,name);
    SetWindowTextW(ui.fader[lane],label);
}
static unsigned axis_value(BankPreset p,unsigned axis)
{
    if(axis==0) return p.x_shift;
    if(axis==1) return p.y_shift;
    return p.gain;
}
static void show_preset(unsigned lane,unsigned axis)
{
    static const wchar_t *const names[]={L"X shift",L"Y shift",L"Coefficient gain"};
    ChainLayer choice=edit_choice(lane);
    unsigned value=axis_value(choice.preset,axis);
    fader_set(ui.axis[lane][axis],value);
    wchar_t label[120],op[40]; op_name(choice.id,op);
    swprintf(label,120,L"Lane %lc, layer %u, %ls, %ls, %u %ls",(wchar_t)(L'A'+lane),
             ui.edit_layer[lane]+1,op,names[axis],value,
             axis==2?L"times":L"pixels");
    SetWindowTextW(ui.axis[lane][axis],label);
}
static void sync_editor(unsigned lane)
{
    const unsigned slot=ui.edit_layer[lane];
    const wchar_t letter=(wchar_t)(L'A'+lane);
    unsigned id=edit_choice(lane).id;
    fader_set(ui.fader[lane],id);
    name_fader(lane,id);
    int enabled=!ui.closing && ui.view.phase!=ENGINE_DRAINING;
    EnableWindow(ui.fader[lane],enabled);
    for(unsigned axis=0;axis<AXES;axis++){
        show_preset(lane,axis);
        EnableWindow(ui.axis[lane][axis],enabled);
    }
    wchar_t label[88];
    for(unsigned k=0;k<CHAIN_MAX;k++){
        swprintf(label,88,L"Lane %lc, edit layer %u, %ls%ls",letter,k+1,
                 layer_on(lane,k)?L"enabled":L"bypassed",k==slot?L", selected":L"");
        SetWindowTextW(ui.layers[lane][k],label);
        EnableWindow(ui.layers[lane][k],!ui.closing);
        InvalidateRect(ui.layers[lane][k],NULL,FALSE);
    }
    swprintf(label,88,L"Lane %lc, %ls layer %u",letter,layer_on(lane,slot)?L"bypass":L"enable",slot+1);
    SetWindowTextW(ui.toggle[lane],label);
    swprintf(label,88,L"Lane %lc, move layer %u earlier",letter,slot+1);
    SetWindowTextW(ui.earlier[lane],label);
    swprintf(label,88,L"Lane %lc, move layer %u later",letter,slot+1);
    SetWindowTextW(ui.later[lane],label);
    EnableWindow(ui.toggle[lane],enabled);
    EnableWindow(ui.earlier[lane],enabled && slot>0);
    EnableWindow(ui.later[lane],enabled && slot+1<CHAIN_MAX);
    InvalidateRect(ui.toggle[lane],NULL,FALSE);
}
static void chain_text(unsigned lane,wchar_t *out,size_t capacity)
{
    if(!ui.view.enabled_mask[lane]){
        swprintf(out,capacity,L"All layers bypassed  ·  Input passes through");
        return;
    }
    size_t used=0;
    for(unsigned k=0;k<CHAIN_MAX;k++){
        if(!layer_on(lane,k)) continue;
        wchar_t name[40]; op_name(ui.view.slots[lane][k].id,name);
        int n=swprintf(out+used,capacity-used,L"%ls%u %ls",used?L"  →  ":L"Route   ",k+1,name);
        if(n<0 || (size_t)n>=capacity-used) {out[capacity-1]=0; return;}
        used+=(size_t)n;
    }
}
static void paint_lane(HDC dc,Layout l,unsigned lane)
{
    const EngineView *v=&ui.view;
    int y=l.cards;
    const OperatorChain *requested=&v->requested_chain[lane];
    int confirmed=v->last_applied[lane]!=0 && chain_equal(requested,&v->active_chain[lane]);
    int pending=v->checked && !confirmed && running(v->phase);
    wchar_t letter[2]={(wchar_t)(L'A'+lane),0}, name[40], title[80], status[130];
    op_name(edit_choice(lane).id,name);
    panel(dc,box(l.left,y,l.width,212),CARD,LINE,13);
    panel(dc,box(l.left+16,y+10,38,38),RGB(43,39,57),RGB(68,58,85),11);
    txt(dc,NAME,VIOLET,box(l.left+16,y+10,38,38),letter,DT_CENTER);
    fill(dc,box(l.left+18,y+55,l.width-36,1),LINE);
    int x=l.left+66, available=split(l)-x-8;
    swprintf(title,80,L"Layer %u  ·  %ls",ui.edit_layer[lane]+1,name);
    txt(dc,NAME,PRIMARY,box(x,y+4,available,29),title,DT_LEFT);
    if(pending) {
        swprintf(status,130,L"Applying edit  ·  Last checked route from frame %llu",
                 (unsigned long long)v->last_applied[lane]);
    } else if(v->placement_known && confirmed) {
        swprintf(status,130,L"CPU %u → %u  ·  From frame %llu",v->cpu[lane+1],v->cpu[lane+4],
                 (unsigned long long)v->last_applied[lane]);
    } else if(v->phase==ENGINE_SCAN) wcscpy(status,L"Queued for live run");
    else if(v->phase==ENGINE_LIVE || v->phase==ENGINE_DRAINING) wcscpy(status,L"Awaiting first checked frame");
    else wcscpy(status,L"Selected for next run");
    txt(dc,SMALL,pending?GOLD:MUTED,box(x,y+31,available,21),status,DT_LEFT);
    wchar_t path[160]={0}; chain_text(lane,path,sizeof(path)/sizeof(*path));
    txt(dc,BODY,SUBTLE,box(l.left+18,y+105,l.width-36,29),path,DT_LEFT);
}
static int output_active(OutputState state)
{
    return state==OUTPUT_STARTING || state==OUTPUT_PLAYING;
}
static const wchar_t *output_label(OutputState state)
{
    switch(state){
    case OUTPUT_STARTING:return L"Opening output";
    case OUTPUT_PLAYING:return L"Playing";
    case OUTPUT_STOPPING:return L"Stopping";
    case OUTPUT_ERROR:return L"Output error";
    default:return L"Sound off";
    }
}
static void sound_panel(HDC dc,Layout l)
{
    int y=l.cards,x=l.left;
    panel(dc,box(x,y,l.width,53),CARD,LINE,13);
    txt(dc,NAME,PRIMARY,box(x+15,y+2,split(l)-x-25,28),L"Default Windows output",DT_LEFT);
    txt(dc,SMALL,MUTED,box(x+15,y+29,split(l)-x-25,19),L"48 kHz  ·  Stereo PCM16",DT_LEFT);
    panel(dc,box(x,controls_y(l),l.width,91),CARD,LINE,13);
    fill(dc,box(x+14,controls_y(l)+45,l.width-28,1),LINE);
    fill(dc,box(x+l.width/2,controls_y(l)+6,1,79),LINE);
}
static void paint_window(HWND w,HDC dc)
{
    RECT r; GetClientRect(w,&r); fill(dc,r,SURFACE);
    Layout l=layout(w);
    const EngineView *v=&ui.view;
    int x=l.left, width=l.width, y=l.head;
    txt(dc,TITLE,PRIMARY,box(x,y,width-247,36),L"Operator bank",DT_LEFT);
    if(ui.page) sound_panel(dc,l);
    else paint_lane(dc,l,ui.lane);
    panel(dc,box(x,l.meter,width,51),CARD,LINE,11);
    const wchar_t *labels[]={L"Checked frames",L"Exact recoveries",L"Late frames"};
    uint64_t values[]={v->checked,v->unity,v->late};
    if(ui.page){
        labels[0]=L"Source frames rendered";labels[1]=L"Missing source frames";labels[2]=L"Source queue drops";
        values[0]=ui.output.frames;values[1]=ui.output.underruns;values[2]=ui.output.overruns;
    }
    for(int i=0;i<3;i++){
        int a=x+(width*i)/3,b=x+(width*(i+1))/3;
        if(i) fill(dc,box(a,l.meter+8,1,35),LINE);
        txt(dc,SMALL,MUTED,box(a+17,l.meter+3,b-a-30,17),labels[i],DT_LEFT);
        wchar_t num[32]; grouped(values[i],num);
        COLORREF c=PRIMARY;
        if(ui.page) {if(i && values[i]) c=GOLD;}
        else {
            if(i==1 && v->checked) c=(v->checked==v->unity)?GREEN:GOLD;
            if(i==2 && v->late) c=GOLD;
        }
        txt(dc,NUMBER,c,box(a+16,l.meter+19,b-a-24,30),num,DT_LEFT);
    }
    int fy=l.foot;
    const wchar_t* status=ui.page?output_label(ui.output.state):phase_label(v->phase);
    COLORREF state_color=(v->phase==ENGINE_ERROR||v->phase==ENGINE_DRAINING)?GOLD:
                         (v->phase==ENGINE_LIVE?GREEN:VIOLET);
    if(ui.page) state_color=ui.output.state==OUTPUT_ERROR?GOLD:(ui.output.state==OUTPUT_PLAYING?GREEN:VIOLET);
    panel(dc,box(x,fy+5,8,8),state_color,state_color,8);
    txt(dc,LABEL,state_color,box(x+15,fy-2,101,23),status,DT_LEFT);
    wchar_t msg[200];
    const char *detail=ui.page?ui.output.message:v->message;
    if(ui.page && ui.output.state==OUTPUT_OFF && v->phase!=ENGINE_LIVE) detail=v->message;
    utf8(detail,msg,200);
    RECT mr=box(x+174,fy-1,width-174,38);
    HFONT old=(HFONT)SelectObject(dc,ui.font[SMALL]);
    SetTextColor(dc,SUBTLE); SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,msg,-1,&mr,DT_LEFT|DT_WORDBREAK|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,old);
    if(v->placement_known){
        wchar_t seed[40];
        swprintf(seed,40,L"Seed  %016llX",(unsigned long long)v->seed);
        txt(dc,SMALL,MUTED,box(x,fy+18,172,19),seed,DT_LEFT);
    }
}
static void render(HWND w)
{
    PAINTSTRUCT ps; HDC out=BeginPaint(w,&ps); RECT r; GetClientRect(w,&r);
    HDC buf=CreateCompatibleDC(out);
    HBITMAP bmp=buf?CreateCompatibleBitmap(out,r.right,r.bottom):NULL;
    if(bmp){
        HGDIOBJ old=SelectObject(buf,bmp); paint_window(w,buf);
        BitBlt(out,ps.rcPaint.left,ps.rcPaint.top,ps.rcPaint.right-ps.rcPaint.left,
               ps.rcPaint.bottom-ps.rcPaint.top,buf,ps.rcPaint.left,ps.rcPaint.top,SRCCOPY);
        SelectObject(buf,old); DeleteObject(bmp);
    } else paint_window(w,out);
    if(buf) DeleteDC(buf);
    EndPaint(w,&ps);
}
static int layer_control(unsigned id)
{
    return (id>=FIRST_LAYER && id<FIRST_LAYER+LANES*CHAIN_MAX) ||
           (id>=FIRST_TOGGLE && id<FIRST_TOGGLE+LANES) ||
           (id>=FIRST_EARLIER && id<FIRST_EARLIER+LANES) ||
           (id>=FIRST_LATER && id<FIRST_LATER+LANES);
}
static void paint_button(const DRAWITEMSTRUCT *di)
{
    HDC dc=di->hDC; RECT r=di->rcItem;
    int off=(di->itemState&ODS_DISABLED)!=0, down=(di->itemState&ODS_SELECTED)!=0;
    unsigned id=(unsigned)di->CtlID;
    int layer_button=(id>=FIRST_LAYER && id<FIRST_LAYER+LANES*CHAIN_MAX);
    fill(dc,r,layer_control(id)?CARD:SURFACE);
    int lane_button=id>=FIRST_LANE && id<FIRST_LANE+LANES;
    int selectable=lane_button || (id==OPERATORS_TAB || id==SOUND_TAB || (id>=GROUP_FIRST && id<GROUP_FIRST+ui.group_count));
    int selected=(id==OPERATORS_TAB && !ui.page) || (id==SOUND_TAB && ui.page) || id==GROUP_FIRST+ui.group || id==FIRST_LANE+ui.lane;
    if(layer_button) selected=ui.edit_layer[(id-FIRST_LAYER)/CHAIN_MAX]==(id-FIRST_LAYER)%CHAIN_MAX;
    int accent=(id==PLAY_BUTTON || ((selectable || layer_button) && selected));
    COLORREF bg=off?CARD:(accent?(down?RGB(148,116,211):ACCENT):(down?RGB(61,61,75):CARD));
    panel(dc,r,bg,accent&&!off?bg:LINE,12);
    wchar_t label[32];
    if(layer_button){
        unsigned lane=(id-FIRST_LAYER)/CHAIN_MAX, slot=(id-FIRST_LAYER)%CHAIN_MAX;
        swprintf(label,32,L"%u  ·  %ls",slot+1,layer_on(lane,slot)?L"On":L"Off");
    } else if(id>=FIRST_TOGGLE && id<FIRST_TOGGLE+LANES){
        unsigned lane=id-FIRST_TOGGLE;
        wcscpy(label,layer_on(lane,ui.edit_layer[lane])?L"Bypass layer":L"Enable layer");
    } else if(id>=FIRST_EARLIER && id<FIRST_EARLIER+LANES) wcscpy(label,L"Move earlier");
    else if(id>=FIRST_LATER && id<FIRST_LATER+LANES) wcscpy(label,L"Move later");
    else GetWindowTextW(di->hwndItem,label,32);
    txt(dc,LABEL,off?MUTED:(accent?RGB(26,20,36):PRIMARY),r,label,DT_CENTER);
    if(di->itemState&ODS_FOCUS){InflateRect(&r,-px(5),-px(5)); DrawFocusRect(dc,&r);}
}
static void refresh(HWND w)
{
    EngineView old=ui.view;
    OutputView old_audio=ui.output;
    engine_snapshot(&ui.view);
    output_snapshot(&ui.output);
    if(ui.view.phase!=ENGINE_LIVE && output_active(ui.output.state)){
        output_stop(); output_snapshot(&ui.output);
    }
    int joined=engine_join_finished();
    if(ui.closing && joined){DestroyWindow(w); return;}
    if(!ui.closing && ui.output.state==OUTPUT_ERROR && old_audio.state!=OUTPUT_ERROR && !ui.page)
        show_page(w,1,ui.group);
    if(old.phase!=ui.view.phase || !GetWindowTextLengthW(ui.action)){
        SetWindowTextW(ui.action,running(ui.view.phase)?L"Stop run":L"Start run");
        EnableWindow(ui.action,!ui.closing && ui.view.phase!=ENGINE_DRAINING);
    }
    if(old.phase!=ui.view.phase || old_audio.state!=ui.output.state){
        const wchar_t *sound_name=output_active(ui.output.state)?L"Stop sound":
                                  ui.output.state==OUTPUT_STOPPING?L"Stopping…":L"Play sound";
        SetWindowTextW(ui.play,sound_name);
        EnableWindow(ui.play,!ui.closing && ui.output.state!=OUTPUT_STOPPING && ui.view.phase==ENGINE_LIVE);
    }
    for(unsigned lane=0;lane<LANES;lane++){
        if(old.phase!=ui.view.phase || old.enabled_mask[lane]!=ui.view.enabled_mask[lane] ||
           memcmp(old.slots[lane],ui.view.slots[lane],sizeof(old.slots[lane])))
            sync_editor(lane);
    }
    if(memcmp(&old,&ui.view,sizeof old) || memcmp(&old_audio,&ui.output,sizeof old_audio))
        InvalidateRect(w,NULL,FALSE);
}
static HWND button(HWND parent,HINSTANCE instance,int id,const wchar_t *name)
{
    return CreateWindowExW(0,L"BUTTON",name,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
                           0,0,1,1,parent,(HMENU)(INT_PTR)id,instance,NULL);
}
static int sound_widgets(HWND w,HINSTANCE instance)
{
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;i++){
        const SoundControl *c=&sound_controls[i];
        if(i && (i==1 || strcmp(c->group,sound_controls[i-1].group))){
            SoundGroup *g=&ui.groups[ui.group_count];
            g->first=i; wchar_t name[64]; utf8(c->group,name,64);
            g->button=button(w,instance,GROUP_FIRST+(int)ui.group_count,name);
            if(!g->button) return 0;
            ++ui.group_count;
        }
        if(i) ++ui.groups[ui.group_count-1].count;
    }
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;i++){
        const SoundControl *c=&sound_controls[i];wchar_t name[96];utf8(c->name,name,96);
        ui.controls[i]=fader_create_range(w,SOUND_FIRST+(int)i,name,(int)c->minimum,
                                          (int)c->maximum,(int)ui.sound.value[i]);
        if(!ui.controls[i]) return 0;
        size_fader(ui.controls[i]);
        format_control(i);
    }
    return ui.group_count>0;
}
/* Non-client borders follow the monitor DPI. Cap the client and reposition
   within the destination work area after monitor or work-area changes. */
static RECT fit_window(RECT anchor,int center,unsigned dpi)
{
    MONITORINFO monitor={0}; monitor.cbSize=sizeof monitor;
    HMONITOR screen=MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST);
    if(!GetMonitorInfoW(screen,&monitor))
        SystemParametersInfoW(SPI_GETWORKAREA,0,&monitor.rcWork,0);
    RECT work=monitor.rcWork;
    RECT frame={0,0,MulDiv(IDEAL_WIDTH,(int)dpi,96),MulDiv(IDEAL_HEIGHT,(int)dpi,96)};
    AdjustWindowRectExForDpi(&frame,WINDOW_STYLE,FALSE,0,dpi);
    int ww=frame.right-frame.left, hh=frame.bottom-frame.top;
    if(ww>work.right-work.left) ww=work.right-work.left;
    if(hh>work.bottom-work.top) hh=work.bottom-work.top;
    int x=center?work.left+(work.right-work.left-ww)/2:anchor.left;
    int y=center?work.top+(work.bottom-work.top-hh)/2:anchor.top;
    if(x+ww>work.right) x=work.right-ww;
    if(y+hh>work.bottom) y=work.bottom-hh;
    if(x<work.left) x=work.left;
    if(y<work.top) y=work.top;
    return (RECT){x,y,x+ww,y+hh};
}
static void refit(HWND w,RECT anchor)
{
    RECT r=fit_window(anchor,0,ui.monitor_dpi);
    SetWindowPos(w,NULL,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
    if(ui.controls[SOUND_CONTROL_COUNT-1]) reflow(w);
}
static LRESULT CALLBACK window_proc(HWND w,UINT m,WPARAM a,LPARAM b)
{
    switch(m){
    case WM_CREATE:{
        ui.monitor_dpi=GetDpiForWindow(w); if(!ui.monitor_dpi)ui.monitor_dpi=96;
        update_content_scale(w); output_init(); sound_default(&ui.sound); output_settings(&ui.sound); output_snapshot(&ui.output);
        engine_init_with_output(output_push); engine_snapshot(&ui.view);
        HINSTANCE instance=((CREATESTRUCTW*)b)->hInstance;
        ui.tabs[0]=button(w,instance,OPERATORS_TAB,L"Operators");
        ui.tabs[1]=button(w,instance,SOUND_TAB,L"Sound");
        ui.action=button(w,instance,RUN_BUTTON,L"Start run");
        ui.play=button(w,instance,PLAY_BUTTON,L"Play sound");
        if(!ui.tabs[0] || !ui.tabs[1] || !ui.action || !ui.play) return -1;
        EnableWindow(ui.play,FALSE);
        for(int i=0;i<LANES;i++){
            wchar_t lane_name[]={L'L',L'a',L'n',L'e',L' ',(wchar_t)(L'A'+i),0};
            ui.lane_tabs[i]=button(w,instance,FIRST_LANE+i,lane_name);
            if(!ui.lane_tabs[i]) return -1;
        }
        for(int i=0;i<LANES;i++){
            for(int k=0;k<CHAIN_MAX;k++){
                ui.layers[i][k]=button(w,instance,FIRST_LAYER+i*CHAIN_MAX+k,L"");
                if(!ui.layers[i][k]) return -1;
            }
            ui.toggle[i]=button(w,instance,FIRST_TOGGLE+i,L"");
            ui.earlier[i]=button(w,instance,FIRST_EARLIER+i,L"");
            ui.later[i]=button(w,instance,FIRST_LATER+i,L"");
            if(!ui.toggle[i] || !ui.earlier[i] || !ui.later[i]) return -1;
            ui.fader[i]=fader_create(w,FIRST_FADER+i,(int)edit_choice(i).id);
            if(!ui.fader[i]) return -1;
            size_fader(ui.fader[i]);
            for(unsigned axis=0;axis<AXES;axis++){
                int id=FIRST_AXIS+i*AXES+(int)axis;
                unsigned val=axis_value(edit_choice(i).preset,axis);
                ui.axis[i][axis]=fader_create_axis(w,id,axis,val);
                if(!ui.axis[i][axis]) return -1;
                size_fader(ui.axis[i][axis]);
            }
            sync_editor(i);
        }
        if(!sound_widgets(w,instance) || !SetTimer(w,REFRESH,100,NULL)) return -1;
        show_page(w,0,0); PostMessageW(w,AUTOSTART,0,0); return 0;
    }
    case AUTOSTART: if(!ui.closing){engine_start(); refresh(w);} return 0;
    case WM_COMMAND:
        if(HIWORD(a)==BN_CLICKED && !ui.closing){
            unsigned id=LOWORD(a);
            if(id==OPERATORS_TAB || id==SOUND_TAB) {show_page(w,id==SOUND_TAB,ui.group);return 0;}
            if(id>=GROUP_FIRST && id<GROUP_FIRST+ui.group_count) {show_page(w,1,id-GROUP_FIRST);return 0;}
            if(id>=FIRST_LANE && id<FIRST_LANE+LANES){
                ui.lane=id-FIRST_LANE;
                show_page(w,0,ui.group);return 0;
            }
            if(id>=FIRST_LAYER && id<FIRST_LAYER+LANES*CHAIN_MAX){
                unsigned lane=(id-FIRST_LAYER)/CHAIN_MAX, k=(id-FIRST_LAYER)%CHAIN_MAX;
                ui.edit_layer[lane]=k;
                sync_editor(lane); InvalidateRect(w,NULL,FALSE);
                return 0;
            }
            if(id>=FIRST_TOGGLE && id<FIRST_TOGGLE+LANES){
                unsigned lane=id-FIRST_TOGGLE, slot=ui.edit_layer[lane];
                engine_set_layer_enabled(lane,slot,!layer_on(lane,slot));
                refresh(w);return 0;
            }
            int earlier=id>=FIRST_EARLIER && id<FIRST_EARLIER+LANES;
            if(earlier || (id>=FIRST_LATER && id<FIRST_LATER+LANES)){
                unsigned lane=id-(earlier?FIRST_EARLIER:FIRST_LATER), from=ui.edit_layer[lane];
                if((earlier && from>0) || (!earlier && from+1<CHAIN_MAX)){
                    unsigned to=earlier?from-1:from+1;
                    engine_move_layer(lane,from,to);
                    ui.edit_layer[lane]=to;
                    refresh(w);
                    /* Identical layers may produce an unchanged engine snapshot. */
                    sync_editor(lane); InvalidateRect(w,NULL,FALSE);
                    if(!IsWindowEnabled((HWND)b)) SetFocus(ui.layers[lane][to]);
                }
                return 0;
            }
            if(id==RUN_BUTTON){
                if(running(ui.view.phase)){output_stop();engine_stop();}
                else engine_start();
                refresh(w);return 0;
            }
            if(id==PLAY_BUTTON){
                EngineView v;OutputView o;engine_snapshot(&v);output_snapshot(&o);
                if(output_active(o.state))output_stop();
                else if(v.phase==ENGINE_LIVE && (o.state==OUTPUT_OFF || o.state==OUTPUT_ERROR))
                    output_start();
                refresh(w);return 0;
            }
        }
        break;
    case FADER_CHANGED:
        if(a>=FIRST_FADER && a<FIRST_FADER+3 && (UINT_PTR)b<BANK_COUNT && !ui.closing){
            unsigned lane=(unsigned)(a-FIRST_FADER);
            engine_set_layer(lane,ui.edit_layer[lane],(unsigned)b); refresh(w);
        } else if(a>=FIRST_AXIS && a<FIRST_AXIS+LANES*AXES && (UINT_PTR)b<=8 && !ui.closing){
            unsigned index=(unsigned)a-FIRST_AXIS;
            unsigned lane=index/AXES;
            engine_set_layer_axis(lane,ui.edit_layer[lane],index%AXES,(unsigned)b); refresh(w);
        } else if(a>=SOUND_FIRST && a<SOUND_FIRST+SOUND_CONTROL_COUNT && !ui.closing){
            unsigned id=(unsigned)a-SOUND_FIRST;
            if((UINT_PTR)b>=sound_controls[id].minimum && (UINT_PTR)b<=sound_controls[id].maximum) {
                ui.sound.value[id]=(unsigned)b; output_settings(&ui.sound); format_control(id);
            }
        }
        return 0;
    case WM_DRAWITEM:
        if(a==RUN_BUTTON || a==PLAY_BUTTON || a==OPERATORS_TAB || a==SOUND_TAB ||
           layer_control((unsigned)a) || (a>=FIRST_LANE && a<FIRST_LANE+LANES) ||
           (a>=GROUP_FIRST && a<GROUP_FIRST+ui.group_count)){
            paint_button((const DRAWITEMSTRUCT*)b); return TRUE;
        }
        break;
    case WM_TIMER: if(a==REFRESH){refresh(w);return 0;} break;
    case WM_SIZE:
        if(ui.controls[SOUND_CONTROL_COUNT-1] && a!=SIZE_MINIMIZED){
            if(ui.refit_on_restore){
                RECT r; GetWindowRect(w,&r);
                ui.refit_on_restore=0;
                refit(w,r);
            } else reflow(w);
        }
        return 0;
    case WM_DPICHANGED:
        ui.monitor_dpi=HIWORD(a);
        if(IsIconic(w)) ui.refit_on_restore=1;
        else refit(w,*(RECT*)b);
        return 0;
    case WM_DISPLAYCHANGE: case WM_SETTINGCHANGE: case WM_EXITSIZEMOVE:
        if(ui.controls[SOUND_CONTROL_COUNT-1] && (m!=WM_SETTINGCHANGE || a==SPI_SETWORKAREA)){
            if(IsIconic(w)) ui.refit_on_restore=1;
            else {RECT r;GetWindowRect(w,&r);refit(w,r);}
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: render(w);return 0;
    case WM_CLOSE:
        if(!ui.closing){
            ui.closing=1;
            EnableWindow(ui.action,FALSE);
            EnableWindow(ui.play,FALSE);
            for(unsigned lane=0;lane<LANES;lane++) sync_editor(lane);
            output_stop();
            engine_stop();
        }
        refresh(w);return 0;
    case WM_DESTROY:
        KillTimer(w,REFRESH); engine_shutdown(); output_close();
        for(int i=0;i<FONT_COUNT;i++) if(ui.font[i]) DeleteObject(ui.font[i]);
        PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,m,a,b);
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE prev,LPWSTR cmd,int show)
{
    (void)prev;(void)cmd;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ui.monitor_dpi=GetDpiForSystem(); if(!ui.monitor_dpi)ui.monitor_dpi=96;
    WNDCLASSW c={0};c.style=CS_HREDRAW|CS_VREDRAW;c.lpfnWndProc=window_proc;c.hInstance=inst;
    c.hCursor=LoadCursorW(NULL,IDC_ARROW);c.lpszClassName=L"XY400OperatorBankGUI";
    c.hIcon=LoadIconW(inst,MAKEINTRESOURCEW(1));
    if(!fader_register(inst)||!RegisterClassW(&c))return 1;
    RECT wr=fit_window((RECT){0,0,1,1},1,ui.monitor_dpi);
    HWND w=CreateWindowExW(0,c.lpszClassName,L"Operator bank v6  ·  XY400",WINDOW_STYLE,
        wr.left,wr.top,wr.right-wr.left,wr.bottom-wr.top,NULL,NULL,inst,NULL);
    if(!w){MessageBoxW(NULL,L"The operator window could not be created.",L"XY400",MB_OK|MB_ICONERROR);return 1;}
    ShowWindow(w,show==SW_SHOWMAXIMIZED?SW_SHOWNORMAL:show);UpdateWindow(w);SetFocus(ui.fader[0]);
    MSG msg;
    BOOL result;
    while((result=GetMessageW(&msg,NULL,0,0))>0){
        if(fader_route_wheel(w,&msg))continue;
        if(msg.message==WM_KEYDOWN && msg.wParam==VK_RETURN && GetParent(msg.hwnd)==w &&
           (layer_control((unsigned)GetDlgCtrlID(msg.hwnd)) ||
            (GetDlgCtrlID(msg.hwnd)>=FIRST_LANE && GetDlgCtrlID(msg.hwnd)<FIRST_LANE+LANES)) &&
           IsWindowEnabled(msg.hwnd)){
            if(!(msg.lParam & (1L<<30))) SendMessageW(msg.hwnd,BM_CLICK,0,0);
            continue;
        }
        if(!IsDialogMessageW(w,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    return result<0?1:(int)msg.wParam;
}
