/* Upcoming for the Shanling Q2, a Q2 Pod card app (README.md): the queue as Cover Flow, one
 * cover per song in play order. The menu itself is a Q2SPOT/1 "covers" level. The queue and the
 * order come from Q2 Pod's player files (q2app's player=1): /tmp/q2-player and
 * /tmp/q2-player.queue. Each cover is the song's own picture, or without one is linked from Cover
 * Flow's cache on the card. Centre plays a song and opens Now Playing over the covers; a held
 * Play/Pause offers Play Next and Remove from Queue. */
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <taglib/tag_c.h>
#include <time.h>
#include <unistd.h>

#define SOCK "/tmp/q2-upcoming.browse.sock"
#define CAPS "/tmp/q2-addon.caps"
#define STATE "/tmp/q2-player"
#define QUEUE "/tmp/q2-player.queue"
#define ASK "/tmp/q2-upcoming.player"
#define DONE ASK ".done"
#define ART "/tmp/q2-upcoming.art"
#define CACHE "/mnt/mmc/.coverflow" /* Cover Flow's covers, <key>.jpg, 160 px */
#define OWN "/tmp/q2-upcoming.own"  /* and the songs' own, as small, kept until a restart */
#define LIBRARY "/mnt/data/database.db"
#define REPLY_MAX (64 << 10) /* Q2SPOT/1's limits */
#define REQ_MAX (8 << 10)
#define ROWS 50     /* a reply's rows, as Q2 Pod reads them */
#define COVERS 500  /* and the pages it fetches for covers: ten */
#define SHUFFLED 50 /* the order Q2 Pod gives under a shuffle (its upnext) */
#define PLAYED 50   /* and what played before (its played), as many */
#define QUEUE_MAX 5000
/* Five text fields per queue row, with room for numbers, the hash and the final count. */
#define FILE_MAX (QUEUE_MAX * (5 * 1024 + 64) + 64)
#ifndef IDLE_S
#define IDLE_S 300
#endif

/* A path, under UPCOMING_ROOT on a computer (the checks), as it is on the Q2 otherwise. */
static const char *R(const char *path) {
    static char buf[4][1200];
    static unsigned k;
    const char *root = getenv("UPCOMING_ROOT");
    if (!root) return path;
    char *b = buf[k++ & 3];
    snprintf(b, sizeof *buf, "%s%s", root, path);
    return b;
}

static void nap(int ms) {
    struct timespec t = { 0, ms * 1000000L };
    nanosleep(&t, 0);
}

/* A file's text, NUL-ended, malloc'd; 0 when it can't be read. */
static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    struct stat st;
    char *b = 0;
    if (!fstat(fileno(f), &st) && st.st_size >= 0 && st.st_size <= FILE_MAX) {
        size_t n = (size_t)st.st_size;
        b = malloc(n + 1);
        if (b && fread(b, 1, n, f) == n)
            b[n] = 0;
        else
            free(b), b = 0;
    }
    fclose(f);
    return b;
}

/* key's value in a key=value text, copied into out (room bytes); "" when it isn't there. */
static const char *value(const char *text, const char *key, char *out, size_t room) {
    size_t k = strlen(key);
    out[0] = 0;
    for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
        if (!strncmp(l, key, k) && l[k] == '=') {
            snprintf(out, room, "%.*s", (int)strcspn(l + k + 1, "\n"), l + k + 1);
            break;
        }
    return out;
}

