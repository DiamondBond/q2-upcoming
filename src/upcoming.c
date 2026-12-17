/* Upcoming for the Shanling Q2, a Q2 Pod card app (README.md): the queue as Cover Flow, what
 * played, the song playing and the ones after it in the order they play, a cover a song, an album
 * or a folder. Its pages are Q2SPOT/1 levels (q2-pod's docs/librespot.md) whose replies say
 * "covers", so Q2 Pod draws them as the theme's own Cover Flow. The queue and the order come from
 * Q2 Pod's player files (q2app's player=1): /tmp/q2-player and /tmp/q2-player.queue. Each cover is
 * the album's picture from Cover Flow's own cache on the card, linked, never decoded here. Centre
 * plays a song and a held Play/Pause offers Play Next and Remove from Queue, through
 * /tmp/q2-upcoming.player. */
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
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
#define REPLY_MAX (64 << 10)        /* Q2SPOT/1's limits */
#define REQ_MAX (8 << 10)
#define ROWS 50     /* a reply's rows, as Q2 Pod reads them */
#define COVERS 500  /* and the pages it fetches for covers: ten */
#define SHUFFLED 50 /* the order Q2 Pod gives under a shuffle (its upnext) */
#define PLAYED 50   /* and what played before (its played), as many */
#define QUEUE_MAX 5000
#define FILE_MAX (4 << 20)
#define IDLE_S 300

/* A path, under UPCOMING_ROOT on a computer (the checks), as it is on the Q2 otherwise. */
static const char *R(const char *path) {
    static char buf[4][600];
    static unsigned k;
    const char *root = getenv("UPCOMING_ROOT");
    char *b = buf[k++ & 3];
    snprintf(b, sizeof *buf, "%s%s", root ? root : "", path);
    return b;
}

static void nap(int ms) {
    struct timespec t = { 0, ms * 1000000L };
    nanosleep(&t, 0);
}

/* A file's text, NUL-ended, malloc'd; 0 when it can't be read. */
static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    char *b = f ? malloc(FILE_MAX + 1) : 0;
    size_t n = b ? fread(b, 1, FILE_MAX, f) : 0;
    if (f) fclose(f);
    if (b) b[n] = 0;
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

/* The queue's records, split in place: rec[i] is record i's line, its fields tab-separated. */
typedef struct {
    char *text;
    char *rec[QUEUE_MAX];
    unsigned n, hash;
} queue_t;

