/* Sign in to AIOStreams (docs/FEATURES.md §5), in the sign-in's own look: the glows, two halves, the glass pills and the
   TV keyboard. Steps: the server's address; then Quick Connect on the left (its code, polled every 3 s, a new one when it
   expires) and the password on the right (a PIN asked when the server says so; the server's public users as faces);
   then who's watching (the configuration's profiles, a password or PIN where one needs it); then login_finish.
   Every server call runs on a worker with its own copy of the session (aio_bg), taken back only while the step that
   asked is still the one shown (gen). Addresses, tokens and passwords are never logged. */
#include "ui/xline.h"
#include "screens/login.h"
#include "screens/splash.h"
#include "core/keys.h"
#include "core/i18n.h"
#include "core/net.h"
#include "core/store.h"
#include "core/json.h"
#include "core/aioaddon.h"
#include "core/aioprefs.h"
#include "ui/gfx.h"
#include "ui/text.h"
#include "ui/qr.h"
#include "ui/img.h"
#include "ui/glass.h"
#include "ui/widgets.h"
#include "ui/osk.h"
#include "ui/face.h"
#include "platform/plat.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/hit.h"
#if SB_IPTV
#include "core/iptvaddon.h"
#endif

enum { ST_ADDR, ST_SIGNIN, ST_WHO, ST_SECRET, ST_IPTV }; /* ST_IPTV: the IPTV build's provider page (Settings > IPTV), in the sign-in's look */
enum { J_FIND, J_QC_START, J_QC_POLL, J_QC_FINISH, J_SIGNIN, J_PROFILES, J_SWITCH };
/* what can have the focus: fields, buttons, a row of faces */
enum { Z_ADDR, Z_CONNECT, Z_FACES, Z_USER, Z_PASS, Z_PIN, Z_SIGNIN, Z_SERVER, Z_NEWCODE, Z_SECRET, Z_SPIN, Z_CONTINUE, Z_ITYPE, Z_ISRV, Z_IUSR, Z_IPWD, Z_IURL, Z_IEPG, Z_ISAVE, Z_IREFRESH, Z_IREMOVE };
typedef struct { int gen, kind, rc, qcOn, nusers; AioSession s; AioErr e; AioQuickConnect qc; AioUser *users; char a[512], b[300]; } Job;

static struct {
  int st, gen, busy, switching; char busyMsg[64], err[256];
  int zone, editing; Osk osk; Nudge nudge;
  char addr[512];
  char qcErr[160]; int qcOn, qcExpired, qcRenewed; AioQuickConnect qc; double qcNext, qcAt; char qrLink[600];
  AioUser *pub; int npub, psel;
  char user[256], pass[256], pin[16]; int needPin, typedSlash;
  AioUser *prof; int nprof, sel; char secret[256], spin[16];
  int revealed; double revealAt; Timer1 in;
  int done; Timer1 doneT; int left; double doneAt; int restarting; Timer1 restart;
#if SB_IPTV
  int iptv; IptvConf ic; char info[200]; /* the provider page: 1 opened from Settings, 2 IPTV Origin's sign-in (no provider yet); the details typed; what the last test found */
#endif
} L;

/* ---- jobs ---- */
static void job_free(Job *j) { free(j->users); memset(j->b, 0, sizeof j->b); memset(&j->s, 0, sizeof j->s); free(j); }
static void work(void *ud) {
  Job *j = ud;
  switch (j->kind) {
    case J_FIND: j->rc = aio_find_server(&j->s, j->a, &j->e);
      if (!j->rc) { aio_qc_enabled(&j->s, &j->qcOn, NULL); aio_public_users(&j->s, &j->users, &j->nusers, NULL); } break;
    case J_QC_START: j->rc = aio_qc_initiate(&j->s, &j->qc, &j->e); break;
    case J_QC_POLL: j->rc = aio_qc_poll(&j->s, &j->qc, &j->e); break;
    case J_QC_FINISH: j->rc = aio_qc_finish(&j->s, &j->qc, &j->e); break;
    case J_SIGNIN: j->rc = aio_sign_in(&j->s, j->a, j->b, &j->e); break;
    case J_PROFILES: j->rc = aio_users(&j->s, &j->users, &j->nusers, &j->e); break;
    case J_SWITCH: j->rc = aio_switch_user(&j->s, j->a, j->b[0] ? j->b : NULL, &j->e); break;
  }
}
static void done(void *ud);
static void start(int kind, const char *a, const char *b, const AioSession *s) {
  Job *j = calloc(1, sizeof *j); j->gen = L.gen; j->kind = kind; j->s = s ? *s : AIO; j->qc = L.qc;
  if (a) snprintf(j->a, sizeof j->a, "%s", a); if (b) snprintf(j->b, sizeof j->b, "%s", b);
  aio_bg(work, done, j);
}
static void busy(const char *m) { L.busy = 1; snprintf(L.busyMsg, sizeof L.busyMsg, "%s", T(m)); L.err[0] = 0; }
static void stop_typing(void) { if (L.editing) { L.editing = 0; plat_text_end(); osk_close(&L.osk); } }
static void go(int st, int zone) { stop_typing(); L.st = st; L.gen++; L.busy = 0; L.err[0] = 0; L.zone = zone; }

static AioSession pend; /* the session a sign-in made, while its profiles are asked (AIO is only set at the end) */
static void login_go_home(void) {
#if SB_IPTV
  if (L.iptv == 1) { memset(&L.ic, 0, sizeof L.ic); L.switching = 1; } /* (back to Settings, the typed password wiped) */
#endif
  app_go(L.switching ? SCR_SET : SCR_HOME, NULL, 1); memset(&L, 0, sizeof L); }
static void finish(const AioSession *s) {
  memset(L.pass, 0, sizeof L.pass); memset(L.pin, 0, sizeof L.pin); memset(L.secret, 0, sizeof L.secret); memset(L.spin, 0, sizeof L.spin);
  if (L.switching) { extern void sb_forget_local(void); AIO.token[0] = 0; sb_forget_local(); } /* another profile: the last one's library and kept streams go first */
  AIO = *s; memset(&pend, 0, sizeof pend); aio_store_save(); aioprefs_pull();
  fprintf(stderr, "[login] signed in (%s server, %d profiles)\n", AIO.is_aiostreams ? "AIOStreams" : "Jellyfin", L.nprof);
  L.switching = 0; login_finish(AIO.token);
}
static void profiles(void) { busy("Loading profiles\xe2\x80\xa6"); start(J_PROFILES, NULL, NULL, &pend); }
static void qc_start(void) { L.qcExpired = 0; L.qcErr[0] = 0; L.qc.code[0] = 0; L.qcNext = 0; start(J_QC_START, NULL, NULL, &pend); }
static void show_signin(void) {
  go(ST_SIGNIN, L.npub ? Z_FACES : Z_USER); L.needPin = 0; L.qcRenewed = 0;
  { const char *b = pend.base; snprintf(L.qrLink, sizeof L.qrLink, "%s/web/", b); } /* (the server's web app, where Quick Connect is approved) */
  if (L.qcOn) qc_start();
}
static void show_who(void) { go(ST_WHO, Z_FACES); L.sel = 0; for (int i = 0; i < L.nprof; i++) if (!strcmp(L.prof[i].id, pend.user_id)) L.sel = i; }

