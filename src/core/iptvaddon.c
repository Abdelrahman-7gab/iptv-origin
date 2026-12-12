/* See iptvaddon.h and docs/IPTV.md. The concept (an addon that turns an IPTV provider into Stremio catalogs) comes
   from IPTV-Stremio-Addon (Abdelrahman-7gab's fork of Inside4ndroid/IPTV-Stremio-Addon, MIT); this is a C port that
   runs on the TV, so servers that refuse cloud addresses answer it. Nothing here is compiled in the plain build. */
#if SB_IPTV
#include "core/iptvaddon.h"
#include "core/aioaddon.h"
#include "core/net.h"
#include "core/stremio.h"
#include "core/live.h"
#include "screens/board.h"
#include "platform/plat.h"
#include "cJSON.h"
#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <SDL2/SDL.h>

#define REFRESH_S (6 * 3600)
#define LIVE_TABS 60     /* tv catalogs at most (live.c keeps 64, the hub 70 tabs): the rest share "Other" */
#define PAGE_TV 200 /* channels per tv page (core/stremio.c reads at most 200 items of a further page: a bigger page lost the rest) */
#define IPAGE 100
#define SEARCH_MAX 40

/* ---- the lists, kept small: one string pool and 24-byte entries (tens of thousands of them) ---- */
enum { K_LIVE, K_VOD, K_SER, K_EP, NK }; /* K_EP: an M3U playlist's episodes (Xtream asks for them per series) */
typedef struct { uint32_t name, icon, extra; int32_t num, cat, t; } Ent; /* extra: live epg id or M3U url; vod container or url; num: the provider's id (M3U episode: season*1000+episode); cat: category (episode: its series); t: added */
typedef struct { Ent *v; int n, cap; } Arr;
typedef struct { char *p; size_t used, cap; Arr e[NK], c[3]; int type; long long at; unsigned sig; int *tabOf, ntab; } Db; /* c: categories (name; extra: the provider's category id) */
#define S(d, o) ((d)->p + (o))

static uint32_t put(Db *d, const char *s) {
  if (!s || !*s) return 0; size_t l = strlen(s) + 1;
  if (d->used + l > d->cap) { size_t nc = d->cap ? d->cap * 2 : 1 << 16; while (nc < d->used + l) nc *= 2; char *g = realloc(d->p, nc); if (!g) return 0; d->p = g; d->cap = nc; }
  if (!d->used) { d->p[0] = 0; d->used = 1; } /* (offset 0 is "") */
  uint32_t o = (uint32_t)d->used; memcpy(d->p + o, s, l); d->used += l; return o; }
static Ent *add(Arr *a) { if (a->n == a->cap) { int nc = a->cap ? a->cap * 2 : 256; Ent *g = realloc(a->v, sizeof *g * (size_t)nc); if (!g) return NULL; a->v = g; a->cap = nc; } Ent *e = &a->v[a->n++]; memset(e, 0, sizeof *e); return e; }
static void db_free(Db *d) { if (!d) return; free(d->p); for (int i = 0; i < NK; i++) free(d->e[i].v); for (int i = 0; i < 3; i++) free(d->c[i].v); free(d->tabOf); free(d); }
static unsigned fnv32(const char *s) { unsigned h = 2166136261u; for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u; return h; }
static unsigned long long fnv64(const char *s) { unsigned long long h = 1469598103934665603ULL; for (; s && *s; s++) h = (h ^ (unsigned char)*s) * 1099511628211ULL; return h; }

/* the live categories as the hub's tabs: each one with channels its own, past LIVE_TABS - 1 they share "Other" */
static void db_tabs(Db *d) {
  int nc = d->c[K_LIVE].n, *cnt = calloc((size_t)nc + 1, sizeof *cnt); free(d->tabOf); d->tabOf = calloc((size_t)nc + 1, sizeof(int)); d->ntab = 0; if (!cnt || !d->tabOf) { free(cnt); return; }
  for (int i = 0; i < d->e[K_LIVE].n; i++) { int c = d->e[K_LIVE].v[i].cat; if (c >= 0 && c < nc) cnt[c]++; }
  int ne = 0; for (int c = 0; c < nc; c++) if (cnt[c]) ne++;
  int k = 0; for (int c = 0; c < nc; c++) { if (!cnt[c]) { d->tabOf[c] = -1; continue; } d->tabOf[c] = ne > LIVE_TABS && k >= LIVE_TABS - 1 ? LIVE_TABS - 1 : k; if (k < LIVE_TABS) k++; }
  d->ntab = k; free(cnt); }
static const char *tab_name(const Db *d, int t) { if (d->ntab == LIVE_TABS && t == LIVE_TABS - 1) { int n = 0; for (int c = 0; c < d->c[K_LIVE].n; c++) if (d->tabOf[c] == t) n++; if (n > 1) return "Other"; }
  for (int c = 0; c < d->c[K_LIVE].n; c++) if (d->tabOf[c] == t) return S(d, d->c[K_LIVE].v[c].name); return "Live"; }

/* ---- a small JSON reader for the providers' long flat arrays (no tree: a list of 30 000 films stays a few MB) ---- */
typedef struct { const char *k; char *v; size_t cap; } JF;
static const char *ws(const char *p) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++; return p; }
static int hex4(const char *p, unsigned *v) { *v = 0; for (int i = 0; i < 4; i++) { char c = p[i]; int x = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; if (x < 0) return 0; *v = *v << 4 | (unsigned)x; } return 1; }
static const char *jstr(const char *p, char *out, size_t cap) { /* p at '"': decoded into out (cut at cap), past the closing quote */
  size_t n = 0; p++;
  while (*p && *p != '"') { unsigned c = (unsigned char)*p++;
    if (c == '\\' && *p) { char e = *p++;
      if (e == 'u') { if (!hex4(p, &c)) continue; p += 4;
        if (c >= 0xD800 && c < 0xDC00 && p[0] == '\\' && p[1] == 'u') { unsigned lo; if (hex4(p + 2, &lo) && lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); p += 6; } }
        char u[4]; int m = c < 0x80 ? (u[0] = (char)c, 1) : c < 0x800 ? (u[0] = (char)(0xC0 | c >> 6), u[1] = (char)(0x80 | (c & 63)), 2) : c < 0x10000 ? (u[0] = (char)(0xE0 | c >> 12), u[1] = (char)(0x80 | (c >> 6 & 63)), u[2] = (char)(0x80 | (c & 63)), 3) : (u[0] = (char)(0xF0 | c >> 18), u[1] = (char)(0x80 | (c >> 12 & 63)), u[2] = (char)(0x80 | (c >> 6 & 63)), u[3] = (char)(0x80 | (c & 63)), 4);
        if (out && n + (size_t)m < cap) { memcpy(out + n, u, (size_t)m); n += (size_t)m; } continue; }
      c = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : (unsigned char)e; }
    if (out && n + 1 < cap) out[n++] = (char)c; }
  if (out && cap) out[n] = 0; return *p ? p + 1 : p; }
static const char *jskip(const char *p) { p = ws(p);
  if (*p == '"') return jstr(p, NULL, 0);
  if (*p == '{' || *p == '[') { int dep = 0; while (*p) { if (*p == '"') { p = jstr(p, NULL, 0); continue; } if (*p == '{' || *p == '[') dep++; else if (*p == '}' || *p == ']') dep--; p++; if (!dep) break; } return p; }
  while (*p && *p != ',' && *p != '}' && *p != ']') p++; return p; }
static const char *jobj(const char *p, JF *f, int nf) { /* p at '{': the wanted keys' values as text ("" when absent or null); past the '}' */
  for (int i = 0; i < nf; i++) f[i].v[0] = 0;
  p = ws(p + 1);
  while (*p && *p != '}') { char k[48]; if (*p != '"') return NULL; p = ws(jstr(p, k, sizeof k)); if (*p != ':') return NULL; p = ws(p + 1);
    int hit = -1; for (int i = 0; i < nf && hit < 0; i++) if (!strcmp(k, f[i].k)) hit = i;
    if (hit >= 0 && *p == '"') p = jstr(p, f[hit].v, f[hit].cap);
    else if (hit >= 0 && *p != '{' && *p != '[') { const char *e = jskip(p); size_t l = (size_t)(e - p); while (l && (p[l - 1] == ' ' || p[l - 1] == '\n' || p[l - 1] == '\r')) l--; if (l >= f[hit].cap) l = f[hit].cap - 1; if (l == 4 && !strncmp(p, "null", 4)) l = 0; memcpy(f[hit].v, p, l); f[hit].v[l] = 0; p = e; }
    else p = jskip(p);
    p = ws(p); if (*p == ',') p = ws(p + 1); }
  return *p ? p + 1 : NULL; }
