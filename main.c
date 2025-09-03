// Copyright © 2025 Daniel Byon
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the “Software”), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "font5x7.h"

typedef volatile uint16_t vu16;
typedef volatile uint32_t vu32;
typedef uint16_t u16;
typedef uint8_t  u8;

// Direction press counters (global)
static unsigned upCnt=0, downCnt=0, leftCnt=0, rightCnt=0;

#define REG_DISPCNT (*(vu16*)0x4000000)
#define MODE_3 0x0003
#define BG2_ENABLE 0x0400
#define VIDEO ((vu16*)0x06000000)

#define REG_KEYINPUT (*(vu16*)0x04000130)
#define KEY_A      (1<<0)
#define KEY_B      (1<<1)
#define KEY_SELECT (1<<2)
#define KEY_START  (1<<3)
#define KEY_RIGHT  (1<<4)
#define KEY_LEFT   (1<<5)
#define KEY_UP     (1<<6)
#define KEY_DOWN   (1<<7)
#define KEY_R      (1<<8)
#define KEY_L      (1<<9)

#define REG_DMA3SAD  (*(vu32*)0x040000D4)
#define REG_DMA3DAD  (*(vu32*)0x040000D8)
#define REG_DMA3CNT  (*(vu32*)0x040000DC)
#define DMA_ENABLE   (1u<<31)
#define DMA16        (0u)

#define RGB15(r,g,b) ((r) | ((g)<<5) | ((b)<<10))
#define C_BLACK  RGB15(0,0,0)
#define C_WHITE  RGB15(31,31,31)
#define C_RED    RGB15(31,0,0)
#define C_GRN    RGB15(0,31,0)
#define C_YEL    RGB15(31,31,0)
#define C_CYN    RGB15(0,31,31)
#define C_MAG    RGB15(31,0,31)
#define C_GRAY   RGB15(12,12,12)

static inline void dma_copy16(const void* src, void* dst, unsigned count_halfwords){
    REG_DMA3SAD = (vu32)src;
    REG_DMA3DAD = (vu32)dst;
    REG_DMA3CNT = (vu32)count_halfwords | DMA_ENABLE | DMA16;
}

static inline void wait_vb(){
    volatile vu16* VCOUNT=(vu16*)0x04000006;
    while(*VCOUNT>=160);
    while(*VCOUNT<160);
}

// ---------- Back buffer in EWRAM ----------
__attribute__((section(".ewram"),aligned(4))) static u16 backbuf[240*160];
#define FB backbuf

// ---------- Pixel & drawing helpers ----------
static inline void pset(int x,int y,u16 c){ if((unsigned)x<240 && (unsigned)y<160) FB[y*240 + x] = c; }

static void fill(int x,int y,int w,int h,u16 c){
    if (w<=0 || h<=0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > 240) { w = 240 - x; }
    if (y + h > 160) { h = 160 - y; }
    for (int j=0; j<h; ++j){
        u16* row = FB + (y+j)*240 + x;
        for (int i=0; i<w; ++i) row[i] = c;
    }
}
static void rect(int x,int y,int w,int h,u16 c){
    for(int i=0;i<w;i++){
        if((unsigned)(x+i)<240 && (unsigned)y<160) pset(x+i,y,c);
        if((unsigned)(x+i)<240 && (unsigned)(y+h-1)<160) pset(x+i,y+h-1,c);
    }
    for(int j=0;j<h;j++){
        if((unsigned)x<240 && (unsigned)(y+j)<160) pset(x,y+j,c);
        if((unsigned)(x+w-1)<240 && (unsigned)(y+j)<160) pset(x+w-1,y+j,c);
    }
}

// ---------- 5x7 text ----------
static void drawChar5x7(int x,int y,char ch,u16 fg){
    const uint8_t* g = font5x7_get(ch);
    for(int r=0;r<7;r++){ uint8_t b=g?g[r]:0; for(int c=0;c<5;c++){ if((b>>(4-c))&1) pset(x+c,y+r,fg); } }
}
static void text(int x,int y,const char* s,u16 fg){
    int cx=x; while(*s){ if(*s=='\n'){ y+=8; cx=x; s++; continue; } drawChar5x7(cx,y,*s,fg); cx+=6; s++; }
}
static int text_width6(const char* s){ int w=0; while(*s && *s!='\n'){ w+=6; s++; } return w; }
static void print_num(int x,int y,unsigned v,u16 col,u16 bg){
    fill(x,y,18,8,bg);
    char buf[12]; int i=0; if(v==0){ buf[i++]='0'; } else { char tmp[12]; int t=0; while(v&&t<10){ tmp[t++]='0'+(v%10); v/=10; } while(t--) buf[i++]=tmp[t]; } buf[i]=0;
    text(x,y,buf,col);
}

