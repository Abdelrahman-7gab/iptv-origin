/* The AIOStreams client: its Jellyfin-compatible API, as packages/web of AIOStreams uses it.
   Every function that talks to the server blocks: call it from net_job(), never from the drawing thread.
   Pure helpers (addresses, URLs, the auth header) do no I/O.

   Threads: jobs may read one AioSession at the same time; change it (sign-in, find server, remember version)
   only from one place at a time, and save it from the drawing thread after the job's done().
   Errors: functions return AIO_OK (0) or a negative AIO_ERR_*, and fill the optional AioErr with the HTTP
   status and a short message (the server's own "Message" when it gives one). */
#ifndef AIO_H
#define AIO_H
#include <stddef.h>

#define AIO_CLIENT_NAME    "AIOStreams webOS" /* the name packages/web gives itself on webOS */
#ifdef SB_ANDROIDTV
#define AIO_DEVICE_NAME    "Android TV" /* (the client name stays the one the server knows) */
#else
#define AIO_DEVICE_NAME    "LG webOS TV" /* default; the app may put the model in s->device_name */
#endif
#define AIO_CLIENT_VERSION "0.4.2"
#define AIO_TICKS_PER_MS   10000LL
#define AIO_LAST_VERSIONS  64
#define AIO_TRACK_UNSET    (-2) /* in a report: leave the track index out; -1 means "off" */

enum { AIO_OK = 0, AIO_ERR_NET = -1, AIO_ERR_HTTP = -2, AIO_ERR_AUTH = -3, AIO_ERR_PARSE = -4,
       AIO_ERR_NOSERVER = -5, AIO_ERR_ARG = -6, AIO_ERR_IO = -7,
       AIO_ERR_PIN = -8 /* sign-in: the server says "PIN required"; send password "<password>/<pin>" */ };

/* aiostreams.features of /System/Info/Public (server system.ts FEATURES); 0 on a stock Jellyfin server. */
enum { AIO_F_CONFIG_SIGNIN = 1 << 0, AIO_F_REPORTS = 1 << 1, AIO_F_USERS = 1 << 2, AIO_F_HISTORY = 1 << 3,
       AIO_F_PLAYED_UP_TO = 1 << 4, AIO_F_DROPPED = 1 << 5, AIO_F_REFRESH_VERSIONS = 1 << 6, AIO_F_VERSIONS = 1 << 7,
       AIO_F_GENRE_REQUIRED = 1 << 8, AIO_F_FILLERS = 1 << 9, AIO_F_PARTIES = 1 << 10, AIO_F_CLIENT_HINTS = 1 << 11 };

typedef struct { int status; char msg[160]; } AioErr;

/* The version an item last played in (kept on the TV, as packages/web keeps it in local storage). */
typedef struct { char item_id[80]; char source_id[80]; char release[48]; char service[48]; } AioLastVersion;

typedef struct {
    char base[512];        /* API base, e.g. "https://host/jellyfin"; no trailing slash */
    char server_name[128];
    char server_id[64];
    int is_aiostreams;     /* /System/Info/Public carried the "aiostreams" object ("stock" = 0) */
    unsigned features;     /* AIO_F_* */
    int pin_sign_in, personal; /* aiostreams.pinSignIn ("User or UUID" / "PIN or password"), .personal */
    char logo[512];        /* aiostreams.logo */
    char device_name[64];  /* Device= in the auth header; AIO_DEVICE_NAME unless the app sets "LG <model>" */
    char user_id[64];
    char user_name[128];
    char token[2048];      /* never shown, never logged */
    char device_id[40];    /* 32 hex, random, made once */
    AioLastVersion last[AIO_LAST_VERSIONS];
} AioSession;

/* ---- session ---- */
void aio_session_init(AioSession *s);                /* empty, with a new device id */
int  aio_load(AioSession *s, const char *path);      /* always leaves s usable; AIO_ERR_IO if no file */
int  aio_save(const AioSession *s, const char *path);/* JSON, mode 0600, written via a temp file */
int  aio_signed_in(const AioSession *s);
void aio_sign_out(AioSession *s);                    /* ends the token on the server, forgets it here */
/* "MediaBrowser Client=..., Device=..., DeviceId=..., Version=...[, Token=...]"; 0 or AIO_ERR_ARG if n too small */
int  aio_auth_header(const AioSession *s, char *out, size_t n);

