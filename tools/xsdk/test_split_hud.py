"""Lay out the actual 3/4-player HUD tables through the widescreen HUD squeeze.

Each 3/4-player viewport is a 16:9 quarter of the 1280x720 screen, while the HUD
squeeze keeps the authored 512-wide layout at 4:3 around the screen's centre:
x -> 640 + (x - 256) * 1.875. That pulled every player's outer elements in over the
kart: the place number sat over the middle of its viewport. Widescreen moves the
outer-half elements out to the title-safe edge (90% of the screen, where TV overscan
cannot hide them); 4:3 keeps the tables as authored.
"""
import argparse,re,subprocess
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--out',type=Path,required=True);p.add_argument('--cc',default='cc')
a=p.parse_args();a.out.mkdir(parents=True,exist_ok=True)
root=Path(__file__).resolve().parents[2]
hd=(root/'game/MAIN/MainHD.c').read_text();data=(root/'game/zGlobal_DATA.c').read_text();ui=(root/'include/namespace_UI.h').read_text()
modes=(root/'game/CTRU/CTRU_Modes.c').read_text()
def function(source,start):
 begin=source.index(start);op=source.index('{',begin);depth=1;end=op+1
 while depth:depth+=(source[end]=='{')-(source[end]=='}');end+=1
 return source[begin:end]+'\n'
code=re.search(r'#define NATIVE_HD_SPLIT_HUD_MARGIN \d+\n',hd)[0]+function(hd,'static int NativeHD_DivRound3(')+\
 function(hd,'static void NativeHD_WidenViewportHud(')+function(hd,'void NativeHD_WidenSplitScreenHud(')+\
 function(hd,'void NativeHD_WidenSideBySideHud(')+function(hd,'int NativeHD_ViewportMidX(')+\
 function(hd,'int NativeHD_ViewportX(')+function(hd,'void NativeHD_ViewportRect(')
slots=ui[ui.index('enum UIHudSlot'):ui.index('};',ui.index('enum UIHudSlot'))+2]
tables=''
for name in ('4P_P1','4P_P2','4P_P3','4P_P4','2P_P1','2P_P2'):
 m=re.search(r'\.hud_%s =\s*\{'%name,data);depth=1;end=m.end()
 while depth:depth+=(data[end]=='{')-(data[end]=='}');end+=1
 tables+='static const struct UiElement2D authored%s[]=%s;\n'%(name,data[m.end()-1:end])