// ---------- Layout ----------
#define HEADER_H 56
#define FOOTER_Y 136

// Arrow panel
#define PX 6
#define PY 70
#define PS 64

// Scope box aligned to arrow panel
#define SX (PX + PS + 6)
#define SY 70
#define SW (240 - SX - 6)
#define SH 64

// Banner
#define ALERT_H 16
#define ALERT_Y 47

// Scope baselines
static int ty[4];

// ---------- Scope drawing ----------
static void scope_grid_once(void){
    rect(SX, PY, SW, PS, C_GRAY);
    for(int x=SX; x<SX+SW; ++x){
        pset(x, SY+6,  C_GRAY);
        pset(x, SY+22, C_GRAY);
        pset(x, SY+38, C_GRAY);
        pset(x, SY+54, C_GRAY);
    }
    ty[0]=SY+6; ty[1]=SY+22; ty[2]=SY+38; ty[3]=SY+54;
}
static inline void clear_banner_strip(void){ fill(SX-1, ALERT_Y-1, SW+2, ALERT_H+2, C_BLACK); }

static inline void scope_col(int x,bool u,bool d,bool l,bool r){
    for(int y=SY; y<SY+SH; ++y) pset(x,y,C_BLACK);
    if(ty[0]>=SY && ty[0]<SY+SH) pset(x,ty[0],C_GRAY);
    if(ty[1]>=SY && ty[1]<SY+SH) pset(x,ty[1],C_GRAY);
    if(ty[2]>=SY && ty[2]<SY+SH) pset(x,ty[2],C_GRAY);
    if(ty[3]>=SY && ty[3]<SY+SH) pset(x,ty[3],C_GRAY);
    if(u){ for(int k=0;k<6;k++){ int yy=ty[0]-1-k; if(yy>=SY && yy<SY+SH) pset(x,yy,C_YEL);} }
    if(d){ for(int k=0;k<6;k++){ int yy=ty[1]-1-k; if(yy>=SY && yy<SY+SH) pset(x,yy,C_GRN);} }
    if(l){ for(int k=0;k<6;k++){ int yy=ty[2]-1-k; if(yy>=SY && yy<SY+SH) pset(x,yy,C_CYN);} }
    if(r){ for(int k=0;k<6;k++){ int yy=ty[3]-1-k; if(yy>=SY && yy<SY+SH) pset(x,yy,C_MAG);} }
}

// ---------- Arrow panel (non-overlapping wedges) ----------
static void draw_wedge_up(int cx,int cy,int rd,int hub,u16 col){
    for(int y = cy - rd; y <= cy - hub - 1; ++y){
        int half = rd - (cy - y); int x0 = cx - half, x1 = cx + half;
        for(int x=x0; x<=x1; ++x) pset(x,y,col);
    }
}
static void draw_wedge_down(int cx,int cy,int rd,int hub,u16 col){
    for(int y = cy + hub + 1; y <= cy + rd; ++y){
        int half = rd - (y - cy); int x0 = cx - half, x1 = cx + half;
        for(int x=x0; x<=x1; ++x) pset(x,y,col);
    }
}
static void draw_wedge_left(int cx,int cy,int rd,int hub,u16 col){
    for(int x = cx - rd; x <= cx - hub - 1; ++x){
        int half = rd - (cx - x); int y0 = cy - half, y1 = cy + half;
        for(int y=y0; y<=y1; ++y) pset(x,y,col);
    }
}
static void draw_wedge_right(int cx,int cy,int rd,int hub,u16 col){
    for(int x = cx + hub + 1; x <= cx + rd; ++x){
        int half = rd - (x - cx); int y0 = cy - half, y1 = cy + half;
        for(int y=y0; y<=y1; ++y) pset(x,y,col);
    }
}
static void panel_draw(bool up,bool down,bool left,bool right){
    fill(PX,PY,PS,PS,C_BLACK);
    rect(PX,PY,PS,PS,C_GRAY);
    int cx = PX + PS/2, cy = PY + PS/2;
    int rd = (PS/2) - 7, hub = rd/3;
    draw_wedge_up(cx,cy,rd,hub,C_GRAY);
    draw_wedge_down(cx,cy,rd,hub,C_GRAY);
    draw_wedge_left(cx,cy,rd,hub,C_GRAY);
    draw_wedge_right(cx,cy,rd,hub,C_GRAY);
    if(up)    draw_wedge_up(cx,cy,rd,hub,C_GRN);
    if(down)  draw_wedge_down(cx,cy,rd,hub,C_GRN);
    if(left)  draw_wedge_left(cx,cy,rd,hub,C_GRN);
    if(right) draw_wedge_right(cx,cy,rd,hub,C_GRN);
}

