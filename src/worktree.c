/* Applying trees to the work tree and index: safe checkout and hard reset. */
#include "gitgud.h"

void remove_from_wt(const char *path)
{
    if (unlink(path) == 0 || errno == ENOENT) prune_empty_dirs(path);
}

void write_entry_to_wt(ientry *e)
{
    char type[16]; size_t len;
    void *d = read_object(&e->oid, type, &len);
    if (!d) die("missing object %s for '%s'", oid_hex(&e->oid), e->path);
    if (mkdir_parents(e->path) < 0) die("cannot create directory for '%s': %s", e->path, strerror(errno));
    if (e->mode == MODE_LINK) {
        unlink(e->path);
        if (symlink(d, e->path) < 0) die("cannot create symlink '%s': %s", e->path, strerror(errno));
    } else if (write_file_plain(e->path, d, len, e->mode == MODE_EXEC ? 0777 : 0666) < 0) {
        die("cannot write '%s': %s", e->path, strerror(errno));
    }
    free(d);
    struct stat st;
    if (lstat(e->path, &st) == 0) {
        uint32_t m = e->mode;
        fill_stat(e, &st);
        e->mode = m;
    }
}

static void flatten_opt(const oid_t *t, index_t *out)
{
    if (t) tree_flatten(t, out); else memset(out, 0, sizeof *out);
}

static int same(const ientry *a, const ientry *b)
{
    return a->mode == b->mode && oid_eq(&a->oid, &b->oid);
}

int tree_switch(const oid_t *from, const oid_t *to)
{
    index_t cur, tgt, ix;
    flatten_opt(from, &cur);
    flatten_opt(to, &tgt);
    index_load(&ix);

    strvec staged = { 0 }, untracked = { 0 };
    size_t i = 0, j = 0;
    typedef struct { const ientry *a, *b; } change;
    change *chg = NULL;
    size_t nchg = 0, capchg = 0;
    while (i < cur.n || j < tgt.n) {
        int c = i >= cur.n ? 1 : j >= tgt.n ? -1 : strcmp(cur.e[i].path, tgt.e[j].path);
        change ch = { c <= 0 ? &cur.e[i] : NULL, c >= 0 ? &tgt.e[j] : NULL };
        if (c <= 0) i++;
        if (c >= 0) j++;
        if (ch.a && ch.b && same(ch.a, ch.b)) continue;
        if (nchg == capchg) { capchg = capchg ? capchg * 2 : 32; chg = xrealloc(chg, capchg * sizeof *chg); }
        chg[nchg++] = ch;
    }

    for (size_t n = 0; n < nchg; n++) {
        const ientry *a = chg[n].a, *b = chg[n].b;
        const char *path = a ? a->path : b->path;
        const ientry *ie = index_find(&ix, path);
        if (ie) {
            int matches_a = a && same(ie, a), matches_b = b && same(ie, b);
            if (!matches_a && !matches_b) { strvec_push(&staged, path); continue; }
            int r = entry_wt_clean(&ix, ie);
            if (r == 0 || (r == -1 && b)) strvec_push(&staged, path);
        } else if (a) {
            strvec_push(&staged, path);            /* removed from the index but present in HEAD */
        } else {
            struct stat st;
            int blocked = lstat(path, &st) == 0;
            if (blocked && S_ISDIR(st.st_mode)) {       /* directory of tracked files this switch removes */
                char *pre = xasprintf("%s/", path);
                size_t pos;
                index_pos(&ix, pre, &pos);
                if (pos < ix.n && starts_with(ix.e[pos].path, pre)) blocked = 0;
                free(pre);
            }
            for (const char *s = strchr(path, '/'); s && !blocked; s = strchr(s + 1, '/')) {
                char *pre = xstrndup(path, (size_t)(s - path));
                if (lstat(pre, &st) == 0 && !S_ISDIR(st.st_mode) && !index_find(&ix, pre)) blocked = 1;
                free(pre);
            }
            if (blocked) strvec_push(&untracked, path);
        }
    }

    if (staged.n || untracked.n) {
        fflush(stdout);
        if (staged.n) {
            fprintf(stderr, "error: Your local changes to the following files would be overwritten by checkout:\n");
            for (size_t n = 0; n < staged.n; n++) fprintf(stderr, "\t%s\n", staged.v[n]);
            fprintf(stderr, "Please commit your changes or reset them before switching.\n");
        }
        if (untracked.n) {
            fprintf(stderr, "error: The following untracked working tree files would be overwritten by checkout:\n");
            for (size_t n = 0; n < untracked.n; n++) fprintf(stderr, "\t%s\n", untracked.v[n]);
            fprintf(stderr, "Please move or remove them before you switch.\n");
        }
        fprintf(stderr, "Aborting\n");
        strvec_free(&staged); strvec_free(&untracked);
        free(chg); index_free(&cur); index_free(&tgt); index_free(&ix);
        return -1;
    }

    for (size_t n = 0; n < nchg; n++)                      /* deletions first (handles dir/file swaps) */
        if (chg[n].a) remove_from_wt(chg[n].a->path);
    for (size_t n = 0; n < nchg; n++) {
        const ientry *a = chg[n].a, *b = chg[n].b;
        if (!b) { index_remove(&ix, a->path); continue; }
        ientry e = *b;
        e.path = xstrdup(b->path);
        write_entry_to_wt(&e);
        index_put(&ix, &e);
    }
    index_save(&ix);
    free(chg);
    index_free(&cur); index_free(&tgt); index_free(&ix);
    strvec_free(&staged); strvec_free(&untracked);
    return 0;
}

void reset_hard(const oid_t *to_tree)
{
    index_t old, tgt;
    index_load(&old);
    flatten_opt(to_tree, &tgt);
    for (size_t i = 0; i < old.n; i++)
        if (!index_find(&tgt, old.e[i].path)) remove_from_wt(old.e[i].path);
    for (size_t i = 0; i < tgt.n; i++) {
        ientry *e = &tgt.e[i];
        const ientry *ie = index_find(&old, e->path);
        if (ie && same(ie, e) && entry_wt_clean(&old, ie) == 1) {
            char *p = e->path;
            *e = *ie;
            e->path = p;
        } else {
            write_entry_to_wt(e);
        }
    }
    tgt.mtime_s = 0;
    index_save(&tgt);
    index_free(&old); index_free(&tgt);
}
