/* User-facing commands: add, rm, commit, log, show, status, diff, branch, tag. */
#include "gitgud.h"
#include <dirent.h>

/* ----------------------------------------------------------------- helpers */
static int head_tree(oid_t *tree)
{
    oid_t h;
    if (head_oid(&h) < 0) return -1;
    commit_t *c = commit_load(&h);
    *tree = c->tree;
    commit_free(c);
    return 0;
}

static void load_head_index(index_t *out)
{
    oid_t t;
    if (head_tree(&t) == 0) tree_flatten(&t, out); else memset(out, 0, sizeof *out);
}

static const char *subject_of(const char *msg, size_t *len)
{
    const char *nl = strchr(msg, '\n');
    *len = nl ? (size_t)(nl - msg) : strlen(msg);
    return msg;
}

static int stage_file(index_t *ix, const char *path)
{
    struct stat st;
    if (lstat(path, &st) < 0) return -1;
    void *data; size_t len;
    if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) { warn("skipping '%s': not a regular file", path); return 0; }
    if (wt_read(path, &st, &data, &len) < 0) die("cannot read '%s': %s", path, strerror(errno));
    ientry e;
    memset(&e, 0, sizeof e);
    hash_object_buf("blob", data, len, 1, &e.oid);
    free(data);
    fill_stat(&e, &st);
    e.path = xstrdup(path);
    index_put(ix, &e);
    return 1;
}

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void list_dir(const char *dir, strvec *out)
{
    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !strcmp(de->d_name, ".git")) continue;
        strvec_push(out, de->d_name);
    }
    closedir(d);
    if (out->n > 1) qsort(out->v, out->n, sizeof(char *), cmp_names);
}

/* ------------------------------------------------------------------- add */
static void add_walk(index_t *ix, const char *dir, int force)
{
    strvec names = { 0 };
    list_dir(dir, &names);
    for (size_t i = 0; i < names.n; i++) {
        char *rel = dir[0] ? xasprintf("%s/%s", dir, names.v[i]) : xstrdup(names.v[i]);
        struct stat st;
        if (lstat(rel, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (!force && ignore_check(rel, 1)) { free(rel); continue; }
                char *sub = xasprintf("%s/.git", rel);
                int nested = path_exists(sub);
                free(sub);
                if (!nested) add_walk(ix, rel, force);
            } else if (force || !ignore_check(rel, 0) || index_find(ix, rel)) {
                stage_file(ix, rel);
            }
        }
        free(rel);
    }
    strvec_free(&names);
}

static void drop_missing(index_t *ix, const char *spec)
{
    for (size_t i = ix->n; i-- > 0;) {
        if (i >= ix->n) continue;
        if (!path_matches_spec(ix->e[i].path, spec)) continue;
        if (!path_exists(ix->e[i].path)) {
            char *p = xstrdup(ix->e[i].path);
            index_remove(ix, p);
            free(p);
        }
    }
}

static int has_entries_under(const index_t *ix, const char *spec)
{
    for (size_t i = 0; i < ix->n; i++) if (path_matches_spec(ix->e[i].path, spec)) return 1;
    return 0;
}

int cmd_add(int argc, char **argv)
{
    repo_discover();
    int all = 0, force = 0;
    strvec specs = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-A") || !strcmp(argv[i], "--all")) all = 1;
        else if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force")) force = 1;
        else if (!strcmp(argv[i], "--")) { for (i++; i < argc; i++) strvec_push(&specs, argv[i]); }
        else if (argv[i][0] == '-' && argv[i][1]) die("add: unknown option '%s'", argv[i]);
        else strvec_push(&specs, argv[i]);
    }
    if (!all && !specs.n) { fprintf(stderr, "Nothing specified, nothing added.\n"); return 1; }
    index_t ix;
    index_load(&ix);
    if (all) { char *root = xstrdup(""); add_walk(&ix, root, force); drop_missing(&ix, root); free(root); }
    int rc = 0;
    for (size_t i = 0; i < specs.n; i++) {
        char *p = normalize_user_path(specs.v[i]);
        struct stat st;
        if (lstat(p[0] ? p : ".", &st) < 0) {
            if (has_entries_under(&ix, p)) drop_missing(&ix, p);
            else { fprintf(stderr, "fatal: pathspec '%s' did not match any files\n", specs.v[i]); rc = 128; }
        } else if (S_ISDIR(st.st_mode)) {
            if (p[0] && !force && ignore_check(p, 1)) { warn("'%s' is ignored (use -f to add anyway)", specs.v[i]); }
            else { add_walk(&ix, p, force); drop_missing(&ix, p); }
        } else if (!force && ignore_check(p, 0) && !index_find(&ix, p)) {
            warn("'%s' is ignored (use -f to add anyway)", specs.v[i]);
        } else {
            stage_file(&ix, p);
        }
        free(p);
    }
    if (rc == 0) index_save(&ix);
    index_free(&ix);
    strvec_free(&specs);
    return rc;
}

