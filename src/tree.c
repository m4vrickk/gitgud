#include "gitgud.h"

int tree_parse(const void *data, size_t len, tree_t *t)
{
    const unsigned char *p = data, *end = p + len;
    size_t cap = 0;
    t->e = NULL; t->n = 0;
    while (p < end) {
        uint32_t mode = 0;
        while (p < end && *p != ' ') {
            if (*p < '0' || *p > '7') return -1;
            mode = mode * 8 + (*p++ - '0');
        }
        if (p >= end) return -1;
        p++;
        const unsigned char *nul = memchr(p, 0, (size_t)(end - p));
        if (!nul || (size_t)(end - nul) < 21) return -1;
        if (t->n == cap) { cap = cap ? cap * 2 : 16; t->e = xrealloc(t->e, cap * sizeof(tentry)); }
        tentry *e = &t->e[t->n++];
        e->mode = mode;
        e->name = xstrndup((const char *)p, (size_t)(nul - p));
        memcpy(e->oid.b, nul + 1, 20);
        p = nul + 21;
    }
    return 0;
}

void tree_free(tree_t *t)
{
    for (size_t i = 0; i < t->n; i++) free(t->e[i].name);
    free(t->e);
    t->e = NULL; t->n = 0;
}

static void write_tree_rec(const index_t *ix, size_t start, size_t end, size_t plen, oid_t *out)
{
    sbuf b = SBUF_INIT;
    size_t i = start;
    while (i < end) {
        const char *rel = ix->e[i].path + plen;
        const char *slash = strchr(rel, '/');
        if (!slash) {
            sb_addf(&b, "%o %s", ix->e[i].mode, rel);
            sb_addc(&b, 0);
            sb_add(&b, ix->e[i].oid.b, 20);
            i++;
        } else {
            size_t dl = (size_t)(slash - rel), j = i + 1;
            while (j < end && strncmp(ix->e[j].path + plen, rel, dl) == 0 && ix->e[j].path[plen + dl] == '/') j++;
            oid_t sub;
            write_tree_rec(ix, i, j, plen + dl + 1, &sub);
            sb_addf(&b, "40000 %.*s", (int)dl, rel);
            sb_addc(&b, 0);
            sb_add(&b, sub.b, 20);
            i = j;
        }
    }
    hash_object_buf("tree", b.buf ? b.buf : "", b.len, 1, out);
    sb_free(&b);
}

void index_write_tree(index_t *ix, oid_t *out)
{
    write_tree_rec(ix, 0, ix->n, 0, out);
}

static void flatten_rec(const oid_t *tree, const char *prefix, index_t *out)
{
    char type[16]; size_t len;
    void *data = read_object(tree, type, &len);
    if (!data) die("cannot read tree %s", oid_hex(tree));
    if (strcmp(type, "tree") != 0) die("object %s is a %s, not a tree", oid_hex(tree), type);
    tree_t t;
    if (tree_parse(data, len, &t) < 0) die("corrupt tree %s", oid_hex(tree));
    free(data);
    for (size_t i = 0; i < t.n; i++) {
        tentry *te = &t.e[i];
        char *path = xasprintf("%s%s", prefix, te->name);
        if (te->mode == MODE_TREE) {
            char *np = xasprintf("%s/", path);
            flatten_rec(&te->oid, np, out);
            free(np); free(path);
        } else if ((te->mode & 0170000) == 0160000) {
            warn("skipping submodule entry '%s' (unsupported)", path);
            free(path);
        } else {
            ientry e;
            memset(&e, 0, sizeof e);
            e.mode = te->mode; e.oid = te->oid; e.path = path;
            index_append(out, &e);
        }
    }
    tree_free(&t);
}

void tree_flatten(const oid_t *tree, index_t *out)
{
    memset(out, 0, sizeof *out);
    flatten_rec(tree, "", out);
}