static void done(void *ud) {
  Job *j = ud;
  if (j->gen != L.gen || SCR != SCR_LOGIN || L.done) { job_free(j); return; } /* the step moved on: dropped */
  if (j->kind != J_QC_POLL && j->kind != J_QC_START) L.busy = 0; /* (a code's poll never ends a sign-in under way) */
  switch (j->kind) {
    case J_FIND:
      if (j->rc) { snprintf(L.err, sizeof L.err, "%s", j->rc == AIO_ERR_NOSERVER || !j->e.msg[0] ? T("No server answered at that address.") : j->e.msg); break; }
      pend = j->s; L.qcOn = j->qcOn; free(L.pub); L.pub = j->users; L.npub = j->nusers; j->users = NULL; L.psel = 0;
      fprintf(stderr, "[login] server found (%s, features 0x%x), Quick Connect %s, %d public users\n", pend.is_aiostreams ? "AIOStreams" : "stock", pend.features, L.qcOn ? "on" : "off", L.npub);
      if (!aio_signed_in(&AIO)) { AIO = pend; aio_store_save(); } /* (the address kept for the next time) */
      show_signin(); break;
    case J_QC_START:
      if (j->rc) { L.qcExpired = 1; snprintf(L.qcErr, sizeof L.qcErr, "%s", j->e.msg[0] ? j->e.msg : T("Quick Connect is not available")); break; }
      L.qc = j->qc; L.qcAt = app_now(); L.qcNext = app_now() + 3; break;
    case J_QC_POLL:
      if (j->rc) { fprintf(stderr, "[login] the Quick Connect code expired (%d)\n", j->e.status);
        if (!L.qcRenewed && app_now() - L.qcAt > 60) { L.qcRenewed = 1; qc_start(); } else L.qcExpired = 1; break; } /* (renewed once by itself; after that, New code) */
      L.qc = j->qc;
      if (L.qc.authenticated) { stop_typing(); busy("Signing in\xe2\x80\xa6"); start(J_QC_FINISH, NULL, NULL, &pend); L.qcNext = 0; }
      else L.qcNext = app_now() + 3;
      break;
    case J_QC_FINISH:
      if (j->rc) { L.qcExpired = 1; snprintf(L.qcErr, sizeof L.qcErr, "%s", j->e.msg); break; }
      pend = j->s; L.typedSlash = 0; L.user[0] = 0; L.gen++; profiles(); break;
    case J_SIGNIN:
      if (j->rc == AIO_ERR_PIN) { L.needPin = 1; L.pin[0] = 0; L.zone = Z_PIN; snprintf(L.err, sizeof L.err, "%s", T("This profile needs its PIN.")); break; }
      if (j->rc) { snprintf(L.err, sizeof L.err, "%s", j->e.msg[0] ? j->e.msg : T("Could not sign in.")); if (L.needPin) { L.pin[0] = 0; L.zone = Z_PIN; } else { L.pass[0] = 0; L.zone = Z_PASS; } break; }
      pend = j->s; L.gen++; profiles(); break;
    case J_PROFILES:
      if (j->rc) { if (L.switching) { snprintf(L.err, sizeof L.err, "%s", T("Could not load the profiles.")); break; } finish(&pend); break; } /* a stock server: the signed-in user stays */
      free(L.prof); L.prof = j->users; L.nprof = j->nusers; j->users = NULL;
      if (!L.switching) {
        if (L.typedSlash || (L.user[0] && !strcmp(L.user, pend.user_name)) || L.nprof == 0) { finish(&pend); break; }
        if (L.nprof == 1) { if (!strcmp(L.prof[0].id, pend.user_id) || L.prof[0].needs[0]) { finish(&pend); break; }
          busy("Switching profile\xe2\x80\xa6"); start(J_SWITCH, L.prof[0].id, "", &pend); break; } }
      show_who(); break;
    case J_SWITCH:
      if (j->rc) { snprintf(L.err, sizeof L.err, "%s", j->e.msg[0] ? j->e.msg : T("Could not switch.")); if (L.st == ST_SECRET) { L.secret[0] = L.spin[0] = 0; L.zone = !strcmp(L.prof[L.sel].needs, "pin") ? Z_SPIN : Z_SECRET; } break; }
      finish(&j->s); break;
  }
  job_free(j);
}

/* ---- the steps' focus lists ---- */
static int zones(int *z) {
  int n = 0;
  if (L.st == ST_ADDR) { z[n++] = Z_ADDR; z[n++] = Z_CONNECT; }
  else if (L.st == ST_SIGNIN) { if (L.npub) z[n++] = Z_FACES; z[n++] = Z_USER; z[n++] = Z_PASS; if (L.needPin) z[n++] = Z_PIN; z[n++] = Z_SIGNIN; z[n++] = Z_SERVER; }
  else if (L.st == ST_WHO) z[n++] = Z_FACES;
#if SB_IPTV
  else if (L.st == ST_IPTV) { IptvConf c; z[n++] = Z_ITYPE; if (L.ic.type == IPTV_M3U) { z[n++] = Z_IURL; z[n++] = Z_IEPG; } else { z[n++] = Z_ISRV; z[n++] = Z_IUSR; z[n++] = Z_IPWD; }
    z[n++] = Z_ISAVE; if (iptv_conf_get(&c)) { z[n++] = Z_IREFRESH; z[n++] = Z_IREMOVE; } memset(&c, 0, sizeof c); }
#endif
  else { const char *nd = L.prof[L.sel].needs; if (strcmp(nd, "pin")) z[n++] = Z_SECRET; if (strstr(nd, "pin")) z[n++] = Z_SPIN; z[n++] = Z_CONTINUE; }
  return n;
}
static int is_secret(int z) { return z == Z_PASS || z == Z_PIN || z == Z_SECRET || z == Z_SPIN
#if SB_IPTV
  || z == Z_IPWD
#endif
  ; }