/* FNV-1a 32, as Q2 Pod hashes a row's uri and context for its cover's name. */
static unsigned fnv1a(unsigned h, const char *s) {
    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
/* Cover Flow's album key (q2-pod's tags_key): each string then one more step, as a separator. */
static unsigned album_key(const char *artist, const char *album) {
    return fnv1a(fnv1a(2166136261u, artist) * 16777619u, album) * 16777619u;
}

static int has_cap(const char *word) {
    char caps[1024] = " ", want[40];
    FILE *f = fopen(R(CAPS), "rb");
    size_t n = f ? fread(caps + 1, 1, sizeof caps - 3, f) : 0;
    if (f) fclose(f);
    caps[n + 1] = ' ', caps[n + 2] = 0;
    for (char *c = caps; *c; ++c)
        if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
    snprintf(want, sizeof want, " %s ", word);
    return !!strstr(caps, want);
}

/* ---- Replies ------------------------------------------------------------------------------ */

typedef struct {
    char rows[REPLY_MAX];
    int n, count;
    char status[16], msg[128], cursor[24];
} rep_t;

/* s escaped into o (room bytes), cut at max bytes on a character's boundary; its length, -1 when
 * it doesn't fit. */
static int esc(char *o, int room, const char *s, int max) {
    int k = 0, n = (int)strlen(s);
    if (n > max) {
        n = max;
        while (n && ((unsigned char)s[n] & 0xc0) == 0x80) --n;
    }
    for (int i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (k + 3 >= room) return -1;
        if (c == '%' || c == '\t' || c == '\n' || c == '\r')
            k += sprintf(o + k, "%%%02X", c);
        else
            o[k++] = (char)c;
    }
    return k;
}
/* A row; 0 when the reply has no room for it. */
static int row(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
               const char *ctx, const char *position) {
    const char *f[] = { kind, uri, title, sub, ctx, position };
    char text[2048];
    int k = 0;
    for (int i = 0; i < 6; ++i) {
        int n = esc(text + k, (int)sizeof text - k - 2, f[i], i == 2 || i == 3 ? 255 : 1024);
        if (n < 0) return 1;
        k += n;
        text[k++] = i < 5 ? '\t' : '\n';
    }
    if (r->count == ROWS || r->n + k > REPLY_MAX - 512) return 0; /* the header's room */
    memcpy(r->rows + r->n, text, (size_t)k);
    r->n += k, r->count++;
    return 1;
}
static void say(rep_t *r, const char *msg) { snprintf(r->msg, sizeof r->msg, "%s", msg); }

/* ---- The queue ---------------------------------------------------------------------------- */

/* Missing tags for the page only. Keep rec[i] exactly as the player wrote it for act's check. */
typedef struct {
    char path[1024];
    int start, end;
    char tag[4][1024]; /* title, artist, album, album artist */
} tags_t;

/* The queue's records, split in place: rec[i] is record i's line, its fields tab-separated. */
typedef struct {
    char *state, *text;
    char *rec[QUEUE_MAX];
    tags_t *extra[QUEUE_MAX + 1]; /* one more for the playing song past the file's end */
    unsigned n, hash;
} queue_t;

static int queue_read(queue_t *q) {
    q->n = 0;
    if (!(q->text = slurp(R(QUEUE)))) return 0;
    char *l = q->text, *e, hash[32];
    q->hash = (unsigned)strtoul(l, &e, 16);
    if (e == l || *e != '\n' ||
        (*value(q->state, "queue", hash, sizeof hash) && q->hash != (unsigned)strtoul(hash, 0, 16)))
        return 0;
    for (l = strchr(l, '\n'); l && *++l && q->n < QUEUE_MAX; l = strchr(l, '\n')) {
        if (!strncmp(l, "more\t", 5)) break;
        q->rec[q->n++] = l;
    }
    for (unsigned i = 0; i < q->n; ++i) {
        *strchrnul(q->rec[i], '\n') = 0;
        q->extra[i] = 0;
    }
    q->extra[q->n] = 0;
    return 1;
}

/* Only the current song can be outside the exported rows. Its real queue index and the
 * player's hash of all the songs identify it, even when the title or elapsed time changes. */
static unsigned record_key(const queue_t *q, unsigned i) {
    return i < q->n ? fnv1a(2166136261u, q->rec[i]) : q->hash;
}

static const char *const state_field[] = { "path",        "title", "artist",   "album",
                                           "albumartist", "track", "cuestart", "cueend" };

/* Field f (path, title, artist, album, album artist, track, CUE start and end) of record i. */
static const char *field(const queue_t *q, unsigned i, int f, char *out, size_t room) {
    if (i > q->n) i = q->n;
    if (f >= 1 && f <= 4 && q->extra[i] && *q->extra[i]->tag[f - 1]) {
        snprintf(out, room, "%s", q->extra[i]->tag[f - 1]);
        return out;
    }
    if (i == q->n) return value(q->state, state_field[f], out, room);
    const char *s = q->rec[i];
    for (; f && s; --f) s = strchr(s, '\t') ? strchr(s, '\t') + 1 : 0;
    snprintf(out, room, "%.*s", s ? (int)strcspn(s, "\t") : 0, s ? s : "");
    return out;
}

static int in(const unsigned *a, unsigned n, unsigned i) {
    while (n--)
        if (a[n] == i) return 1;
    return 0;
}
/* idx gets i once, a record of the n the file has, up to COVERS. */
static void take(unsigned *idx, unsigned *k, unsigned i, unsigned n) {
    if (i < n && *k < COVERS && !in(idx, *k, i)) idx[(*k)++] = i;
}
/* Each index of a comma-separated list that isn't one of not's. */
static void take_list(const char *s, unsigned *idx, unsigned *k, unsigned n, const unsigned *not,
                      unsigned nots) {
    for (char *e; *s; s = e + (*e == ',')) {
        unsigned i = (unsigned)strtoul(s, &e, 10);
        if (e == s) break;
        if (!in(not, nots, i)) take(idx, k, i, n);
    }
}

/* The play order round the song playing, as queue indices into idx, each once: what played before
 * it and isn't to play again, the song, its place in *now, then what plays after it. After is Q2
 * Pod's upnext, or with none the queue's own from the song on. Before is its played, or with none,
 * and the queue's own order after, the queue's own before the song, the last PLAYED: a list
 * started part-way. Q2 Pod without the word coverat opens covers on their first row, so there the
 * order starts at the song. ponytail: Q2 Pod tells at most SHUFFLED of a shuffle's order either
 * way, and one song after under Now Playing's Shuffle button, which draws its next as it goes. */
static unsigned order(const char *state, unsigned pos, unsigned n, unsigned *idx, unsigned *now) {
    static unsigned after[COVERS];
    char v[1024], sh[8];
    unsigned a = 0, k = 0;
    int shuffled = atoi(value(state, "shuffle", sh, sizeof sh)) != 0;
    int own = !*value(state, "upnext", v, sizeof v);
    after[a++] = pos; /* Now Playing has this one even beyond the first 5,000 records. */
    if (!own)
        take_list(v, after, &a, n, &pos, 1);
    else
        for (unsigned i = pos + 1, last = shuffled ? SHUFFLED + 1 : COVERS; i < n && a < last; ++i)
            take(after, &a, i, n);
    if (!has_cap("coverat")) {
    } else if (*value(state, "played", v, sizeof v))
        take_list(v, idx, &k, n, after, a);
    else if (own)
        for (unsigned i = pos > PLAYED ? pos - PLAYED : 0; i < pos; ++i)
            if (!in(after, a, i)) take(idx, &k, i, n);
    *now = k;
    for (unsigned i = 0; i < a && k < COVERS; ++i) idx[k++] = after[i];
    return k;
}

/* Record i's album as Cover Flow tells albums apart (q2-pod's album_cmp): the name and the album
 * artist, else the folder. Only tags ignore ASCII case. All songs with no album share key 0.
 * ponytail: an album artist-less album's disc folders count apart, where Cover Flow joins them. */
static unsigned album_of(const queue_t *q, unsigned i) {
    char album[1024], by[1024];
    if (!*field(q, i, 3, album, sizeof album)) return 0;
    if (*field(q, i, 4, by, sizeof by)) {
        for (char *s = by; *s; ++s) *s += *s >= 'A' && *s <= 'Z' ? 32 : 0;
    } else {
        field(q, i, 0, by, sizeof by);
        char *e = strrchr(by, '/');
        if (e) *e = 0;
    }
    for (char *s = album; *s; ++s) *s += *s >= 'A' && *s <= 'Z' ? 32 : 0;
    unsigned h = album_key(by, album);
    return h | !h;
}
/* The queue in play order. idx[at] is the queue index of the song playing. */
typedef struct {
    queue_t q;
    unsigned at, idx[COVERS];
    int waiting;
} view_t;
static void view_free(view_t *w) { free(w->q.state), free(w->q.text); }

/* Q2 Pod replaces these two files separately on launch and on a shuffle. Wait for a
 * matching pair before showing the queue or acting on a row from it. */
static unsigned view_read(view_t *w) {
    queue_t *q = &w->q;
    char v[32];
    w->at = w->waiting = 0;
    for (int i = 0;; ++i) {
        q->text = 0;
        if ((q->state = slurp(R(STATE)))) {
            int count = *value(q->state, "count", v, sizeof v) ? atoi(v) : -1;
            if (!count && !strcmp(value(q->state, "status", v, sizeof v), "stopped")) return 0;
            int pos = *value(q->state, "pos", v, sizeof v) ? atoi(v) : -1;
            if (pos >= 0 && queue_read(q)) {
                if (count < 0) count = (int)q->n;
                if (pos < count && q->n == (unsigned)(count < QUEUE_MAX ? count : QUEUE_MAX))
                    return order(q->state, (unsigned)pos, q->n, w->idx, &w->at);
            }
        }
        if (i == 20 || !has_cap("player")) break;
        view_free(w);
        nap(50);
    }
    w->waiting = 1;
    return 0;
}

/* A song on the card, for its tags; 0 for anything else. */
static TagLib_File *song_open(const char *song) {
    const char *card = R("/mnt/mmc/");
    char *path = realpath(R(song), 0);
    struct stat st;
    TagLib_File *file = 0;
    if (path && !strncmp(path, card, strlen(card)) && !stat(path, &st) && S_ISREG(st.st_mode))
        file = taglib_file_new(path);
    free(path);
    return file;
}

/* A playlist can point to a file the library doesn't know. Read only the missing tags from
 * that file. A CUE track's tags belong to the sheet, not the whole recording. */
static void file_tags(tags_t *t) {
    static const char *const keys[] = { "TITLE", "ARTIST", "ALBUM", "ALBUMARTIST" };
    if ((*t->tag[1] && *t->tag[2]) || t->start || t->end) return;
    TagLib_File *file = song_open(t->path);
    if (!file) return;
    if (taglib_file_is_valid(file)) {
        const char *name = strrchr(t->path, '/') + 1;
        for (int f = 0; f < 4; ++f) {
            if (*t->tag[f] && (f || strcmp(t->tag[f], name))) continue;
            char **values = taglib_property_get(file, keys[f]);
            if (values && *values) snprintf(t->tag[f], sizeof t->tag[f], "%s", *values);
            if (values) taglib_property_free(values);
        }
    }
    taglib_file_free(file);
}

/* A playlist or folder can give the queue just file names. Look up this page's missing tags
 * together, by the library's filename index even on a shuffle. Only the full path and CUE
 * range identify a song. A busy or missing library leaves the queue usable. */
static void page_tags(view_t *w, unsigned first, unsigned count) {
    static tags_t want[ROWS];
    queue_t *q = &w->q;
    unsigned n = 0;
    char v[1024], params[2 * ROWS] = "";
    for (unsigned j = first; j < count && j - first < ROWS; ++j) {
        unsigned i = w->idx[j];
        if (*field(q, i, 3, v, sizeof v) && *field(q, i, 2, v, sizeof v)) continue;
        tags_t *t = &want[n];
        field(q, i, 0, t->path, sizeof t->path);
        if (strncmp(t->path, "/mnt/mmc/", 9)) continue;
        t->start = atoi(field(q, i, 6, v, sizeof v));
        t->end = atoi(field(q, i, 7, v, sizeof v));
        for (int f = 0; f < 4; ++f) field(q, i, f + 1, t->tag[f], sizeof t->tag[f]);
        const char *name = strrchr(t->path, '/') + 1;
        if (!strcmp(t->tag[0], name)) t->tag[0][0] = 0;
        /* The playing file may already have tags, even before the library has a row. */
        if (i < q->n && j == w->at && !strcmp(t->path, value(q->state, "path", v, sizeof v)) &&
            t->start == atoi(value(q->state, "cuestart", v, sizeof v)) &&
            t->end == atoi(value(q->state, "cueend", v, sizeof v))) {
            for (int f = 0; f < 4; ++f)
                if (!*t->tag[f]) value(q->state, state_field[f + 1], t->tag[f], sizeof t->tag[f]);
            if (!strcmp(t->tag[0], name)) t->tag[0][0] = 0;
        }
        q->extra[i < q->n ? i : q->n] = t;
        strcat(params, n++ ? ",?" : "?");
    }
    if (!n) return;
    /* Have SQLite discard other folders' copies of common names such as 01.flac. */
    char sql[256 + 4 * ROWS];
    snprintf(sql, sizeof sql,
             "select fileurl,ifnull(time,0)*1000,ifnull(time_end,0)*1000,"
             "name,songer,album,albumsonger from songtable where filename in (%s) "
             "and fileurl in (%s)",
             params, params);
    sqlite3 *db = 0;
    sqlite3_stmt *st = 0;
    if (sqlite3_open_v2(R(LIBRARY), &db, SQLITE_OPEN_READONLY, 0) ||
        sqlite3_prepare_v2(db, sql, -1, &st, 0))
        goto done;
    for (unsigned j = 0; j < n; ++j) {
        sqlite3_bind_text(st, j + 1, strrchr(want[j].path, '/') + 1, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, n + j + 1, want[j].path, -1, SQLITE_STATIC);
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *path = (const char *)sqlite3_column_text(st, 0);
        for (unsigned j = 0; path && j < n; ++j) {
            if (strcmp(path, want[j].path) || sqlite3_column_int(st, 1) != want[j].start ||
                sqlite3_column_int(st, 2) != want[j].end)
                continue;
            for (int f = 0; f < 4; ++f) {
                const char *s = (const char *)sqlite3_column_text(st, 3 + f);
                char *tag = want[j].tag[f];
                if (s && !*tag) snprintf(tag, sizeof want[j].tag[f], "%s", s);
            }
        }
    }
done:
    sqlite3_finalize(st);
    sqlite3_close(db);
    for (unsigned j = 0; j < n; ++j) file_tags(&want[j]);
}

/* dir there, and emptied if it has more than most files. */
static void dir_clear(const char *dir, int most) {
    DIR *d = opendir(R(dir));
    char p[700];
    for (struct dirent *e; d && (e = readdir(d));) most -= e->d_name[0] != '.';
    if (d) rewinddir(d);
    for (struct dirent *e; d && most < 0 && (e = readdir(d));)
        if (e->d_name[0] != '.') snprintf(p, sizeof p, "%s/%s", R(dir), e->d_name), unlink(p);
    if (d) closedir(d);
    mkdir(R(dir), 0755);
}
/* Whether Cover Flow has key's picture: an empty file is its mark for an album without. */
static int cached(unsigned key) {
    char p[600];
    struct stat st;
    snprintf(p, sizeof p, "%s/%08x.jpg", R(CACHE), key);
    return !stat(p, &st) && st.st_size > 0;
}

/* The first n records searched for this page. Clear a record's album key on a miss so later
 * rows can skip it without parsing the tags or checking the file again. */
typedef struct {
    unsigned album[QUEUE_MAX], n;
} search_t;

/* Record i's cover's key. Cover Flow names an album's one file by the artist of its first song, so:
 * the album artist's, the song's artist's, then each artist's of the album's songs in the queue,
 * the first with a picture; with none, the song's own. */
static unsigned cover_key(const queue_t *q, unsigned i, search_t *search) {
    char artist[1024], album[1024], other[1024];
    field(q, i, 3, album, sizeof album);
    unsigned own = album_key(field(q, i, 2, artist, sizeof artist), album), last = own, key;
    if (!*album) return own;
    if (*field(q, i, 4, artist, sizeof artist) && cached(key = album_key(artist, album)))
        return key;
    if (cached(own)) return own;
    for (unsigned j = 0, id = album_of(q, i); j < q->n; ++j) {
        if (j == search->n) search->album[search->n++] = album_of(q, j);
        if (search->album[j] != id || strcasecmp(field(q, j, 3, other, sizeof other), album))
            continue;
        key = album_key(field(q, j, 2, artist, sizeof artist), other);
        if (key != last && cached(key)) return key;
        search->album[j] = 0;
        last = key;
    }
    return own;
}

/* A row's cover: a link, named as Q2 Pod looks for it, to key's file in dir. An album Cover Flow
 * hasn't drawn yet has none there, and shows the placeholder. */
static void art_link(unsigned name, const char *dir, unsigned key) {
    char to[600], at[600], tmp[620];
    snprintf(to, sizeof to, "%s/%08x.jpg", R(dir), key);
    snprintf(at, sizeof at, "%s/%08x.jpg", R(ART), name);
    snprintf(tmp, sizeof tmp, "%s.tmp", at);
    unlink(tmp);
    if (symlink(to, tmp) || rename(tmp, at)) unlink(tmp);
}

/* The picture file from, of ffmpeg's type, drawn as to at Cover Flow's size by the Q2's ffmpeg. */
static int shrink(const char *type, const char *from, const char *to) {
    int st = -1;
    pid_t pid = fork();
    if (!pid) {
        execl("/usr/bin/ffmpeg", "ffmpeg", "-nostdin", "-v", "quiet", "-y", "-threads", "1", "-f",
              type, "-i", from, "-frames:v", "1", "-vf",
              "scale=160:160:force_original_aspect_ratio=decrease", "-q:v", "3", "-c:v", "mjpeg",
              "-f", "image2pipe", to, (char *)0);
        _exit(127);
    }
    while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return !st;
}

/* song's own picture made as OWN's key file: an empty one when it has none that can be drawn.
 * Songs with the same picture share one, so an album's is drawn once. ponytail: JPEG and PNG
 * only, and a file whose picture changes shows the old one until a restart. */
static void own_make(const char *song, unsigned key) {
    char at[600], raw[600], tmp[600], pic[600];
    snprintf(at, sizeof at, "%s/%08x.jpg", R(OWN), key);
    snprintf(raw, sizeof raw, "%s/raw", R(OWN));
    snprintf(tmp, sizeof tmp, "%s/tmp", R(OWN));
    TagLib_File *file = song_open(song);
    if (!file) return;
    FILE *f = fopen(at, "wb");
    if (f) fclose(f);
    TagLib_Complex_Property_Attribute ***props = taglib_complex_property_get(file, "PICTURE");
    TagLib_Complex_Property_Picture_Data p = { 0 };
    if (props) taglib_picture_from_complex_property(props, &p);
    const char *type = !p.data || p.size < 4            ? 0
                       : !memcmp(p.data, "\xff\xd8", 2) ? "jpeg_pipe"
                       : !memcmp(p.data, "\x89PNG", 4)  ? "png_pipe"
                                                        : 0;
    if (type) {
        unsigned h = 2166136261u;
        for (unsigned i = 0; i < p.size; ++i) h = (h ^ (unsigned char)p.data[i]) * 16777619u;
        snprintf(pic, sizeof pic, "%s/p%08x.jpg", R(OWN), h);
        if (access(pic, F_OK) && (f = fopen(raw, "wb"))) {
            int ok = fwrite(p.data, 1, p.size, f) == p.size;
            if (!fclose(f) && ok && shrink(type, raw, tmp)) rename(tmp, pic);
            unlink(raw), unlink(tmp);
        }
        if (!link(pic, tmp)) rename(tmp, at);
    }
    if (props) taglib_complex_property_free(props);
    taglib_file_free(file);
}

/* The covers on show whose song's own picture isn't known yet, by row, and the row playing. */
static struct {
    char *song;
    unsigned name;
} todo[COVERS];
static unsigned todo_at;

/* Record x's cover as row i's: the song's own picture when it's made. Until then, or with none,
 * its album's from Cover Flow. */
static void row_cover(const queue_t *q, unsigned x, unsigned i, const char *ctx, search_t *search) {
    char song[1024], p[600];
    struct stat st;
    unsigned name = fnv1a(fnv1a(fnv1a(2166136261u, "jump"), "\t"), ctx);
    unsigned key = fnv1a(2166136261u, field(q, x, 0, song, sizeof song));
    snprintf(p, sizeof p, "%s/%08x.jpg", R(OWN), key);
    int known = !stat(p, &st);
    if (known && st.st_size) {
        art_link(name, OWN, key);
        return;
    }
    art_link(name, CACHE, cover_key(q, x, search));
    if (known || strncmp(song, "/mnt/mmc/", 9)) return;
    free(todo[i].song); /* the page asked for again */
    todo[i].song = strdup(song), todo[i].name = name;
}

/* The song nearest the one playing, within so many rows, given its own picture. 0: none left. */
static int own_next(unsigned within) {
    for (unsigned d = 0; d <= within && d < COVERS; ++d)
        for (int side = 0; side < 2; ++side) {
            unsigned i = side ? todo_at - d : todo_at + d;
            if (i >= COVERS || !todo[i].song) continue;
            char p[600];
            struct stat st;
            unsigned key = fnv1a(2166136261u, todo[i].song);
            snprintf(p, sizeof p, "%s/%08x.jpg", R(OWN), key);
            if (stat(p, &st)) own_make(todo[i].song, key);
            if (!stat(p, &st) && st.st_size) art_link(todo[i].name, OWN, key);
            free(todo[i].song), todo[i].song = 0;
            return 1;
        }
    return 0;
}

/* The menu's covers from cursor on. Keep the queue index and a hash of its record in the row
 * so a press can check that the same song is still there. */
static void page_covers(rep_t *r, const char *cursor) {
    static view_t w;
    static search_t search;
    search.n = 0;
    unsigned k = view_read(&w), i = (unsigned)atoi(cursor);
    int at = has_cap("coverat"), menu = at && has_cap("options");
    if (!k) {
        const char *msg = "Nothing playing";
        if (!has_cap("player"))
            msg = "Update Q2 Pod";
        else if (w.waiting) {
            char title[1024], artist[1024];
            msg = w.q.state ? "Waiting for queue" : "Waiting for player";
            if (*value(w.q.state, "title", title, sizeof title))
                row(r, "info", "", title, value(w.q.state, "artist", artist, sizeof artist), "",
                    "");
        }
        row(r, "info", "", msg, "", "", "");
        say(r, "refresh"); /* asked again every 2 s: covers once a song plays */
    }
    if (k && !i) {
        /* Only the next list replaces these links. Q2 Pod can still read them on Return from
         * Now Playing after the server has gone idle and exited. */
        dir_clear(ART, 0);
        dir_clear(OWN, 2 * COVERS);
        for (unsigned j = 0; j < COVERS; ++j) free(todo[j].song), todo[j].song = 0;
    }
    page_tags(&w, i, k);
    for (; i < k; ++i) {
        char ctx[40], title[1024], artist[1024];
        unsigned x = w.idx[i];
        field(&w.q, x, 1, title, sizeof title);
        field(&w.q, x, 2, artist, sizeof artist);
        snprintf(ctx, sizeof ctx, "s %u %08x", x, record_key(&w.q, x));
        if (!row(r, "action", "jump", title, artist, ctx, menu && i != w.at ? "hold" : "")) break;
        row_cover(&w.q, x, i, ctx, &search);
    }
    todo_at = w.at;
    /* Cover Flow loads three covers either side as it opens. Have those right, in 2 s at most:
     * serve makes the rest. */
    if (k && i == k) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        for (time_t end = t.tv_sec + 2; t.tv_sec < end && own_next(3);)
            clock_gettime(CLOCK_MONOTONIC, &t);
    }
    if (k) snprintf(r->msg, sizeof r->msg, at ? "covers %u" : "covers", w.at);
    if (k && i < k) snprintf(r->cursor, sizeof r->cursor, "%u", i);
    view_free(&w);
}