// ---------- Header/footer ----------
#define FOOTER_Y 136
static void draw_header(unsigned thr,unsigned win,unsigned roll,unsigned count){
    fill(0,0,240,HEADER_H,C_BLACK);
    text(8,20,"SEL:LOCK  STA:RESET  L/R:THR  B:WIN", C_CYN);
    text(8,32,"THR:",C_WHITE);   print_num(34,32,thr,C_YEL,C_BLACK);
    text(66,32,"N:",C_WHITE);     print_num(82,32,win,C_YEL,C_BLACK);
    text(122,32,"ROLL:",C_WHITE); print_num(154,32,roll,C_YEL,C_BLACK);
    text(176,32,"COUNT:",C_WHITE);print_num(216,32,count,C_CYN,C_BLACK);
    text(8,8,"FALSE DIAGONAL TEST BY WHATOBIPLAYS", C_WHITE);
}
static void draw_footer(void){
    fill(0,FOOTER_Y,240,24,C_BLACK);
    text(16,FOOTER_Y+8,  "U:", C_WHITE); print_num(28,FOOTER_Y+8, upCnt,   C_GRN, C_BLACK);
    text(70,FOOTER_Y+8,  "D:", C_WHITE); print_num(82,FOOTER_Y+8, downCnt, C_GRN, C_BLACK);
    text(124,FOOTER_Y+8, "L:", C_WHITE); print_num(136,FOOTER_Y+8,leftCnt, C_GRN, C_BLACK);
    text(178,FOOTER_Y+8, "R:", C_WHITE); print_num(190,FOOTER_Y+8,rightCnt,C_GRN, C_BLACK);
}
static void draw_labels(void){
    // "INPUT" gray; color-matched U/D/L/R
    int x = PX;
    int y = PY - 10;
    text(x, y, "INPUT", C_GRAY);
    x += text_width6("INPUT");
    x += text_width6("  ");
    text(x, y, "U", C_YEL); x += text_width6("U") + text_width6(" ");
    text(x, y, "D", C_GRN); x += text_width6("D") + text_width6(" ");
    text(x, y, "L", C_CYN); x += text_width6("L") + text_width6(" ");
    text(x, y, "R", C_MAG);
}

// ---------- Banner rendering (drawn last each frame) ----------
static inline void render_banner(int mode){
    clear_banner_strip();
    if(!mode) return;

    const int margin = 6;
    int innerW = SW - margin*2;
    int need1 = text_width6("DIAGONAL");
    int need2 = text_width6("FALSE DIAGONAL!");
    int bw = (need1>need2?need1:need2) + 12;
    if(bw > innerW) bw = innerW;
    int bx = SX + margin + (innerW - bw)/2;

    if(mode == 1){
        rect(bx, ALERT_Y, bw, ALERT_H, C_RED);
        text(bx + (bw - need1)/2, ALERT_Y + 4, "DIAGONAL", C_RED);
    }else if(mode == 2){
        fill(bx, ALERT_Y, bw, ALERT_H, C_RED);
        text(bx + (bw - need2)/2, ALERT_Y + 4, "FALSE DIAGONAL!", C_WHITE);
    }
}

// ---------- App ----------
typedef enum { TARGET_OFF=0, TARGET_UP, TARGET_DOWN, TARGET_LEFT, TARGET_RIGHT } Target;

static void draw_static_once(void){
    fill(0,0,240,160,C_BLACK);
    scope_grid_once();
    panel_draw(false,false,false,false);
    draw_labels();
}