/* ---- server address ---- */
#define AIO_MAX_CANDIDATES 4
#define AIO_URL_LEN 512
/* What the user typed -> API bases to try, best first (no I/O). Takes a bare host, a full URL, the web app's
   address (.../web), or an AIOStreams Stremio manifest URL. No scheme: https, then http. A bare host tries
   /jellyfin first. Returns the count, 0 when it is not an address. */
int  aio_address_candidates(const char *input, char out[AIO_MAX_CANDIDATES][AIO_URL_LEN]);
/* Tries each candidate's /System/Info/Public; on success sets base/server_name/server_id (signing out if the
   base changed). AIO_ERR_NOSERVER when nothing answered as a Jellyfin/AIOStreams server. */
int  aio_find_server(AioSession *s, const char *input, AioErr *e);

/* ---- sign-in ---- */
typedef struct { char code[16]; char secret[128]; int authenticated; } AioQuickConnect;
int aio_qc_enabled(const AioSession *s, int *enabled, AioErr *e);
int aio_qc_initiate(const AioSession *s, AioQuickConnect *qc, AioErr *e); /* show qc->code */
int aio_qc_poll(const AioSession *s, AioQuickConnect *qc, AioErr *e);     /* every 3 s until qc->authenticated */
int aio_qc_finish(AioSession *s, const AioQuickConnect *qc, AioErr *e);  /* signs in as the user the approver chose */
/* user = configuration UUID or alias (optionally "uuid/profile"), password = its password. */
int aio_sign_in(AioSession *s, const char *user, const char *password, AioErr *e); /* AIO_ERR_PIN: ask the PIN */

/* Users (profiles) of the configuration. After aio_sign_in, packages/web does: if the name typed contains '/'
   or equals s->user_name, done; else list users: one -> switch to it if it is not s->user_id; several ->
   let the user pick. needs: "" | "pin" | "password" | "password-pin" (secret "password/pin").
   AIO_ERR_HTTP from a server without the picker: keep the signed-in user. */
typedef struct { char id[64]; char name[128]; char needs[16]; char avatar[1024]; /* absolute URL or "" */ } AioUser;
int  aio_users(const AioSession *s, AioUser **out, int *count, AioErr *e); /* free(*out) */
/* The sign-in screen's user picker (before signing in): needs = "password" when the user has one.
   An empty list (the usual case on a bare /jellyfin address) means: show the typed-name form. */
int  aio_public_users(const AioSession *s, AioUser **out, int *count, AioErr *e);
int  aio_switch_user(AioSession *s, const char *user_id, const char *secret /* NULL */, AioErr *e);

/* ---- items ---- */
typedef struct {
    char *id, *name, *type;             /* type: Movie, Series, Season, Episode, BoxSet, CollectionFolder... */
    char *collection_type;              /* views: movies, tvshows, boxsets, mixed (NULL = mixed) */
    char *series_id, *series_name, *season_id;
    char *overview, *official_rating, *premiere_date, *genres; /* genres comma-joined */
    char *tag_primary, *tag_thumb, *tag_logo, *tag_backdrop;   /* image tags (they carry the image URL) */
    char *series_primary_tag, *parent_backdrop_id, *parent_backdrop_tag, *parent_thumb_id, *parent_thumb_tag;
    int year, index_number, parent_index_number; /* episode number, season number */
    long long runtime_ticks;
    double community_rating;
    long long position_ticks;           /* UserData.PlaybackPositionTicks: resume point */
    double played_pct;
    int played, favorite;
    int genre_required;                 /* views: aiostreams.genreRequired */
    char *last_played;                  /* UserData.LastPlayedDate (ISO) */
    long long watched_at;               /* epoch s: aiostreams.showWatchedAt, else LastPlayedDate; 0 unknown */
    long long aired_at;                 /* epoch s: PremiereDate; 0 unknown */
    int user_rating;                    /* UserData.Rating 0-10, -1 none */
    char *imdb, *tmdb;                  /* ProviderIds.Imdb ("tt123"), .Tmdb; NULL when the server gives none */
    char *trailers;                     /* RemoteTrailers as YouTube ids, comma-joined; NULL when none */
} AioItem;
typedef struct { AioItem *items; int count; int total; } AioItemList;
void aio_item_free(AioItem *it);
void aio_items_free(AioItemList *l);