static int jrows(const char *b, JF *f, int nf, void (*row)(void *, JF *), void *ud) { /* each object of a top-level array; -1 when it is not one */
  const char *p = ws(b); if (*p != '[') return -1; p = ws(p + 1); int n = 0;
  while (*p && *p != ']') { if (*p == '{') { p = jobj(p, f, nf); if (!p) return n ? n : -1; row(ud, f); n++; } else p = jskip(p); p = ws(p); if (*p == ',') p = ws(p + 1); }
  return n; }

/* ---- the provider's details ---- */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static IptvConf conf; static int confOk = -1; /* -1 not read yet */
static Db *db; static int fetching, cacheTried; static double lastFail;
static void cpath(char *o, size_t n, const char *f) { snprintf(o, n, "%s/%s", plat_data_dir(), f); }
static unsigned conf_sig(const IptvConf *c) { char b[2048]; snprintf(b, sizeof b, "%d\n%s\n%s\n%s\n%s", c->type, c->type == IPTV_XTREAM ? c->server : "", c->type == IPTV_XTREAM ? c->user : "", c->type == IPTV_XTREAM ? c->pass : "", c->type == IPTV_M3U ? c->url : ""); return fnv32(b); }
static int conf_valid(const IptvConf *c) { return c->type == IPTV_M3U ? c->url[0] != 0 : c->server[0] && c->user[0] && c->pass[0]; }
static void conf_read_locked(void) {
  if (confOk >= 0) return; confOk = 0; memset(&conf, 0, sizeof conf); char p[1200]; cpath(p, sizeof p, "iptv.json");
  FILE *f = fopen(p, "rb"); if (!f) return; char b[8192]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
  cJSON *j = cJSON_Parse(b); if (!j) return;
  const char *ty = cJSON_GetStringValue(cJSON_GetObjectItem(j, "type")); conf.type = ty && !strcmp(ty, "m3u") ? IPTV_M3U : IPTV_XTREAM;
  struct { const char *k; char *v; size_t c; } F[] = { { "server", conf.server, sizeof conf.server }, { "user", conf.user, sizeof conf.user }, { "pass", conf.pass, sizeof conf.pass }, { "url", conf.url, sizeof conf.url }, { "epg", conf.epg, sizeof conf.epg } };
  for (size_t i = 0; i < sizeof F / sizeof *F; i++) { const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, F[i].k)); if (v) snprintf(F[i].v, F[i].c, "%s", v); }
  cJSON_Delete(j); confOk = conf_valid(&conf); }
int iptv_conf_get(IptvConf *out) { pthread_mutex_lock(&mu); conf_read_locked(); *out = conf; int ok = confOk; pthread_mutex_unlock(&mu); return ok; }
static void conf_write(const IptvConf *c) { /* only on this TV, readable by the app alone */
  char p[1200], t[1210]; cpath(p, sizeof p, "iptv.json"); snprintf(t, sizeof t, "%s.tmp", p);
  cJSON *j = cJSON_CreateObject(); cJSON_AddStringToObject(j, "type", c->type == IPTV_M3U ? "m3u" : "xtream"); cJSON_AddStringToObject(j, "server", c->server); cJSON_AddStringToObject(j, "user", c->user);
  cJSON_AddStringToObject(j, "pass", c->pass); cJSON_AddStringToObject(j, "url", c->url); cJSON_AddStringToObject(j, "epg", c->epg);
  char *s = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (!s) return;
  int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd >= 0) { fchmod(fd, 0600); ssize_t w = write(fd, s, strlen(s)); close(fd); if (w == (ssize_t)strlen(s)) rename(t, p); else unlink(t); }
  memset(s, 0, strlen(s)); free(s); }

/* ---- fetching ---- */
static void enc(const char *s, char *o, size_t cap) { size_t n = 0; for (; *s && n + 4 < cap; s++) { unsigned char c = (unsigned char)*s; if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o[n++] = (char)c; else n += (size_t)snprintf(o + n, cap - n, "%%%02X", c); } o[n] = 0; }
static void base_of(const IptvConf *c, char *o, size_t cap) { const char *s = c->server; while (*s == ' ') s++; snprintf(o, cap, "%s%s", strstr(s, "://") ? "" : "http://", s); size_t n = strlen(o); while (n && (o[n - 1] == '/' || o[n - 1] == ' ')) o[--n] = 0;
  char *q = strstr(o, "/player_api.php"); if (!q) q = strstr(o, "/get.php"); if (q) *q = 0; } /* (an address pasted with the API's page in it) */
static char *api(const IptvConf *c, const char *action, const char *more, int *st, size_t *len, int timeoutMs) {
  char b[600], u[400], p[400], url[2048]; base_of(c, b, sizeof b); enc(c->user, u, sizeof u); enc(c->pass, p, sizeof p);
  snprintf(url, sizeof url, "%s/player_api.php?username=%s&password=%s%s%s%s", b, u, p, action ? "&action=" : "", action ? action : "", more ? more : "");
  char *r = (char *)net_fetch_sync(url, len, st, timeoutMs); memset(url, 0, sizeof url); memset(p, 0, sizeof p); return r; }
static void say(char *err, size_t cap, int st, const char *what) {
  if (!st) snprintf(err, cap, "No answer from the server (%s).", what);
  else if (st == 401 || st == 403) snprintf(err, cap, "The server refused the user name or password (%d).", st);
  else snprintf(err, cap, "The server answered %d (%s).", st, what); }
static __thread char vbuf[6][1024];
typedef struct { Db *d; int kind; int *H, hn, unc; JF *f; } Ctx;
static int cat_find(Ctx *x, const char *id) { if (!id[0] || !x->H) return -1; unsigned h = fnv32(id) & (unsigned)(x->hn - 1); Arr *c = &x->d->c[x->kind];
  while (x->H[h] >= 0) { if (!strcmp(S(x->d, c->v[x->H[h]].extra), id)) return x->H[h]; h = (h + 1) & (unsigned)(x->hn - 1); } return -1 - (int)h; }
static int cat_add(Ctx *x, const char *id, const char *name) { Arr *c = &x->d->c[x->kind]; if (c->n >= x->hn / 2) return -1; int f = cat_find(x, id); if (f >= 0) return f;
  Ent *e = add(c); if (!e) return -1; e->name = put(x->d, name[0] ? name : "Uncategorized"); e->extra = put(x->d, id); if (f < 0 && id[0]) x->H[-1 - f] = c->n - 1; return c->n - 1; }
static int unc(Ctx *x) { if (x->unc < 0) { Ent *e = add(&x->d->c[x->kind]); if (e) { e->name = put(x->d, "Uncategorized"); x->unc = x->d->c[x->kind].n - 1; } } return x->unc; }
static void row_cat(void *ud, JF *f) { Ctx *x = ud; cat_add(x, f[0].v, f[1].v); }
static void row_ent(void *ud, JF *f) { /* id, name, icon, category_id, extra, added */
  Ctx *x = ud; if (!f[1].v[0]) return; Ent *e = add(&x->d->e[x->kind]); if (!e) return;
  e->num = atoi(f[0].v); e->name = put(x->d, f[1].v); e->icon = put(x->d, f[2].v); e->extra = put(x->d, f[4].v); e->t = (int32_t)atol(f[5].v);
  int c = cat_find(x, f[3].v); e->cat = c >= 0 ? c : unc(x); }
