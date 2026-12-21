/* Low-level commands: init, hash-object, cat-file, ls-files, ls-tree, write-tree, rev-parse, config. */
#include "gitgud.h"

int cmd_init(int argc, char **argv)
{
    const char *branch = "main", *dir = ".";
    for (int i = 1; i < argc; i++) {
        if ((strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--initial-branch") == 0) && i + 1 < argc) branch = argv[++i];
        else if (starts_with(argv[i], "--initial-branch=")) branch = argv[i] + 17;
        else if (argv[i][0] == '-') die("init: unknown option '%s'", argv[i]);
        else dir = argv[i];
    }
    char *ref = xasprintf("refs/heads/%s", branch);
    if (!check_refname(ref)) die("'%s' is not a valid branch name", branch);
    if (mkdir_p(dir) < 0) die("cannot create directory '%s': %s", dir, strerror(errno));
    char *abs = realpath(dir, NULL);
    if (!abs) die("cannot resolve '%s'", dir);
    char *gd = xasprintf("%s/.git", abs);
    char *headp = xasprintf("%s/HEAD", gd);
    int existed = path_exists(headp);
    const char *subdirs[] = { "objects", "refs/heads", "refs/tags", "info" };
    for (size_t i = 0; i < 4; i++) {
        char *p = xasprintf("%s/%s", gd, subdirs[i]);
        if (mkdir_p(p) < 0) die("cannot create '%s': %s", p, strerror(errno));
        free(p);
    }
    if (!existed) {
        char *head = xasprintf("ref: %s\n", ref);
        write_file_atomic(headp, head, strlen(head), 0644);
        free(head);
        char *cp = xasprintf("%s/config", gd);
        const char *cfg = "[core]\n\trepositoryformatversion = 0\n\tfilemode = true\n\tbare = false\n";
        write_file_atomic(cp, cfg, strlen(cfg), 0644);
        free(cp);
    }
    printf("%s empty gitgud repository in %s/\n", existed ? "Reinitialized existing" : "Initialized", gd);
    free(ref); free(abs); free(gd); free(headp);
    return 0;
}

int cmd_hash_object(int argc, char **argv)
{
    int write = 0, use_stdin = 0;
    const char *type = "blob";
    strvec files = { 0 };
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0) write = 1;
        else if (strcmp(argv[i], "--stdin") == 0) use_stdin = 1;
        else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) type = argv[++i];
        else if (strcmp(argv[i], "--") == 0) { for (i++; i < argc; i++) strvec_push(&files, argv[i]); }
        else if (argv[i][0] == '-' && argv[i][1]) die("hash-object: unknown option '%s'", argv[i]);
        else strvec_push(&files, argv[i]);
    }
    if (strcmp(type, "blob") && strcmp(type, "tree") && strcmp(type, "commit") && strcmp(type, "tag"))
        die("invalid object type '%s'", type);
    if (write) repo_discover();      /* plain hashing works outside a repository */
    if (!use_stdin && !files.n) die("usage: gitgud hash-object [-w] [-t type] [--stdin] <file>...");
    void *data; size_t len; oid_t o;
    if (use_stdin) {
        if (read_fd_all(0, &data, &len) < 0) die("cannot read stdin");
        hash_object_buf(type, data, len, write, &o);
        puts(oid_hex(&o));
        free(data);
    }
    for (size_t i = 0; i < files.n; i++) {
        const char *f = files.v[i];
        if (read_file(f, &data, &len) < 0) die("cannot read '%s': %s", f, strerror(errno));
        hash_object_buf(type, data, len, write, &o);
        puts(oid_hex(&o));
        free(data);
    }
    strvec_free(&files);
    return 0;
}

static void pretty_tree(const void *data, size_t len)
{
    tree_t t;
    if (tree_parse(data, len, &t) < 0) die("corrupt tree");
    for (size_t i = 0; i < t.n; i++) {
        const char *ty = t.e[i].mode == MODE_TREE ? "tree" : ((t.e[i].mode & 0170000) == 0160000 ? "commit" : "blob");
        printf("%06o %s %s\t%s\n", t.e[i].mode, ty, oid_hex(&t.e[i].oid), t.e[i].name);
    }
    tree_free(&t);
}

int cmd_cat_file(int argc, char **argv)
{
    repo_discover();
    const char *mode = NULL, *name = NULL, *want_type = NULL;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] && !argv[i][2] && strchr("tspe", argv[i][1])) mode = argv[i];
        else if (!mode && !want_type && i + 1 < argc && argv[i][0] != '-') want_type = argv[i];
        else name = argv[i];
    }
    if (!name) die("usage: gitgud cat-file (-t | -s | -p | -e | <type>) <object>");
    oid_t o;
    if (resolve_rev(name, &o) < 0) die("Not a valid object name %s", name);
    char type[16]; size_t len;
    void *d = read_object(&o, type, &len);
    if (!d) {
        if (mode && mode[1] == 'e') return 1;
        die("object %s not found (packfiles are not supported)", oid_hex(&o));
    }
    int rc = 0;
    if (mode && mode[1] == 'e') { }
    else if (mode && mode[1] == 't') puts(type);
    else if (mode && mode[1] == 's') printf("%zu\n", len);
    else if (mode && mode[1] == 'p') {
        if (strcmp(type, "tree") == 0) pretty_tree(d, len); else fwrite(d, 1, len, stdout);
    } else if (want_type) {
        if (strcmp(want_type, type) != 0) die("object %s is a %s, not a %s", oid_hex(&o), type, want_type);
        fwrite(d, 1, len, stdout);
    } else die("usage: gitgud cat-file (-t | -s | -p | -e | <type>) <object>");
    free(d);
    return rc;
}

