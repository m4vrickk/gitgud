/* Commit objects, identities, and history traversal. */
#include "gitgud.h"

/* ------------------------------------------------------------ identity */
static char *tz_string(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    long off = tm.tm_gmtoff / 60;
    return xasprintf("%c%02ld%02ld", off < 0 ? '-' : '+', labs(off) / 60, labs(off) % 60);
}

static char *ident_field(int author, int email)
{
    const char *env = getenv(author ? (email ? "GIT_AUTHOR_EMAIL" : "GIT_AUTHOR_NAME")
                                    : (email ? "GIT_COMMITTER_EMAIL" : "GIT_COMMITTER_NAME"));
    if (env && *env) return xstrdup(env);
    char *v = config_get(email ? "user.email" : "user.name");
    if (v && *v) return v;
    free(v);
    return NULL;
}

char *ident_string(int author)
{
    char *name = ident_field(author, 0), *mail = ident_field(author, 1);
    if (!name || !mail)
        die("Author identity unknown\n\n"
            "Tell gitgud who you are:\n\n"
            "  gitgud config user.name \"Your Name\"\n"
            "  gitgud config user.email \"you@example.com\"\n\n"
            "(or set GIT_AUTHOR_NAME / GIT_AUTHOR_EMAIL / GIT_COMMITTER_NAME / GIT_COMMITTER_EMAIL)");
    const char *date = getenv(author ? "GIT_AUTHOR_DATE" : "GIT_COMMITTER_DATE");
    char *r;
    long ts; char tz[16];
    if (date && sscanf(date, "%ld %15s", &ts, tz) == 2) {
        r = xasprintf("%s <%s> %ld %s", name, mail, ts, tz);
    } else {
        char *z = tz_string();
        r = xasprintf("%s <%s> %lld %s", name, mail, (long long)time(NULL), z);
        free(z);
    }
    free(name); free(mail);
    return r;
}

size_t ident_name_len(const char *ident)
{
    const char *gt = strrchr(ident, '>');
    return gt ? (size_t)(gt - ident) + 1 : strlen(ident);
}

void format_ident_date(const char *ident, sbuf *out)
{
    const char *gt = strrchr(ident, '>');
    long ts = 0; char tz[16] = "+0000";
    if (gt) sscanf(gt + 1, " %ld %15s", &ts, tz);
    int sign = tz[0] == '-' ? -1 : 1;
    long hh = 0, mm = 0;
    if (strlen(tz) >= 5) { hh = (tz[1] - '0') * 10 + (tz[2] - '0'); mm = (tz[3] - '0') * 10 + (tz[4] - '0'); }
    time_t t = (time_t)(ts + sign * (hh * 3600 + mm * 60));
    struct tm tm;
    gmtime_r(&t, &tm);
    char buf[64];
    strftime(buf, sizeof buf, "%a %b %-d %H:%M:%S %Y", &tm);
    sb_addf(out, "%s %s", buf, tz);
}

/* -------------------------------------------------------------- commits */
static long ident_ts(const char *ident)
{
    const char *gt = strrchr(ident, '>');
    long ts = 0;
    if (gt) sscanf(gt + 1, " %ld", &ts);
    return ts;
}

commit_t *commit_load(const oid_t *oid)
{
    char type[16]; size_t len;
    char *data = read_object(oid, type, &len);
    if (!data) die("cannot read object %s", oid_hex(oid));
    if (strcmp(type, "commit") != 0) die("object %s is a %s, not a commit", oid_hex(oid), type);
    commit_t *c = xcalloc(1, sizeof *c);
    c->oid = *oid;
    char *p = data;
    int have_tree = 0;
    while (*p && *p != '\n') {
        char *eol = strchr(p, '\n');
        if (!eol) die("corrupt commit %s", oid_hex(oid));
        *eol = 0;
        if (starts_with(p, "tree ")) {
            if (oid_from_hex(p + 5, &c->tree) < 0) die("corrupt commit %s", oid_hex(oid));
            have_tree = 1;
        } else if (starts_with(p, "parent ")) {
            c->parents = xrealloc(c->parents, (c->nparents + 1) * sizeof(oid_t));
            if (oid_from_hex(p + 7, &c->parents[c->nparents]) < 0) die("corrupt commit %s", oid_hex(oid));
            c->nparents++;
        } else if (starts_with(p, "author ")) {
            c->author = xstrdup(p + 7);
        } else if (starts_with(p, "committer ")) {
            c->committer = xstrdup(p + 10);
        }
        p = eol + 1;
    }
    if (!have_tree) die("commit %s has no tree", oid_hex(oid));
    if (*p == '\n') p++;
    c->message = xstrdup(p);
    if (!c->author) c->author = xstrdup("unknown <unknown> 0 +0000");
    if (!c->committer) c->committer = xstrdup(c->author);
    c->author_ts = ident_ts(c->author);
    c->committer_ts = ident_ts(c->committer);
    free(data);
    return c;
}

void commit_free(commit_t *c)
{
    if (!c) return;
    free(c->parents); free(c->author); free(c->committer); free(c->message);
    free(c);
}