static int x_list(const IptvConf *c, Db *d, int kind, const char *catAction, const char *action, const char *idk, const char *iconk, const char *extrak, const char *addk, char *err, size_t ecap) {
  int st; size_t len; char *b = api(c, catAction, NULL, &st, &len, 30000);
  Ctx x = { d, kind, NULL, 0, -1, NULL }; JF cf[2] = { { "category_id", vbuf[0], sizeof vbuf[0] }, { "category_name", vbuf[1], sizeof vbuf[1] } };
  x.hn = 1024; while (x.hn < (int)(len / 40)) x.hn <<= 1; x.H = malloc(sizeof(int) * (size_t)x.hn); if (!x.H) { free(b); return 0; } for (int i = 0; i < x.hn; i++) x.H[i] = -1;
  if (b) jrows(b, cf, 2, row_cat, &x); free(b); /* (no categories: every entry "Uncategorized") */
  b = api(c, action, NULL, &st, &len, 300000); /* (a big provider builds its series list slowly: 90 s was not enough) */ if (!b) { free(x.H); say(err, ecap, st, action); return 0; }
  JF ef[6] = { { idk, vbuf[0], 32 }, { "name", vbuf[1], sizeof vbuf[1] }, { iconk, vbuf[2], sizeof vbuf[2] }, { "category_id", vbuf[3], 64 }, { extrak, vbuf[4], 256 }, { addk, vbuf[5], 32 } };
  int n = jrows(b, ef, 6, row_ent, &x); free(b); free(x.H);
  if (n < 0) { snprintf(err, ecap, "The server's answer is not a list (%s).", action); return 0; }
  return 1; }
static int cmp_new(const void *a, const void *b) { const Ent *x = a, *y = b; return y->t > x->t ? 1 : y->t < x->t ? -1 : 0; }
static int x_fetch(const IptvConf *c, Db *d, char *err, size_t ecap, int series) {
  int st; size_t len; char *b = api(c, NULL, NULL, &st, &len, 20000); if (!b) { say(err, ecap, st, "sign-in"); return 0; }
  cJSON *j = cJSON_Parse(b); free(b); cJSON *ui = cJSON_GetObjectItem(j, "user_info"), *au = cJSON_GetObjectItem(ui, "auth");
  int auth = cJSON_IsNumber(au) ? au->valueint : cJSON_IsString(au) ? atoi(au->valuestring) : cJSON_IsBool(au) ? cJSON_IsTrue(au) : -1;
  const char *ss = cJSON_GetStringValue(cJSON_GetObjectItem(ui, "status")); int expired = ss && strcasecmp(ss, "Active") && *ss;
  cJSON_Delete(j);
  if (auth == 0) { snprintf(err, ecap, "Wrong user name or password."); return 0; }
  if (auth < 0) { snprintf(err, ecap, "That is not an Xtream Codes server (no user info)."); return 0; }
  if (expired) { snprintf(err, ecap, "The provider says this account is not active (%s).", ss ? "status" : "?"); return 0; }
  if (!x_list(c, d, K_LIVE, "get_live_categories", "get_live_streams", "stream_id", "stream_icon", "epg_channel_id", "added", err, ecap)) return 0;
  char e2[200]; /* films and series are optional: a provider without them still has its channels */
  if (!x_list(c, d, K_VOD, "get_vod_categories", "get_vod_streams", "stream_id", "stream_icon", "container_extension", "added", e2, sizeof e2)) fprintf(stderr, "[iptv] no films: %s\n", e2);
  if (series && !x_list(c, d, K_SER, "get_series_categories", "get_series", "series_id", "cover", "plot_none", "last_modified", e2, sizeof e2)) fprintf(stderr, "[iptv] no series: %s\n", e2);
  qsort(d->e[K_VOD].v, (size_t)d->e[K_VOD].n, sizeof(Ent), cmp_new); qsort(d->e[K_SER].v, (size_t)d->e[K_SER].n, sizeof(Ent), cmp_new); /* (newest first, as the reference addon) */
  return 1; }

/* M3U: #EXTINF lines with tvg-logo and group-title; films and series told apart as the reference's directProvider does,
   except that a channel ending in HD / FHD / 4K is not taken for a film (most channels do) and the address decides first */
static void attr(const char *h, const char *key, char *o, size_t cap) { o[0] = 0; size_t kl = strlen(key);
  for (const char *p = h; (p = strstr(p, key)); p += kl) if ((p == h || p[-1] == ' ') && p[kl] == '=' && p[kl + 1] == '"') { const char *s = p + kl + 2, *e = strchr(s, '"'); if (!e) return; size_t l = (size_t)(e - s); if (l >= cap) l = cap - 1; memcpy(o, s, l); o[l] = 0; return; } }
static int se_of(const char *n, int *s, int *e, const char **at) { /* SxxEyy, "Season x ... Episode y"; at: where the show's name ends */
  for (const char *p = n; *p; p++) { if ((*p == 'S' || *p == 's') && (p == n || !isalnum((unsigned char)p[-1])) && isdigit((unsigned char)p[1])) { const char *q = p + 1; int a = 0; while (isdigit((unsigned char)*q) && q - p < 4) a = a * 10 + *q++ - '0';
        if ((*q == 'E' || *q == 'e') && isdigit((unsigned char)q[1])) { int b = 0; q++; while (isdigit((unsigned char)*q)) b = b * 10 + *q++ - '0'; *s = a; *e = b; *at = p; return 1; } } }
  const char *p = strcasestr(n, "season"); if (p) { *s = atoi(p + 6 + (p[6] == ' ')); const char *q = strcasestr(p, "episode"); int ep = q ? atoi(q + 7 + (q[7] == ' ')) : 0; if (!q && (q = strcasestr(p, " ep"))) ep = atoi(q + 3 + (q[3] == ' ')); *e = ep; *at = p; return *s > 0; }
  return 0; }
static int m_kind(const char *name, const char *group, const char *url) {
  if (strstr(url, "/movie/")) return K_VOD; if (strstr(url, "/series/")) return K_EP; if (strstr(url, "/live/")) return K_LIVE;
  int s, e; const char *at; if (strcasestr(group, "series") || strcasestr(group, "show") || se_of(name, &s, &e, &at)) return K_EP;
  if (strcasestr(group, "movie") || strcasestr(group, "vod") || strcasestr(group, "film") || strcasestr(name, "movie")) return K_VOD;
  const char *q = strchr(url, '?'), *dot = NULL; for (const char *p = url; *p && (!q || p < q); p++) if (*p == '.') dot = p; else if (*p == '/') dot = NULL;
  if (dot && (!strncasecmp(dot, ".mp4", 4) || !strncasecmp(dot, ".mkv", 4) || !strncasecmp(dot, ".avi", 4) || !strncasecmp(dot, ".mov", 4))) return K_VOD;
  return K_LIVE; }