int cmd_ls_files(int argc, char **argv)
{
    repo_discover();
    int stage = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--stage") == 0) stage = 1;
        else die("ls-files: unknown option '%s'", argv[i]);
    }
    index_t ix;
    index_load(&ix);
    for (size_t i = 0; i < ix.n; i++) {
        if (stage) printf("%06o %s 0\t%s\n", ix.e[i].mode, oid_hex(&ix.e[i].oid), ix.e[i].path);
        else puts(ix.e[i].path);
    }
    index_free(&ix);
    return 0;
}

static void ls_tree_rec(const oid_t *tree, const char *prefix, int recurse)
{
    char type[16]; size_t len;
    void *d = read_object(tree, type, &len);
    if (!d || strcmp(type, "tree")) die("cannot read tree %s", oid_hex(tree));
    tree_t t;
    if (tree_parse(d, len, &t) < 0) die("corrupt tree %s", oid_hex(tree));
    free(d);
    for (size_t i = 0; i < t.n; i++) {
        tentry *e = &t.e[i];
        if (recurse && e->mode == MODE_TREE) {
            char *np = xasprintf("%s%s/", prefix, e->name);
            ls_tree_rec(&e->oid, np, 1);
            free(np);
            continue;
        }
        const char *ty = e->mode == MODE_TREE ? "tree" : ((e->mode & 0170000) == 0160000 ? "commit" : "blob");
        printf("%06o %s %s\t%s%s\n", e->mode, ty, oid_hex(&e->oid), prefix, e->name);
    }
    tree_free(&t);
}

int cmd_ls_tree(int argc, char **argv)
{
    repo_discover();
    int recurse = 0;
    const char *rev = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) recurse = 1;
        else if (argv[i][0] == '-') die("ls-tree: unknown option '%s'", argv[i]);
        else rev = argv[i];
    }
    if (!rev) die("usage: gitgud ls-tree [-r] <tree-ish>");
    oid_t t;
    tree_or_die(rev, &t);
    ls_tree_rec(&t, "", recurse);
    return 0;
}

int cmd_write_tree(int argc, char **argv)
{
    (void)argc; (void)argv;
    repo_discover();
    index_t ix;
    index_load(&ix);
    oid_t o;
    index_write_tree(&ix, &o);
    puts(oid_hex(&o));
    index_free(&ix);
    return 0;
}

int cmd_rev_parse(int argc, char **argv)
{
    repo_discover();
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--show-toplevel") == 0) puts(repo_root);
        else if (strcmp(argv[i], "--git-dir") == 0) puts(git_dir);
        else if (strcmp(argv[i], "--show-prefix") == 0) puts(cwd_prefix);
        else if (strcmp(argv[i], "--is-inside-work-tree") == 0) puts("true");
        else if (strcmp(argv[i], "--abbrev-ref") == 0 && i + 1 < argc) {
            const char *spec = argv[++i];
            char *hb = head_branch();
            if (strcmp(spec, "HEAD") == 0 && hb) puts(hb + (starts_with(hb, "refs/heads/") ? 11 : 0));
            else if (strcmp(spec, "HEAD") == 0) puts("HEAD");
            else puts(spec);
            free(hb);
        } else if (strcmp(argv[i], "--verify") == 0 || strcmp(argv[i], "--quiet") == 0) { }
        else if (strcmp(argv[i], "--short") == 0 && i + 1 < argc) {
            oid_t o;
            rev_or_die(argv[++i], &o);
            printf("%.7s\n", oid_hex(&o));
        } else if (argv[i][0] == '-') die("rev-parse: unknown option '%s'", argv[i]);
        else {
            oid_t o;
            if (resolve_rev(argv[i], &o) < 0) { fprintf(stderr, "fatal: bad revision '%s'\n", argv[i]); status = 128; break; }
            puts(oid_hex(&o));
        }
    }
    return status;
}

int cmd_config(int argc, char **argv)
{
    if (argc < 2 || argc > 3) die("usage: gitgud config <section.key> [<value>]");
    int in_repo = 0;
    {
        char *cwd = getcwd(NULL, 0);
        char *dir = xstrdup(cwd ? cwd : "/");
        for (;;) {
            char *h = xasprintf("%s/.git/HEAD", dir);
            int ok = path_exists(h);
            free(h);
            if (ok) { in_repo = 1; break; }
            if (strcmp(dir, "/") == 0) break;
            char *s = strrchr(dir, '/');
            if (s == dir) dir[1] = 0; else *s = 0;
        }
        free(dir); free(cwd);
    }
    if (in_repo) repo_discover();
    if (argc == 3) {
        if (!in_repo) die("not a gitgud repository: cannot set config");
        config_set(argv[1], argv[2]);
        return 0;
    }
    char *v = config_get(argv[1]);
    if (!v) return 1;
    puts(v);
    free(v);
    return 0;
}