static char *field_buf(int z, size_t *cap) {
  switch (z) { case Z_ADDR: *cap = sizeof L.addr; return L.addr; case Z_USER: *cap = sizeof L.user; return L.user; case Z_PASS: *cap = sizeof L.pass; return L.pass;
    case Z_PIN: *cap = sizeof L.pin; return L.pin; case Z_SECRET: *cap = sizeof L.secret; return L.secret; case Z_SPIN: *cap = sizeof L.spin; return L.spin;
#if SB_IPTV
    case Z_ISRV: *cap = sizeof L.ic.server; return L.ic.server; case Z_IUSR: *cap = sizeof L.ic.user; return L.ic.user; case Z_IPWD: *cap = sizeof L.ic.pass; return L.ic.pass;
    case Z_IURL: *cap = sizeof L.ic.url; return L.ic.url; case Z_IEPG: *cap = sizeof L.ic.epg; return L.ic.epg;
#endif
  }
  *cap = 0; return NULL;
}
static const char *user_label(void) { return pend.features & AIO_F_CONFIG_SIGNIN ? (pend.pin_sign_in ? "User or UUID" : "UUID or alias") : "User name"; }
static const char *pass_label(void) { return pend.pin_sign_in ? "PIN or password" : "Password"; }

/* ---- actions ---- */
static void connect_addr(void) {
  if (!L.addr[0]) { snprintf(L.err, sizeof L.err, "%s", T("Type your server's address first.")); return; }
  char c[AIO_MAX_CANDIDATES][AIO_URL_LEN]; if (!aio_address_candidates(L.addr, c)) { snprintf(L.err, sizeof L.err, "%s", T("That is not a valid address.")); return; }
  stop_typing(); busy("Connecting\xe2\x80\xa6"); pend = AIO; start(J_FIND, L.addr, NULL, &pend);
}
static void submit_pass(void) {
  if (!L.user[0]) { snprintf(L.err, sizeof L.err, "%s", T("Type your user name first.")); L.zone = Z_USER; return; }
  char pw[300]; snprintf(pw, sizeof pw, "%s%s%s", L.pass, L.needPin ? "/" : "", L.needPin ? L.pin : "");
  L.typedSlash = strchr(L.user, '/') != NULL; stop_typing(); busy("Signing in\xe2\x80\xa6"); start(J_SIGNIN, L.user, pw, &pend); memset(pw, 0, sizeof pw);
}
static void pick_public(void) { AioUser *u = &L.pub[L.psel]; snprintf(L.user, sizeof L.user, "%s", u->name); L.pass[0] = 0;
  if (!u->needs[0]) submit_pass(); else { L.zone = Z_PASS; L.err[0] = 0; } }
static void pick_profile(void) {
  AioUser *u = &L.prof[L.sel];
  if (L.switching && !strcmp(u->id, AIO.user_id)) { login_go_home(); return; } /* the same one: nothing changes */
  if (!u->needs[0]) { busy("Switching profile\xe2\x80\xa6"); start(J_SWITCH, u->id, "", &pend); return; }
  int s = L.sel; go(ST_SECRET, strcmp(u->needs, "pin") ? Z_SECRET : Z_SPIN); L.sel = s; L.secret[0] = L.spin[0] = 0;
  if (getenv("AIO_MOCK") && getenv("SB_LOGIN_FILL")) snprintf(L.spin, sizeof L.spin, "%s", L.pin); /* (development, mock server only: the PIN typed in) */
}
static void submit_secret(void) {
  const char *nd = L.prof[L.sel].needs; char sec[300];
  if (!strcmp(nd, "password-pin")) snprintf(sec, sizeof sec, "%s/%s", L.secret, L.spin); else snprintf(sec, sizeof sec, "%s", !strcmp(nd, "pin") ? L.spin : L.secret);
  stop_typing(); busy("Switching profile\xe2\x80\xa6"); start(J_SWITCH, L.prof[L.sel].id, sec, &pend); memset(sec, 0, sizeof sec);
}
#if SB_IPTV
static void iptv_info(int ok, int lv, int vod, int ser) { (void)ok; char a[16], b[16], c[16]; snprintf(a, sizeof a, "%d", lv); snprintf(b, sizeof b, "%d", vod); snprintf(c, sizeof c, "%d", ser);
  snprintf(L.info, sizeof L.info, "%s \xc2\xb7 %s \xc2\xb7 %s", T1("{n} channels", "n", a), T1("{n} films", "n", b), T1("{n} series", "n", c)); }
static void iptv_tested(int ok, int lv, int vod, int ser, const char *err, void *ud) {
  if (((int)(intptr_t)ud != L.gen && !(ok && L.iptv == 2)) || SCR != SCR_LOGIN || L.st != ST_IPTV) return; L.busy = 0; /* (IPTV Origin: any test that got the lists in, even an earlier Save's, signs in) */
  if (ok) { iptv_info(1, lv, vod, ser); L.err[0] = 0; fprintf(stderr, "[login] IPTV test: %d channels, %d films, %d series\n", lv, vod, ser);
    if (L.iptv == 2) { memset(&L.ic, 0, sizeof L.ic); login_finish("iptv"); } } /* (IPTV Origin's sign-in: the provider answered, in we go) */
  else { L.info[0] = 0; snprintf(L.err, sizeof L.err, "%s", T(err && *err ? err : "Could not reach the provider.")); fprintf(stderr, "[login] IPTV test failed\n"); } }
static void iptv_save(void) { stop_typing(); busy("Testing\xe2\x80\xa6"); L.info[0] = 0; iptv_save_test(&L.ic, iptv_tested, (void *)(intptr_t)L.gen); }
#endif
static void press(int z) {
  size_t cap; if (field_buf(z, &cap)) { L.zone = z; L.editing = 1; if (plat_text_input()) plat_text_begin(field_buf(z, &cap), is_secret(z)); else osk_open(&L.osk); return; }
  switch (z) {
    case Z_CONNECT: connect_addr(); break;
    case Z_FACES: if (L.st == ST_WHO) pick_profile(); else pick_public(); break;
    case Z_SIGNIN: submit_pass(); break;
    case Z_SERVER: go(ST_ADDR, Z_ADDR); break;
    case Z_NEWCODE: L.qcRenewed = 0; qc_start(); L.zone = L.npub ? Z_FACES : Z_USER; break;
    case Z_CONTINUE: submit_secret(); break;
#if SB_IPTV
    case Z_ITYPE: L.ic.type = L.ic.type == IPTV_M3U ? IPTV_XTREAM : IPTV_M3U; L.err[0] = 0; break;
    case Z_ISAVE: iptv_save(); break;
    case Z_IREFRESH: iptv_refresh(); L.err[0] = 0; snprintf(L.info, sizeof L.info, "%s", T("Refreshing the lists\xe2\x80\xa6")); break;
    case Z_IREMOVE: iptv_conf_remove(); memset(&L.ic, 0, sizeof L.ic); if (SB_IPTVONLY) { extern void sb_forget_local(void); sb_forget_local(); L.iptv = 2; } /* (IPTV Origin: nothing left to watch: the page is the sign-in now) */ L.err[0] = 0; snprintf(L.info, sizeof L.info, "%s", T("IPTV removed from this TV.")); L.zone = Z_ITYPE; break;
#endif
  }
}
/* the last field's Done (or Return) goes on: the address connects, the password signs in */
static void field_done(void) {
  int z = L.zone; stop_typing();
  if (z == Z_ADDR) connect_addr();
  else if (z == Z_USER) L.zone = Z_PASS;
  else if (z == Z_PASS) { if (L.needPin) L.zone = Z_PIN; else submit_pass(); }
  else if (z == Z_PIN) submit_pass();
  else if (z == Z_SECRET) { if (strstr(L.prof[L.sel].needs, "pin")) L.zone = Z_SPIN; else submit_secret(); }
  else if (z == Z_SPIN) submit_secret();
#if SB_IPTV
  else if (z == Z_ISRV) L.zone = Z_IUSR; else if (z == Z_IUSR) L.zone = Z_IPWD; else if (z == Z_IURL) L.zone = Z_IEPG;
  else if (z == Z_IPWD || z == Z_IEPG) iptv_save();
#endif
}
static void back(void) {
#if SB_IPTV
  if (L.st == ST_IPTV) { if (L.iptv == 2) app_quit(); else login_go_home(); return; } /* (the sign-in: nowhere to go back to) */
#endif
  if (L.st == ST_ADDR) { if (L.switching) login_go_home(); else app_quit(); } /* nowhere to go back to: Back closes the app */
  else if (L.st == ST_SIGNIN) go(ST_ADDR, Z_ADDR);
  else if (L.st == ST_WHO) { if (L.switching) login_go_home(); else finish(&pend); } /* (signed in: Back keeps who it signed in as) */
  else { int s = L.sel; go(ST_WHO, Z_FACES); L.sel = s; }
}