static int m_fetch(const IptvConf *c, Db *d, char *err, size_t ecap) {
  int st; size_t len; char *b = (char *)net_fetch_sync(c->url, &len, &st, 120000); if (!b) { say(err, ecap, st, "playlist"); return 0; }
  if (!strstr(b, "#EXTINF")) { free(b); snprintf(err, ecap, "That address is not an M3U playlist."); return 0; }
  int lines = 0; for (const char *p = b; (p = strstr(p, "#EXTINF")); p += 7) lines++;
  Ctx cx[3]; int hn = 1024; while (hn < lines * 2) hn <<= 1;
  int *SH = malloc(sizeof(int) * (size_t)hn); /* the series by name */ for (int k = 0; k < 3; k++) { cx[k] = (Ctx){ d, k, malloc(sizeof(int) * (size_t)hn), hn, -1, NULL }; }
  if (!SH || !cx[0].H || !cx[1].H || !cx[2].H) { free(SH); for (int k = 0; k < 3; k++) free(cx[k].H); free(b); snprintf(err, ecap, "Out of memory."); return 0; }
  for (int i = 0; i < hn; i++) SH[i] = cx[0].H[i] = cx[1].H[i] = cx[2].H[i] = -1;
  char name[512], logo[1024], group[256], hdr[2048]; int have = 0;
  for (char *ln = b, *nx; ln && *ln; ln = nx) { nx = strchr(ln, '\n'); if (nx) *nx++ = 0; size_t l = strlen(ln); while (l && (ln[l - 1] == '\r' || ln[l - 1] == ' ')) ln[--l] = 0; while (*ln == ' ') ln++;
    if (!strncmp(ln, "#EXTINF:", 8)) { const char *p = ln + 8; int q = 0; for (; *p; p++) { if (*p == '"') q = !q; else if (*p == ',' && !q) break; }
      snprintf(hdr, sizeof hdr, "%.*s", (int)(p - ln), ln); snprintf(name, sizeof name, "%s", *p ? p + 1 : ""); { char *t = name; while (*t == ' ') t++; memmove(name, t, strlen(t) + 1); }
      attr(hdr, "tvg-logo", logo, sizeof logo); attr(hdr, "group-title", group, sizeof group); if (!name[0]) attr(hdr, "tvg-name", name, sizeof name); have = name[0] != 0; continue; }
    if (!*ln || *ln == '#' || !have) continue; have = 0;
    int k = m_kind(name, group, ln); int ck = k == K_EP ? K_SER : k; int cat = group[0] ? cat_add(&cx[ck], group, group) : unc(&cx[ck]); if (cat < 0) cat = unc(&cx[ck]);
    if (k != K_EP) { Ent *e = add(&d->e[k]); if (!e) break; e->name = put(d, name); e->icon = put(d, logo); e->extra = put(d, ln); e->cat = cat; continue; }
    int s = 1, ep = 0; const char *at = NULL; char base[512]; if (!se_of(name, &s, &ep, &at)) { s = 1; ep = 0; } snprintf(base, sizeof base, "%.*s", at ? (int)(at - name) : (int)strlen(name), name);
    { size_t bl = strlen(base); while (bl && strchr(" -._|:", base[bl - 1])) base[--bl] = 0; if (!bl) snprintf(base, sizeof base, "%s", name); }
    unsigned h = fnv32(base) & (unsigned)(hn - 1); int si = -1; while (SH[h] >= 0) { if (!strcmp(S(d, d->e[K_SER].v[SH[h]].name), base)) { si = SH[h]; break; } h = (h + 1) & (unsigned)(hn - 1); }
    if (si < 0) { Ent *se = add(&d->e[K_SER]); if (!se) break; se->name = put(d, base); se->icon = put(d, logo); se->cat = cat; si = d->e[K_SER].n - 1; SH[h] = si; }
    Ent *e = add(&d->e[K_EP]); if (!e) break; int nth = ++d->e[K_SER].v[si].t; /* (t: the series' episodes so far, for one with no number) */
    e->name = put(d, name); e->icon = put(d, logo); e->extra = put(d, ln); e->cat = si; e->num = s * 1000 + (ep ? ep : nth); }
  free(SH); for (int k = 0; k < 3; k++) free(cx[k].H); free(b);
  if (!d->e[K_LIVE].n && !d->e[K_VOD].n && !d->e[K_SER].n) { snprintf(err, ecap, "The playlist has no entries."); return 0; }
  return 1; }

/* ---- the disk copy: the pool and the entries as they are in memory ---- */
static void cache_write(const Db *d) {
  char p[1200], t[1210]; cpath(p, sizeof p, "iptv.cache"); snprintf(t, sizeof t, "%s.tmp", p);
  int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd < 0) return; FILE *f = fdopen(fd, "wb"); if (!f) { close(fd); return; }
  int ok = fwrite("IPTV2", 1, 6, f) == 6 && fwrite(&d->type, sizeof d->type, 1, f) && fwrite(&d->at, sizeof d->at, 1, f) && fwrite(&d->sig, sizeof d->sig, 1, f) && fwrite(&d->used, sizeof d->used, 1, f) && fwrite(d->p, 1, d->used, f) == d->used;
  for (int i = 0; i < NK + 3 && ok; i++) { const Arr *a = i < NK ? &d->e[i] : &d->c[i - NK]; ok = fwrite(&a->n, sizeof a->n, 1, f) && (!a->n || fwrite(a->v, sizeof(Ent), (size_t)a->n, f) == (size_t)a->n); }
  ok = !fclose(f) && ok; if (ok) rename(t, p); else unlink(t); }
static Db *cache_read(unsigned sig) {
  char p[1200]; cpath(p, sizeof p, "iptv.cache"); FILE *f = fopen(p, "rb"); if (!f) return NULL; Db *d = calloc(1, sizeof *d); char mg[6]; int ok = d != NULL;
  ok = ok && fread(mg, 1, 6, f) == 6 && (!memcmp(mg, "IPTV2", 6) || !memcmp(mg, "IPTV1", 6)) && fread(&d->type, sizeof d->type, 1, f) && fread(&d->at, sizeof d->at, 1, f) && fread(&d->sig, sizeof d->sig, 1, f) && d->sig == sig && fread(&d->used, sizeof d->used, 1, f) && d->used < (1u << 30);
  if (ok) { d->cap = d->used; d->p = malloc(d->used ? d->used : 1); ok = d->p && fread(d->p, 1, d->used, f) == d->used; }
  for (int i = 0; i < NK + 3 && ok; i++) { Arr *a = i < NK ? &d->e[i] : &d->c[i - NK]; ok = fread(&a->n, sizeof a->n, 1, f) && a->n >= 0 && a->n < (1 << 22); if (!ok || !a->n) continue;
    a->cap = a->n; a->v = malloc(sizeof(Ent) * (size_t)a->n); ok = a->v && fread(a->v, sizeof(Ent), (size_t)a->n, f) == (size_t)a->n;
    for (int k = 0; ok && k < a->n; k++) ok = a->v[k].name < d->used && a->v[k].icon < d->used && a->v[k].extra < d->used; }
  fclose(f); if (!ok) { db_free(d); return NULL; } if (mg[4] == '1') d->at = 0; /* (0.2.1 and older could keep a copy without its series: shown, and fetched again now) */ db_tabs(d); return d; }

/* a fetch of c's lists (blocking: a background thread) */
static Db *fetch(const IptvConf *c, char *err, size_t ecap, int series) { /* series 0: channels and films only (the sign-in's test: quick), a full fetch follows */
  Db *d = calloc(1, sizeof *d); if (!d) return NULL; d->type = c->type; d->sig = conf_sig(c); put(d, "x"); d->used = 1; /* (offset 0: "") */
  double t0 = SDL_GetTicks() / 1000.0; int ok = c->type == IPTV_M3U ? m_fetch(c, d, err, ecap) : x_fetch(c, d, err, ecap, series);
  if (!ok) { db_free(d); fprintf(stderr, "[iptv] fetch failed (%s): %s\n", c->type == IPTV_M3U ? "M3U" : "Xtream", err); return NULL; }
  d->at = series || c->type == IPTV_M3U ? (long long)time(NULL) : 0; db_tabs(d); /* (at 0: not complete, fetched again at the next start) */
  size_t mem = d->cap; for (int i = 0; i < NK; i++) mem += sizeof(Ent) * (size_t)d->e[i].cap;
  fprintf(stderr, "[iptv] %s lists: %d channels in %d tabs, %d films, %d series, %d episodes (%.1f s, %.1f MB kept)\n", c->type == IPTV_M3U ? "M3U" : "Xtream", d->e[K_LIVE].n, d->ntab, d->e[K_VOD].n, d->e[K_SER].n, d->e[K_EP].n, SDL_GetTicks() / 1000.0 - t0, mem / 1048576.0);
  return d; }

