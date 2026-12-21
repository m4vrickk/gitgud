/* Commands that move HEAD / rewrite the work tree: checkout, reset, merge. */
#include "gitgud.h"

static void set_head_to(const oid_t *c)
{
    char *hb = head_branch();
    if (hb) ref_update(hb, c); else head_set_detached(c);
    free(hb);
}

static void print_head_is_now_at(const oid_t *c)
{
    commit_t *cm = commit_load(c);
    const char *nl = strchr(cm->message, '\n');
    printf("HEAD is now at %.7s %.*s\n", oid_hex(c), (int)(nl ? (size_t)(nl - cm->message) : strlen(cm->message)), cm->message);
    commit_free(cm);
}

static int head_tree_oid(oid_t *t)
{
    oid_t h;
    if (head_oid(&h) < 0) return -1;
    commit_t *c = commit_load(&h);
    *t = c->tree;
    commit_free(c);
    return 0;
}

/* ---------------------------------------------------------------- checkout */
static int checkout_paths(const char *rev, const strvec *paths)
{
    index_t ix, src;
    index_load(&ix);
    if (rev) { oid_t t; tree_or_die(rev, &t); tree_flatten(&t, &src); }
    else src = ix;
    for (size_t p = 0; p < paths->n; p++) {
        char *spec = normalize_user_path(paths->v[p]);
        int found = 0;
        for (size_t i = 0; i < src.n; i++) {
            if (!path_matches_spec(src.e[i].path, spec)) continue;
            found = 1;
            ientry e = src.e[i];
            e.path = xstrdup(src.e[i].path);
            write_entry_to_wt(&e);
            if (rev) index_put(&ix, &e);
            else {
                ientry *dst = index_find(&ix, e.path);
                if (dst) { char *keep = dst->path; *dst = e; dst->path = keep; }
                free(e.path);
            }
        }
        if (!found) die("pathspec '%s' did not match any file(s) known to gitgud", paths->v[p]);
        free(spec);
    }
    index_save(&ix);
    if (rev) { index_free(&src); }
    index_free(&ix);
    return 0;
}

int cmd_checkout(int argc, char **argv)
{
    repo_discover();
    const char *newbranch = NULL;
    strvec before = { 0 }, after = { 0 };
    int seen_dd = 0;
    for (int i = 1; i < argc; i++) {
        if (seen_dd) strvec_push(&after, argv[i]);
        else if (!strcmp(argv[i], "--")) seen_dd = 1;
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) newbranch = argv[++i];
        else if (!strcmp(argv[i], "-f")) { }
        else if (argv[i][0] == '-') die("checkout: unknown option '%s'", argv[i]);
        else strvec_push(&before, argv[i]);
    }
    if (seen_dd) {
        if (!after.n) die("checkout: no paths given after '--'");
        return checkout_paths(before.n ? before.v[0] : NULL, &after);
    }

    oid_t cur_tree, to_commit;
    int have_head = head_tree_oid(&cur_tree) == 0;
    char *hb = head_branch();

    if (newbranch) {
        char *ref = xasprintf("refs/heads/%s", newbranch);
        oid_t tmp;
        if (!check_refname(ref)) die("'%s' is not a valid branch name", newbranch);
        if (ref_read(ref, &tmp) == 0) die("a branch named '%s' already exists", newbranch);
        if (before.n) commit_or_die(before.v[0], &to_commit);
        else if (have_head) head_oid(&to_commit);
        else { head_set_symbolic(ref); printf("Switched to a new branch '%s'\n", newbranch); return 0; }
        commit_t *c = commit_load(&to_commit);
        if (!have_head || !oid_eq(&c->tree, &cur_tree)) {
            if (tree_switch(have_head ? &cur_tree : NULL, &c->tree) < 0) return 1;
        }
        commit_free(c);
        ref_update(ref, &to_commit);
        head_set_symbolic(ref);
        printf("Switched to a new branch '%s'\n", newbranch);
        return 0;
    }

    if (!before.n) die("usage: gitgud checkout [-b <new>] <branch|commit> | checkout [<rev>] -- <paths>");
    const char *spec = before.v[0];
    char *bref = xasprintf("refs/heads/%s", spec);
    int is_branch = ref_read(bref, &to_commit) == 0;
    if (!is_branch) commit_or_die(spec, &to_commit);
    if (is_branch && hb && !strcmp(hb, bref)) { printf("Already on '%s'\n", spec); return 0; }

    commit_t *c = commit_load(&to_commit);
    if (!have_head || !oid_eq(&c->tree, &cur_tree)) {
        if (tree_switch(have_head ? &cur_tree : NULL, &c->tree) < 0) return 1;
    }
    commit_free(c);
    if (is_branch) {
        head_set_symbolic(bref);
        printf("Switched to branch '%s'\n", spec);
    } else {
        head_set_detached(&to_commit);
        puts("Note: switching to a commit puts you in 'detached HEAD' state; create a branch with 'gitgud checkout -b <name>' to keep new commits.");
        print_head_is_now_at(&to_commit);
    }
    free(bref); free(hb);
    return 0;
}