/* -------------------------------------------------------------------- rm */
int cmd_rm(int argc, char **argv)
{
    repo_discover();
    int cached = 0, recursive = 0, force = 0;
    strvec specs = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cached")) cached = 1;
        else if (!strcmp(argv[i], "-r")) recursive = 1;
        else if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force")) force = 1;
        else if (!strcmp(argv[i], "--")) { for (i++; i < argc; i++) strvec_push(&specs, argv[i]); }
        else if (argv[i][0] == '-') die("rm: unknown option '%s'", argv[i]);
        else strvec_push(&specs, argv[i]);
    }
    if (!specs.n) die("usage: gitgud rm [--cached] [-r] [-f] <path>...");
    index_t ix;
    index_load(&ix);
    strvec victims = { 0 };
    for (size_t s = 0; s < specs.n; s++) {
        char *p = normalize_user_path(specs.v[s]);
        int found = 0, is_exact = 0;
        for (size_t i = 0; i < ix.n; i++) {
            if (!path_matches_spec(ix.e[i].path, p)) continue;
            found = 1;
            if (!strcmp(ix.e[i].path, p)) is_exact = 1;
        }
        if (!found) die("pathspec '%s' did not match any files", specs.v[s]);
        if (!is_exact && !recursive) die("not removing '%s' recursively without -r", specs.v[s]);
        for (size_t i = 0; i < ix.n; i++) {
            if (!path_matches_spec(ix.e[i].path, p)) continue;
            if (!force && !cached && entry_wt_clean(&ix, &ix.e[i]) == 0)
                die("'%s' has local modifications (use --cached to keep the file, or -f to force removal)", ix.e[i].path);
            strvec_push(&victims, ix.e[i].path);
        }
        free(p);
    }
    for (size_t i = 0; i < victims.n; i++) {
        if (!cached) remove_from_wt(victims.v[i]);
        index_remove(&ix, victims.v[i]);
        printf("rm '%s'\n", victims.v[i]);
    }
    index_save(&ix);
    index_free(&ix); strvec_free(&victims); strvec_free(&specs);
    return 0;
}

/* ---------------------------------------------------------------- commit */
int cmd_commit(int argc, char **argv)
{
    repo_discover();
    sbuf msg = SBUF_INIT;
    int all = 0, amend = 0, allow_empty = 0;
    const char *author = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-m") && i + 1 < argc) { if (msg.len) sb_adds(&msg, "\n\n"); sb_adds(&msg, argv[++i]); }
        else if (starts_with(argv[i], "-m") && argv[i][2]) { if (msg.len) sb_adds(&msg, "\n\n"); sb_adds(&msg, argv[i] + 2); }
        else if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--all")) all = 1;
        else if (!strcmp(argv[i], "--amend")) amend = 1;
        else if (!strcmp(argv[i], "--allow-empty")) allow_empty = 1;
        else if (starts_with(argv[i], "--author=")) author = argv[i] + 9;
        else die("commit: unknown option '%s'", argv[i]);
    }
    index_t ix;
    index_load(&ix);
    if (all) {
        for (size_t i = ix.n; i-- > 0;) {
            if (i >= ix.n) continue;
            int r = entry_wt_clean(&ix, &ix.e[i]);
            char *p = xstrdup(ix.e[i].path);
            if (r == -1) index_remove(&ix, p);
            else if (r == 0) stage_file(&ix, p);
            free(p);
        }
        index_save(&ix);
    }
    oid_t tree, head, parents[16];
    size_t np = 0;
    int have_head = head_oid(&head) == 0;
    commit_t *old = have_head ? commit_load(&head) : NULL;
    if (amend && !old) die("you have nothing to amend");
    index_write_tree(&ix, &tree);
    if (amend) {
        for (size_t i = 0; i < old->nparents && i < 16; i++) parents[np++] = old->parents[i];
        if (!msg.len) sb_adds(&msg, old->message);
    } else if (have_head) {
        parents[np++] = head;
    }
    if (!msg.len) die("no commit message given (use -m \"message\")");
    if (!amend && !allow_empty) {
        int empty = have_head ? oid_eq(&old->tree, &tree) : ix.n == 0;
        if (empty) {
            printf("nothing to commit%s\n", have_head ? ", working tree clean" : " (create/copy files and use \"gitgud add\" to track)");
            return 1;
        }
    }
    oid_t newc;
    commit_create(&tree, parents, np, msg.buf, amend ? old->author : author, &newc);
    char *hb = head_branch();
    if (hb) ref_update(hb, &newc); else head_set_detached(&newc);
    size_t sl; const char *subj = subject_of(msg.buf, &sl);
    printf("[%s%s %.7s] %.*s\n", hb ? hb + (starts_with(hb, "refs/heads/") ? 11 : 0) : "detached HEAD",
           (!have_head) ? " (root-commit)" : (amend ? " (amend)" : ""), oid_hex(&newc), (int)sl, subj);
    free(hb); commit_free(old); sb_free(&msg); index_free(&ix);
    return 0;
}