/* the lists changed: the addon's manifest again (its catalogs follow the categories), the channels, Home */
static void on_synced(int changed, void *ud) { (void)ud; live_refresh(1); board_invalidate();
#if SB_IPTVONLY
#ifdef SB_PHONE
  if (changed > 0) app_refresh_boards(); /* (the phone's Home: its rows made again in place) */
#else
  if (changed > 0) { extern void board_addons_changed(void), board_refresh_current(void); board_addons_changed(); board_refresh_current(); } /* (IPTV Origin: the groups are the rows: Movies and Series made again with them) */
#endif
#endif
}
static void changed_main(void) { sb_sync_addons(on_synced, NULL); }
typedef struct { IptvConf c; Db *d; int test; char err[256]; void (*done)(int, int, int, int, const char *, void *); void *ud; } Job;
static void job_work(void *ud) { Job *j = ud; j->d = fetch(&j->c, j->err, sizeof j->err, !j->test); if (j->d) cache_write(j->d); }
static void start_locked(int test, void (*done)(int, int, int, int, const char *, void *), void *ud);
static void job_done(void *ud) { Job *j = ud; int n[3] = { 0, 0, 0 }, in = 0;
  pthread_mutex_lock(&mu); fetching = 0;
  if (j->d && j->d->sig == conf_sig(&conf) && confOk > 0) { for (int i = 0; i < 3; i++) n[i] = j->d->e[i].n; db_free(db); db = j->d; j->d = NULL; in = 1; } else lastFail = SDL_GetTicks() / 1000.0;
  if (in && j->test && conf.type == IPTV_XTREAM) start_locked(0, NULL, NULL); /* the test fetched no series: everything now, in the background */
  pthread_mutex_unlock(&mu);
  if (j->done) j->done(in, n[0], n[1], n[2], j->err[0] ? j->err : in ? "" : "The provider changed while testing.", j->ud);
  if (!j->err[0] || j->test) changed_main();
  db_free(j->d); memset(&j->c, 0, sizeof j->c); free(j); }
static void start_locked(int test, void (*done)(int, int, int, int, const char *, void *), void *ud) { /* under mu */
  if (fetching && !test) return; Job *j = calloc(1, sizeof *j); if (!j) return; j->c = conf; j->test = test; j->done = done; j->ud = ud; fetching = 1; aio_bg(job_work, job_done, j); }
static void cache_drop(void) { char p[1200]; cpath(p, sizeof p, "iptv.cache"); unlink(p); }
void iptv_save_test(const IptvConf *c, void (*done)(int, int, int, int, const char *, void *), void *ud) {
  pthread_mutex_lock(&mu); conf = *c; confOk = conf_valid(&conf); conf_write(&conf); db_free(db); db = NULL; cache_drop(); cacheTried = 1;
  if (confOk) start_locked(1, done, ud); pthread_mutex_unlock(&mu);
  fprintf(stderr, "[iptv] provider saved (%s)\n", c->type == IPTV_M3U ? "M3U" : "Xtream");
  if (!confOk && done) done(0, 0, 0, 0, c->type == IPTV_M3U ? "Type the playlist's address." : "Type the server, user name and password.", ud); }
void iptv_conf_remove(void) {
  char p[1200]; cpath(p, sizeof p, "iptv.json");
  pthread_mutex_lock(&mu); memset(&conf, 0, sizeof conf); confOk = 0; db_free(db); db = NULL; unlink(p); cache_drop(); pthread_mutex_unlock(&mu);
  fprintf(stderr, "[iptv] provider removed\n"); changed_main(); }
int iptv_bar_state(long long *at) { pthread_mutex_lock(&mu); conf_read_locked(); int st = confOk > 0 ? (fetching ? 1 : 0) : -1; *at = db ? (long long)db->at : 0; pthread_mutex_unlock(&mu); return st; }
void iptv_refresh(void) { pthread_mutex_lock(&mu); conf_read_locked(); if (confOk > 0) start_locked(0, NULL, NULL); pthread_mutex_unlock(&mu); }
int iptv_counts(int *l, int *v, int *s) { pthread_mutex_lock(&mu); int r = db ? 1 : fetching ? -1 : 0; *l = db ? db->e[K_LIVE].n : 0; *v = db ? db->e[K_VOD].n : 0; *s = db ? db->e[K_SER].n : 0; if (db && fetching) r = -1; pthread_mutex_unlock(&mu); return r; }
/* under mu: the lists in memory, else the disk copy, and a fetch when they are old or missing */
static void ensure_locked(void) {
  conf_read_locked(); if (confOk <= 0) return;
  if (!db && !cacheTried) { cacheTried = 1; db = cache_read(conf_sig(&conf)); if (db) fprintf(stderr, "[iptv] lists from the disk copy: %d channels, %d films, %d series\n", db->e[K_LIVE].n, db->e[K_VOD].n, db->e[K_SER].n); }
  double now = SDL_GetTicks() / 1000.0; if (!fetching && (!db || time(NULL) - db->at > REFRESH_S) && (lastFail == 0 || now - lastFail > 600)) start_locked(0, NULL, NULL); }

/* ---- the addon ---- */
static void pct_decode(char *s) { char *o = s; for (; *s; s++) { if (*s == '%' && s[1] && s[2]) { char h[3] = { s[1], s[2], 0 }; *o++ = (char)strtol(h, NULL, 16); s += 2; } else if (*s == '+') *o++ = ' '; else *o++ = *s; } *o = 0; }
static void extra_get(const char *ex, const char *key, char *out, size_t cap) { out[0] = 0; size_t kl = strlen(key);
  for (const char *p = ex; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) if (!strncmp(p, key, kl) && p[kl] == '=') { size_t l = strcspn(p + kl + 1, "&"); if (l >= cap) l = cap - 1; memcpy(out, p + kl + 1, l); out[l] = 0; pct_decode(out); return; } }
static void add_str(cJSON *o, const char *k, const char *v) { if (v && *v) cJSON_AddStringToObject(o, k, v); }
static const char *ext_ok(const char *e) { static __thread char b[8]; size_t n = 0; for (; e && *e && n < 6; e++) if (isalnum((unsigned char)*e)) b[n++] = (char)tolower((unsigned char)*e); b[n] = 0; return n ? b : "mp4"; }
static const char *const TY[NK] = { "tv", "movie", "series", "series" };
static void ent_id(const Db *d, int k, const Ent *e, char *o, size_t cap) {
  static const char L[] = "lvsf";
  if (d->type == IPTV_XTREAM) { if (k == K_VOD) snprintf(o, cap, "iptv_v%d.%s", e->num, ext_ok(S(d, e->extra))); else snprintf(o, cap, "iptv_%c%d", L[k], e->num); }
  else snprintf(o, cap, "iptv_%ch%016llx", L[k], fnv64(S(d, k == K_SER ? e->name : e->extra))); }
static int year_of(const char *n) { const char *p = strchr(n, '('); while (p) { int y = atoi(p + 1); if (y > 1900 && y < 2100 && p[5] == ')') return y; p = strchr(p + 1, '('); } return 0; }
static cJSON *meta_min(const Db *d, int k, const Ent *e) {
  cJSON *m = cJSON_CreateObject(); char id[96]; ent_id(d, k, e, id, sizeof id); cJSON_AddStringToObject(m, "id", id); cJSON_AddStringToObject(m, "type", TY[k]); cJSON_AddStringToObject(m, "name", S(d, e->name));
  add_str(m, "poster", S(d, e->icon)); if (k == K_LIVE) add_str(m, "logo", S(d, e->icon));
  int y = year_of(S(d, e->name)); if (y) { char b[8]; snprintf(b, sizeof b, "%d", y); cJSON_AddStringToObject(m, "releaseInfo", b); }
  return m; }
static int find(const Db *d, int k, const char *id, int *at) { /* an entry by its id */
  char b[96]; for (int i = 0; i < d->e[k].n; i++) { ent_id(d, k, &d->e[k].v[i], b, sizeof b); if (!strcmp(b, id)) { *at = i; return 1; } } return 0; }
#if SB_IPTVONLY
/* IPTV Origin: each film and series category of the provider is a catalog of its own (a row on Movies or Series).
   rank[c]: the category's place among those with entries; past GROUPS - 1 they share one "Other" catalog (the board
   holds 127 rows: films and series take at most 60 each). Returns how many catalogs */
#define GROUPS 60
static int grp_rank(const Db *d, int k, int *rank) {
  int nc = d->c[k].n, *cnt = calloc((size_t)nc + 1, sizeof *cnt), r = 0; if (!cnt) return 0;
  for (int i = 0; i < d->e[k].n; i++) { int c = d->e[k].v[i].cat; if (c >= 0 && c < nc) cnt[c]++; }
  int ne = 0; for (int c = 0; c < nc; c++) if (cnt[c]) ne++;
  for (int c = 0; c < nc; c++) { if (!cnt[c]) { rank[c] = -1; continue; } rank[c] = ne > GROUPS && r >= GROUPS - 1 ? GROUPS - 1 : r; if (r < GROUPS) r++; }
  free(cnt); return r; }