/* ---- screen ---- */
static void reveal(void) { if (L.revealed) return; L.revealed = 1; timer_start(&L.in, 0.79f); }
void login_switch_profile(void) { /* Settings > Switch profile: who's watching, for the signed-in configuration */
  memset(&L, 0, sizeof L); L.switching = 1; pend = AIO; app_go(SCR_LOGIN, NULL, 1);
}
#if SB_IPTV
void login_iptv(void) { /* Settings > IPTV: the provider's page */
  memset(&L, 0, sizeof L); L.iptv = 1; app_go(SCR_LOGIN, NULL, 1); }
#endif
static void enter(const void *p) { (void)p;
  stop_typing(); L.revealAt = app_now() + 0.3; if (L.done) return;
#if SB_IPTVONLY
  if (!L.iptv) L.iptv = 2; /* IPTV Origin: the sign-in is the provider's page */
#endif
#if SB_IPTV
  if (L.iptv) { go(ST_IPTV, Z_ITYPE); int has = iptv_conf_get(&L.ic), lv, vod, ser, st = iptv_counts(&lv, &vod, &ser);
    if (!has) { if (getenv("AIO_MOCK") && !L.ic.server[0]) { snprintf(L.ic.server, sizeof L.ic.server, "mock.aio"); snprintf(L.ic.user, sizeof L.ic.user, "mock"); snprintf(L.ic.pass, sizeof L.ic.pass, "mock"); } /* (development: the mock's provider typed in) */
      snprintf(L.info, sizeof L.info, "%s", T("Not set up yet.")); }
    else if (st > 0) iptv_info(1, lv, vod, ser); else if (st < 0) snprintf(L.info, sizeof L.info, "%s", T("Refreshing the lists\xe2\x80\xa6"));
    fprintf(stderr, "[login] the IPTV page (%s)\n", has ? "set up" : "not set up"); return; }
#endif
  if (L.switching) { L.st = ST_WHO; L.zone = Z_FACES; L.gen++; profiles(); return; }
  go(ST_ADDR, Z_ADDR);
  if (!L.addr[0]) { const char *b = AIO.base, *h = strstr(b, "://"); snprintf(L.addr, sizeof L.addr, "%s", h ? h + 3 : b); }
  if (getenv("AIO_MOCK") && !L.addr[0]) snprintf(L.addr, sizeof L.addr, "mock.aio");
  { const char *f = getenv("AIO_MOCK") ? getenv("SB_LOGIN_FILL") : NULL; if (f) { char *d[3] = { L.user, L.pass, L.pin }; size_t c[3] = { sizeof L.user, sizeof L.pass, sizeof L.pin }; for (int i = 0; i < 3 && f; i++) { const char *e = strchr(f, '|'); snprintf(d[i], c[i], "%.*s", (int)(e ? e - f : (long)strlen(f)), f); f = e ? e + 1 : NULL; } } } /* (development, mock server only: "user|password|pin" typed in for scripted screenshots) */
  fprintf(stderr, "[login] the server's address\n");
}
static void leave(void) { stop_typing(); }
static void step(void) { if (--L.left <= 0 && !L.restarting) { L.restarting = 1; timer_start(&L.restart, 0.5f); } }
static void on_user(int ok, const char *err, void *ud) { (void)ok; (void)err; (void)ud; step(); }
static void on_addons(int changed, void *ud) { (void)changed; (void)ud; step(); }
static void on_lib(int changed, void *ud) { (void)changed; (void)ud; step(); }
/* signed in: the two halves step back, a slim line runs while the account comes down (library, addons), then
   the start screen fades in over it and Home is revealed from there like at any start: complete, never in pieces */