int main(void){
    REG_DISPCNT = MODE_3 | BG2_ENABLE;

    unsigned holdThr=1;
    const unsigned winOpts[3]={120,240,360};
    int winIdx=1; unsigned winLen=winOpts[winIdx];

    draw_static_once();
    draw_header(holdThr,winLen,0,0);
    draw_footer();

    int scope_x = SX;
    Target target = TARGET_OFF;
    unsigned failCount=0;
    vu16 prev=0;

    #define MAXW 360
    u8 roll[MAXW]; for(int i=0;i<MAXW;i++) roll[i]=0;
    unsigned rollSum=0, rollHead=0;

    int banner_mode = 0; // 0=off, 1=DIAGONAL, 2=FALSE DIAGONAL!

    // in-progress runs
    unsigned diagRun=0, targetRun=0;

    while(1){
        u16 raw = ~REG_KEYINPUT & 0x03FF;
        bool up=raw&KEY_UP, down=raw&KEY_DOWN, left=raw&KEY_LEFT, right=raw&KEY_RIGHT;
        bool sel=raw&KEY_SELECT, st=raw&KEY_START, btnB=raw&KEY_B;
        bool lbtn=raw&KEY_L, rbtn=raw&KEY_R;
        bool diag = ( (up&&left) || (up&&right) || (down&&left) || (down&&right) );

        bool selEdge = sel && !(prev & KEY_SELECT);
        bool stEdge  = st  && !(prev & KEY_START);
        bool lEdge   = lbtn && !(prev & KEY_L);
        bool rEdge   = rbtn && !(prev & KEY_R);
        bool bEdge   = btnB && !(prev & KEY_B);
        bool upEdge   = up   && !(prev & KEY_UP);
        bool downEdge = down && !(prev & KEY_DOWN);
        bool leftEdge = left && !(prev & KEY_LEFT);
        bool rightEdge= right&& !(prev & KEY_RIGHT);
        if(upEdge)   upCnt++;
        if(downEdge) downCnt++;
        if(leftEdge) leftCnt++;
        if(rightEdge)rightCnt++;
        prev = raw;

        if(lEdge && holdThr>1) holdThr--;
        if(rEdge && holdThr<10) holdThr++;
        if(bEdge){ winIdx=(winIdx+1)%3; winLen=winOpts[winIdx]; }

        if(selEdge){
            if(target==TARGET_OFF){
                int c=(up?1:0)+(down?1:0)+(left?1:0)+(right?1:0);
                if(c==1){ target = up?TARGET_UP : (down?TARGET_DOWN : (left?TARGET_LEFT : TARGET_RIGHT)); failCount=0; }
            }else target=TARGET_OFF;
        }
        if(target!=TARGET_OFF){
            int c=(up?1:0)+(down?1:0)+(left?1:0)+(right?1:0);
            if(c==1){
                Target t2 = up?TARGET_UP : (down?TARGET_DOWN : (left?TARGET_LEFT : TARGET_RIGHT));
                if(t2!=target){ target=t2; failCount=0; }
            }
        }

        if(stEdge){
            failCount=0;
            rollSum=0; rollHead=0; for(int i=0;i<MAXW;i++) roll[i]=0;
            upCnt=downCnt=leftCnt=rightCnt=0;
            diagRun=0; targetRun=0; banner_mode=0;
        }

        int new_mode = 0;
        bool falseDiag=false;
        if(target!=TARGET_OFF){
            switch(target){
                case TARGET_UP:    falseDiag = up && (left||right||down); break;
                case TARGET_DOWN:  falseDiag = down && (left||right||up); break;
                case TARGET_LEFT:  falseDiag = left && (up||down||right); break;
                case TARGET_RIGHT: falseDiag = right && (up||down||left); break;
                default: break;
            }
            if(falseDiag){
                targetRun++;
                if(targetRun==holdThr){ failCount++; }
                if(targetRun>=holdThr){ new_mode = 2; }
            }else{
                targetRun=0;
            }
            diagRun=0;
        }else{
            if(diag){
                diagRun++;
                if(diagRun>=holdThr){ new_mode = 1; }
            }else{
                diagRun=0;
            }
            targetRun=0;
        }
        if(new_mode != banner_mode){ banner_mode = new_mode; }

        u8 met=0;
        if(target!=TARGET_OFF){ if(targetRun>=holdThr) met=1; }
        else { if(diagRun>=holdThr) met=1; }
        rollSum -= roll[rollHead];
        roll[rollHead]=met;
        rollSum += met;
        rollHead++; if(rollHead>=winLen) rollHead=0;

        scope_col(scope_x, up, down, left, right);
        scope_x++; if(scope_x>=SX+SW){ scope_x=SX; scope_grid_once(); }

        panel_draw(up,down,left,right);
        draw_header(holdThr,winLen,rollSum,failCount);
        render_banner(banner_mode);
        draw_labels();
        draw_footer();

        wait_vb();
        dma_copy16(FB, (void*)VIDEO, 240*160);
    }
    return 0;
}