static void grp_catalogs(const Db *d, cJSON *cats) {
  for (int k = K_VOD; k <= K_SER; k++) { int nc = d->c[k].n, *rank = calloc((size_t)nc + 1, sizeof *rank); if (!rank) continue; int ng = grp_rank(d, k, rank);
    for (int g = 0; g < ng; g++) { const char *nm = NULL; int many = 0; for (int c = 0; c < nc; c++) if (rank[c] == g) { if (nm) many = 1; else nm = S(d, d->c[k].v[c].name); }
      cJSON *c = cJSON_CreateObject(); char id[16]; snprintf(id, sizeof id, "%c%d", k == K_VOD ? 'v' : 's', g); cJSON_AddStringToObject(c, "type", TY[k]); cJSON_AddStringToObject(c, "id", id);
      cJSON_AddStringToObject(c, "name", many ? "Other" : nm && *nm ? nm : k == K_VOD ? "Movies" : "Series");
      cJSON *ex = cJSON_AddArrayToObject(c, "extra"), *sk = cJSON_CreateObject(); cJSON_AddStringToObject(sk, "name", "skip"); cJSON_AddItemToArray(ex, sk); cJSON_AddItemToArray(cats, c); }
    free(rank); } }
#endif
static cJSON *manifest(const Db *d) {
  cJSON *m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "id", "iptv.native"); cJSON_AddStringToObject(m, "version", "1.0.0"); cJSON_AddStringToObject(m, "name", "IPTV");
  cJSON_AddStringToObject(m, "description", "Your IPTV provider, fetched by this TV");
  cJSON *r = cJSON_AddArrayToObject(m, "resources"), *ty = cJSON_AddArrayToObject(m, "types"), *pf = cJSON_AddArrayToObject(m, "idPrefixes"), *cats = cJSON_AddArrayToObject(m, "catalogs");
  const char *R[] = { "catalog", "meta", "stream" }; for (int i = 0; i < 3; i++) cJSON_AddItemToArray(r, cJSON_CreateString(R[i]));
  for (int i = 0; i < 3; i++) cJSON_AddItemToArray(ty, cJSON_CreateString(TY[i])); cJSON_AddItemToArray(pf, cJSON_CreateString("iptv_"));
#if SB_IPTVONLY
  if (d) grp_catalogs(d, cats);
  for (int k = K_VOD; 0; k++) {
#else
  for (int k = K_VOD; d && k <= K_SER; k++) { if (!d->e[k].n) continue; /* films and series: one row each, the provider's categories as genres */
#endif
    cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", TY[k]); cJSON_AddStringToObject(c, "id", k == K_VOD ? "vod" : "ser"); cJSON_AddStringToObject(c, "name", "IPTV");
    cJSON *ex = cJSON_AddArrayToObject(c, "extra"), *g = cJSON_CreateObject(), *o = cJSON_AddArrayToObject(g, "options"); cJSON_AddStringToObject(g, "name", "genre"); cJSON_AddBoolToObject(g, "isRequired", 0);
    for (int i = 0; i < d->c[k].n; i++) cJSON_AddItemToArray(o, cJSON_CreateString(S(d, d->c[k].v[i].name)));
    cJSON_AddItemToArray(ex, g); cJSON *sk = cJSON_CreateObject(); cJSON_AddStringToObject(sk, "name", "skip"); cJSON_AddItemToArray(ex, sk); cJSON_AddItemToArray(cats, c); }
  for (int t = 0; d && t < d->ntab; t++) { cJSON *c = cJSON_CreateObject(); char id[16]; snprintf(id, sizeof id, "l%d", t); cJSON_AddStringToObject(c, "type", "tv"); cJSON_AddStringToObject(c, "id", id); cJSON_AddStringToObject(c, "name", tab_name(d, t));
    cJSON *ex = cJSON_AddArrayToObject(c, "extra"), *sk = cJSON_CreateObject(); cJSON_AddStringToObject(sk, "name", "skip"); cJSON_AddItemToArray(ex, sk); cJSON_AddItemToArray(cats, c); }
  for (int k = 0; k < 3; k++) { cJSON *c = cJSON_CreateObject(); cJSON_AddStringToObject(c, "type", TY[k]); cJSON_AddStringToObject(c, "id", "search"); cJSON_AddStringToObject(c, "name", "IPTV");
    cJSON *ex = cJSON_AddArrayToObject(c, "extra"), *se = cJSON_CreateObject(); cJSON_AddStringToObject(se, "name", "search"); cJSON_AddBoolToObject(se, "isRequired", 1); cJSON_AddItemToArray(ex, se); cJSON_AddItemToArray(cats, c); }
  return m; }
static cJSON *catalog(const Db *d, const char *type, const char *cid, const char *ex, int *st) {
  cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "metas"); cJSON_AddNumberToObject(o, "cacheMaxAge", 0); if (!d) return o;
  char v[256], sk[16]; extra_get(ex, "skip", sk, sizeof sk); int skip = atoi(sk), n = 0, seen = 0, more = 0;
  if (!strcmp(cid, "search")) { extra_get(ex, "search", v, sizeof v); if (strlen(v) < 2) return o; int k = !strcmp(type, "tv") ? K_LIVE : !strcmp(type, "movie") ? K_VOD : K_SER;
    for (int i = 0; i < d->e[k].n && n < SEARCH_MAX; i++) if (strcasestr(S(d, d->e[k].v[i].name), v)) { cJSON_AddItemToArray(a, meta_min(d, k, &d->e[k].v[i])); n++; }
    return o; }
  int k = -1, tab = -1, cat = -1; if (cid[0] == 'l') { k = K_LIVE; tab = atoi(cid + 1); } else if (!strcmp(cid, "vod")) k = K_VOD; else if (!strcmp(cid, "ser")) k = K_SER;
#if SB_IPTVONLY
  int *rank = NULL, grp = -1; if ((cid[0] == 'v' || cid[0] == 's') && isdigit((unsigned char)cid[1])) { k = cid[0] == 'v' ? K_VOD : K_SER; grp = atoi(cid + 1); rank = calloc((size_t)d->c[k].n + 1, sizeof *rank); if (!rank) k = -1; else grp_rank(d, k, rank); }
#endif
  if (k < 0) { *st = 404; cJSON_Delete(o); return NULL; }
  extra_get(ex, "genre", v, sizeof v); if (v[0] && k != K_LIVE) { for (int i = 0; i < d->c[k].n && cat < 0; i++) if (!strcmp(S(d, d->c[k].v[i].name), v)) cat = i; if (cat < 0) return o; }
  int lim = k == K_LIVE ? PAGE_TV : IPAGE;
  for (int i = 0; i < d->e[k].n; i++) { const Ent *e = &d->e[k].v[i];
    if (k == K_LIVE ? (e->cat < 0 || e->cat >= d->c[K_LIVE].n || d->tabOf[e->cat] != tab) : cat >= 0 && e->cat != cat) continue;
#if SB_IPTVONLY
    if (rank && (e->cat < 0 || e->cat >= d->c[k].n || rank[e->cat] != grp)) continue;
#endif
    if (seen++ < skip) continue; if (n >= lim) { more = 1; break; } cJSON_AddItemToArray(a, meta_min(d, k, e)); n++; }
#if SB_IPTVONLY
  free(rank);
#endif
  cJSON_AddBoolToObject(o, "hasMore", more); return o; }