void commit_create(const oid_t *tree, const oid_t *parents, size_t np, const char *msg,
                   const char *author_override, oid_t *out)
{
    sbuf b = SBUF_INIT;
    sb_addf(&b, "tree %s\n", oid_hex(tree));
    for (size_t i = 0; i < np; i++) sb_addf(&b, "parent %s\n", oid_hex(&parents[i]));
    char *author = author_override ? xstrdup(author_override) : ident_string(1);
    char *committer = ident_string(0);
    sb_addf(&b, "author %s\ncommitter %s\n\n", author, committer);
    free(author); free(committer);
    size_t ml = strlen(msg);
    while (ml && (msg[ml-1] == '\n' || msg[ml-1] == ' ' || msg[ml-1] == '\t' || msg[ml-1] == '\r')) ml--;
    if (!ml) die("aborting commit due to empty commit message");
    sb_add(&b, msg, ml);
    sb_addc(&b, '\n');
    hash_object_buf("commit", b.buf, b.len, 1, out);
    sb_free(&b);
}

int peel_to_commit(oid_t *oid)
{
    for (int i = 0; i < 10; i++) {
        char type[16]; size_t len;
        char *d = read_object(oid, type, &len);
        if (!d) return -1;
        if (strcmp(type, "commit") == 0) { free(d); return 0; }
        if (strcmp(type, "tag") == 0 && starts_with(d, "object ") && oid_from_hex(d + 7, oid) == 0) { free(d); continue; }
        free(d);
        return -1;
    }
    return -1;
}

/* ---------------------------------------------------------------- oidset */
static size_t oh(const oid_t *o, size_t cap)
{
    uint32_t h = (uint32_t)o->b[0] << 24 | (uint32_t)o->b[1] << 16 | (uint32_t)o->b[2] << 8 | o->b[3];
    return h % cap;
}

int oidset_has(const oidset *s, const oid_t *o)
{
    if (!s->cap) return 0;
    for (size_t i = oh(o, s->cap);; i = (i + 1) % s->cap) {
        if (oid_is_null(&s->k[i])) return 0;
        if (oid_eq(&s->k[i], o)) return 1;
    }
}

int oidset_add(oidset *s, const oid_t *o)
{
    if (oidset_has(s, o)) return 0;
    if ((s->n + 1) * 2 > s->cap) {
        oidset ns = { NULL, 0, s->cap ? s->cap * 2 : 64 };
        ns.k = xcalloc(ns.cap, sizeof(oid_t));
        for (size_t i = 0; i < s->cap; i++) {
            if (oid_is_null(&s->k[i])) continue;
            size_t j = oh(&s->k[i], ns.cap);
            while (!oid_is_null(&ns.k[j])) j = (j + 1) % ns.cap;
            ns.k[j] = s->k[i];
            ns.n++;
        }
        free(s->k);
        *s = ns;
    }
    size_t j = oh(o, s->cap);
    while (!oid_is_null(&s->k[j])) j = (j + 1) % s->cap;
    s->k[j] = *o;
    s->n++;
    return 1;
}

void oidset_free(oidset *s) { free(s->k); memset(s, 0, sizeof *s); }

/* --------------------------------------------------------------- revwalk */
static void rw_push(revwalk *w, const oid_t *o)
{
    if (!oidset_add(&w->seen, o)) return;
    if (w->n == w->cap) { w->cap = w->cap ? w->cap * 2 : 16; w->q = xrealloc(w->q, w->cap * sizeof(commit_t *)); }
    w->q[w->n++] = commit_load(o);
}

void revwalk_init(revwalk *w, const oid_t *start)
{
    memset(w, 0, sizeof *w);
    rw_push(w, start);
}

commit_t *revwalk_next(revwalk *w)
{
    if (!w->n) return NULL;
    size_t best = 0;
    for (size_t i = 1; i < w->n; i++)
        if (w->q[i]->committer_ts > w->q[best]->committer_ts) best = i;
    commit_t *c = w->q[best];
    memmove(&w->q[best], &w->q[best + 1], (w->n - best - 1) * sizeof(commit_t *));
    w->n--;
    for (size_t i = 0; i < c->nparents; i++) rw_push(w, &c->parents[i]);
    return c;
}

void revwalk_free(revwalk *w)
{
    for (size_t i = 0; i < w->n; i++) commit_free(w->q[i]);
    free(w->q);
    oidset_free(&w->seen);
    memset(w, 0, sizeof *w);
}

int is_ancestor(const oid_t *anc, const oid_t *desc)
{
    revwalk w;
    revwalk_init(&w, desc);
    commit_t *c;
    int found = 0;
    while ((c = revwalk_next(&w))) {
        int hit = oid_eq(&c->oid, anc);
        commit_free(c);
        if (hit) { found = 1; break; }
    }
    revwalk_free(&w);
    return found;
}

int merge_base(const oid_t *a, const oid_t *b, oid_t *out)
{
    oidset anc = { 0 };
    revwalk w;
    commit_t *c;
    revwalk_init(&w, a);
    while ((c = revwalk_next(&w))) { oidset_add(&anc, &c->oid); commit_free(c); }
    revwalk_free(&w);

    int found = -1;
    revwalk_init(&w, b);
    while ((c = revwalk_next(&w))) {
        if (oidset_has(&anc, &c->oid)) { *out = c->oid; found = 0; commit_free(c); break; }
        commit_free(c);
    }
    revwalk_free(&w);
    oidset_free(&anc);
    return found;
}