/* ------------------------------------------------------------------- reset */
int cmd_reset(int argc, char **argv)
{
    repo_discover();
    enum { MIXED, SOFT, HARD } mode = MIXED;
    int explicit_mode = 0;
    strvec before = { 0 }, after = { 0 };
    int seen_dd = 0;
    for (int i = 1; i < argc; i++) {
        if (seen_dd) strvec_push(&after, argv[i]);
        else if (!strcmp(argv[i], "--")) seen_dd = 1;
        else if (!strcmp(argv[i], "--soft")) { mode = SOFT; explicit_mode = 1; }
        else if (!strcmp(argv[i], "--mixed")) { mode = MIXED; explicit_mode = 1; }
        else if (!strcmp(argv[i], "--hard")) { mode = HARD; explicit_mode = 1; }
        else if (argv[i][0] == '-') die("reset: unknown option '%s'", argv[i]);
        else strvec_push(&before, argv[i]);
    }
    const char *rev = "HEAD";
    strvec paths = { 0 };
    size_t first_path = 0;
    if (seen_dd) {
        if (before.n) rev = before.v[0];
        for (size_t i = 0; i < after.n; i++) strvec_push(&paths, after.v[i]);
    } else if (before.n) {
        oid_t probe;
        if (resolve_commit(before.v[0], &probe) == 0) { rev = before.v[0]; first_path = 1; }
        for (size_t i = first_path; i < before.n; i++) strvec_push(&paths, before.v[i]);
    }

    oid_t target;
    if (resolve_commit(rev, &target) < 0) {
        if (!strcmp(rev, "HEAD") && !paths.n) die("cannot reset: no commits yet");
        die("ambiguous argument '%s': unknown revision or path", rev);
    }
    commit_t *c = commit_load(&target);

    if (paths.n) {
        if (explicit_mode && mode != MIXED) die("cannot do a %s reset with paths", mode == SOFT ? "soft" : "hard");
        index_t ix, tgt;
        index_load(&ix);
        tree_flatten(&c->tree, &tgt);
        for (size_t p = 0; p < paths.n; p++) {
            char *spec = normalize_user_path(paths.v[p]);
            for (size_t i = ix.n; i-- > 0;) {
                if (i >= ix.n || !path_matches_spec(ix.e[i].path, spec)) continue;
                char *pp = xstrdup(ix.e[i].path);
                index_remove(&ix, pp);
                free(pp);
            }
            for (size_t i = 0; i < tgt.n; i++) {
                if (!path_matches_spec(tgt.e[i].path, spec)) continue;
                ientry e = tgt.e[i];
                e.path = xstrdup(tgt.e[i].path);
                index_put(&ix, &e);
            }
            free(spec);
        }
        index_save(&ix);
        index_free(&ix); index_free(&tgt);
        commit_free(c);
        return 0;
    }

    if (mode == HARD) reset_hard(&c->tree);
    else if (mode == MIXED) {
        index_t old, tgt;
        index_load(&old);
        tree_flatten(&c->tree, &tgt);
        for (size_t i = 0; i < tgt.n; i++) {
            const ientry *o = index_find(&old, tgt.e[i].path);
            if (o && o->mode == tgt.e[i].mode && oid_eq(&o->oid, &tgt.e[i].oid)) {
                char *p = tgt.e[i].path;
                tgt.e[i] = *o;
                tgt.e[i].path = p;
            }
        }
        index_save(&tgt);
        index_free(&old); index_free(&tgt);
    }
    set_head_to(&target);
    if (mode == HARD) print_head_is_now_at(&target);
    commit_free(c);
    return 0;
}