/* base64 (the short EPG's titles) */
static void b64(const char *in, char *out, size_t cap) { size_t n = 0; unsigned v = 0; int bits = 0;
  for (; *in && n + 1 < cap; in++) { const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", *p = strchr(T, *in); if (*in == '=' || !p) continue; v = v << 6 | (unsigned)(p - T); bits += 6; if (bits >= 8) { bits -= 8; out[n++] = (char)(v >> bits & 255); } }
  out[n] = 0; }
static cJSON *jfetch(const IptvConf *c, const char *action, const char *more) { int st; size_t len; char *b = api(c, action, more, &st, &len, 20000); cJSON *j = b ? cJSON_Parse(b) : NULL; free(b); return j; }
static const char *jstrv(const cJSON *o, const char *k) { const cJSON *v = cJSON_GetObjectItem(o, k); return cJSON_IsString(v) ? v->valuestring : ""; }
/* a title's page: the list's entry, with what the provider says of it (Xtream: asked now; M3U: the playlist alone) */
static cJSON *meta(const IptvConf *c, const char *type, const char *id, int *st) {
  int k = !strcmp(type, "tv") ? K_LIVE : !strcmp(type, "movie") ? K_VOD : K_SER, at; cJSON *m = NULL; cJSON *eps = NULL;
  pthread_mutex_lock(&mu); const Db *d = db;
  if (d && d->type == IPTV_M3U && find(d, k, id, &at)) { m = meta_min(d, k, &d->e[k].v[at]);
    if (k == K_SER) { eps = cJSON_CreateArray(); for (int i = 0; i < d->e[K_EP].n; i++) { const Ent *e = &d->e[K_EP].v[i]; if (e->cat != at) continue; char vid[96], h[64]; ent_id(d, K_EP, e, h, sizeof h); snprintf(vid, sizeof vid, "%s:%d:%d", h, e->num / 1000, e->num % 1000);
        cJSON *v = cJSON_CreateObject(); cJSON_AddStringToObject(v, "id", vid); cJSON_AddStringToObject(v, "title", S(d, e->name)); cJSON_AddNumberToObject(v, "season", e->num / 1000); cJSON_AddNumberToObject(v, "episode", e->num % 1000); add_str(v, "thumbnail", S(d, e->icon)); cJSON_AddItemToArray(eps, v); } } }
  else if (d && d->type == IPTV_XTREAM) { int num = atoi(id + 6); for (int i = 0; i < d->e[k].n && !m; i++) if (d->e[k].v[i].num == num) m = meta_min(d, k, &d->e[k].v[i]); }
  pthread_mutex_unlock(&mu);
  if (!m) { if (c->type != IPTV_XTREAM) { *st = 404; return NULL; } m = cJSON_CreateObject(); cJSON_AddStringToObject(m, "id", id); cJSON_AddStringToObject(m, "type", type); cJSON_AddStringToObject(m, "name", "IPTV"); }
  cJSON_ReplaceItemInObject(m, "id", cJSON_CreateString(id));
  if (c->type == IPTV_XTREAM) { char q[64]; int num = atoi(id + 6);
    if (k == K_LIVE) { snprintf(q, sizeof q, "&stream_id=%d&limit=2", num); cJSON *j = jfetch(c, "get_short_epg", q), *e; char desc[1024] = ""; size_t n = 0; int i = 0;
      cJSON_ArrayForEach(e, cJSON_GetObjectItem(j, "epg_listings")) { char t[256]; b64(jstrv(e, "title"), t, sizeof t); if (!t[0]) continue; const char *s = jstrv(e, "start"), *en = jstrv(e, "end"); /* "2024-01-01 20:00:00" */
        n += (size_t)snprintf(desc + n, sizeof desc - n, "%s%s %.5s%s%.5s  %s", n ? "\n" : "", i++ ? "Next:" : "Now:", strlen(s) > 11 ? s + 11 : "", *s ? "\xe2\x80\x93" : "", strlen(en) > 11 ? en + 11 : "", t); if (n >= sizeof desc) break; }
      cJSON_Delete(j); add_str(m, "description", desc); cJSON_AddStringToObject(m, "runtime", "Live"); }
    else if (k == K_VOD) { snprintf(q, sizeof q, "&vod_id=%d", num); cJSON *j = jfetch(c, "get_vod_info", q), *in = cJSON_GetObjectItem(j, "info");
      if (cJSON_IsObject(in)) { add_str(m, "description", jstrv(in, "plot")); const char *g = jstrv(in, "genre"); if (*g) { cJSON *ga = cJSON_AddArrayToObject(m, "genres"); char b[256]; snprintf(b, sizeof b, "%s", g); for (char *t = strtok(b, ",/"); t; t = strtok(NULL, ",/")) { while (*t == ' ') t++; if (*t) cJSON_AddItemToArray(ga, cJSON_CreateString(t)); } }
        const char *rd = jstrv(in, "releasedate"); if (strlen(rd) >= 4 && !cJSON_GetObjectItem(m, "releaseInfo")) { char y[5]; snprintf(y, sizeof y, "%.4s", rd); cJSON_AddStringToObject(m, "releaseInfo", y); }
        const char *du = jstrv(in, "duration"); int h = 0, mi = 0; if (sscanf(du, "%d:%d", &h, &mi) == 2 && h * 60 + mi > 0) { char r[24]; snprintf(r, sizeof r, "%d min", h * 60 + mi); cJSON_AddStringToObject(m, "runtime", r); }
        const cJSON *bp = cJSON_GetObjectItem(in, "backdrop_path"); const char *bg = cJSON_IsArray(bp) ? cJSON_GetStringValue(cJSON_GetArrayItem(bp, 0)) : cJSON_GetStringValue(bp); add_str(m, "background", bg);
        const cJSON *rt = cJSON_GetObjectItem(in, "rating"); double r = cJSON_IsNumber(rt) ? rt->valuedouble : cJSON_IsString(rt) ? atof(rt->valuestring) : 0; if (r > 0) { char rb[16]; snprintf(rb, sizeof rb, "%.1f", r); cJSON_AddStringToObject(m, "imdbRating", rb); } }
      cJSON_Delete(j); }
    else { snprintf(q, sizeof q, "&series_id=%d", num); cJSON *j = jfetch(c, "get_series_info", q), *in = cJSON_GetObjectItem(j, "info"), *sea; eps = cJSON_CreateArray();
      if (cJSON_IsObject(in)) { add_str(m, "description", jstrv(in, "plot")); const cJSON *bp = cJSON_GetObjectItem(in, "backdrop_path"); add_str(m, "background", cJSON_IsArray(bp) ? cJSON_GetStringValue(cJSON_GetArrayItem(bp, 0)) : cJSON_GetStringValue(bp));
        if (!cJSON_GetObjectItem(m, "poster")) add_str(m, "poster", jstrv(in, "cover")); const char *rd = jstrv(in, "releaseDate"); if (strlen(rd) >= 4 && !cJSON_GetObjectItem(m, "releaseInfo")) { char y[5]; snprintf(y, sizeof y, "%.4s", rd); cJSON_AddStringToObject(m, "releaseInfo", y); } }
      cJSON_ArrayForEach(sea, cJSON_GetObjectItem(j, "episodes")) { const cJSON *ep; int idx = 0; /* {"1": [...], "2": [...]} (some panels: a list of lists) */
        cJSON_ArrayForEach(ep, sea) { idx++; const char *eid = jstrv(ep, "id"); if (!*eid) { const cJSON *x = cJSON_GetObjectItem(ep, "id"); if (!cJSON_IsNumber(x)) continue; }
          int eidn = cJSON_IsNumber(cJSON_GetObjectItem(ep, "id")) ? cJSON_GetObjectItem(ep, "id")->valueint : atoi(eid);
          const cJSON *sv = cJSON_GetObjectItem(ep, "season"), *nv = cJSON_GetObjectItem(ep, "episode_num");
          int s = cJSON_IsNumber(sv) ? sv->valueint : cJSON_IsString(sv) ? atoi(sv->valuestring) : sea->string ? atoi(sea->string) : 1; if (s < 1) s = 1;
          int e = cJSON_IsNumber(nv) ? nv->valueint : cJSON_IsString(nv) ? atoi(nv->valuestring) : 0; if (e < 1) e = idx;
          char vid[96]; snprintf(vid, sizeof vid, "iptv_e%d.%s:%d:%d", eidn, ext_ok(jstrv(ep, "container_extension")), s, e);
          cJSON *v = cJSON_CreateObject(), *inf = cJSON_GetObjectItem(ep, "info"); cJSON_AddStringToObject(v, "id", vid); const char *tt = jstrv(ep, "title"); char tb[64]; if (!*tt) { snprintf(tb, sizeof tb, "Episode %d", e); tt = tb; }
          cJSON_AddStringToObject(v, "title", tt); cJSON_AddNumberToObject(v, "season", s); cJSON_AddNumberToObject(v, "episode", e);
          if (cJSON_IsObject(inf)) { const char *th = jstrv(inf, "movie_image"); if (!*th) th = jstrv(inf, "cover_big"); add_str(v, "thumbnail", th); add_str(v, "overview", jstrv(inf, "plot")); }
          const char *rel = jstrv(inf, "releasedate"); if (strlen(rel) >= 10) { char iso[32]; snprintf(iso, sizeof iso, "%.10sT00:00:00.000Z", rel); cJSON_AddStringToObject(v, "released", iso); }
          cJSON_AddItemToArray(eps, v); } }
      cJSON_Delete(j); } }
  if (eps) cJSON_AddItemToObject(m, "videos", eps);
  cJSON *o = cJSON_CreateObject(); cJSON_AddItemToObject(o, "meta", m); return o; }
static void stream_add(cJSON *a, const char *title, const char *url, const char *filename, const char *binge) {
  cJSON *s = cJSON_CreateObject(); cJSON_AddStringToObject(s, "name", "IPTV"); add_str(s, "title", title); cJSON_AddStringToObject(s, "url", url);
  cJSON *bh = cJSON_AddObjectToObject(s, "behaviorHints"); cJSON_AddBoolToObject(bh, "notWebReady", 1); add_str(bh, "filename", filename); add_str(bh, "bingeGroup", binge); cJSON_AddItemToArray(a, s); }
static cJSON *streams(const IptvConf *c, const char *type, const char *vid, int *st) {
  cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "streams"); char url[2200];
  if (c->type == IPTV_XTREAM && strlen(vid) > 6) { char b[600], u[400], p[400], id[96]; base_of(c, b, sizeof b); enc(c->user, u, sizeof u); enc(c->pass, p, sizeof p); snprintf(id, sizeof id, "%s", vid + 6); char *col = strchr(id, ':'); if (col) *col = 0;
    char *dot = strrchr(id, '.'); const char *ext = dot ? ext_ok(dot + 1) : "mp4"; int num = atoi(id);
    if (vid[5] == 'l') { snprintf(url, sizeof url, "%s/live/%s/%s/%d.m3u8", b, u, p, num); stream_add(a, "HLS", url, NULL, NULL); snprintf(url, sizeof url, "%s/live/%s/%s/%d.ts", b, u, p, num); stream_add(a, "MPEG-TS", url, NULL, NULL); } /* (two: the channel's failover tries the second) */
    else if (vid[5] == 'v') { snprintf(url, sizeof url, "%s/movie/%s/%s/%d.%s", b, u, p, num, ext); char f[32]; snprintf(f, sizeof f, "%d.%s", num, ext); stream_add(a, ext, url, f, NULL); }
    else if (vid[5] == 'e') { snprintf(url, sizeof url, "%s/series/%s/%s/%d.%s", b, u, p, num, ext); char f[32]; snprintf(f, sizeof f, "%d.%s", num, ext); stream_add(a, ext, url, f, "iptv"); }
    else *st = 404;
    memset(p, 0, sizeof p); memset(url, 0, sizeof url); }
  else if (c->type == IPTV_M3U) { char id[96]; snprintf(id, sizeof id, "%s", vid); char *col = strchr(id, ':'); if (col) *col = 0; int k = id[5] == 'l' ? K_LIVE : id[5] == 'v' ? K_VOD : id[5] == 'f' ? K_EP : -1, at;
    pthread_mutex_lock(&mu); if (k >= 0 && db && find(db, k, id, &at)) { snprintf(url, sizeof url, "%s", S(db, db->e[k].v[at].extra)); stream_add(a, k == K_LIVE ? "Live" : NULL, url, NULL, k == K_EP ? "iptv" : NULL); } else *st = 404; pthread_mutex_unlock(&mu); }
  (void)type; if (*st != 200) { cJSON_Delete(o); return NULL; } return o; }