/* lines to Q2 Pod's player as one request, its answer waited for: 1 once it is ok, else 0 with why
 * as r's message. */
static int ask_player(rep_t *r, const char *lines) {
    static unsigned n;
    char req[1024], seq[24], tmp[620], *done = 0;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    snprintf(seq, sizeof seq, "%lx%x", (long)t.tv_nsec, ++n);
    int len = snprintf(req, sizeof req, "%s\n%s", seq, lines);
    snprintf(tmp, sizeof tmp, "%s.tmp", R(ASK));
    FILE *f = fopen(tmp, "wb");
    int ok = f && len < (int)sizeof req && fwrite(req, 1, (size_t)len, f) == (size_t)len;
    if (f && fclose(f)) ok = 0;
    if (!ok || rename(tmp, R(ASK))) {
        unlink(tmp);
        say(r, "Couldn't ask the player");
        return 0;
    }
    size_t sl = strlen(seq);
    for (int i = 0; i < 100; ++i, nap(20)) { /* Q2 Pod reads it within about 30 ms */
        done = slurp(R(DONE));
        if (done && !strncmp(done, seq, sl) && done[sl] == ' ') break;
        free(done), done = 0;
    }
    char *why = done ? strstr(done, ": ") : 0;
    ok = done && !strcmp(done + sl, " ok\n");
    if (why)
        say(r, why + 2), r->msg[strcspn(r->msg, "\n")] = 0;
    else if (!ok)
        say(r, "The player didn't answer");
    free(done);
    return ok;
}
/* Until the state's key is (same) or isn't (!same) v, a second at most: not any change, as sec
 * ticks. */