/* ------------------------------------------------------------------- merge */
static int same_e(const ientry *a, const ientry *b)
{
    if (!a || !b) return a == b;
    return a->mode == b->mode && oid_eq(&a->oid, &b->oid);
}

int cmd_merge(int argc, char **argv)
{
    repo_discover();
    int noff = 0;
    const char *msg = NULL, *spec = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-ff")) noff = 1;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) msg = argv[++i];
        else if (argv[i][0] == '-') die("merge: unknown option '%s'", argv[i]);
        else spec = argv[i];
    }
    if (!spec) die("usage: gitgud merge [--no-ff] [-m <message>] <commit>");
    char *hb = head_branch();
    if (!hb) die("merge requires a checked-out branch (HEAD is detached)");
    oid_t head, theirs;
    if (head_oid(&head) < 0) die("cannot merge into a branch with no commits");
    commit_or_die(spec, &theirs);

    if (oid_eq(&head, &theirs) || is_ancestor(&theirs, &head)) { puts("Already up to date."); return 0; }
    commit_t *hc = commit_load(&head), *tc = commit_load(&theirs);

    if (!noff && is_ancestor(&head, &theirs)) {
        if (tree_switch(&hc->tree, &tc->tree) < 0) return 1;
        ref_update(hb, &theirs);
        printf("Updating %.7s..%.7s\nFast-forward\n", oid_hex(&head), oid_hex(&theirs));
        return 0;
    }

    oid_t base;
    if (merge_base(&head, &theirs, &base) < 0) die("refusing to merge unrelated histories");
    commit_t *bc = commit_load(&base);
    index_t B, O, T, M;
    tree_flatten(&bc->tree, &B); tree_flatten(&hc->tree, &O); tree_flatten(&tc->tree, &T);
    memset(&M, 0, sizeof M);
    strvec conflicts = { 0 };
    size_t b = 0, o = 0, t = 0;
    while (b < B.n || o < O.n || t < T.n) {
        const char *min = NULL;
        if (b < B.n) min = B.e[b].path;
        if (o < O.n && (!min || strcmp(O.e[o].path, min) < 0)) min = O.e[o].path;
        if (t < T.n && (!min || strcmp(T.e[t].path, min) < 0)) min = T.e[t].path;
        const ientry *eb = b < B.n && !strcmp(B.e[b].path, min) ? &B.e[b++] : NULL;
        const ientry *eo = o < O.n && !strcmp(O.e[o].path, min) ? &O.e[o++] : NULL;
        const ientry *et = t < T.n && !strcmp(T.e[t].path, min) ? &T.e[t++] : NULL;
        const ientry *pick;
        if (same_e(eo, et)) pick = eo;
        else if (same_e(eb, eo)) pick = et;
        else if (same_e(eb, et)) pick = eo;
        else { strvec_push(&conflicts, min); continue; }
        if (pick) {
            ientry e;
            memset(&e, 0, sizeof e);
            e.mode = pick->mode;
            e.oid = pick->oid;
            e.path = xstrdup(pick->path);
            index_append(&M, &e);
        }
    }
    /* a file on one side and a directory of the same name on the other cannot coexist */
    for (size_t i = 0; i < M.n; i++)
        for (const char *s = strchr(M.e[i].path, '/'); s; s = strchr(s + 1, '/')) {
            char *pre = xstrndup(M.e[i].path, (size_t)(s - M.e[i].path));
            if (index_find(&M, pre)) strvec_push(&conflicts, pre);
            free(pre);
        }
    if (conflicts.n) {
        for (size_t i = 0; i < conflicts.n; i++) printf("CONFLICT: changes to '%s' on both sides\n", conflicts.v[i]);
        puts("Automatic merge failed; no changes were made.\n"
             "(gitgud merges whole files only: when both branches change the same path, merge by hand.)");
        return 1;
    }
    oid_t mtree;
    index_write_tree(&M, &mtree);
    if (tree_switch(&hc->tree, &mtree) < 0) return 1;
    char *defmsg = msg ? NULL : xasprintf("Merge branch '%s'", spec);
    oid_t parents[2] = { head, theirs }, nc;
    commit_create(&mtree, parents, 2, msg ? msg : defmsg, NULL, &nc);
    ref_update(hb, &nc);
    printf("Merge made by the 'path-level three-way' strategy.\n");
    free(defmsg);
    return 0;
}