int iptvaddon_serve(const char *url, char **body, size_t *len) {
  *body = NULL; *len = 0; if (strncmp(url, "iptv://i/", 9)) return 404;
  char p[2048]; snprintf(p, sizeof p, "%s", url + 9); char *q = strchr(p, '?'); if (q) *q = 0; size_t n = strlen(p); if (n > 5 && !strcmp(p + n - 5, ".json")) p[n - 5] = 0;
  char *seg[4] = { 0 }; int ns = 0; for (char *t = p; t && ns < 4; ns++) { seg[ns] = t; t = strchr(t, '/'); if (t) *t++ = 0; }
  for (int i = 1; i < 3 && i < ns; i++) pct_decode(seg[i]);
  IptvConf c; pthread_mutex_lock(&mu); ensure_locked(); c = conf; int ok = confOk > 0; pthread_mutex_unlock(&mu);
  if (!ok) return 404;
  int st = 200; cJSON *o = NULL; const char *ex = ns > 3 ? seg[3] : "";
  if (!strcmp(seg[0], "manifest")) { pthread_mutex_lock(&mu); o = manifest(db); pthread_mutex_unlock(&mu); }
  else if (ns < 3) st = 404;
  else if (!strcmp(seg[0], "catalog")) { pthread_mutex_lock(&mu); o = catalog(db, seg[1], seg[2], ex, &st); pthread_mutex_unlock(&mu); }
  else if (!strcmp(seg[0], "meta")) o = meta(&c, seg[1], seg[2], &st);
  else if (!strcmp(seg[0], "stream")) o = streams(&c, seg[1], seg[2], &st);
  else st = 404;
  memset(&c, 0, sizeof c);
  if (o) { *body = cJSON_PrintUnformatted(o); cJSON_Delete(o); *len = *body ? strlen(*body) : 0; }
  return o ? st : st == 200 ? 404 : st; }
/* diagnosis (launch parameter "iptvProbe"): a few channels', films' and posters' links followed hop by hop ([probe] lines,
   kinds only: net_probe) */
static void probe_work(void *ud) { (void)ud;
  char (*u)[1400] = calloc(16, sizeof *u); const char *tag[16]; int n = 0; if (!u) return;
  pthread_mutex_lock(&mu); conf_read_locked(); if (confOk > 0 && !db) db = cache_read(conf_sig(&conf));
  if (db && conf.type == IPTV_XTREAM) { char b[600], us[400], pw[400]; base_of(&conf, b, sizeof b); enc(conf.user, us, sizeof us); enc(conf.pass, pw, sizeof pw);
    for (int i = 0; i < 2 && i < db->e[K_LIVE].n; i++) { const Ent *e = &db->e[K_LIVE].v[i * (db->e[K_LIVE].n / 2)];
      snprintf(u[n], sizeof u[n], "%s/live/%s/%s/%d.m3u8", b, us, pw, e->num); tag[n++] = "channel (HLS)"; snprintf(u[n], sizeof u[n], "%s/live/%s/%s/%d.ts", b, us, pw, e->num); tag[n++] = "channel (TS)"; }
    for (int i = 0; i < 2 && i < db->e[K_VOD].n; i++) { const Ent *e = &db->e[K_VOD].v[i * (db->e[K_VOD].n / 2)]; snprintf(u[n], sizeof u[n], "%s/movie/%s/%s/%d.%s", b, us, pw, e->num, ext_ok(S(db, e->extra))); tag[n++] = "film"; } }
  if (db) { static const char *const T[3] = { "channel logo", "film poster", "series poster" };
    for (int k = 0; k < 3; k++) for (int i = 0, got = 0; i < db->e[k].n && got < 2 && n < 16; i++) { const char *ic = S(db, db->e[k].v[i].icon); if (strncmp(ic, "http", 4)) continue; snprintf(u[n], sizeof u[n], "%s", ic); tag[n++] = T[k]; got++; i += db->e[k].n / 3; } }
  pthread_mutex_unlock(&mu);
  fprintf(stderr, "[probe] %d links to follow\n", n); for (int i = 0; i < n; i++) net_probe(tag[i], u[i]); fprintf(stderr, "[probe] done\n"); free(u); }
static void probe_done(void *ud) { (void)ud; }
void iptv_probe(void) { aio_bg(probe_work, probe_done, NULL); }
#else
typedef int iptv_compiled_out; /* (the plain build: no IPTV) */
#endif
