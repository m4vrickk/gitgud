/* References: HEAD, branches, tags, packed-refs (read), and revision parsing. */
#include "gitgud.h"
#include <ctype.h>
#include <dirent.h>

static void rtrim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n-1] == '\n' || s[n-1] == '\r' || s[n-1] == ' ' || s[n-1] == '\t')) s[--n] = 0;
}

int check_refname(const char *name)
{
    if (!*name || name[0] == '/' || name[strlen(name) - 1] == '/' || name[strlen(name) - 1] == '.') return 0;
    if (strcmp(name, "@") == 0 || strstr(name, "..") || strstr(name, "//") || strstr(name, "@{")) return 0;
    size_t n = strlen(name);
    if (n > 5 && strcmp(name + n - 5, ".lock") == 0) return 0;
    for (const char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7f || strchr(" ~^:?*[\\", c)) return 0;
        if (c == '.' && (p == name || p[-1] == '/')) return 0;
    }
    return 1;
}

/* ---------------------------------------------------------- packed-refs */
static int packed_lookup(const char *name, oid_t *out)
{
    char *path = git_path("packed-refs");
    char *d; size_t l;
    int rc = read_file(path, (void **)&d, &l);
    free(path);
    if (rc < 0) return -1;
    int found = -1;
    for (char *line = strtok(d, "\n"); line; line = strtok(NULL, "\n")) {
        if (line[0] == '#' || line[0] == '^' || strlen(line) < 42) continue;
        if (strcmp(line + 41, name) == 0 && line[40] == ' ') {
            line[40] = 0;
            if (oid_from_hex(line, out) == 0) found = 0;
            break;
        }
    }
    free(d);
    return found;
}

static void reflist_push(reflist *l, const char *name, const oid_t *oid)
{
    if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 16; l->v = xrealloc(l->v, l->cap * sizeof(refent)); }
    l->v[l->n].name = xstrdup(name);
    l->v[l->n].oid = *oid;
    l->n++;
}

void reflist_free(reflist *l)
{
    for (size_t i = 0; i < l->n; i++) free(l->v[i].name);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static int cmp_ref(const void *a, const void *b) { return strcmp(((const refent *)a)->name, ((const refent *)b)->name); }

static void walk_refs(const char *relname, reflist *out)
{
    char *dp = git_path("%s", relname);
    DIR *d = opendir(dp);
    free(dp);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        size_t nl = strlen(de->d_name);
        if ((nl > 5 && strcmp(de->d_name + nl - 5, ".lock") == 0) || strstr(de->d_name, ".tmp")) continue;
        char *child = xasprintf("%s%s", relname, de->d_name);
        char *cp = git_path("%s", child);
        struct stat st;
        if (stat(cp, &st) == 0 && S_ISDIR(st.st_mode)) {
            char *sub = xasprintf("%s/", child);
            walk_refs(sub, out);
            free(sub);
        } else {
            oid_t o;
            if (ref_read(child, &o) == 0) reflist_push(out, child, &o);
        }
        free(cp); free(child);
    }
    closedir(d);
}

void refs_list(const char *prefix, reflist *out)
{
    memset(out, 0, sizeof *out);
    walk_refs(prefix, out);
    char *path = git_path("packed-refs");
    char *d; size_t l;
    if (read_file(path, (void **)&d, &l) == 0) {
        for (char *line = strtok(d, "\n"); line; line = strtok(NULL, "\n")) {
            if (line[0] == '#' || line[0] == '^' || strlen(line) < 42 || line[40] != ' ') continue;
            const char *name = line + 41;
            if (!starts_with(name, prefix)) continue;
            int dup = 0;
            for (size_t i = 0; i < out->n; i++) if (strcmp(out->v[i].name, name) == 0) { dup = 1; break; }
            if (dup) continue;
            line[40] = 0;
            oid_t o;
            if (oid_from_hex(line, &o) == 0) reflist_push(out, name, &o);
        }
        free(d);
    }
    free(path);
    if (out->n > 1) qsort(out->v, out->n, sizeof(refent), cmp_ref);
}

/* ------------------------------------------------------------- read/write */
int ref_read(const char *name, oid_t *out)
{
    char *cur = xstrdup(name);
    for (int depth = 0; depth < 8; depth++) {
        char *path = git_path("%s", cur);
        char *d; size_t l;
        int rc = read_file(path, (void **)&d, &l);
        free(path);
        if (rc == 0) {
            rtrim(d);
            if (starts_with(d, "ref: ")) {
                char *next = xstrdup(d + 5);
                free(d); free(cur);
                cur = next;
                continue;
            }
            if (strlen(d) >= 40 && oid_from_hex(d, out) == 0) { free(d); free(cur); return 0; }
            free(d);
            die("ref '%s' is corrupt", cur);
        }
        int r = packed_lookup(cur, out);
        free(cur);
        return r;
    }
    die("symbolic ref loop detected at '%s'", name);
}

