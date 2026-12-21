/* Unified diffs using Myers' O(ND) algorithm. */
#include "gitgud.h"

#define CONTEXT 3
#define MAX_EDIT_DISTANCE 4000   /* beyond this we fall back to "replace everything" */

typedef struct { const char *p; size_t len; } line_t;

int diff_binary(const void *d, size_t n) { return memchr(d, 0, n > 8000 ? 8000 : n) != NULL; }

static line_t *split_lines(const char *d, size_t n, size_t *cnt)
{
    size_t cap = 0, c = 0;
    line_t *v = NULL;
    size_t i = 0;
    while (i < n) {
        const char *nl = memchr(d + i, '\n', n - i);
        size_t e = nl ? (size_t)(nl - d) + 1 : n;
        if (c == cap) { cap = cap ? cap * 2 : 64; v = xrealloc(v, cap * sizeof *v); }
        v[c].p = d + i; v[c].len = e - i; c++;
        i = e;
    }
    *cnt = c;
    return v;
}

static int line_eq(const line_t *a, const line_t *b) { return a->len == b->len && memcmp(a->p, b->p, a->len) == 0; }

/* Edit script as a string of ' ', '-', '+' (one per output line). */
static char *edit_script(const line_t *a, size_t n, const line_t *b, size_t m, size_t *nops)
{
    size_t pre = 0, suf = 0;
    while (pre < n && pre < m && line_eq(&a[pre], &b[pre])) pre++;
    while (suf < n - pre && suf < m - pre && line_eq(&a[n-1-suf], &b[m-1-suf])) suf++;
    const line_t *A = a + pre, *B = b + pre;
    long N = (long)(n - pre - suf), M = (long)(m - pre - suf);

    char *ops = xmalloc(n + m + 2);
    size_t o = 0;
    memset(ops, ' ', pre); o = pre;

    int solved = 0;
    if (N == 0 || M == 0) {
        memset(ops + o, '-', (size_t)N); o += (size_t)N;
        memset(ops + o, '+', (size_t)M); o += (size_t)M;
        solved = 1;
    } else {
        long max = N + M;
        long off = max + 1;
        long *V = xcalloc((size_t)(2 * max + 3), sizeof(long));
        long **trace = xcalloc((size_t)max + 1, sizeof(long *));
        long D = -1;
        for (long d = 0; d <= max && d <= MAX_EDIT_DISTANCE && D < 0; d++) {
            long *snap = xmalloc((size_t)(2 * d + 3) * sizeof(long));
            for (long k = -d - 1; k <= d + 1; k++) snap[k + d + 1] = V[off + k];
            trace[d] = snap;
            for (long k = -d; k <= d; k += 2) {
                long x;
                if (k == -d || (k != d && V[off + k - 1] < V[off + k + 1])) x = V[off + k + 1];
                else x = V[off + k - 1] + 1;
                long y = x - k;
                while (x < N && y < M && line_eq(&A[x], &B[y])) { x++; y++; }
                V[off + k] = x;
                if (x >= N && y >= M) { D = d; break; }
            }
        }
        if (D >= 0) {
            char *mid = xmalloc((size_t)(N + M) + 1);
            size_t mi = 0;
            long x = N, y = M;
            for (long d = D; d >= 0; d--) {
                long *v = trace[d];
                long k = x - y, pk;
                if (k == -d || (k != d && v[k - 1 + d + 1] < v[k + 1 + d + 1])) pk = k + 1; else pk = k - 1;
                long px = v[pk + d + 1], py = px - pk;
                while (x > px && y > py) { mid[mi++] = ' '; x--; y--; }
                if (d > 0) {
                    if (x == px) { mid[mi++] = '+'; y--; } else { mid[mi++] = '-'; x--; }
                }
            }
            for (size_t i = mi; i-- > 0;) ops[o++] = mid[i];
            free(mid);
            solved = 1;
        }
        for (long d = 0; d <= max; d++) free(trace[d]);
        free(trace); free(V);
        if (!solved) {                      /* pathological input: replace the middle wholesale */
            memset(ops + o, '-', (size_t)N); o += (size_t)N;
            memset(ops + o, '+', (size_t)M); o += (size_t)M;
        }
    }
    memset(ops + o, ' ', suf); o += suf;
    *nops = o;
    return ops;
}

