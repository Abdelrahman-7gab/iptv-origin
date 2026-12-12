#include "ui/osk.h"
#include "core/keys.h"
#include "core/i18n.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/icon.h"
#include <stdio.h>
#include <string.h>

/* 10 keys a row: letters, digits, the address symbols; a last row of Shift, ◀, ▶, Space, Backspace, TV keyboard, Done */
static const char *ROWS[4] = { "abcdefghij", "klmnopqrst", "uvwxyz1234", "567890@._-" };
/* Shift: capitals, and the address symbols in place of the digits and . _ - (one key, then back) */
static const char *SROWS[4] = { "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ:/?=", "&#%+~!$,*'" };
static char key_ch(const Osk *k, int r, int c) { return (k->shift ? SROWS : ROWS)[r][c]; }
#define KW 76.0f
#define KH 62.0f
#define GAP 8.0f
#define COLS 10
enum { B_SHIFT, B_LEFT, B_RIGHT, B_SPACE, B_DEL, B_TV, B_DONE, NB };
static float key_w(int r, int c) { if (r < 4) return KW; return c == B_SHIFT || c == B_DONE ? KW * 1.5f + GAP / 2 : c == B_SPACE ? 3 * KW + 2 * GAP : KW; }
static float key_x(int r, int c) { if (r < 4) return c * (KW + GAP); float x = 0; for (int i = 0; i < c; i++) x += key_w(r, i) + GAP; return x; }
static int ncols(int r) { return r < 4 ? COLS : NB; }
int osk_at_done(const Osk *k) { return k->r == 4 && k->c == B_DONE; }
int osk_caret(const Osk *k, const char *buf) { int n = (int)strlen(buf); return k->cur < 0 || k->cur > n ? n : k->cur; }
static void ins(Osk *k, char *buf, size_t cap, char ch) { size_t n = strlen(buf); int at = osk_caret(k, buf); if (n + 1 >= cap) return; memmove(buf + at + 1, buf + at, n - at + 1); buf[at] = ch; k->cur = at + 1; }
static void del(Osk *k, char *buf) { int at = osk_caret(k, buf), b = at; if (!b) return; b--; while (b && (buf[b] & 0xc0) == 0x80) b--; memmove(buf + b, buf + at, strlen(buf + at) + 1); k->cur = b; }
static void step(Osk *k, const char *buf, int d) { int at = osk_caret(k, buf), n = (int)strlen(buf); if (d < 0 && at) { at--; while (at && (buf[at] & 0xc0) == 0x80) at--; } else if (d > 0 && at < n) { at++; while (at < n && (buf[at] & 0xc0) == 0x80) at++; } k->cur = at; }
void osk_open(Osk *k) { k->open = 1; k->r = 0; k->c = 0; k->cur = -1; tween_to(&k->a, 1, 0.25f, EASE_OUT); k->shown = 0; }
void osk_close(Osk *k) { k->open = 0; tween_to(&k->a, 0, 0.2f, EASE_OUT); }
float osk_height(void) { return 5 * (KH + GAP) - GAP; }
int osk_key(Osk *k, int key, char *buf, size_t cap) {
  if (!k->open) return 0; int r0 = k->r, c0 = k->c;
  key = app_mirror_key(key); /* the keys are always laid out left to right (addresses, names): undo the app's right-to-left swap */
  if (key == K_LEFT) { if (k->c > 0) k->c--; }
  else if (key == K_RIGHT) { if (k->c < ncols(k->r) - 1) k->c++; }
  else if (key == K_UP) { if (k->r > 0) { int fx = (int)(key_x(k->r, k->c) + key_w(k->r, k->c) / 2); k->r--; k->c = fx / (int)(KW + GAP); if (k->c >= ncols(k->r)) k->c = ncols(k->r) - 1; } else return 0; }
  else if (key == K_DOWN) { if (k->r < 4) { int fx = (int)(key_x(k->r, k->c) + key_w(k->r, k->c) / 2); k->r++; if (k->r == 4) { k->c = 0; for (int i = 0; i < 4; i++) if (fx >= key_x(4, i)) k->c = i; } else if (k->c >= ncols(k->r)) k->c = ncols(k->r) - 1; } }
  else if (key == K_OK) { int at = osk_caret(k, buf);
    if (k->r < 4) { ins(k, buf, cap, key_ch(k, k->r, k->c)); } /* (Shift stays on until pressed again: a toggle, like Caps Lock) */
    else if (k->c == B_SHIFT) k->shift = !k->shift; else if (k->c == B_LEFT) step(k, buf, -1); else if (k->c == B_RIGHT) step(k, buf, 1);
    else if (k->c == B_SPACE) { if (at && buf[at - 1] != ' ') ins(k, buf, cap, ' '); }
    else if (k->c == B_DEL) del(k, buf); else if (k->c == B_TV) return 3;
    else return 2; }
  else if (key == K_BACK) { if (osk_caret(k, buf)) del(k, buf); else if (!buf[0]) return 2; }
  else return 0;
  if (key != K_OK && key != K_BACK && r0 == k->r && c0 == k->c) nudge_start(&k->nudge, key);
  return 1;
}
void osk_tick(Osk *k, float dt) { tween_tick(&k->a, dt); nudge_tick(&k->nudge, dt); tween_tick(&k->fx, dt); tween_tick(&k->fy, dt); tween_tick(&k->fw, dt); }
void osk_draw(Osk *k, float x, float y, float w) {
  float a = k->a.v; if (a <= 0.001f) return; (void)w;
  gfx_opacity_push(a); gfx_offset_push(0, 12 * (1 - a));
  float tx = x + key_x(k->r, k->c), ty = y + k->r * (KH + GAP), tw = key_w(k->r, k->c);
  if (!k->shown) { tween_set(&k->fx, tx); tween_set(&k->fy, ty); tween_set(&k->fw, tw); k->shown = 1; } else { tween_to(&k->fx, tx, 0.14f, EASE_OUT); tween_to(&k->fy, ty, 0.14f, EASE_OUT); tween_to(&k->fw, tw, 0.14f, EASE_OUT); }
  gfx_offset_push(nudge_x(&k->nudge), nudge_y(&k->nudge)); gfx_rrect(k->fx.v, k->fy.v, k->fw.v, KH, 14, ACC); gfx_offset_pop();
  for (int r = 0; r < 5; r++) for (int c = 0; c < ncols(r); c++) { float kx = x + key_x(r, c), ky = y + r * (KH + GAP), kw = key_w(r, c); int f = r == k->r && c == k->c; float nx = f ? nudge_x(&k->nudge) : 0, ny = f ? nudge_y(&k->nudge) : 0;
    if (!f) gfx_rrect(kx, ky, kw, KH, 14, WHITE_A(r == 4 && c == 0 && k->shift ? 46 : 15)); uint32_t fg = f ? ACC_FG : WHITE_A(219);
    if (r < 4) { char s[2] = { key_ch(k, r, c), 0 }; text_draw(s, kx + kw / 2 + nx, ky + (KH - text_line_height(26)) / 2 + ny, 26, 700, fg, 0, 0, ALIGN_CENTER); }
    else if (c == B_SHIFT) text_draw(k->shift ? "abc 123" : "ABC :/?", kx + kw / 2 + nx, ky + (KH - text_line_height(22)) / 2 + ny, 22, 700, fg, 0.5f, 0, ALIGN_CENTER);
    else if (c == B_LEFT || c == B_RIGHT) text_draw(c == B_LEFT ? "\xe2\x97\x80" : "\xe2\x96\xb6", kx + kw / 2 + nx, ky + (KH - text_line_height(24)) / 2 + ny, 24, 700, fg, 0, 0, ALIGN_CENTER);
    else if (c == B_SPACE) text_draw(T("Space"), kx + kw / 2 + nx, ky + (KH - text_line_height(22)) / 2 + ny, 22, 700, fg, 0.5f, 0, ALIGN_CENTER);
    else if (c == B_DEL) icon_draw("backspace", kx + kw / 2 - 14 + nx, ky + KH / 2 - 14 + ny, 28, fg);
    else if (c == B_TV) icon_draw("kbd", kx + kw / 2 - 16 + nx, ky + KH / 2 - 16 + ny, 32, fg);
    else text_draw(T("Done"), kx + kw / 2 + nx, ky + (KH - text_line_height(22)) / 2 + ny, 22, 700,
 fg, 0.5f, 0, ALIGN_CENTER); }
  gfx_offset_pop(); gfx_opacity_pop();
}
