/* A download played on the TV: the TV fetches the film itself, so while it plays there the phone serves that one file
   (and its subtitle files) over HTTP on the Wi-Fi, at http://<the phone's address>:<port>/<a random 128-bit token>/<name>.
   Bound to the one address on the TV's network (never every interface); the token is the only key, and only the files
   of this cast answer (anything else: 404). Players seek with byte ranges: 206 with Content-Range, Accept-Ranges, the
   exact Content-Length; HEAD too. Stopped, nothing answers (the port closed, every reader cut). iOS may take a
   listening socket back while the app is out of sight: lanfile_check finds that and makes it again, on its own port
   when it can. Portable C (POSIX sockets, a thread a reader): iOS and Android alike, the Mac preview and the tests. */
#define _FILE_OFFSET_BITS 64 /* (a 32-bit Android phone: films past 2 GB read and seeked in full) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include "phone/lanfile.h"
#include "core/sbrand.h"
_Static_assert(sizeof(off_t) == 8, "off_t must be 64-bit");

#ifdef MSG_NOSIGNAL
#define LF_SNDF (MSG_NOSIGNAL | MSG_DONTWAIT)
#else
#define LF_SNDF MSG_DONTWAIT
#endif
#define LF_MAX 10  /* the film, up to 8 subtitles and its seek previews */
#define LF_CL 24   /* readers at once (a player opens a few: the start, the end's index, a seek) */
typedef struct { char path[1024], name[128]; } LfFile;
static struct { int on, sock, port, wake[2], thOn; volatile int thDead; pthread_t th; char ip[48], tok[33]; LfFile f[LF_MAX]; int nf, cl[LF_CL], init; unsigned gen; double lastAt; long hits; } L = { .sock = -1 };
static pthread_mutex_t lmu = PTHREAD_MUTEX_INITIALIZER;
static double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void nosig(int s) {
#ifdef SO_NOSIGPIPE
  int on = 1; setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#else
  (void)s;
#endif
}

/* ---- this phone's address: the one on the TV's network (a home network's private IPv4) ---- */
static int lf_private(unsigned ip) { return (ip >> 24) == 10 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168); }
int lanfile_lan_ip(const char *peer, char *out, int cap) { struct in_addr pa; int hp = peer && *peer && inet_pton(AF_INET, peer, &pa) == 1; unsigned p = hp ? ntohl(pa.s_addr) : 0;
  struct ifaddrs *ifs = NULL; if (getifaddrs(&ifs)) return 0; int got = 0; char wifi[48] = "";
  for (struct ifaddrs *f = ifs; f && !got; f = f->ifa_next) { if (!f->ifa_addr || f->ifa_addr->sa_family != AF_INET || !f->ifa_netmask || (f->ifa_flags & IFF_LOOPBACK) || !(f->ifa_flags & IFF_UP)) continue;
    unsigned ip = ntohl(((struct sockaddr_in *)f->ifa_addr)->sin_addr.s_addr), m = ntohl(((struct sockaddr_in *)f->ifa_netmask)->sin_addr.s_addr); if (!lf_private(ip)) continue;
    char a[48]; inet_ntop(AF_INET, &((struct sockaddr_in *)f->ifa_addr)->sin_addr, a, sizeof a);
    if (hp && m && m != 0xffffffffu && (ip & m) == (p & m)) { snprintf(out, (size_t)cap, "%s", a); got = 1; } /* (the TV's own network: never a one-address VPN tunnel) */
    else if (!wifi[0] && f->ifa_name && (!strcmp(f->ifa_name, "en0") || !strcmp(f->ifa_name, "wlan0"))) snprintf(wifi, sizeof wifi, "%s", a); } /* (iOS's Wi-Fi, Android's) */
  freeifaddrs(ifs); if (!got && !hp && wifi[0]) { snprintf(out, (size_t)cap, "%s", wifi); got = 1; } return got; }