char *head_branch(void)
{
    char *path = git_path("HEAD");
    char *d; size_t l;
    int rc = read_file(path, (void **)&d, &l);
    free(path);
    if (rc < 0) die("cannot read HEAD");
    rtrim(d);
    char *r = starts_with(d, "ref: ") ? xstrdup(d + 5) : NULL;
    free(d);
    return r;
}

int head_oid(oid_t *out) { return ref_read("HEAD", out); }

void ref_update(const char *refname, const oid_t *oid)
{
    if (!starts_with(refname, "refs/") || !check_refname(refname)) die("'%s' is not a valid reference name", refname);
    char *path = git_path("%s", refname);
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) die("cannot update ref '%s': a reference with a longer name exists", refname);
    if (mkdir_parents(path) < 0) die("cannot update ref '%s': a reference with a shorter name exists", refname);
    char line[64];
    snprintf(line, sizeof line, "%s\n", oid_hex(oid));
    if (write_file_atomic(path, line, strlen(line), 0644) < 0) die("cannot update ref '%s': %s", refname, strerror(errno));
    free(path);
}

int ref_delete(const char *refname)
{
    int existed = 0;
    char *path = git_path("%s", refname);
    if (unlink(path) == 0) existed = 1;
    free(path);
    /* prune now-empty directories below refs/<kind>/ */
    char *n = xstrdup(refname), *s;
    while ((s = strrchr(n, '/')) != NULL) {
        *s = 0;
        int slashes = 0;
        for (char *q = n; *q; q++) if (*q == '/') slashes++;
        if (slashes < 2) break;
        char *dp = git_path("%s", n);
        int r = rmdir(dp);
        free(dp);
        if (r < 0) break;
    }
    free(n);
    /* drop from packed-refs too */
    char *pp = git_path("packed-refs");
    char *d; size_t l;
    if (read_file(pp, (void **)&d, &l) == 0) {
        sbuf nb = SBUF_INIT;
        int changed = 0, skip_peel = 0;
        for (char *line = d, *next; *line; line = next) {
            next = strchr(line, '\n');
            size_t ll = next ? (size_t)(next - line) : strlen(line);
            next = next ? next + 1 : line + ll;
            if (skip_peel && line[0] == '^') { skip_peel = 0; changed = 1; continue; }
            skip_peel = 0;
            if (ll > 41 && line[40] == ' ' && strlen(refname) == ll - 41 && strncmp(line + 41, refname, ll - 41) == 0) {
                changed = 1; existed = 1; skip_peel = 1;
                continue;
            }
            sb_add(&nb, line, next - line);
        }
        if (changed) write_file_atomic(pp, nb.buf ? nb.buf : "", nb.len, 0644);
        sb_free(&nb);
        free(d);
    }
    free(pp);
    return existed ? 0 : -1;
}

void head_set_symbolic(const char *refname)
{
    char *path = git_path("HEAD");
    char *line = xasprintf("ref: %s\n", refname);
    if (write_file_atomic(path, line, strlen(line), 0644) < 0) die("cannot write HEAD");
    free(line); free(path);
}

void head_set_detached(const oid_t *oid)
{
    char *path = git_path("HEAD");
    char line[64];
    snprintf(line, sizeof line, "%s\n", oid_hex(oid));
    if (write_file_atomic(path, line, strlen(line), 0644) < 0) die("cannot write HEAD");
    free(path);
}

/* -------------------------------------------------------- revision syntax */
static int all_hex(const char *s)
{
    for (; *s; s++) if (hexval(*s) < 0) return 0;
    return 1;
}

static int resolve_base(const char *base, oid_t *out)
{
    size_t n = strlen(base);
    if (!n) return -1;
    if (strcmp(base, "HEAD") == 0 || strcmp(base, "@") == 0) return ref_read("HEAD", out);
    if (n == 40 && all_hex(base)) {
        oid_from_hex(base, out);
        if (object_exists(out)) return 0;
    }
    if (check_refname(base)) {
        static const char *const prefixes[] = { "", "refs/", "refs/tags/", "refs/heads/", "refs/remotes/" };
        for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++) {
            char *full = xasprintf("%s%s", prefixes[i], base);
            int ok = starts_with(full, "refs/") && ref_read(full, out) == 0;
            free(full);
            if (ok) return 0;
        }
    }
    if (n >= 4 && n < 40 && all_hex(base) && resolve_prefix(base, n, out) == 0) return 0;
    return -1;
}