int aio_views(const AioSession *s, AioItemList *out, AioErr *e);   /* the libraries the home shows */
int aio_genres(const AioSession *s, const char *view_id, AioItemList *out, AioErr *e);
/* A page of a library. genre_id NULL: the library's default genre when it needs one (as packages/web). */
int aio_view_items(const AioSession *s, const AioItem *view, const char *genre_id, int start, int limit,
                   AioItemList *out, AioErr *e);
int aio_resume(const AioSession *s, AioItemList *out, AioErr *e);  /* part-watched, Limit 24 */
int aio_next_up(const AioSession *s, AioItemList *out, AioErr *e); /* next episodes of shows in progress, Limit 24 */
/* The home's Continue Watching with mergeNextUp on (its default): Resume then Next Up, one per show,
   most recently watched or aired first (queries.ts mergeRows). */
int aio_continue_watching(const AioSession *s, AioItemList *out, AioErr *e);
int aio_upcoming(const AioSession *s, AioItemList *out, AioErr *e); /* next episode to air of shows caught up on */
int aio_similar(const AioSession *s, const char *id, AioItemList *out, AioErr *e);
/* types: "Movie,Series", "Movie" or "Series" */
int aio_person_items(const AioSession *s, const char *person_id, const char *types, int start, int limit,
                     AioItemList *out, AioErr *e);
int aio_search(const AioSession *s, const char *term, AioItemList *out, AioErr *e); /* Movie,Series; term >= 2 chars */
int aio_favourites(const AioSession *s, int start, int limit, AioItemList *out, AioErr *e);
int aio_history(const AioSession *s, int start, int limit, AioItemList *out, AioErr *e); /* played, newest first */
/* Detail by id (via /Items?Ids=, which unlike /Items/{id} does not make the server run its addons). */
int aio_item(const AioSession *s, const char *id, AioItem *out, AioErr *e);
int aio_seasons(const AioSession *s, const char *series_id, AioItemList *out, AioErr *e);
int aio_episodes(const AioSession *s, const char *series_id, const char *season_id, AioItemList *out, AioErr *e);
/* The episode a show continues with; *found = 0 when none. */
int aio_series_next_up(const AioSession *s, const char *series_id, AioItem *out, int *found, AioErr *e);
/* The episode after this one (for autoplay); *found = 0 at the end. */
int aio_next_episode(const AioSession *s, const AioItem *episode, AioItem *out, int *found, AioErr *e);

int aio_set_favourite(const AioSession *s, const char *id, int on, AioErr *e);
int aio_set_played(const AioSession *s, const char *id, int on, AioErr *e);
int aio_clear_resume(const AioSession *s, const char *id, AioErr *e);
int aio_set_rating(const AioSession *s, const char *id, int rating /* 0-10, -1 clears */, AioErr *e);
int aio_set_dropped(const AioSession *s, const char *series_id, int on, AioErr *e); /* feature AIO_F_DROPPED */

/* ---- streams ---- */
typedef struct {
    int index;
    char type[12];                      /* Video, Audio, Subtitle */
    char *language, *title, *codec;
    char *url;                          /* external subtitle: absolute URL, token included; NULL otherwise */
    int external, is_default, forced, channels;
} AioTrack;
typedef struct {
    char *id;           /* the version's own id (aiostreams.id), what MediaSourceId and reports take */
    char *name;         /* Name: the label line */
    char *title;        /* aiostreams.name: left column of the AIOStreams stream list (multi-line) */
    char *description;  /* aiostreams.description: right column (multi-line) */
    char *path, *container, *addon, *service, *release, *resolution;
    char *binge_group;  /* aiostreams.bingeGroup: next-episode autoplay carries on with the same group */
    long long size, bitrate, runtime_ticks;
    int cached;         /* -1 unknown */
    int placeholder;    /* a notice ("No streams found", an addon error): show, don't play */
    AioTrack *tracks; int track_count;  /* only from aio_stream_detail */
    int default_audio, default_subtitle;
} AioSource;
typedef struct { AioSource *sources; int count; char play_session_id[128]; } AioStreams;
void aio_streams_free(AioStreams *st);
/* The version list. refresh = run the addons again ("Search again"). Can take tens of seconds. */
int aio_streams(const AioSession *s, const char *item_id, int refresh, AioStreams *out, AioErr *e);
/* One version in full, with its tracks; addon_subs = also the subtitle addons' tracks (slower). */
int aio_stream_detail(const AioSession *s, const char *item_id, const char *source_id, int addon_subs,
                      AioStreams *out, AioErr *e);
