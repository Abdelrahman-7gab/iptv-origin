#include "screens/splash.h"
#include "screens/board.h"
#include "core/app.h"
#include "ui/gfx.h"
#include "ui/img.h"
#include "ui/icon.h"
#include "ui/text.h"
#include "platform/plat.h"
#include "screens/login.h"
#include "screens/welcome.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

/* The start screen, quiet: AIOStreams' mark on black, settling as it fades in, the name under it, still until Home
   is complete; leaving, it grows a touch and fades. */
static int on, waitHome, gone; static float outS; static double t0, cap, signedAt; static Timer1 out; 
#define MIN_UP 0.9  /* the entrance has room to finish */
/* ready = the first two rows' visible posters are in, the hero text is set and the backdrop is up:
   Home is revealed complete, never with empty cards; 2.5 s at most (a slow network), 9 s right after signing in (nothing cached yet) */
void splash_start(int waitForHome, double signedInAt) {
  int justSignedIn = signedInAt > 0; signedAt = signedInAt;
  on = 1; gone = 0; waitHome = waitForHome; t0 = justSignedIn ? app_now() - 2 : app_now(); cap = justSignedIn ? 9.0 : 2.5; outS = 1; /* the restart after signing in: already up, no second entrance */
  }
static void splash_end(void) {
  if (gone) return; gone = 1; timer_start(&out, 0.36f); app_splash_done = 1;
  fprintf(stderr, "[start] ready in %.0f ms\n", (app_now() - t0) * 1000);
  if (waitHome) app_reveal_start();
  if (signedAt > 0) welcome_open_now(); /* right after signing in: the guide comes straight from the loading (Home revealed under it) */
}
int splash_up(void) { return on; }
int splash_signed_in(void) { return on && signedAt > 0; }
void splash_tick(float dt) {
  if (!on) return;
  if (gone) { if (timer_tick(&out, dt) >= 1 && !out.on) on = 0; return; }
  double el = app_now() - t0;
  if (el < MIN_UP || (waitHome && el < cap && (!board_home_ready() || (signedAt > 0 && !welcome_ready())))) return; /* (signed in: the guide's pictures in too) */
  splash_end();
}
/* AIOStreams' mark (assets/splashicon.png: white on transparent) on black, settling from 0.96 as it fades in, the name under it */
void splash_draw(void) {
  if (!on) return;
  float lv = gone ? ease_apply(EASE_CSS_EASE, timer_x(&out)) : 0, a = 1 - lv; gfx_opacity_push(a);
  float t = (float)(app_now() - t0), cx = SB_W / 2, cy = SB_H / 2 - 40, S = 300;
  gfx_rect(0, 0, SB_W, SB_H, RGB(0, 0, 0));
  if (signedAt > 0) { login_backdrop_draw(); login_loading_draw(signedAt, 1); gfx_opacity_pop(); return; } /* right after signing in: the same loading carries on, no mark */
  float k = ease_apply(EASE_OUT, (t - 0.05f) / 0.7f), kt = ease_apply(EASE_OUT, (t - 0.45f) / 0.7f);
  float s = 0.96f + 0.04f * k;
#ifdef SB_PHONE
  { float m = ease_apply(EASE_IN_OUT, (t - 0.05f) / 0.55f); k = 1; s = 1; cy = SB_H / 2 - 40 * m; } /* a phone: Android's start card already showed the mark in the middle; it is there from the first frame and rises into place */
#endif
  if (gone) { s = outS + (1.05f - outS) * lv; } else outS = s;
  gfx_scale_push(s, s, cx, cy);
  { static char u[1100]; if (!u[0]) snprintf(u, sizeof u, "file://%s/splashicon.png", plat_asset_dir()); float asp; GLuint tx = img_get(u, 400, 400, &asp);
    if (!tx) img_urgent(u, 400, 400); 
    if (tx) { gfx_opacity_push(k); gfx_image(tx, cx - S / 2, cy - S / 2, S, S, 0, WHITE_A(255), 0, 0, 1, 1); gfx_opacity_pop(); } }
  gfx_scale_pop();
  gfx_opacity_push(kt); text_draw(SB_IPTVONLY ? "IPTV Origin" : "AIOStreams", cx, cy + S / 2 + 30 + 8 * (1 - kt), 44, 700, WHITE_A(240), 2 - 2 * kt, 0, ALIGN_CENTER); gfx_opacity_pop();
  gfx_opacity_pop();
}