static int wait_state(const char *key, const char *v, int same) {
    char now[1024];
    for (int i = 0; i < 50; ++i, nap(20)) {
        char *s = slurp(R(STATE));
        int there = s && (!strcmp(value(s, key, now, sizeof now), v)) == same;
        free(s);
        if (there) return 1;
    }
    return 0;
}

/* A jump to the current song can restart it. Open Now Playing directly if it's playing or
 * paused. With older firmware the covers stay in front. */
static void act(rep_t *r, const char *op, const char *ctx) {
    static view_t w;
    char v[1024], line[48];
    unsigned k = view_read(&w), x, key;
    if (!k || sscanf(ctx, "s %u %x", &x, &key) != 2 || !in(w.idx, k, x) ||
        record_key(&w.q, x) != key) {
        say(r, "The queue has changed");
    } else if (!strcmp(op, "jump")) {
        value(w.q.state, "status", v, sizeof v);
        int ready = x == w.idx[w.at] && (!strcmp(v, "playing") || !strcmp(v, "paused"));
        if (!ready) {
            snprintf(line, sizeof line, "jump %u\n", x);
            snprintf(v, sizeof v, "%u", x);
            if (ask_player(r, line)) {
                ready = wait_state("pos", v, 1);
                if (!ready) say(r, "The player didn't switch songs");
            }
        }
        if (ready && has_cap("playernow")) say(r, "playernow");
    } else if (x == w.idx[w.at]) {
        say(r, "It's playing");
    } else if (!strcmp(op, "hold")) {
        /* A shuffle's actual next song may be past the exported rows and have no cover. */
        unsigned next = *value(w.q.state, "upnext", v, sizeof v) ? (unsigned)strtoul(v, 0, 10)
                                                                 : w.idx[w.at] + 1;
        if (x != next) row(r, "action", "next", "Play Next", "", ctx, "");
        row(r, "action", "drop", "Remove from Queue", "", ctx, "");
        say(r, "options");
    } else {
        int drop = !strcmp(op, "drop");
        const char *changed = drop ? "queue" : "upnext";
        value(w.q.state, changed, v, sizeof v);
        snprintf(line, sizeof line, "%s %u\n", drop ? "remove" : "playnext", x);
        if (ask_player(r, line)) wait_state(changed, v, 0);
    }
    view_free(&w);
}