# CTR Unlimited's side-by-side 2P entries, as CTRU_ModesFrame writes them over the 2P tables.
block=modes[modes.index('sideBySide[][4] = {'):modes.index('};',modes.index('sideBySide[][4] = {'))]
tables+='static const s16 sideBySide[][4]={%s};\n'%','.join('{%s}'%','.join(t) for t in re.findall(r'\{(\d+), (\d+), (-?\d+), (-?\d+)\}',block))
c=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef short s16;
struct UiElement2D {s16 x,y,z,scale;};
SLOTS
typedef struct {s16 x,y,w,h;} RECT;
struct PushBuffer {RECT rect;};
struct GameTracker {int numPlyrCurrGame;};
static struct GameTracker tracker;static struct {struct GameTracker *gGT;} state={&tracker},*sdata=&state;
static struct {struct UiElement2D hud_2P_P1[20],hud_2P_P2[20],hud_4P_P1[20],hud_4P_P2[20],hud_4P_P3[20],hud_4P_P4[20];} data;
static int g_nativeHDWidescreen=1,g_ctrUnlimited;
TABLES
CODE
static const struct UiElement2D *authored[4]={authored4P_P1,authored4P_P2,authored4P_P3,authored4P_P4};
static struct UiElement2D *table(int p){return p==0?data.hud_4P_P1:p==1?data.hud_4P_P2:p==2?data.hud_4P_P3:data.hud_4P_P4;}
/* Output pixels: the squeeze, and each viewport's 16:9 span (PushBuffer_Init: 0 or 0x103, 0xfd wide). */
static double Out(int x){return 640+(x-256)*1.875;}
static double Left(int p){return (p&1)?0x103*2.5:0;}
static double Right(int p){return Left(p)+0xfd*2.5;}
static int Shines(int slot){return slot==UI_HUD_SLOT_BATTLE_WEAPON_BG || slot==UI_HUD_SLOT_RACING_WEAPON_BG;}
static int Abs(int p,int slot,int x){return x+(Shines(slot) && (p&1)?0x103:0);}
static void Load(void){for(int p=0;p<4;p++)memcpy(table(p),authored[p],sizeof(data.hud_4P_P1));}
int main(void){
 Load();g_nativeHDWidescreen=0;NativeHD_WidenSplitScreenHud();
 for(int p=0;p<4;p++)assert(!memcmp(table(p),authored[p],sizeof(data.hud_4P_P1)));   /* 4:3: as authored */
 g_nativeHDWidescreen=1;NativeHD_WidenSplitScreenHud();NativeHD_WidenSplitScreenHud();
 unsigned moved=0;
 for(int p=0;p<4;p++){
  double width=Right(p)-Left(p);
  for(int s=0;s<UI_HUD_SLOT_COUNT;s++){
   int was=Abs(p,s,authored[p][s].x),now=Abs(p,s,table(p)[s].x);
   assert(table(p)[s].y==authored[p][s].y && table(p)[s].scale==authored[p][s].scale);
   double before=Out(was),after=Out(now);
   if(now!=was){moved++;
    /* Outer elements move to 30 squeeze units (56 pixels) inside their 4:3 distance from
     * the screen edge, within a pixel, and stay in the title-safe 90%: 64 pixels in. The
     * battle-weapon shine is a glow larger than its weapon, centred on it. */
    double edge=(p&1)?1280-after:after,authoredEdge=(p&1)?(512-was)*1.875:was*1.875;
    assert(edge>authoredEdge+56.25-1.2 && edge<authoredEdge+56.25+1.2);
    assert(edge>=64 || s==UI_HUD_SLOT_BATTLE_WEAPON_BG);
    assert((p&1)?after>before:after<before);
   }
   /* ...and every anchor stays on its own player's side of the screen. */
   assert(after>=Left(p)-20 && after<=Right(p)+20);
  }
  /* The place number and its suffix sit at the outer side of the viewport, clear of the
   * kart in its middle (squeezed, they started at 37% and 52% of their viewports; title-safe,
   * they are at 12% and 20%, or 68% and 77%). */
  for(int k=0;k<2;k++){
   int s=k?UI_HUD_SLOT_RANK:UI_HUD_SLOT_BIG1;double at=(Out(Abs(p,s,table(p)[s].x))-Left(p))/width;
   assert((p&1)?at>0.65:at<0.25);
  }
  /* Groups keep their spacing: number and suffix; weapon and its shine; fruit, count and shine. */
  int groups[3][3]={{UI_HUD_SLOT_BIG1,UI_HUD_SLOT_RANK,UI_HUD_SLOT_RANK},{UI_HUD_SLOT_WEAPON,UI_HUD_SLOT_BATTLE_WEAPON_BG,UI_HUD_SLOT_WEAPON},
   {UI_HUD_SLOT_FRUIT_MODEL,UI_HUD_SLOT_WUMPA_COUNT,UI_HUD_SLOT_RACING_WEAPON_BG}};
  for(int g=0;g<3;g++)for(int k=1;k<3;k++){
   int s0=groups[g][0],s1=groups[g][k];
   assert(Abs(p,s1,table(p)[s1].x)-Abs(p,s0,table(p)[s0].x)==Abs(p,s1,authored[p][s1].x)-Abs(p,s0,authored[p][s0].x));
  }
 }
 /* Text centred on a viewport lands on its 16:9 centre; 1/2 players keep the screen's. */
 static const RECT quarters[4]={{0,0,0xfd,0x6a},{0x103,0,0xfd,0x6a},{0,0x6e,0xfd,0x6a},{0x103,0x6e,0xfd,0x6a}};
 for(int players=3;players<=4;players++)for(int p=0;p<players;p++){
  struct PushBuffer pb={quarters[p]};tracker.numPlyrCurrGame=players;
  assert(Out(NativeHD_ViewportMidX(&pb))>(Left(p)+Right(p))/2-2 && Out(NativeHD_ViewportMidX(&pb))<(Left(p)+Right(p))/2+2);
 }
 /* The versus finish screen's comment and shade: on the viewport's centre and over all of it,
  * two full-width views included. */
 for(int players=2;players<=4;players++)for(int p=0;p<players;p++){
  RECT r=players==2?(RECT){0,(s16)(p?0x6e:0),0x200,0x6a}:quarters[p];double l=r.x*2.5,e=(r.x+r.w)*2.5;tracker.numPlyrCurrGame=players;
  assert(Out(NativeHD_ViewportX(r.x+r.w/2))>(l+e)/2-3 && Out(NativeHD_ViewportX(r.x+r.w/2))<(l+e)/2+3);
  NativeHD_ViewportRect(&r);assert(Out(r.x)>l-1.2 && Out(r.x)<l+1.2 && Out(r.x+r.w)>e-1.2 && Out(r.x+r.w)<e+1.2);
 }
 struct PushBuffer full={{0,0,0x200,0x6a}};tracker.numPlyrCurrGame=2;assert(NativeHD_ViewportMidX(&full)==256);
 g_nativeHDWidescreen=0;tracker.numPlyrCurrGame=4;{struct PushBuffer pb={quarters[1]};assert(NativeHD_ViewportMidX(&pb)==0x103+0xfd/2);}
 /* CTR Unlimited's side-by-side 2P: full-height halves 0xfd wide at x 0 and 0x103, the
  * 4P anchoring. Its tables put each player's HUD in its own half (player 2's place number
  * on the inner side, as the mod lays it out); outer elements move out by the 4P rule. */
 struct UiElement2D side[2][20];unsigned sideMoved=0;
 memcpy(data.hud_2P_P1,authored2P_P1,sizeof(side[0]));memcpy(data.hud_2P_P2,authored2P_P2,sizeof(side[0]));
 for(unsigned i=0;i<sizeof(sideBySide)/sizeof(sideBySide[0]);i++){
  struct UiElement2D *e=&(sideBySide[i][0]?data.hud_2P_P2:data.hud_2P_P1)[sideBySide[i][1]];e->x=sideBySide[i][2];e->y=sideBySide[i][3];}
 memcpy(side[0],data.hud_2P_P1,sizeof(side[0]));memcpy(side[1],data.hud_2P_P2,sizeof(side[1]));
 g_nativeHDWidescreen=1;g_ctrUnlimited=1;NativeHD_WidenSideBySideHud();NativeHD_WidenSideBySideHud();
 static const int shown[]={UI_HUD_SLOT_WEAPON,UI_HUD_SLOT_LAP_COUNT,UI_HUD_SLOT_BIG1,UI_HUD_SLOT_FRUIT_MODEL,UI_HUD_SLOT_WUMPA_COUNT,UI_HUD_SLOT_RANK,
  UI_HUD_SLOT_SLIDE_METER,UI_HUD_SLOT_BATTLE_WEAPON_BG,UI_HUD_SLOT_RACING_WEAPON_BG,UI_HUD_SLOT_BATTLE_SCORE};
 for(int p=0;p<2;p++){
  struct UiElement2D *t=p?data.hud_2P_P2:data.hud_2P_P1;
  for(unsigned k=0;k<sizeof(shown)/sizeof(shown[0]);k++){
   int s=shown[k],was=Abs(p,s,side[p][s].x),now=Abs(p,s,t[s].x);double after=Out(now);
   assert(t[s].y==side[p][s].y);
   assert(after>=Left(p)-20 && after<=Right(p)+20);
   if(now!=was){sideMoved++;double edge=(p&1)?1280-after:after,authoredEdge=(p&1)?(512-was)*1.875:was*1.875;
    assert(edge>authoredEdge+56.25-1.2 && edge<authoredEdge+56.25+1.2);}
  }
 }
 for(int p=0;p<2;p++){struct PushBuffer pb={{p?0x103:0,0,0xfd,0xd8}};tracker.numPlyrCurrGame=2;
  assert(Out(NativeHD_ViewportMidX(&pb))>(Left(p)+Right(p))/2-2 && Out(NativeHD_ViewportMidX(&pb))<(Left(p)+Right(p))/2+2);}
 printf("PASS: %u outer 3/4-player HUD anchors moved out to the title-safe edge; place numbers at each viewport's outer side; groups kept; centred text, comments and shades on each viewport; 4:3 as authored; CTR Unlimited side-by-side 2P: each HUD in its own half, %u outer anchors moved, centred text on each half\n",moved,sideMoved);
}
'''.replace('SLOTS',slots).replace('TABLES',tables).replace('CODE',code)
def run(text,name):
 source=a.out/(name+'.c');source.write_text(text);exe=a.out/(name+'.exe')
 subprocess.run([a.cc,'-std=gnu17','-w',str(source),'-o',str(exe)],check=True)
 return subprocess.run([str(exe.resolve())],capture_output=True,text=True)
r=run(c,'split-hud');assert r.returncode==0,r.stdout+r.stderr;print(r.stdout.strip())
unmoved=c.replace('widened = 1;','widened = 1;return;',1)
assert unmoved!=c and run(unmoved,'split-hud-squeezed').returncode!=0
shade=c.replace('{\n    int left = NativeHD_ViewportX','{\n    return;int left = NativeHD_ViewportX')
assert shade!=c and run(shade,'split-hud-shade').returncode!=0
print('PASS: the squeezed layout (place numbers over the middle of each viewport) rejected')