static void emit_hunks(sbuf *out, const line_t *a, size_t n, const line_t *b, size_t m)
{
    size_t nops;
    char *ops = edit_script(a, n, b, m, &nops);
    size_t *ab = xmalloc((nops + 1) * sizeof(size_t)), *bb = xmalloc((nops + 1) * sizeof(size_t));
    size_t ia = 0, ib = 0;
    for (size_t i = 0; i < nops; i++) {
        ab[i] = ia; bb[i] = ib;
        if (ops[i] != '+') ia++;
        if (ops[i] != '-') ib++;
    }
    ab[nops] = ia; bb[nops] = ib;

    size_t i = 0;
    while (i < nops) {
        while (i < nops && ops[i] == ' ') i++;
        if (i >= nops) break;
        size_t hs = i, he = i, k = i + 1;
        while (k < nops) {
            if (ops[k] != ' ') { he = k; k++; continue; }
            size_t r = k;
            while (r < nops && ops[r] == ' ') r++;
            if (r < nops && r - k <= 2 * CONTEXT) { k = r; continue; }
            break;
        }
        size_t from = hs > CONTEXT ? hs - CONTEXT : 0, to = he + 1 + CONTEXT;
        if (to > nops) to = nops;
        size_t olen = 0, nlen = 0;
        for (size_t t = from; t < to; t++) {
            if (ops[t] != '+') olen++;
            if (ops[t] != '-') nlen++;
        }
        size_t os = olen ? ab[from] + 1 : ab[from], ns = nlen ? bb[from] + 1 : bb[from];
        sb_addf(out, "@@ -%zu", os);
        if (olen != 1) sb_addf(out, ",%zu", olen);
        sb_addf(out, " +%zu", ns);
        if (nlen != 1) sb_addf(out, ",%zu", nlen);
        sb_adds(out, " @@");
        /* like git's default funcname heuristic: nearest earlier line starting with a letter, '_' or '$' */
        for (long k = (long)ab[from] - 1; k >= 0; k--) {
            unsigned char ch = (unsigned char)a[k].p[0];
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_' || ch == '$')) continue;
            size_t ll = a[k].len;
            while (ll && (a[k].p[ll-1] == '\n' || a[k].p[ll-1] == '\r' || a[k].p[ll-1] == ' ' || a[k].p[ll-1] == '\t')) ll--;
            if (ll > 80) ll = 80;
            sb_addf(out, " %.*s", (int)ll, a[k].p);
            break;
        }
        sb_addc(out, '\n');
        for (size_t t = from; t < to; t++) {
            const line_t *l = ops[t] == '+' ? &b[bb[t]] : &a[ab[t]];
            sb_addc(out, ops[t]);
            sb_add(out, l->p, l->len);
            if (l->len == 0 || l->p[l->len - 1] != '\n') sb_adds(out, "\n\\ No newline at end of file\n");
        }
        i = he + 1;
    }
    free(ops); free(ab); free(bb);
}

void diff_blobs(sbuf *out, const char *path,
                uint32_t omode, const oid_t *ooid, const void *odata, size_t olen,
                uint32_t nmode, const oid_t *noid, const void *ndata, size_t nlen)
{
    int same_oid = ooid && noid && oid_eq(ooid, noid);
    if (same_oid && omode == nmode) return;
    sb_addf(out, "diff --git a/%s b/%s\n", path, path);
    if (!ooid) sb_addf(out, "new file mode %o\n", nmode);
    else if (!noid) sb_addf(out, "deleted file mode %o\n", omode);
    else if (omode != nmode) sb_addf(out, "old mode %o\nnew mode %o\n", omode, nmode);
    if (same_oid) return;                    /* pure mode change */

    char oa[16] = "0000000", na[16] = "0000000";
    if (ooid) snprintf(oa, sizeof oa, "%.7s", oid_hex(ooid));
    if (noid) snprintf(na, sizeof na, "%.7s", oid_hex(noid));
    sb_addf(out, "index %s..%s", oa, na);
    if (ooid && noid && omode == nmode) sb_addf(out, " %o", omode);
    sb_addc(out, '\n');

    if ((odata && diff_binary(odata, olen)) || (ndata && diff_binary(ndata, nlen))) {
        sb_addf(out, "Binary files %s%s and %s%s differ\n", ooid ? "a/" : "", ooid ? path : "/dev/null",
                noid ? "b/" : "", noid ? path : "/dev/null");
        return;
    }
    size_t na_, nb_;
    line_t *la = split_lines(odata ? odata : "", odata ? olen : 0, &na_);
    line_t *lb = split_lines(ndata ? ndata : "", ndata ? nlen : 0, &nb_);
    sbuf hunks = SBUF_INIT;
    emit_hunks(&hunks, la, na_, lb, nb_);
    if (hunks.len) {
        if (ooid) sb_addf(out, "--- a/%s\n", path); else sb_adds(out, "--- /dev/null\n");
        if (noid) sb_addf(out, "+++ b/%s\n", path); else sb_adds(out, "+++ /dev/null\n");
        sb_add(out, hunks.buf, hunks.len);
    }
    sb_free(&hunks); free(la); free(lb);
}

static int spec_ok(const strvec *specs, const char *path)
{
    if (!specs || !specs->n) return 1;
    for (size_t i = 0; i < specs->n; i++) if (path_matches_spec(path, specs->v[i])) return 1;
    return 0;
}

static void *blob_data(const ientry *e, size_t *len)
{
    char type[16];
    void *d = read_object(&e->oid, type, len);
    if (!d) die("cannot read blob %s for '%s'", oid_hex(&e->oid), e->path);
    return d;
}

void diff_indexes(sbuf *out, const index_t *a, const index_t *b, const strvec *specs)
{
    size_t i = 0, j = 0;
    while (i < a->n || j < b->n) {
        int c = i >= a->n ? 1 : j >= b->n ? -1 : strcmp(a->e[i].path, b->e[j].path);
        const ientry *ea = c <= 0 ? &a->e[i] : NULL, *eb = c >= 0 ? &b->e[j] : NULL;
        const char *path = ea ? ea->path : eb->path;
        if (c <= 0) i++;
        if (c >= 0) j++;
        if (!spec_ok(specs, path)) continue;
        if (ea && eb && oid_eq(&ea->oid, &eb->oid) && ea->mode == eb->mode) continue;
        size_t ol = 0, nl = 0;
        void *od = ea ? blob_data(ea, &ol) : NULL, *nd = eb ? blob_data(eb, &nl) : NULL;
        diff_blobs(out, path, ea ? ea->mode : 0, ea ? &ea->oid : NULL, od, ol,
                   eb ? eb->mode : 0, eb ? &eb->oid : NULL, nd, nl);
        free(od); free(nd);
    }
}