/* ------------------------------------------------------------- log / show */
static void print_commit(sbuf *out, const commit_t *c, int oneline)
{
    size_t sl; const char *subj = subject_of(c->message, &sl);
    if (oneline) { sb_addf(out, "%.7s %.*s\n", oid_hex(&c->oid), (int)sl, subj); return; }
    sb_addf(out, "commit %s\n", oid_hex(&c->oid));
    if (c->nparents > 1) {
        sb_adds(out, "Merge:");
        for (size_t i = 0; i < c->nparents; i++) sb_addf(out, " %.7s", oid_hex(&c->parents[i]));
        sb_addc(out, '\n');
    }
    sb_addf(out, "Author: %.*s\nDate:   ", (int)ident_name_len(c->author), c->author);
    format_ident_date(c->author, out);
    sb_adds(out, "\n\n");
    const char *p = c->message;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t ll = nl ? (size_t)(nl - p) : strlen(p);
        if (ll) sb_addf(out, "    %.*s\n", (int)ll, p); else sb_addc(out, '\n');
        p += ll + (nl ? 1 : 0);
    }
}

static void commit_patch(sbuf *out, const commit_t *c)
{
    index_t a, b;
    if (c->nparents) { commit_t *p = commit_load(&c->parents[0]); tree_flatten(&p->tree, &a); commit_free(p); }
    else memset(&a, 0, sizeof a);
    tree_flatten(&c->tree, &b);
    diff_indexes(out, &a, &b, NULL);
    index_free(&a); index_free(&b);
}

int cmd_log(int argc, char **argv)
{
    repo_discover();
    int oneline = 0, patch = 0;
    long max = -1;
    const char *rev = "HEAD";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--oneline")) oneline = 1;
        else if (!strcmp(argv[i], "-p") || !strcmp(argv[i], "--patch")) patch = 1;
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) max = atol(argv[++i]);
        else if (starts_with(argv[i], "--max-count=")) max = atol(argv[i] + 12);
        else if (starts_with(argv[i], "-n") && argv[i][2] >= '0' && argv[i][2] <= '9') max = atol(argv[i] + 2);
        else if (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9') max = atol(argv[i] + 1);
        else if (argv[i][0] == '-') die("log: unknown option '%s'", argv[i]);
        else rev = argv[i];
    }
    oid_t start;
    if (resolve_commit(rev, &start) < 0) {
        if (!strcmp(rev, "HEAD")) {
            char *hb = head_branch();
            die("your current branch '%s' does not have any commits yet", hb ? hb + 11 : "HEAD");
        }
        die("bad revision '%s'", rev);
    }
    revwalk w;
    revwalk_init(&w, &start);
    commit_t *c;
    long shown = 0;
    while ((max < 0 || shown < max) && (c = revwalk_next(&w))) {
        sbuf out = SBUF_INIT;
        if (shown && !oneline) sb_addc(&out, '\n');
        print_commit(&out, c, oneline);
        if (patch) { sb_addc(&out, '\n'); commit_patch(&out, c); }
        fwrite(out.buf, 1, out.len, stdout);
        sb_free(&out);
        commit_free(c);
        shown++;
    }
    revwalk_free(&w);
    return 0;
}