static int queue_read(queue_t *q) {
    q->n = 0;
    if (!(q->text = slurp(R(QUEUE)))) return 0;
    char *l = q->text, *e;
    q->hash = (unsigned)strtoul(l, &e, 16);
    for (l = strchr(l, '\n'); l && *++l && q->n < QUEUE_MAX; l = strchr(l, '\n')) {
        if (!strncmp(l, "more\t", 5)) break;
        q->rec[q->n++] = l;
    }
    for (unsigned i = 0; i < q->n; ++i) *strchrnul(q->rec[i], '\n') = 0;
    return 1;
}
/* Field f (0 path, 1 title, 2 artist, 3 album, 4 album artist) of record i, copied into out. */
static const char *field(const queue_t *q, unsigned i, int f, char *out, size_t room) {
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
static unsigned order(const char *state, unsigned n, unsigned *idx, unsigned *now) {
    static unsigned after[COVERS];
    char v[1024], sh[8];
    unsigned pos = (unsigned)atoi(value(state, "pos", v, sizeof v)), a = 0, k = 0;
    if (!*v || pos >= n) return 0;
    int shuffled = atoi(value(state, "shuffle", sh, sizeof sh)) != 0;
    int own = !*value(state, "upnext", v, sizeof v);
    take(after, &a, pos, n);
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
    for (unsigned i = 0; i < a; ++i) take(idx, &k, after[i], n);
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
/* Record i's group in a view: Albums' is its album, Folders' its folder's path hashed. */
static unsigned group(const queue_t *q, unsigned i, char view) {
    char a[1024];
    if (view == 'a') return album_of(q, i);
    field(q, i, 0, a, sizeof a);
    char *e = strrchr(a, '/');
    if (e) *e = 0;
    return fnv1a(2166136261u, a);
}

/* A view's covers: Songs ('s') a cover a song, in play order; Albums ('a') and Folders ('f') one a
 * group, where its first song in that order is. first gets each cover's song, key its group's,
 * *at the cover of the song playing; the count. */
typedef struct {
    queue_t q;
    char *state;
    unsigned pos, n, at, first[COVERS], key[COVERS];
} view_t;
static unsigned view_read(view_t *w, char view) {
    static unsigned idx[COVERS];
    unsigned now = 0, k;
    w->state = 0, w->q.text = 0, w->n = w->at = 0;
    for (int i = 0; i < 20 && !(w->state = slurp(R(STATE))) && has_cap("player"); ++i)
        nap(50); /* the app just started: Q2 Pod writes it on its next look */
    k = w->state && queue_read(&w->q) ? order(w->state, w->q.n, idx, &now) : 0;
    w->pos = k ? idx[now] : 0;
    for (unsigned i = 0, j; i < k; ++i) {
        unsigned g =
            view == 's' ? fnv1a(2166136261u, w->q.rec[idx[i]]) : group(&w->q, idx[i], view);
        for (j = 0; view != 's' && j < w->n && w->key[j] != g;) ++j;
        if (view == 's' || j == w->n) j = w->n++, w->key[j] = g, w->first[j] = idx[i];
        if (i == now) w->at = j;
    }
    return w->n;
}
static void view_free(view_t *w) { free(w->state), free(w->q.text); }

/* The art folder emptied: the last list's covers go. */
static void art_clear(void) {
    DIR *d = opendir(R(ART));
    char p[700];
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.') snprintf(p, sizeof p, "%s/%s", R(ART), e->d_name), unlink(p);
    if (d) closedir(d);
    mkdir(R(ART), 0755);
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

/* The row's cover: a link, named as Q2 Pod looks for it, to key's in Cover Flow's cache. An album
 * Cover Flow hasn't drawn yet has none there, and shows the placeholder. */
static void art_link(const char *uri, const char *ctx, unsigned key) {
    char to[600], at[600], tmp[620];
    snprintf(to, sizeof to, "%s/%08x.jpg", R(CACHE), key);
    snprintf(at, sizeof at, "%s/%08x.jpg", R(ART),
             fnv1a(fnv1a(fnv1a(2166136261u, uri), "\t"), ctx));
    snprintf(tmp, sizeof tmp, "%s.tmp", at);
    unlink(tmp);
    if (symlink(to, tmp) || rename(tmp, at)) unlink(tmp);
}

static void page_menu(rep_t *r) {
    row(r, "list", "songs", "Songs", "", "", "");
    row(r, "list", "albums", "Albums", "", "", "");
    row(r, "list", "folders", "Folders", "", "", "");
}

/* A view's covers from cursor on. Each row's context names its song ("s <index> <its record's
 * hash>") or its group ("a <key>", "f <key>"), so a press finds it again in the queue as it is
 * then; a held Play/Pause asks what it can do, where Q2 Pod shows that as a menu (options). */
static void page_covers(rep_t *r, char view, const char *cursor) {
    static view_t w;
    static search_t search;
    search.n = 0;
    unsigned k = view_read(&w, view), i = (unsigned)atoi(cursor);
    int at = has_cap("coverat"), menu = at && has_cap("options");
    if (!k) {
        row(r, "info", "", has_cap("player") ? "Nothing playing" : "Update Q2 Pod", "", "", "");
        say(r, "refresh"); /* asked again every 2 s: covers once a song plays */
    }
    if (k && !i) art_clear();
    for (; i < k; ++i) {
        char ctx[40], title[1024], artist[1024], album[1024], path[1024];
        unsigned x = w.first[i];
        field(&w.q, x, 1, title, sizeof title);
        field(&w.q, x, 2, artist, sizeof artist);
        field(&w.q, x, 3, album, sizeof album);
        const char *t = title;
        if (view == 'a') {
            t = *album ? album : "Unknown Album";
            if (*field(&w.q, x, 4, path, sizeof path)) strcpy(artist, path); /* the album's */
        }
        if (view == 'f') {
            char *e = strrchr(field(&w.q, x, 0, path, sizeof path), '/');
            for (*(e ? e : path) = 0, t = path; strchr(t, '/');) t = strchr(t, '/') + 1;
            if (!*t) t = "Unknown Folder";
        }
        if (view == 's')
            snprintf(ctx, sizeof ctx, "s %u %08x", x, w.key[i]);
        else
            snprintf(ctx, sizeof ctx, "%c %08x", view, w.key[i]);
        if (!row(r, "action", "jump", t, artist, ctx,
                 menu && !(view == 's' && x == w.pos) ? "hold" : ""))
            break;
        art_link("jump", ctx, cover_key(&w.q, x, &search));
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
    if (!done)
        say(r, "The player didn't answer");
    else if (why)
        say(r, why + 2), r->msg[strcspn(r->msg, "\n")] = 0;
    free(done);
    return done && !why;
}
/* Until the state's key is (same) or isn't (!same) v, a second at most: not any change, as sec
 * ticks. */
static void wait_state(const char *key, const char *v, int same) {
    char now[1024];
    for (int i = 0; i < 50; ++i, nap(20)) {
        char *s = slurp(R(STATE));
        int there = s && (!strcmp(value(s, key, now, sizeof now), v)) == same;
        free(s);
        if (there) break;
    }
}

/* A row's press. Centre ("jump"): its song, or its group's first, the one playing for its own
 * group. Its held Play/Pause ("hold"): what it can do, as options, for Q2 Pod's hold menu; a pick
 * there is "next", its song, or its group's songs in their order, to play after the one playing,
 * or "drop", them out of the queue. Neither touches the song playing. */
static void act(rep_t *r, const char *op, const char *ctx) {
    static view_t w;
    char view = ctx[0], v[1024], lines[1024];
    unsigned x = 0, key = 0, found = 0;
    if (view != 's' && view != 'a' && view != 'f') view = 's';
    unsigned k = view_read(&w, view);
    if (view == 's' ? sscanf(ctx, "s %u %x", &x, &key) == 2 : sscanf(ctx + 1, " %x", &key) == 1)
        for (unsigned i = 0; i < k && !found; ++i)
            if (w.key[i] == key && (view != 's' || w.first[i] == x))
                found = 1, x = i == w.at ? w.pos : w.first[i]; /* the playing one's group: it */
    if (!found) {
        say(r, "The queue has changed");
    } else if (!strcmp(op, "jump")) {
        snprintf(lines, sizeof lines, "jump %u\n", x);
        snprintf(v, sizeof v, "%u", x);
        if (ask_player(r, lines)) wait_state("pos", v, 1);
    } else if (!strcmp(op, "hold")) {
        /* only what applies, the one that takes away last; a group's say how many songs */
        char t[48];
        unsigned m = 0;
        for (unsigned i = 0; i < w.q.n; ++i)
            m += i != w.pos && (view == 's' ? i == x : group(&w.q, i, view) == key);
        if (view != 's' || w.at + 1 >= k || w.first[w.at + 1] != x) {
            snprintf(t, sizeof t, "Play %u Songs Next", m);
            row(r, "action", "next", m > 1 ? t : "Play Next", "", ctx, "");
        }
        snprintf(t, sizeof t, "Remove %u Songs", m);
        row(r, "action", "drop", m > 1 ? t : "Remove from Queue", "", ctx, "");
        say(r, m ? "options" : "It's playing");
        if (!m) r->n = r->count = 0;
    } else {
        int drop = op[0] == 'd';
        unsigned did = 0, n = 0, ok = 1;
        value(w.state, drop ? "queue" : "upnext", v, sizeof v);
        /* from the end: an index stays right as the ones after it go, and each Play Next goes in
         * before the last, so they play in their order; 16 lines a request */
        for (unsigned i = w.q.n; ok && i-- > 0;)
            if (i != w.pos && (view == 's' ? i == x : group(&w.q, i, view) == key)) {
                n += (unsigned)snprintf(lines + n, sizeof lines - n, "%s %u\n",
                                        drop ? "remove" : "playnext", i);
                if (++did % 16 == 0) ok = ask_player(r, lines), n = 0;
            }
        if (ok && n) ok = ask_player(r, lines);
        if (!did)
            say(r, "It's playing");
        else if (ok)
            wait_state(drop ? "queue" : "upnext", v, 0);
    }
    view_free(&w);
}

/* ---- The server --------------------------------------------------------------------------- */

static void handle(char **a, int n, rep_t *r) {
    const char *op = n > 1 ? a[1] : "", *x = n > 2 ? a[2] : "";
    snprintf(r->status, sizeof r->status, "ok");
    if (!strcmp(op, "menu"))
        page_menu(r);
    else if (!strcmp(op, "songs") || !strcmp(op, "albums") || !strcmp(op, "folders"))
        page_covers(r, op[0], x);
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
        if (poll(&p, 1, 1000) > 0) {
            int fd = accept(s, 0, 0);
            if (fd >= 0) serve_one(fd), last = t.tv_sec;
        }
        clock_gettime(CLOCK_MONOTONIC, &t);
    }
    close(s);
    unlink(addr.sun_path);
    art_clear();
    rmdir(R(ART));
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--version")) return puts(VERSION) < 0;
    return serve();
}
