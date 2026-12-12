#include <string.h>
/* The TVs' own screens that a phone does not build (tools/phone/build.sh's SCREENS filter), answered here as never
   open: the Player studio (screens/pstudio.c, the TVs' player settings over the film; a phone changes them in its own
   sheets and Settings) */
#include "screens/pstudio.h"
void pstudio_open(int stop) { (void)stop; }
void pstudio_open_film(void) {}
int  pstudio_key(int k) { (void)k; return 0; }
void pstudio_ptr(float x, float y, int down) { (void)x; (void)y; (void)down; }
void pstudio_draw(void) {}
int  pstudio_showing(void) { return 0; }
int  pstudio_covers(void) { return 0; }
int  pstudio_on_subs(void) { return 0; }
int  pstudio_prev_can(void) { return 0; }
void pstudio_abort(void) {}
int  pstudio_fit_check(const char *assetDir) { (void)assetDir; return 0; }
const char *pstudio_scene(int i) { (void)i; return NULL; }
void pstudio_demo_free(void) {}
/* the TVs' Home studio (board.c), not built on phones either: its demo pictures never made */
void homeedit_demo_free(void) {}
int  pstudio_demo_draw(float x, float y, float w, float h, float r, float a) { (void)x; (void)y; (void)w; (void)h; (void)r; (void)a; return 0; }
int  homeedit_demo_draw(float x, float y, float w, float h, float r, float a) { (void)x; (void)y; (void)w; (void)h; (void)r; (void)a; return 0; }
/* the TVs' first-start guide draws Home and the long-press menu through their own code (board.c, cwmenu.c), not built on
   phones (a phone has its own guide): nothing drawn */
#include "screens/board.h"
#include "screens/cwmenu.h"
void board_picture(BoardPic *p) { if (p) memset(p, 0, sizeof *p); } /* (cleared: a caller reading it reads nothing) */
void cwmenu_picture(const Item *it, float sel, float press, int inLib, float a) { (void)it; (void)sel; (void)press; (void)inLib; (void)a; }
/* the TVs' Taste words fit check lives in screens/tasteoffer.c (not built on phones): nothing measured here */
int taste_fit_check(const char *assetDir) { (void)assetDir; return 0; }