/* "<tree-ish>:<path>" and ":<path>" (index) */
static int resolve_colon(const char *spec, const char *colon, oid_t *out)
{
    const char *path = colon + 1;
    if (colon == spec) {
        index_t ix;
        index_load(&ix);
        const ientry *e = index_find(&ix, path);
        int rc = -1;
        if (e) { *out = e->oid; rc = 0; }
        index_free(&ix);
        return rc;
    }
    char *left = xstrndup(spec, (size_t)(colon - spec));
    oid_t cur;
    int rc = resolve_tree(left, &cur);
    free(left);
    if (rc < 0) return -1;
    char *p = xstrdup(path), *save = NULL;
    for (char *tok = strtok_r(p, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        char type[16]; size_t len;
        void *d = read_object(&cur, type, &len);
        if (!d || strcmp(type, "tree") != 0) { free(d); free(p); return -1; }
        tree_t t;
        int ok = tree_parse(d, len, &t) == 0, found = 0;
        free(d);
        if (!ok) { free(p); return -1; }
        for (size_t i = 0; i < t.n; i++)
            if (strcmp(t.e[i].name, tok) == 0) { cur = t.e[i].oid; found = 1; break; }
        tree_free(&t);
        if (!found) { free(p); return -1; }
    }
    free(p);
    *out = cur;
    return 0;
}

int resolve_rev(const char *spec, oid_t *out)
{
    const char *colon = strchr(spec, ':');
    if (colon) return resolve_colon(spec, colon, out);
    size_t bl = strcspn(spec, "^~");
    char *base = xstrndup(spec, bl);
    oid_t cur;
    int rc = resolve_base(base, &cur);
    free(base);
    if (rc < 0) return -1;
    const char *p = spec + bl;
    while (*p) {
        if (p[0] == '^' && p[1] == '{') {
            const char *close = strchr(p, '}');
            if (!close) return -1;
            char *what = xstrndup(p + 2, (size_t)(close - p - 2));
            p = close + 1;
            if (strcmp(what, "commit") == 0) { free(what); if (peel_to_commit(&cur) < 0) return -1; }
            else if (strcmp(what, "tree") == 0) {
                free(what);
                char type[16]; size_t len;
                char *d = read_object(&cur, type, &len);
                if (!d) return -1;
                free(d);
                if (strcmp(type, "tree") != 0) {
                    if (peel_to_commit(&cur) < 0) return -1;
                    commit_t *c = commit_load(&cur);
                    cur = c->tree;
                    commit_free(c);
                }
            } else { free(what); return -1; }
            continue;
        }
        char op = *p++;
        long n = 1;
        if (isdigit((unsigned char)*p)) { char *e; n = strtol(p, &e, 10); p = e; }
        if (peel_to_commit(&cur) < 0) return -1;
        if (op == '^') {
            if (n == 0) continue;
            commit_t *c = commit_load(&cur);
            if ((size_t)n > c->nparents) { commit_free(c); return -1; }
            cur = c->parents[n - 1];
            commit_free(c);
        } else {
            for (long i = 0; i < n; i++) {
                commit_t *c = commit_load(&cur);
                if (!c->nparents) { commit_free(c); return -1; }
                cur = c->parents[0];
                commit_free(c);
            }
        }
    }
    *out = cur;
    return 0;
}

int resolve_commit(const char *spec, oid_t *out)
{
    if (resolve_rev(spec, out) < 0) return -1;
    return peel_to_commit(out);
}

int resolve_tree(const char *spec, oid_t *out)
{
    oid_t o;
    if (resolve_rev(spec, &o) < 0) return -1;
    char type[16]; size_t len;
    char *d = read_object(&o, type, &len);
    if (!d) return -1;
    free(d);
    if (strcmp(type, "tree") == 0) { *out = o; return 0; }
    if (peel_to_commit(&o) < 0) return -1;
    commit_t *c = commit_load(&o);
    *out = c->tree;
    commit_free(c);
    return 0;
}

void rev_or_die(const char *spec, oid_t *out)
{ if (resolve_rev(spec, out) < 0) die("bad revision '%s'", spec); }
void commit_or_die(const char *spec, oid_t *out)
{ if (resolve_commit(spec, out) < 0) die("'%s' does not name a commit", spec); }
void tree_or_die(const char *spec, oid_t *out)
{ if (resolve_tree(spec, out) < 0) die("'%s' does not name a tree", spec); }