int cmd_show(int argc, char **argv)
{
    repo_discover();
    const char *rev = argc > 1 ? argv[1] : "HEAD";
    oid_t o;
    rev_or_die(rev, &o);
    char type[16]; size_t len;
    void *d = read_object(&o, type, &len);
    if (!d) die("cannot read object %s", oid_hex(&o));
    if (!strcmp(type, "blob")) fwrite(d, 1, len, stdout);
    else if (!strcmp(type, "tree")) {
        tree_t t;
        tree_parse(d, len, &t);
        printf("tree %s\n\n", rev);
        for (size_t i = 0; i < t.n; i++) printf("%s%s\n", t.e[i].name, t.e[i].mode == MODE_TREE ? "/" : "");
        tree_free(&t);
    } else {
        oid_t c = o;
        if (peel_to_commit(&c) < 0) die("cannot show %s object", type);
        commit_t *cm = commit_load(&c);
        sbuf out = SBUF_INIT;
        print_commit(&out, cm, 0);
        sb_addc(&out, '\n');
        commit_patch(&out, cm);
        fwrite(out.buf, 1, out.len, stdout);
        sb_free(&out); commit_free(cm);
    }
    free(d);
    return 0;
}

/* ---------------------------------------------------------------- status */
typedef struct { char code; char *path; } change;
typedef struct { change *v; size_t n, cap; } changes;

static void push_change(changes *c, char code, const char *path)
{
    if (c->n == c->cap) { c->cap = c->cap ? c->cap * 2 : 16; c->v = xrealloc(c->v, c->cap * sizeof(change)); }
    c->v[c->n].code = code;
    c->v[c->n].path = xstrdup(path);
    c->n++;
}

static int dir_has_tracked(const index_t *ix, const char *dir)
{
    char *pre = xasprintf("%s/", dir);
    size_t pos;
    index_pos(ix, pre, &pos);
    int r = pos < ix->n && starts_with(ix->e[pos].path, pre);
    free(pre);
    return r;
}

static int dir_has_visible_files(const char *dir)
{
    strvec names = { 0 };
    list_dir(dir, &names);
    int found = 0;
    for (size_t i = 0; i < names.n && !found; i++) {
        char *rel = xasprintf("%s/%s", dir, names.v[i]);
        struct stat st;
        if (lstat(rel, &st) == 0) {
            if (S_ISDIR(st.st_mode)) found = !ignore_check(rel, 1) && dir_has_visible_files(rel);
            else found = !ignore_check(rel, 0);
        }
        free(rel);
    }
    strvec_free(&names);
    return found;
}

static void walk_untracked(const index_t *ix, const char *dir, strvec *out)
{
    strvec names = { 0 };
    list_dir(dir, &names);
    for (size_t i = 0; i < names.n; i++) {
        char *rel = dir[0] ? xasprintf("%s/%s", dir, names.v[i]) : xstrdup(names.v[i]);
        struct stat st;
        if (lstat(rel, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (!ignore_check(rel, 1)) {
                    if (dir_has_tracked(ix, rel)) walk_untracked(ix, rel, out);
                    else {
                        char *g = xasprintf("%s/.git", rel);
                        int nested = path_exists(g);
                        free(g);
                        if (nested || dir_has_visible_files(rel)) { char *d = xasprintf("%s/", rel); strvec_push(out, d); free(d); }
                    }
                }
            } else if (!index_find(ix, rel) && !ignore_check(rel, 0)) {
                strvec_push(out, rel);
            }
        }
        free(rel);
    }
    strvec_free(&names);
}

static const char *label(char c)
{
    return c == 'A' ? "new file:   " : c == 'D' ? "deleted:    " : "modified:   ";
}

