/* A download played on the TV from the phone: the phone serves that one file (and its subtitle files) on the Wi-Fi while
   it plays there (phone/lanfile.c). One cast at a time; called from the main thread. */
#ifndef SB_LANFILE_H
#define SB_LANFILE_H
int    lanfile_lan_ip(const char *peer, char *ip, int cap); /* this phone's address on peer's network (peer NULL: the Wi-Fi's); 0 none */
int    lanfile_start(const char *bindIp, const char *path, char *url, int cap); /* the film (a new token, the last one stopped); 1 ok */
int    lanfile_add(const char *path, char *url, int cap);   /* a subtitle file beside it, the same token; 1 ok */
int    lanfile_url(int k, char *url, int cap);              /* file k's address now (0 the film); 1 ok */
int    lanfile_count(void);
int    lanfile_check(const char *bindIp);                   /* 0 fine, 1 made again on its port, 2 on a new address (send its urls again), -1 down */
void   lanfile_stop(void);                                  /* nothing answers after it (the port closed, every reader cut) */
int    lanfile_on(void);
double lanfile_idle(void);                                  /* seconds since the TV last read (or since it started) */
long   lanfile_hits(void);                                  /* requests answered */
#endif