/* ---- answering ---- */
static int send_all(int c, const char *b, size_t n, unsigned gen) { size_t at = 0; double since = mono();
  while (at < n) { struct pollfd p = { c, POLLOUT, 0 }; int r = poll(&p, 1, 1000);
    pthread_mutex_lock(&lmu); int live = L.on && L.gen == gen; pthread_mutex_unlock(&lmu); if (!live) return 0; /* (stopped: cut at once) */
    if (r == 0) { if (mono() - since > 3 * 3600) return 0; continue; } /* (the TV paused: its reading waits, hours at most) */
    if (r < 0) { if (errno == EINTR) continue; return 0; } if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return 0;
    ssize_t w = send(c, b + at, n - at, LF_SNDF); if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue; if (w <= 0) return 0; at += (size_t)w; since = mono(); }
  return 1; }
static void reply(int c, unsigned gen, const char *st, const char *extra) { char h[400]; int n = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Length: 0\r\n%sConnection: close\r\n\r\n", st, extra ? extra : ""); send_all(c, h, (size_t)n, gen); }
static const char *ctype(const char *name) { const char *e = strrchr(name, '.'); if (!e) return "application/octet-stream"; e++;
  static const char *M[][2] = { { "mkv", "video/x-matroska" }, { "mk3d", "video/x-matroska" }, { "mka", "audio/x-matroska" }, { "mp4", "video/mp4" }, { "m4v", "video/mp4" }, { "mov", "video/quicktime" }, { "webm", "video/webm" }, { "avi", "video/x-msvideo" },
    { "ts", "video/mp2t" }, { "m2ts", "video/mp2t" }, { "mts", "video/mp2t" }, { "mpg", "video/mpeg" }, { "mpeg", "video/mpeg" }, { "wmv", "video/x-ms-wmv" }, { "flv", "video/x-flv" }, { "ogv", "video/ogg" },
    { "srt", "application/x-subrip" }, { "vtt", "text/vtt" }, { "ass", "text/x-ssa" }, { "ssa", "text/x-ssa" }, { "sub", "text/plain" } };
  for (size_t i = 0; i < sizeof M / sizeof *M; i++) if (!strcasecmp(e, M[i][0])) return M[i][1]; return "application/octet-stream"; }
/* a request's header (its value), NULL when it has none */
static const char *header(const char *req, const char *name) { size_t ln = strlen(name); for (const char *l = strchr(req, '\n'); l; l = strchr(l, '\n')) { l++; if (!strncasecmp(l, name, ln) && l[ln] == ':') { l += ln + 1; while (*l == ' ' || *l == '\t') l++; return l; } } return NULL; }
/* Range: 0 none (or one we do not read: the whole file), 1 a..b, -1 past the end (416). One range (a list: its first) */
static int range(const char *req, long long size, long long *a, long long *b) { const char *h = header(req, "Range"); if (!h || strncasecmp(h, "bytes=", 6)) return 0; h += 6; while (*h == ' ') h++; char *e;
  if (*h == '-') { long long n = strtoll(h + 1, &e, 10); if (e == h + 1) return 0; if (n <= 0) return -1; *a = n >= size ? 0 : size - n; *b = size - 1; return 1; } /* (the last n bytes) */
  long long s = strtoll(h, &e, 10); if (e == h || *e != '-' || s < 0) return 0; const char *q = e + 1; long long t = size - 1;
  if (*q >= '0' && *q <= '9') { t = strtoll(q, &e, 10); if (t < s) return 0; if (t > size - 1) t = size - 1; } if (s >= size) return -1; *a = s; *b = t; return 1; }
typedef struct { int c, slot; unsigned gen; } LfC;
static void cl_done(const LfC *x) { pthread_mutex_lock(&lmu); if (x->slot >= 0 && L.cl[x->slot] == x->c) L.cl[x->slot] = -1; pthread_mutex_unlock(&lmu); close(x->c); }
static void *lf_client(void *arg) { LfC x = *(LfC *)arg; free(arg); int c = x.c; nosig(c); struct timeval tv = { 15, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  char req[8192]; int n = 0; while (n < (int)sizeof req - 1) { ssize_t r = recv(c, req + n, sizeof req - 1 - (size_t)n, 0); if (r <= 0) break; n += (int)r; req[n] = 0; if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n")) break; }
  if (n <= 0) { cl_done(&x); return NULL; } req[n] = 0; /* (nothing asked: our own check that it answers) */
  char meth[12], path[1400]; if (sscanf(req, "%11s %1399s", meth, path) != 2) { reply(c, x.gen, "400 Bad Request", NULL); cl_done(&x); return NULL; }
  int head = !strcmp(meth, "HEAD"); if (!head && strcmp(meth, "GET")) { reply(c, x.gen, "405 Method Not Allowed", "Allow: GET, HEAD\r\n"); cl_done(&x); return NULL; }
  { char *q = strchr(path, '?'); if (q) *q = 0; }
  char fp[1024] = "", nm[128] = ""; pthread_mutex_lock(&lmu);
  if (L.on && L.gen == x.gen && path[0] == '/' && strlen(path) > 34 && !strncmp(path + 1, L.tok, 32) && path[33] == '/') for (int k = 0; k < L.nf; k++) if (!strcmp(path + 34, L.f[k].name)) { snprintf(fp, sizeof fp, "%s", L.f[k].path); snprintf(nm, sizeof nm, "%s", L.f[k].name); }
  if (fp[0]) { L.hits++; L.lastAt = mono(); } pthread_mutex_unlock(&lmu);
  int fd = fp[0] ? open(fp, O_RDONLY) : -1; struct stat sb; if (fd >= 0 && (fstat(fd, &sb) || !S_ISREG(sb.st_mode))) { close(fd); fd = -1; }
  if (fd < 0) { fprintf(stderr, "[lan] %s: 404 (%s)\n", meth, fp[0] ? "the file is gone" : "not this cast's"); reply(c, x.gen, "404 Not Found", NULL); cl_done(&x); return NULL; }
  long long size = (long long)sb.st_size, a = 0, b = size - 1; int rg = range(req, size, &a, &b);
  if (rg < 0) { char ex[80]; snprintf(ex, sizeof ex, "Content-Range: bytes */%lld\r\n", size); fprintf(stderr, "[lan] %s %s: 416\n", meth, nm); reply(c, x.gen, "416 Range Not Satisfiable", ex); close(fd); cl_done(&x); return NULL; }
  char h[700]; int hl = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\nContent-Length: %lld\r\n", rg ? "206 Partial Content" : "200 OK", ctype(nm), b - a + 1);
  if (rg) hl += snprintf(h + hl, sizeof h - (size_t)hl, "Content-Range: bytes %lld-%lld/%lld\r\n", a, b, size);
  hl += snprintf(h + hl, sizeof h - (size_t)hl, "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"); /* (a TV app made of web pages reads the subtitles from its page: let it) */
  fprintf(stderr, "[lan] %s %s: %s %lld-%lld of %lld\n", meth, nm, rg ? "206" : "200", a, b, size);
  if (!send_all(c, h, (size_t)hl, x.gen) || head) { close(fd); cl_done(&x); return NULL; }
  size_t cap = 256 * 1024; char *buf = malloc(cap); long long pos = a;
  while (buf && pos <= b) { size_t want = (size_t)(b - pos + 1 < (long long)cap ? b - pos + 1 : (long long)cap); ssize_t r = pread(fd, buf, want, (off_t)pos); if (r < 0 && errno == EINTR) continue; if (r <= 0) break;
    if (!send_all(c, buf, (size_t)r, x.gen)) break; pos += r; pthread_mutex_lock(&lmu); L.lastAt = mono(); pthread_mutex_unlock(&lmu); }
  free(buf); close(fd); cl_done(&x); return NULL; }

/* ---- the listening socket: its own thread, woken through a pipe to end ---- */
static void *lf_accept(void *arg) { int s = ((int *)arg)[0], wk = ((int *)arg)[1]; free(arg); int fails = 0;
  for (;;) { struct pollfd p[2] = { { s, POLLIN, 0 }, { wk, POLLIN, 0 } }; int r = poll(p, 2, -1); if (r < 0) { if (errno == EINTR) continue; break; }
    if (p[1].revents) return NULL; /* (stopped) */
    if (p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) { fprintf(stderr, "[lan] the server's socket failed: made again at the next check\n"); break; }
    if (!(p[0].revents & POLLIN)) continue;
    int c = accept(s, NULL, NULL); if (c < 0) { if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue; if (++fails > 50) { fprintf(stderr, "[lan] the server's socket failed (%s): made again at the next check\n", strerror(errno)); break; } usleep(20000); continue; }
    fails = 0; pthread_mutex_lock(&lmu); int slot = -1; for (int k = 0; k < LF_CL; k++) if (L.cl[k] < 0) { slot = k; break; } if (slot >= 0) L.cl[slot] = c; unsigned gen = L.gen; pthread_mutex_unlock(&lmu);
    if (slot < 0) { nosig(c); const char *busy = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"; send(c, busy, strlen(busy), LF_SNDF); close(c); continue; }
    LfC *x = malloc(sizeof *x); pthread_t t; if (x) { x->c = c; x->slot = slot; x->gen = gen; } if (!x || pthread_create(&t, NULL, lf_client, x)) { free(x); LfC y = { c, slot, gen }; cl_done(&y); continue; } pthread_detach(t); }
  L.thDead = 1; return NULL; }
static int lf_up(const char *ip, int port) { int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return 0; int on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on); nosig(s);
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((unsigned short)port); if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { close(s); return 0; }
  if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16)) { close(s); return 0; } socklen_t al = sizeof a; getsockname(s, (struct sockaddr *)&a, &al);
  int wk[2]; if (pipe(wk)) { close(s); return 0; } int *arg = malloc(2 * sizeof(int)); if (!arg) { close(s); close(wk[0]); close(wk[1]); return 0; } arg[0] = s; arg[1] = wk[0]; L.thDead = 0;
  if (pthread_create(&L.th, NULL, lf_accept, arg)) { free(arg); close(s); close(wk[0]); close(wk[1]); return 0; }
  L.sock = s; L.port = ntohs(a.sin_port); L.wake[0] = wk[0]; L.wake[1] = wk[1]; L.thOn = 1; snprintf(L.ip, sizeof L.ip, "%s", ip); return 1; }
static void lf_down(void) { if (!L.thOn) return; (void)!write(L.wake[1], "x", 1); pthread_join(L.th, NULL); close(L.wake[0]); close(L.wake[1]); close(L.sock); L.sock = -1; L.thOn = 0; }
/* it answers: a connection to itself (a listening socket the system took back takes none, or nobody accepts it) */
static int lf_alive(void) { if (!L.thOn || L.thDead) return 0; int p = socket(AF_INET, SOCK_STREAM, 0); if (p < 0) return 1; nosig(p);
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((unsigned short)L.port); inet_pton(AF_INET, L.ip, &a.sin_addr);
  fcntl(p, F_SETFL, fcntl(p, F_GETFL, 0) | O_NONBLOCK); int ok = connect(p, (struct sockaddr *)&a, sizeof a) == 0;
  if (!ok && errno == EINPROGRESS) { struct pollfd q = { p, POLLOUT, 0 }; if (poll(&q, 1, 500) == 1) { int e = 0; socklen_t el = sizeof e; getsockopt(p, SOL_SOCKET, SO_ERROR, &e, &el); ok = !e; } }
  close(p); return ok; }

/* ---- a cast's files ---- */
static void safe_name(const char *path, const char *pre, char *out, size_t cap) { const char *b = strrchr(path, '/'); b = b ? b + 1 : path; size_t o = (size_t)snprintf(out, cap, "%s", pre);
  for (; *b && o + 1 < cap && o < 120; b++) { unsigned char ch = (unsigned char)*b; out[o++] = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '_' ? (char)ch : '_'; } /* (plain letters only: nothing to encode) */
  out[o] = 0; if (!out[0] || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, cap, "%sfile", pre); }
static int file_ok(const char *path) { struct stat sb; return path && !stat(path, &sb) && S_ISREG(sb.st_mode) && sb.st_size > 0; }
static void init_once(void) { if (L.init) return; L.init = 1; for (int k = 0; k < LF_CL; k++) L.cl[k] = -1; }
int lanfile_url(int k, char *url, int cap) { if (!L.on || k < 0 || k >= L.nf) return 0; snprintf(url, (size_t)cap, "http://%s:%d/%s/%s", L.ip, L.port, L.tok, L.f[k].name); return 1; }
int lanfile_count(void) { return L.on ? L.nf : 0; }
int lanfile_on(void) { return L.on; }
double lanfile_idle(void) { pthread_mutex_lock(&lmu); double t = L.on ? mono() - L.lastAt : 0; pthread_mutex_unlock(&lmu); return t; }
long lanfile_hits(void) { pthread_mutex_lock(&lmu); long h = L.hits; pthread_mutex_unlock(&lmu); return h; }
void lanfile_stop(void) { init_once(); if (!L.on && !L.thOn) return; pthread_mutex_lock(&lmu); L.on = 0; L.gen++; for (int k = 0; k < LF_CL; k++) if (L.cl[k] >= 0) shutdown(L.cl[k], SHUT_RDWR); pthread_mutex_unlock(&lmu); /* (every reader cut; each closes its own) */
  lf_down(); memset(L.tok, 0, sizeof L.tok); L.nf = 0; fprintf(stderr, "[lan] stopped: nothing served any more\n"); }
int lanfile_start(const char *bindIp, const char *path, char *url, int cap) { init_once(); lanfile_stop(); if (!bindIp || !*bindIp || !file_ok(path)) return 0;
  unsigned char r[16]; if (!sb_random(r, sizeof r)) return 0; for (int i = 0; i < 16; i++) snprintf(L.tok + 2 * i, 3, "%02x", r[i]);
  L.nf = 1; snprintf(L.f[0].path, sizeof L.f[0].path, "%s", path); safe_name(path, "", L.f[0].name, sizeof L.f[0].name);
  if (!lf_up(bindIp, 0)) { fprintf(stderr, "[lan] could not listen on %s (%s)\n", bindIp, strerror(errno)); memset(L.tok, 0, sizeof L.tok); L.nf = 0; return 0; }
  pthread_mutex_lock(&lmu); L.gen++; L.on = 1; L.hits = 0; L.lastAt = mono(); pthread_mutex_unlock(&lmu);
  fprintf(stderr, "[lan] serving %s on %s:%d for the TV\n", L.f[0].name, L.ip, L.port); return lanfile_url(0, url, cap); }
int lanfile_add(const char *path, char *url, int cap) { if (!L.on || L.nf >= LF_MAX || !file_ok(path)) return 0; char pre[8]; snprintf(pre, sizeof pre, "s%d-", L.nf);
  pthread_mutex_lock(&lmu); LfFile *f = &L.f[L.nf]; snprintf(f->path, sizeof f->path, "%s", path); safe_name(path, pre, f->name, sizeof f->name); L.nf++; pthread_mutex_unlock(&lmu); return lanfile_url(L.nf - 1, url, cap); }
int lanfile_check(const char *bindIp) { if (!L.on) return -1; int moved = bindIp && *bindIp && strcmp(bindIp, L.ip); if (!moved && lf_alive()) return 0;
  char ip[48]; snprintf(ip, sizeof ip, "%s", moved ? bindIp : L.ip); int port = L.port; lf_down();
  if (lf_up(ip, port) || lf_up(ip, 0)) { int same = !moved && L.port == port; fprintf(stderr, "[lan] the server no longer answered%s: made again on %s:%d\n", moved ? " (a new address)" : "", L.ip, L.port); return same ? 1 : 2; }
  fprintf(stderr, "[lan] the server could not be made again on %s (%s)\n", ip, strerror(errno)); return -1; }
