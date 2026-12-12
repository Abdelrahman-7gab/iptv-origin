/* The IPTV build only (SB_IPTV=1, docs/IPTV.md): a built-in addon answering iptv:// URLs with Stremio-shaped JSON,
   from the user's IPTV provider (Xtream Codes or an M3U playlist) fetched by this TV, from the home connection.
   The lists are kept small in memory and on disk (plat_data_dir()/iptv.cache), fetched again every 6 hours.
   The provider's details live in plat_data_dir()/iptv.json (mode 0600) and are never logged. */
#ifndef IPTVADDON_H
#define IPTVADDON_H
#include <stddef.h>
#define IPTV_MANIFEST "iptv://i/manifest.json"
enum { IPTV_XTREAM = 0, IPTV_M3U = 1 };
typedef struct { int type; char server[512], user[160], pass[160], url[1024], epg[1024]; } IptvConf;
int  iptv_conf_get(IptvConf *out);    /* 1 when a provider is set up (out filled either way) */
void iptv_conf_remove(void);          /* the provider, its lists and its cache gone; the addon leaves */
/* saves c, fetches its lists off the drawing thread; done on the drawing thread: ok, the counts, or why not */
void iptv_save_test(const IptvConf *c, void (*done)(int ok, int live, int vod, int ser, const char *err, void *ud), void *ud);
void iptv_refresh(void);
int iptv_bar_state(long long *at); /* the bar's refresh button: -1 no provider set up, 1 fetching now, 0 idle; at: when the lists were fetched (0 never) */              /* the lists fetched again now (in the background) */
int  iptv_counts(int *live, int *vod, int *ser); /* what is loaded: 1 loaded, 0 not (yet), -1 fetching */
int  iptvaddon_serve(const char *url, char **body, size_t *len); /* on a net worker: status, malloc'd body */
void iptv_probe(void);              /* diagnosis: launch parameter "iptvProbe" */
#endif