int cmd_status(int argc, char **argv)
{
    repo_discover();
    int shortfmt = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "--short") || !strcmp(argv[i], "--porcelain")) shortfmt = 1;
        else die("status: unknown option '%s'", argv[i]);
    }
    index_t ix, head;
    index_load(&ix);
    load_head_index(&head);
    oid_t hoid;
    int born = head_oid(&hoid) == 0;

    changes staged = { 0 }, unstaged = { 0 };
    size_t i = 0, j = 0;
    while (i < head.n || j < ix.n) {
        int c = i >= head.n ? 1 : j >= ix.n ? -1 : strcmp(head.e[i].path, ix.e[j].path);
        if (c < 0) { push_change(&staged, 'D', head.e[i].path); i++; }
        else if (c > 0) { push_change(&staged, 'A', ix.e[j].path); j++; }
        else {
            if (head.e[i].mode != ix.e[j].mode || !oid_eq(&head.e[i].oid, &ix.e[j].oid)) push_change(&staged, 'M', ix.e[j].path);
            i++; j++;
        }
    }
    for (size_t k = 0; k < ix.n; k++) {
        int r = entry_wt_clean(&ix, &ix.e[k]);
        if (r == -1) push_change(&unstaged, 'D', ix.e[k].path);
        else if (r == 0) push_change(&unstaged, 'M', ix.e[k].path);
    }
    strvec untracked = { 0 };
    walk_untracked(&ix, "", &untracked);

    if (shortfmt) {
        size_t a = 0, b = 0;
        while (a < staged.n || b < unstaged.n) {
            int c = a >= staged.n ? 1 : b >= unstaged.n ? -1 : strcmp(staged.v[a].path, unstaged.v[b].path);
            char x = ' ', y = ' ';
            const char *path;
            if (c <= 0) { x = staged.v[a].code; path = staged.v[a].path; a++; }
            else path = unstaged.v[b].path;
            if (c >= 0) { y = unstaged.v[b].code; b++; }
            printf("%c%c %s\n", x, y, path);
        }
        for (size_t k = 0; k < untracked.n; k++) printf("?? %s\n", untracked.v[k]);
    } else {
        char *hb = head_branch();
        if (hb) printf("On branch %s\n", hb + (starts_with(hb, "refs/heads/") ? 11 : 0));
        else printf("HEAD detached at %.7s\n", oid_hex(&hoid));
        if (!born) printf("\nNo commits yet\n");
        if (staged.n) {
            printf("\nChanges to be committed:\n");
            for (size_t k = 0; k < staged.n; k++) printf("\t%s%s\n", label(staged.v[k].code), staged.v[k].path);
        }
        if (unstaged.n) {
            printf("\nChanges not staged for commit:\n");
            for (size_t k = 0; k < unstaged.n; k++) printf("\t%s%s\n", label(unstaged.v[k].code), unstaged.v[k].path);
        }
        if (untracked.n) {
            printf("\nUntracked files:\n");
            for (size_t k = 0; k < untracked.n; k++) printf("\t%s\n", untracked.v[k]);
        }
        printf("\n");
        if (!staged.n && !unstaged.n) {
            if (untracked.n) puts("nothing added to commit but untracked files present (use \"gitgud add\" to track)");
            else if (!born) puts("nothing to commit (create/copy files and use \"gitgud add\" to track)");
            else puts("nothing to commit, working tree clean");
        } else if (!staged.n) puts("no changes added to commit (use \"gitgud add\" and/or \"gitgud commit -a\")");
        free(hb);
    }
    for (size_t k = 0; k < staged.n; k++) free(staged.v[k].path);
    for (size_t k = 0; k < unstaged.n; k++) free(unstaged.v[k].path);
    free(staged.v); free(unstaged.v); strvec_free(&untracked);
    index_free(&ix); index_free(&head);
    return 0;
}