/* ---- The server --------------------------------------------------------------------------- */

static void handle(char **a, int n, rep_t *r) {
    const char *op = n > 1 ? a[1] : "", *x = n > 2 ? a[2] : "";
    snprintf(r->status, sizeof r->status, "ok");
    if (!strcmp(op, "menu"))
        page_covers(r, x);
    else if (!strcmp(op, "jump") || !strcmp(op, "hold") || !strcmp(op, "next") ||
             !strcmp(op, "drop"))
        act(r, op, x);
    else
        snprintf(r->status, sizeof r->status, "unsupported");
}

static int hexv(char c) {
    return c >= '0' && c <= '9'                 ? c - '0'
           : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10
                                                : -1;
}
/* s's escapes undone in place: 0 when one isn't a % and two hex digits, or is a NUL's. */
static int unescape(char *s) {
    char *o = s;
    for (; *s; ++o) {
        if (*s != '%') {
            *o = *s++;
            continue;
        }
        int hi = hexv(s[1]), lo = hi < 0 ? -1 : hexv(s[2]);
        if (lo < 0 || !(hi << 4 | lo)) return 0;
        *o = (char)(hi << 4 | lo), s += 3;
    }
    *o = 0;
    return 1;
}

static void serve_one(int fd) {
    static char req[REQ_MAX + 1];
    static rep_t r;
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    int n = 0;
    for (int in; n < REQ_MAX && (in = (int)read(fd, req + n, (size_t)(REQ_MAX - n))) > 0;) n += in;
    req[n] = 0;
    r.n = r.count = 0, r.status[0] = r.msg[0] = r.cursor[0] = 0;
    char *a[16], *first = n < REQ_MAX && !strncmp(req, "Q2SPOT/1\n", 9) ? req + 9 : 0;
    int k = 0;
    if (first) {
        first[strcspn(first, "\n")] = 0;
        for (char *s = first; s && k < 16;) a[k++] = strsep(&s, "\t");
        for (int i = 0; i < k; ++i)
            if (!unescape(a[i])) k = 0;
    }
    if (k >= 2)
        handle(a, k, &r);
    else
        snprintf(r.status, sizeof r.status, "bad");
    char head[512], m[400], cu[64], id[32] = "0";
    if (k) snprintf(id, sizeof id, "%.20s", a[0]);
    int mn = esc(m, sizeof m, r.msg, 120), cn = esc(cu, sizeof cu, r.cursor, 24);
    m[mn < 0 ? 0 : mn] = 0, cu[cn < 0 ? 0 : cn] = 0;
    int h = snprintf(head, sizeof head, "Q2SPOT/1\n%s\t%s\t%s\t%s\n", id, r.status, m, cu);
    if (write(fd, head, (size_t)h) == h)
        for (int at = 0, w; at < r.n; at += w)
            if ((w = (int)write(fd, r.rows + at, (size_t)(r.n - at))) <= 0) break;
    close(fd);
}

static volatile sig_atomic_t quit;
static void on_term(int sig) { quit = sig; }

static int serve(void) {
    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, 0);
    sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    struct sockaddr_un addr = { AF_UNIX, "" };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", R(SOCK));
    unlink(addr.sun_path);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0 || bind(s, (struct sockaddr *)&addr, sizeof addr) || listen(s, 4)) return 1;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    time_t last = t.tv_sec;
    while (!quit && t.tv_sec - last <= IDLE_S) { /* idle, it ends: Q2 Pod starts it again */
        struct pollfd p = { s, POLLIN, 0 };
        int more = own_next(COVERS);
        if (poll(&p, 1, more ? 0 : 1000) > 0) {
            int fd = accept(s, 0, 0);
            if (fd >= 0) serve_one(fd), last = t.tv_sec;
        }
        clock_gettime(CLOCK_MONOTONIC, &t);
    }
    close(s);
    unlink(addr.sun_path);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--version")) return puts(VERSION) < 0;
    return serve();
}