void login_finish(const char *ak) {
  if (L.done) return; L.done = 1; stop_typing(); timer_start(&L.doneT, 0.6f); L.doneAt = app_now(); L.left = 3;
  sb_finish_login(ak, on_user, NULL); sb_sync_addons(on_addons, NULL); sb_pull_library(on_lib, NULL);
}
static int key(int k) {
  if (L.done) return 1;
  if (L.busy) { if (k == K_BACK) { L.gen++; L.busy = 0; if (L.st == ST_WHO && !L.nprof) back(); } return 1; } /* Back while waiting: give up the step */
  size_t cap; char *buf = field_buf(L.zone, &cap);
  if (L.editing && L.osk.open) { int r = osk_key(&L.osk, k, buf, cap);
    if (r == 3) { osk_close(&L.osk); plat_text_begin(buf, is_secret(L.zone)); return 1; } /* the TV's own keyboard (other languages, a phone's typing): its text comes in text() */
    if (r == 2) { if (k == K_BACK) stop_typing(); else field_done(); } else if (!r && k == K_UP) stop_typing(); else if (r) L.err[0] = 0; return 1; } /* (Back on an empty field only puts the keyboard away) */
  if (L.editing) { /* the Mac's keyboard types; the remote's keys end it */
    if (k == K_BACK) { size_t n = strlen(buf); if (n) { n--; while (n && (buf[n] & 0xc0) == 0x80) n--; buf[n] = 0; } else stop_typing(); return 1; }
    if (k == K_OK) { field_done(); return 1; }
    if (k == K_DOWN || k == K_UP) stop_typing(); else return 1;
  }
  int z[12], n = zones(z), i = 0; for (int q = 0; q < n; q++) if (z[q] == L.zone) i = q;
  if (k == K_BACK) { back(); return 1; }
  if (L.zone == Z_FACES && (k == K_LEFT || k == K_RIGHT)) { int *s = L.st == ST_WHO ? &L.sel : &L.psel, m = L.st == ST_WHO ? L.nprof : L.npub, d = app_mirror_key(k) == K_RIGHT ? 1 : -1;
    if (*s + d >= 0 && *s + d < m) *s += d; else nudge_start(&L.nudge, k); return 1; }
  if (L.st == ST_SIGNIN && L.qcExpired && k == (app_rtl() ? K_RIGHT : K_LEFT) && L.zone != Z_NEWCODE) { L.zone = Z_NEWCODE; return 1; } /* the code's half: New code */
  if (L.zone == Z_NEWCODE) { if (k == K_OK) press(Z_NEWCODE); else if (k == (app_rtl() ? K_LEFT : K_RIGHT)) L.zone = z[0]; else nudge_start(&L.nudge, k); return 1; }
  if (k == K_DOWN) { if (i < n - 1) L.zone = z[i + 1]; else nudge_start(&L.nudge, k); }
  else if (k == K_UP) { if (i > 0) L.zone = z[i - 1]; else nudge_start(&L.nudge, k); }
  else if (k == K_OK) press(L.zone);
  else nudge_start(&L.nudge, k);
  return 1;
}
static void text(const char *s) {
  if (!L.editing || L.done || L.busy) return; size_t cap; char *f = field_buf(L.zone, &cap); if (!f) return;
  if (!strcmp(s, "\b")) { size_t n = strlen(f); while (n && ((unsigned char)f[n - 1] & 0xc0) == 0x80) n--; if (n) n--; f[n] = 0; return; } /* (the TV keyboard's delete: #113) */
  if (s[0] == '\r' || s[0] == '\n') { field_done(); return; }
  if ((unsigned char)s[0] < 0x20) return; if (strlen(f) + strlen(s) < cap - 1) strcat(f, s);
}
static void tick(float dt) {
  timer_tick(&L.in, dt); nudge_tick(&L.nudge, dt); osk_tick(&L.osk, dt);
  if (!L.revealed && app_now() >= L.revealAt) reveal();
  if (L.st == ST_SIGNIN && L.qcNext > 0 && !L.busy && !L.done && app_now() >= L.qcNext) { L.qcNext = 0; start(J_QC_POLL, NULL, NULL, &pend); }
  if (L.done) { timer_tick(&L.doneT, dt);
    if (!L.restarting && app_now() - L.doneAt > 9) { L.restarting = 1; timer_start(&L.restart, 0.5f); } /* a slow network never keeps it here */
    if (L.restarting && timer_tick(&L.restart, dt) >= 1 && !L.restart.on) { /* the app restarts behind the start screen */
      L.restart.on = 0; L.restarting = 2; app_splash_done = 0; splash_start(1, L.doneAt); topNav.idx = NAV_HOME; app_go(SCR_HOME, NULL, 1); memset(&L, 0, sizeof L); } }
}

/* ---- the look (kept from the Stremio sign-in) ---- */
/* the glow: two big soft discs wandering slowly (as rings of falling alpha: no radial shader needed) */
static void blob(float cx, float cy, uint32_t c, float peak) {
  float R = 550; gfx_alpha_tex(gfx_radial_tex(), cx - R, cy - R, 2 * R, 2 * R, col_alpha(c, peak * 0.55f)); /* a soft disc from a small texture: one cheap quad */
}
static void zone_focus(int z, int b) { (void)b; if (L.zone != z) { stop_typing(); L.zone = z; } }
static void zone_act(int z, int b) { (void)b; if (L.busy || L.done) return; zone_focus(z, 0); press(z); }
static void face_focus(int i, int b) { (void)b; zone_focus(Z_FACES, 0); if (L.st == ST_WHO) L.sel = i; else L.psel = i; }
static void face_act(int i, int b) { face_focus(i, b); if (!L.busy && !L.done) press(Z_FACES); }
static double glowT0 = -1; /* the glows' own clock: kept past signing in, the start screen carries them on */
void login_glows_draw(void) {
  if (glowT0 < 0) glowT0 = app_now(); float t = (float)(app_now() - glowT0);
  float a = fmodf(t / 22, 2), b = fmodf(t / 27, 2); a = a > 1 ? 2 - a : a; b = b > 1 ? 2 - b : b; a = ease_apply(EASE_IN_OUT, a); b = ease_apply(EASE_IN_OUT, b);
  if (!getenv("SB_NOGLASS")) { blob(-380 + 550 + 760 * a, -420 + 550 + 300 * a, RGB(140, 92, 255), 0.55f);
  blob(SB_W + 420 - 550 - 820 * b, SB_H + 480 - 550 - 260 * b, RGB(96, 140, 255), 0.42f); }
}
/* the glows, small, for the glass over them (made in the tick each frame: they move; never while drawing, no target is nested) */
static GfxTarget glowT; static int glowOk = -1, glowFresh;
void login_glow_bake(void) {
  if (glowOk < 0) glowOk = gfx_target_create(&glowT, 384, 216);
  if (!glowOk) return; { extern unsigned app_frame(void); if (glowFresh && app_frame() % 4) return; } /* (every fourth frame: they drift slowly) */
  gfx_target_begin(&glowT, PAGE | 0xff000000u); login_backdrop_draw(); gfx_target_end(); glowFresh = 1;
}
GLuint login_glow_tex(void) { return glowOk > 0 && glowFresh ? glowT.tex : 0; }
/* the liquid glass over the glows (the bar's), and the accent's glass lit over it when focused */
static void lpill(float x, float y, float w, float h, float r, int foc, int seed) {
  lglass_liquid(login_glow_tex(), x, y, w, h, r, x / SB_W, 1 - y / SB_H, (x + w) / SB_W, 1 - (y + h) / SB_H, foc ? 1.15f : 0.85f, 0, seed, w < 300);
  if (foc) { gfx_rrect_v(x, y, w, h, r, col_alpha(ACC2 | 0xff000000u, 0.46f), col_alpha(ACC | 0xff000000u, 0.36f)); gfx_rrect_v(x, y, w, h, r, WHITE_A(40), WHITE_A(0)); gfx_ring(x, y, w, h, r, 1.2f, WHITE_A(70)); }
  lglass_light(0);
}
void login_backdrop_draw(void) {
  static char url[600]; if (!url[0]) snprintf(url, sizeof url, "file://%s/splashbg.jpg", plat_asset_dir());
  gfx_rect(0, 0, SB_W, SB_H, PAGE | 0xff000000u); float asp; GLuint t = img_get(url, 1920, 1080, &asp);
  if (t) { float u0, v0, u1, v1; img_cover_uv(asp, SB_W / SB_H, 0, &u0, &v0, &u1, &v1); gfx_image(t, 0, 0, SB_W, SB_H, 0, WHITE_A(255), u0, v0, u1, v1); }
  login_glows_draw();
}