/* ------------------------------------------------------------------ diff */
int cmd_diff(int argc, char **argv)
{
    repo_discover();
    int cached = 0;
    strvec revs = { 0 }, specs = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cached") || !strcmp(argv[i], "--staged")) cached = 1;
        else if (!strcmp(argv[i], "--")) {
            for (i++; i < argc; i++) { char *p = normalize_user_path(argv[i]); strvec_push(&specs, p); free(p); }
        } else if (argv[i][0] == '-') die("diff: unknown option '%s'", argv[i]);
        else {
            oid_t t;
            if (resolve_rev(argv[i], &t) == 0) strvec_push(&revs, argv[i]);
            else { char *p = normalize_user_path(argv[i]); strvec_push(&specs, p); free(p); }
        }
    }
    sbuf out = SBUF_INIT;
    index_t ix, a, b;
    index_load(&ix);
    if (revs.n == 2) {
        oid_t t1, t2;
        tree_or_die(revs.v[0], &t1); tree_or_die(revs.v[1], &t2);
        tree_flatten(&t1, &a); tree_flatten(&t2, &b);
        diff_indexes(&out, &a, &b, &specs);
        index_free(&a); index_free(&b);
    } else if (cached) {
        if (revs.n == 1) { oid_t t; tree_or_die(revs.v[0], &t); tree_flatten(&t, &a); }
        else load_head_index(&a);
        diff_indexes(&out, &a, &ix, &specs);
        index_free(&a);
    } else if (revs.n == 0) {
        for (size_t i = 0; i < ix.n; i++) {
            const ientry *e = &ix.e[i];
            if (specs.n) { int ok = 0; for (size_t s = 0; s < specs.n; s++) if (path_matches_spec(e->path, specs.v[s])) ok = 1; if (!ok) continue; }
            int r = entry_wt_clean(&ix, e);
            if (r == 1) continue;
            size_t ol; char type[16];
            void *od = read_object(&e->oid, type, &ol);
            if (!od) die("cannot read blob %s", oid_hex(&e->oid));
            if (r == -1) {
                diff_blobs(&out, e->path, e->mode, &e->oid, od, ol, 0, NULL, NULL, 0);
            } else {
                struct stat st;
                void *nd; size_t nl;
                if (lstat(e->path, &st) < 0 || wt_read(e->path, &st, &nd, &nl) < 0) { free(od); continue; }
                oid_t no;
                hash_object_buf("blob", nd, nl, 0, &no);
                diff_blobs(&out, e->path, e->mode, &e->oid, od, ol, mode_from_stat(st.st_mode), &no, nd, nl);
                free(nd);
            }
            free(od);
        }
    } else {
        die("diff <rev> against the work tree is not supported; use '--cached <rev>' or '<rev> <rev>'");
    }
    fwrite(out.buf, 1, out.len, stdout);
    sb_free(&out); index_free(&ix); strvec_free(&revs); strvec_free(&specs);
    return 0;
}

/* ---------------------------------------------------------------- branch */
int cmd_branch(int argc, char **argv)
{
    repo_discover();
    int del = 0, force = 0, verbose = 0, rename = 0, show_current = 0;
    strvec args = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") || !strcmp(argv[i], "--delete")) del = 1;
        else if (!strcmp(argv[i], "-D")) del = force = 1;
        else if (!strcmp(argv[i], "-m") || !strcmp(argv[i], "--move")) rename = 1;
        else if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose")) verbose = 1;
        else if (!strcmp(argv[i], "--show-current")) show_current = 1;
        else if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "--list")) { }
        else if (argv[i][0] == '-') die("branch: unknown option '%s'", argv[i]);
        else strvec_push(&args, argv[i]);
    }
    char *cur = head_branch();
    const char *curshort = cur && starts_with(cur, "refs/heads/") ? cur + 11 : NULL;
    if (show_current) { if (curshort) puts(curshort); return 0; }

    if (del) {
        if (!args.n) die("branch name required");
        for (size_t i = 0; i < args.n; i++) {
            char *ref = xasprintf("refs/heads/%s", args.v[i]);
            oid_t o;
            if (ref_read(ref, &o) < 0) die("branch '%s' not found", args.v[i]);
            if (cur && !strcmp(cur, ref)) die("cannot delete branch '%s' checked out here", args.v[i]);
            if (!force) {
                oid_t h;
                if (head_oid(&h) < 0 || !is_ancestor(&o, &h))
                    die("the branch '%s' is not fully merged (use -D to delete it anyway)", args.v[i]);
            }
            ref_delete(ref);
            printf("Deleted branch %s (was %.7s).\n", args.v[i], oid_hex(&o));
            free(ref);
        }
        return 0;
    }
    if (rename) {
        if (args.n < 1 || args.n > 2) die("usage: gitgud branch -m [<old>] <new>");
        const char *oldn = args.n == 2 ? args.v[0] : curshort, *newn = args.v[args.n - 1];
        if (!oldn) die("no branch to rename");
        char *oref = xasprintf("refs/heads/%s", oldn), *nref = xasprintf("refs/heads/%s", newn);
        oid_t o;
        if (ref_read(oref, &o) < 0) die("branch '%s' not found", oldn);
        if (!check_refname(nref)) die("'%s' is not a valid branch name", newn);
        oid_t tmp;
        if (ref_read(nref, &tmp) == 0) die("a branch named '%s' already exists", newn);
        ref_update(nref, &o);
        if (cur && !strcmp(cur, oref)) head_set_symbolic(nref);
        ref_delete(oref);
        return 0;
    }
    if (args.n) {
        const char *name = args.v[0];
        char *ref = xasprintf("refs/heads/%s", name);
        if (!check_refname(ref)) die("'%s' is not a valid branch name", name);
        oid_t tmp, start;
        if (ref_read(ref, &tmp) == 0) die("a branch named '%s' already exists", name);
        if (args.n > 1) commit_or_die(args.v[1], &start);
        else if (head_oid(&start) < 0) die("not a valid object name: '%s' (no commits yet)", curshort ? curshort : "HEAD");
        ref_update(ref, &start);
        free(ref);
        return 0;
    }
    reflist l;
    refs_list("refs/heads/", &l);
    for (size_t i = 0; i < l.n; i++) {
        const char *n = l.v[i].name + 11;
        int is_cur = curshort && !strcmp(n, curshort);
        printf("%c %s", is_cur ? '*' : ' ', n);
        if (verbose) {
            commit_t *c = commit_load(&l.v[i].oid);
            size_t sl; const char *s = subject_of(c->message, &sl);
            printf(" %.7s %.*s", oid_hex(&c->oid), (int)sl, s);
            commit_free(c);
        }
        putchar('\n');
    }
    if (!cur) { oid_t h; if (head_oid(&h) == 0) printf("* (HEAD detached at %.7s)\n", oid_hex(&h)); }
    reflist_free(&l);
    free(cur); strvec_free(&args);
    return 0;
}