/* The URL the TV's player opens: the version's own http(s) Path (no headers needed: versions that need them
   are not offered), else the server's stream route with the token in the query. 0, or AIO_ERR_ARG. */
int aio_play_url(const AioSession *s, const char *item_id, const AioSource *src, char *out, size_t n);
void aio_remember_version(AioSession *s, const char *item_id, const AioSource *src);
int  aio_find_version(const AioSession *s, const char *item_id, const AioStreams *st); /* index or -1 */

/* ---- images ---- */
/* type: Primary, Backdrop, Thumb, Logo. max_width is rounded up to the web app's steps (120 ... 3840) so the
   same URLs come back. Returns 0 (and out = "") without a tag. The server answers with a
   redirect to the image's own host; it does not convert, so the bytes may be WebP: check aio_image_kind. */
int aio_image_url(const AioSession *s, const char *item_id, const char *type, const char *tag, int max_width,
                  char *out, size_t n);
int aio_poster_url(const AioSession *s, const AioItem *it, int max_width, char *out, size_t n);   /* episode: its show's */
int aio_backdrop_url(const AioSession *s, const AioItem *it, int max_width, char *out, size_t n); /* else the parent's */
int aio_landscape_url(const AioSession *s, const AioItem *it, int max_width, char *out, size_t n); /* thumb/still */
enum { AIO_IMG_UNKNOWN, AIO_IMG_JPEG, AIO_IMG_PNG, AIO_IMG_WEBP, AIO_IMG_GIF };
int aio_image_kind(const unsigned char *bytes, size_t len);

/* ---- playback ---- */
typedef struct {
    char item_id[80], source_id[80], play_session_id[128];
    long long position_ms, runtime_ms; /* runtime 0 = unknown */
    int paused;
    int audio_index, subtitle_index;   /* AIO_TRACK_UNSET to leave out */
} AioPlayReport;
int aio_report_start(const AioSession *s, const AioPlayReport *r);
/* event: TimeUpdate (every 10 s), Pause, Unpause, AudioTrackChange, SubtitleTrackChange */
int aio_report_progress(const AioSession *s, const AioPlayReport *r, const char *event);
int aio_report_stop(const AioSession *s, const AioPlayReport *r);

/* The user's playback preferences, kept on the server (Jellyfin user configuration). */
typedef struct {
    int next_episode_autoplay;   /* EnableNextEpisodeAutoPlay, on unless false */
    int play_default_audio;      /* PlayDefaultAudioTrack */
    int remember_audio, remember_subtitles;
    char audio_language[16], subtitle_language[16]; /* "" = none; may be "OriginalLanguage" */
    char subtitle_mode[16];      /* Default, Always, OnlyForced, None, Smart */
} AioPrefs;
int aio_prefs_get(const AioSession *s, AioPrefs *out, AioErr *e);
/* POST /Users/Configuration: the server merges what is sent (preferences.ts saveUserConfiguration), so one
   key at a time is fine although the web app sends the whole object. */
int aio_prefs_set_bool(const AioSession *s, const char *key, int value, AioErr *e);
int aio_prefs_set_string(const AioSession *s, const char *key, const char *value, AioErr *e);

/* The app's own settings, kept on the server per user as DisplayPreferences CustomPrefs (string values;
   booleans "1"/"0"). doc "aiostreams-web" = settings, "aiostreams-web-tracks" = per-show track memory.
   set sends the whole document: get, change, set. The web app adds "saved":"1" and leaves defaults out. */
typedef struct { char *key, *value; } AioPair;
int  aio_custom_prefs_get(const AioSession *s, const char *doc, AioPair **out, int *count, AioErr *e);
int  aio_custom_prefs_set(const AioSession *s, const char *doc, const AioPair *pairs, int count, AioErr *e);
void aio_pairs_free(AioPair *p, int count);

/* Percent-encodes for a query value; returns 0 or AIO_ERR_ARG when n is too small. */
int aio_urlencode(const char *in, char *out, size_t n);
#endif