/* a field: a glass pill with its words (a placeholder when empty, dots for a secret) and the caret while typing */
#define LIN (18 * 2 + text_line_height(28))
static float field(float x, float y, float w, int z, const char *ph, int secret) {
  int foc = L.zone == z && !L.busy, rtl = app_rtl(); size_t cap; const char *v = field_buf(z, &cap); char shown[400];
  if (secret) { size_t n = 0; for (const char *p = v; *p; p++) if ((*p & 0xc0) != 0x80) n++; if (n > 120) n = 120; for (size_t i = 0; i < n; i++) memcpy(shown + i * 3, "\xe2\x80\xa2", 3); shown[n * 3] = 0; }
  else snprintf(shown, sizeof shown, "%s", v);
  float nx = foc ? nudge_x(&L.nudge) : 0, ny = foc ? nudge_y(&L.nudge) : 0, tw = text_width(shown, 28, 400, 0), avail = w - 52, sx = !rtl && tw > avail ? avail - tw : 0; /* (a long address: its end stays in view) */
  hit_add(x, y, w, LIN, zone_focus, zone_act, z, 0);
  lpill(x + nx, y + ny, w, LIN, LIN / 2, foc, 4 + z);
  gfx_clip_push(x + 24, y, w - 48, LIN);
  if (shown[0]) text_draw(shown, rtl ? x + w - 26 + nx : x + 26 + sx + nx, y + 18 + ny, 28, 400, WHITE_A(255), 0, 0, rtl ? ALIGN_RIGHT : ALIGN_LEFT);
  else text_draw(T(ph), rtl ? x + w - 26 + nx : x + 26 + nx, y + 18 + ny, 28, 400, WHITE_A(133), 0, w - 52, rtl ? ALIGN_RIGHT : ALIGN_LEFT);
  float cw = tw; if (foc && L.editing && L.osk.open) { int at = osk_caret(&L.osk, v); char pre[400]; if (secret) { int n = 0; for (int i = 0; i < at; i++) if ((v[i] & 0xc0) != 0x80) n++; if (n > 120) n = 120; for (int i = 0; i < n; i++) memcpy(pre + i * 3, "\xe2\x80\xa2", 3); pre[n * 3] = 0; } else snprintf(pre, sizeof pre, "%.*s", at, v); cw = text_width(pre, 28, 400, 0); } /* (the caret where the keyboard's arrows put it) */
  if (foc && L.editing && ((int)(app_now() * 2) & 1)) gfx_rect((rtl ? x + w - 26 - cw - 3 : x + 26 + sx + cw + 2) + nx, y + 18 + 2 + ny, 3, text_line_height(28) - 4, WHITE_A(255));
  gfx_clip_pop();
  return y + LIN + 16;
}
#define BTN_H (16 * 2 + text_line_height(29))
static float button(float cx, float y, int z, const char *lbl, int small) {
  int foc = L.zone == z && !L.busy; float px = small ? 24 : 29, bw = text_width(T(lbl), px, 700, 0.2f) + (small ? 64 : 92), bh = small ? 12 * 2 + text_line_height(24) : BTN_H, bx = cx - bw / 2;
  float nx = foc ? nudge_x(&L.nudge) : 0, ny = foc ? nudge_y(&L.nudge) : 0;
  hit_add(bx, y, bw, bh, zone_focus, zone_act, z, 0);
  lpill(bx + nx, y + ny, bw, bh, bh / 2, foc, 6 + z);
  text_draw(T(lbl), bx + bw / 2 + nx, y + (bh - text_line_height(px)) / 2 + ny, px, 700, WHITE_A(foc || !small ? 255 : 210), 0.2f, 0, ALIGN_CENTER);
  return y + bh + 16;
}
/* a user's face: the picture the server has for them, else one of the app's faces (by their name) */
static void user_face(const AioUser *u, float cx, float cy, float d, int foc) {
  unsigned h = 2166136261u; for (const char *p = u->name; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
  float dd = d * (foc ? 1.08f : 1); GLuint t = 0; float asp;
  if (u->avatar[0]) t = img_get(u->avatar, (int)d, (int)d, &asp);
  gfx_shadow(cx - dd / 2, cy - dd / 2 + 10, dd, dd, dd / 2, 30, BLACK_A(110));
  if (t) gfx_image(t, cx - dd / 2, cy - dd / 2, dd, dd, dd / 2, WHITE_A(255), 0, 0, 1, 1); else face_draw(h, (int)(h >> 8) % FACE_PALETTES, cx, cy, dd, NULL, 1);
  if (foc) gfx_ring(cx - dd / 2 - 8, cy - dd / 2 - 8, dd + 16, dd + 16, dd / 2 + 8, 4, WHITE_A(230));
}
static void faces_row(const AioUser *u, int n, int sel, float cx, float y, float d, float gap, int locks) {
  int vis = n > 6 ? 6 : n, first = sel >= vis ? sel - vis + 1 : 0; float w = vis * d + (vis - 1) * gap; int rtl = app_rtl();
  for (int q = 0; q < vis; q++) { int i = first + q; float fx = rtl ? cx + w / 2 - d / 2 - q * (d + gap) : cx - w / 2 + d / 2 + q * (d + gap); int foc = L.zone == Z_FACES && sel == i && !L.busy;
    float nx = foc ? nudge_x(&L.nudge) : 0, ny = foc ? nudge_y(&L.nudge) : 0;
    hit_add(fx - d / 2, y, d, d + 70, face_focus, face_act, i, 0);
    user_face(&u[i], fx + nx, y + d / 2 + ny, d, foc);
    text_draw(u[i].name, fx + nx, y + d + 24 + ny, 28, foc ? 700 : 500, WHITE_A(foc ? 255 : 200), 0, d + gap - 8, ALIGN_CENTER);
    if (locks && u[i].needs[0]) text_draw(T(!strcmp(u[i].needs, "pin") ? "PIN" : "Password"), fx + nx, y + d + 24 + text_line_height(28) + 4 + ny, 22, 500, WHITE_A(140), 0, d + gap, ALIGN_CENTER); }
}
static void status(float x, float y, float w, int al) {
  if (L.busy) text_draw(L.busyMsg, x, y, 24, 500, WHITE_A(200), 0, w, al);
  else if (L.err[0]) text_draw(L.err, x, y, 24, 400, RGB(0xff, 0x9a, 0x9a), 0, w, al);
}

static void draw(void) {
  login_glows_draw();
  int rtl = app_rtl(), al = rtl ? ALIGN_RIGHT : ALIGN_LEFT;
  float h2 = text_line_height(40), fW = 560, lW = 560, oskW = 10 * 76 + 9 * 8;
  float doneK = L.done ? ease_apply(EASE_OUT, timer_x(&L.doneT) * 0.6f / 0.45f > 1 ? 1 : timer_x(&L.doneT) * 0.6f / 0.45f) : 0;
  float boxA = L.done ? 1 - (timer_x(&L.doneT) * 0.6f / 0.35f > 1 ? 1 : timer_x(&L.doneT) * 0.6f / 0.35f) : 1;
  if (boxA > 0.001f) {
    gfx_opacity_push(boxA); gfx_scale_push(1 - 0.04f * doneK, 1 - 0.04f * doneK, SB_W / 2, SB_H / 2);
    float inX = L.in.on ? timer_x(&L.in) : (L.revealed ? 1 : 0);
    float k1 = L.revealed ? ease_apply(EASE_OUT, inX * 0.79f / 0.7f > 1 ? 1 : inX * 0.79f / 0.7f) : 0, k2 = L.revealed ? ease_apply(EASE_OUT, (inX * 0.79f - 0.09f) / 0.7f < 0 ? 0 : (inX * 0.79f - 0.09f) / 0.7f) : 0;
    float oskUp = L.osk.a.v * (osk_height() + 30) / 2; /* the keyboard below: everything moves up to share the screen */
    if (L.st == ST_WHO) { /* who's watching: the faces across the middle */
      gfx_opacity_push(k1 < 0.004f ? 0.004f : k1); gfx_offset_push(0, 18 * (1 - k1));
      float y = SB_H / 2 - 260; text_draw(T("Who\xe2\x80\x99s watching?"), SB_W / 2, y, 56, 800, WHITE_A(255), -0.6f, 0, ALIGN_CENTER); y += text_line_height(56) + 70;
      if (L.nprof) faces_row(L.prof, L.nprof, L.sel, SB_W / 2, y, 200, 60, 1);
      status(SB_W / 2, y + 200 + 130, SB_W - 200, ALIGN_CENTER);
      gfx_offset_pop(); gfx_opacity_pop();
    } else {
      /* the box: the left half | a divider | the form half, centred */
      float formH = L.st == ST_ADDR ? h2 + 22 + text_line_height(24) + 22 + LIN + 16 + 10 + BTN_H + 16 + 30
                  : L.st == ST_SIGNIN ? h2 + 22 + (L.npub ? 150 + 70 : 0) + (2 + L.needPin) * (LIN + 16) + 10 + BTN_H + 16 + 12 * 2 + text_line_height(24) + 16 + 30
                  : L.st == ST_IPTV ? 0 : h2 + 22 + (strcmp(L.prof[L.sel].needs, "password-pin") ? 1 : 2) * (LIN + 16) + 10 + BTN_H + 16 + 30;
#if SB_IPTV
      if (L.st == ST_IPTV) formH = h2 + 22 + BTN_H + 16 + (L.ic.type == IPTV_M3U ? 2 : 3) * (LIN + 16) + 10 + BTN_H + 16 + 30;
#endif
      float leftH = L.st == ST_IPTV ? 520 + 34 * 3 : L.st == ST_SIGNIN && L.qcOn ? h2 + 10 + text_line_height(24) + 26 + 260 + 20 + text_line_height(72) + 14 + text_line_height(24) + 60 : 420;
      float boxW = lW + 90 + 1 + 90 + fW, boxH = leftH > formH ? leftH : formH, bx = SB_W / 2 - boxW / 2, by = SB_H / 2 - boxH / 2 - oskUp;
      float lx = rtl ? bx + boxW - lW : bx, lcx = lx + lW / 2, fx = rtl ? bx : bx + lW + 90 + 1 + 90, y;
      /* the left half */
      gfx_opacity_push(k1 < 0.004f ? 0.004f : k1); gfx_offset_push(0, 18 * (1 - k1));
      if (L.st == ST_SIGNIN && L.qcOn) {
        y = by + (boxH - leftH) / 2;
        text_draw(T("Sign in with Quick Connect"), lcx, y, 40, 700, WHITE_A(255), 0, lW, ALIGN_CENTER); y += h2 + 10;
        text_draw(T("Enter this code in AIOStreams on your phone"), lcx, y, 24, 400, WHITE_A(191), 0, lW, ALIGN_CENTER); y += text_line_height(24) + 26;
        if (L.qrLink[0]) qr_draw(L.qrLink, lcx - 130, y, 260, 18, 12); else gfx_rrect(lcx - 130, y, 260, 260, 18, WHITE_A(255)); y += 260 + 20;
        { const char *c = L.qc.code[0] && !L.qcExpired ? L.qc.code : "\xc2\xb7 \xc2\xb7 \xc2\xb7"; text_draw(c, lcx + 7, y, 72, 800, WHITE_A(L.qcExpired ? 90 : 255), 14, 0, ALIGN_CENTER); } y += text_line_height(72) + 14; /* the big code, wide apart */
        if (L.qcExpired) { text_draw(L.qcErr[0] ? L.qcErr : T("This code has expired."), lcx, y, 24, 400, RGB(0xff, 0x9a, 0x9a), 0, lW, ALIGN_CENTER); y += text_line_height(24) + 14; button(lcx, y, Z_NEWCODE, "New code", 1); }
        else text_draw(T(L.qc.code[0] ? "Waiting for approval\xe2\x80\xa6" : "Getting a code\xe2\x80\xa6"), lcx, y, 24, 400, WHITE_A(191), 0, lW, ALIGN_CENTER);
      }
#if SB_IPTV
      else if (L.st == ST_IPTV) { /* what this is, what the last test found, and the provider's buttons */
        y = by + (boxH - leftH) / 2; text_draw(SB_IPTVONLY ? "IPTV Origin" : "IPTV", lcx, y, 48, 800, WHITE_A(255), -0.6f, 0, ALIGN_CENTER); y += text_line_height(48) + 16;
        { const char *ds = T("Live TV, films and series from your IPTV provider. This TV fetches them itself, from your home connection, so providers that block cloud servers work. The details stay on this TV."); int dl = text_wrap_count(ds, lW, 8, 24, 400, 0); /* (longer in some languages) */
          text_draw_wrapped(ds, lcx, y, lW, 8, 24, 400, WHITE_A(191), 0, ALIGN_CENTER, 34); y += (dl > 5 ? dl : 5) * 34 + 20; }
        if (L.busy) text_draw(L.busyMsg, lcx, y, 26, 600, WHITE_A(230), 0, lW, ALIGN_CENTER); else if (L.err[0]) text_draw_wrapped(L.err, lcx, y, lW, 2, 24, 500, RGB(0xff, 0x9a, 0x9a), 0, ALIGN_CENTER, 32); else if (L.info[0]) text_draw(L.info, lcx, y, 26, 600, WHITE_A(240), 0, lW, ALIGN_CENTER);
        y += 2 * 34 + 16; IptvConf c; if (iptv_conf_get(&c)) { y = button(lcx, y, Z_IREFRESH, "Refresh now", 1); button(lcx, y, Z_IREMOVE, "Remove", 1); } memset(&c, 0, sizeof c);
      }
#endif
      else if (L.st == ST_SECRET) {
        y = by + boxH / 2 - 150; user_face(&L.prof[L.sel], lcx, y + 100, 200, 0); y += 200 + 30;
        text_draw(L.prof[L.sel].name, lcx, y, 40, 700, WHITE_A(255), 0, lW, ALIGN_CENTER);
      } else { /* the app's mark and what this is */
        y = by + boxH / 2 - 190; static char logo[600]; if (!logo[0]) snprintf(logo, sizeof logo, "file://%s/logo.png", plat_asset_dir());
        float asp; GLuint t = img_get(logo, 240, 240, &asp); if (t) gfx_image(t, lcx - 90, y, 180, 180 / (asp > 0 ? asp : 1), 0, WHITE_A(255), 0, 0, 1, 1); y += 200;
        text_draw("AIOStreams Origin", lcx, y, 48, 800, WHITE_A(255), -0.6f, 0, ALIGN_CENTER); y += text_line_height(48) + 12;
        text_draw_wrapped(T(L.st == ST_ADDR ? "Connect this TV to your AIOStreams server. The address stays on this TV." : "Quick Connect is off on this server: sign in with your password."), lcx, y, lW, 3, 24, 400, WHITE_A(191), 0, ALIGN_CENTER, 34);
      }
      gfx_offset_pop(); gfx_opacity_pop();
      gfx_rect(rtl ? bx + fW + 90 : bx + lW + 90, by, 1, boxH, WHITE_A((int)(36 * k1))); /* the divider */
      /* the form half */
      gfx_opacity_push(k2 < 0.004f ? 0.004f : k2); gfx_offset_push(0, 18 * (1 - k2));
      float tx = rtl ? fx + fW : fx, fcx = fx + fW / 2; y = by + (boxH - formH) / 2;
      if (L.st == ST_ADDR) {
        text_draw(T("Your server"), tx, y, 40, 700, WHITE_A(255), 0, fW, al); y += h2 + 22;
        text_draw(T("The address you open AIOStreams at"), tx, y, 24, 400, WHITE_A(191), 0, fW, al); y += text_line_height(24) + 22;
        y = field(fx, y, fW, Z_ADDR, "aiostreams.example.com", 0); y += 10;
        y = button(fcx, y, Z_CONNECT, "Connect", 0);
      } else if (L.st == ST_SIGNIN) {
        text_draw(T(L.qcOn ? "Or use your password" : "Sign in"), tx, y, 40, 700, WHITE_A(255), 0, fW, al); y += h2 + 22;
        if (L.npub) { faces_row(L.pub, L.npub, L.psel, fcx, y, 130, 30, 0); y += 150 + 70; }
        y = field(fx, y, fW, Z_USER, user_label(), 0); y = field(fx, y, fW, Z_PASS, pass_label(), 1); if (L.needPin) y = field(fx, y, fW, Z_PIN, "PIN", 1);
        y += 10; y = button(fcx, y, Z_SIGNIN, "Sign in", 0); y = button(fcx, y, Z_SERVER, "Change server", 1);
      }
#if SB_IPTV
      else if (L.st == ST_IPTV) {
        text_draw(T("Your IPTV provider"), tx, y, 40, 700, WHITE_A(255), 0, fW, al); y += h2 + 22;
        y = button(fcx, y, Z_ITYPE, L.ic.type == IPTV_M3U ? "Source: M3U playlist" : "Source: Xtream Codes", 0);
        if (L.ic.type == IPTV_M3U) { y = field(fx, y, fW, Z_IURL, "Playlist address (M3U)", 0); y = field(fx, y, fW, Z_IEPG, "EPG address (optional)", 0); }
        else { y = field(fx, y, fW, Z_ISRV, "Server address", 0); y = field(fx, y, fW, Z_IUSR, "User name", 0); y = field(fx, y, fW, Z_IPWD, "Password", 1); }
        y += 10; y = button(fcx, y, Z_ISAVE, "Save and test", 0);
      }
#endif
      else {
        const char *nd = L.prof[L.sel].needs;
        text_draw(T(!strcmp(nd, "pin") ? "Enter the PIN" : "Enter the password"), tx, y, 40, 700, WHITE_A(255), 0, fW, al); y += h2 + 22;
        if (strcmp(nd, "pin")) y = field(fx, y, fW, Z_SECRET, "Password", 1); if (strstr(nd, "pin")) y = field(fx, y, fW, Z_SPIN, "PIN", 1);
        y += 10; y = button(fcx, y, Z_CONTINUE, "Continue", 0);
      }
      if (L.st != ST_IPTV) status(tx, y, fW, al);
      if (L.osk.a.v > 0.001f) osk_draw(&L.osk, fcx - oskW / 2, by + boxH + 30, oskW); /* the TV's keyboard under the fields */
      gfx_offset_pop(); gfx_opacity_pop();
    }
    gfx_scale_pop(); gfx_opacity_pop();
  }
  if (L.done) { /* "Signed in! Loading…" with the running line */
    float x = timer_x(&L.doneT) * 0.6f; float da = x < 0.2f ? 0 : (x - 0.2f) / 0.4f > 1 ? 1 : (x - 0.2f) / 0.4f;
    login_loading_draw(L.doneAt, da);
  }
}
void login_loading_draw(double since, float a) {
  if (a <= 0.004f) return; gfx_opacity_push(a);
  { static XLine xl; static WlSlot ws; /* a light line over it while a big library comes in (core/waitlines): the same place, nothing moves */
    xline_draw_w(&xl, xline_wait(&ws, (unsigned)(since * 1000), T("Signed in! Loading…"), 1, WL_SIGNIN, WL_ACT_NONE, 0), SB_W / 2, SB_H / 2 - 44, 32, 700, 0, WHITE_A(255), 0, ALIGN_CENTER); }
  float ly = SB_H / 2 - 44 + text_line_height(32) + 28, lx = SB_W / 2 - 190; gfx_rrect(lx, ly, 380, 4, 2, WHITE_A(31));
  gfx_clip_push(lx, ly, 380, 4); float ph = fmodf((float)(app_now() - since) / 1.25f, 1), p = ease_apply(EASE_IN_OUT, ph), sx = lx + 380 * 0.42f * (-1 + 3.4f * p);
  gfx_rrect_h(sx, ly, 380 * 0.21f, 4, 2, col_alpha(ACC2, 0), ACC2); gfx_rrect_h(sx + 380 * 0.21f, ly, 380 * 0.21f, 4, 2, ACC2, col_alpha(ACC2, 0)); gfx_clip_pop();
  gfx_opacity_pop();
}
Screen loginScreen = { enter, leave, key, tick, draw, NULL, NULL, text };