/* ------------------------------------------------------------------- tag */
int cmd_tag(int argc, char **argv)
{
    repo_discover();
    int del = 0, annotated = 0;
    const char *msg = NULL;
    strvec args = { 0 };
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d")) del = 1;
        else if (!strcmp(argv[i], "-a")) annotated = 1;
        else if (!strcmp(argv[i], "-l") || !strcmp(argv[i], "--list")) { }
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) { msg = argv[++i]; annotated = 1; }
        else if (argv[i][0] == '-') die("tag: unknown option '%s'", argv[i]);
        else strvec_push(&args, argv[i]);
    }
    if (del) {
        if (!args.n) die("tag name required");
        for (size_t i = 0; i < args.n; i++) {
            char *ref = xasprintf("refs/tags/%s", args.v[i]);
            oid_t o;
            if (ref_read(ref, &o) < 0) die("tag '%s' not found", args.v[i]);
            ref_delete(ref);
            printf("Deleted tag '%s' (was %.7s)\n", args.v[i], oid_hex(&o));
            free(ref);
        }
        return 0;
    }
    if (!args.n) {
        reflist l;
        refs_list("refs/tags/", &l);
        for (size_t i = 0; i < l.n; i++) puts(l.v[i].name + 10);
        reflist_free(&l);
        return 0;
    }
    const char *name = args.v[0];
    char *ref = xasprintf("refs/tags/%s", name);
    if (!check_refname(ref)) die("'%s' is not a valid tag name", name);
    oid_t tmp, target;
    if (ref_read(ref, &tmp) == 0) die("tag '%s' already exists", name);
    if (args.n > 1) rev_or_die(args.v[1], &target);
    else if (head_oid(&target) < 0) die("cannot tag: no commits yet");
    if (annotated) {
        if (!msg) die("annotated tags need a message (use -m \"message\")");
        char type[16]; size_t len;
        void *d = read_object(&target, type, &len);
        if (!d) die("cannot read object %s", oid_hex(&target));
        free(d);
        char *tagger = ident_string(0);
        sbuf b = SBUF_INIT;
        sb_addf(&b, "object %s\ntype %s\ntag %s\ntagger %s\n\n%s\n", oid_hex(&target), type, name, tagger, msg);
        oid_t t;
        hash_object_buf("tag", b.buf, b.len, 1, &t);
        sb_free(&b); free(tagger);
        target = t;
    }
    ref_update(ref, &target);
    free(ref); strvec_free(&args);
    return 0;
}
