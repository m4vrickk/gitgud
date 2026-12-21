/* gitgud - a small, Git-compatible version control system written in C.
 * Single shared header: types and prototypes for every module. */
#ifndef GITGUD_H
#define GITGUD_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#define GG_VERSION "0.1.0"
#define NORETURN __attribute__((noreturn))
#define PRINTF(a, b) __attribute__((format(printf, a, b)))

/* ------------------------------------------------------------------ oid */
typedef struct { unsigned char b[20]; } oid_t;

static inline int oid_eq(const oid_t *a, const oid_t *b) { return memcmp(a->b, b->b, 20) == 0; }
int oid_is_null(const oid_t *o);
const char *oid_hex(const oid_t *o);                 /* rotating static buffer */
int oid_from_hex(const char *hex, oid_t *out);       /* exactly 40 hex digits */
int hexval(int c);

/* ----------------------------------------------------------------- sha1 */
typedef struct { uint32_t h[5]; uint64_t len; unsigned char buf[64]; size_t blen; } sha1_ctx;
void sha1_init(sha1_ctx *c);
void sha1_update(sha1_ctx *c, const void *data, size_t n);
void sha1_final(sha1_ctx *c, unsigned char out[20]);
void sha1_buf(const void *data, size_t n, oid_t *out);

/* ----------------------------------------------------------------- util */
void die(const char *fmt, ...) NORETURN PRINTF(1, 2);
void warn(const char *fmt, ...) PRINTF(1, 2);
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t m);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) PRINTF(1, 2);

typedef struct { char *buf; size_t len, cap; } sbuf;   /* always NUL-terminated once used */
#define SBUF_INIT { NULL, 0, 0 }
void sb_grow(sbuf *s, size_t extra);
void sb_add(sbuf *s, const void *d, size_t n);
void sb_adds(sbuf *s, const char *str);
void sb_addc(sbuf *s, char c);
void sb_addf(sbuf *s, const char *fmt, ...) PRINTF(2, 3);
void sb_free(sbuf *s);

typedef struct { char **v; size_t n, cap; } strvec;
void strvec_push(strvec *v, const char *s);          /* copies */
void strvec_free(strvec *v);
void strvec_sort(strvec *v);

int read_file(const char *path, void **data, size_t *len);   /* 0 ok; data NUL-terminated */
int read_fd_all(int fd, void **data, size_t *len);
int write_file_atomic(const char *path, const void *data, size_t len, mode_t mode);
int write_file_plain(const char *path, const void *data, size_t len, mode_t mode);
int mkdir_p(const char *path);
int mkdir_parents(const char *filepath);
int path_exists(const char *p);                       /* lstat based */
void prune_empty_dirs(const char *filepath);          /* rmdir parents while empty */
int starts_with(const char *s, const char *prefix);

/* ----------------------------------------------------------------- repo */
extern char *repo_root;      /* absolute path of the work tree */
extern char *git_dir;        /* <root>/.git */
extern char *cwd_prefix;     /* cwd relative to root, "" or "sub/dir/" */
void repo_discover(void);    /* dies if not inside a repository; chdirs to root */
char *git_path(const char *fmt, ...) PRINTF(1, 2);
char *normalize_user_path(const char *arg);  /* cwd-relative argument -> root-relative path */
int path_matches_spec(const char *path, const char *spec);  /* spec "" matches all */

/* --------------------------------------------------------------- object */
int hash_object_buf(const char *type, const void *data, size_t len, int write, oid_t *out);
void *read_object(const oid_t *oid, char *type /* >=16 bytes */, size_t *len); /* NULL if missing */
int object_exists(const oid_t *oid);
int resolve_prefix(const char *hex, size_t n, oid_t *out);  /* 0 ok, -1 none, -2 ambiguous */
void *pack_read_object(const oid_t *oid, char *type, size_t *len);   /* NULL if not packed */
int pack_has(const oid_t *oid);
size_t pack_prefix_matches(const char *hex, size_t n, oid_t *out, size_t max);

/* ---------------------------------------------------------------- index */
typedef struct {
    uint32_t ctime_s, ctime_ns, mtime_s, mtime_ns, dev, ino, mode, uid, gid, size;
    oid_t oid;
    char *path;
} ientry;
typedef struct { ientry *e; size_t n, cap; time_t mtime_s; } index_t;

#define MODE_TREE 040000
#define MODE_FILE 0100644
#define MODE_EXEC 0100755
#define MODE_LINK 0120000

void index_load(index_t *ix);
void index_save(index_t *ix);
void index_free(index_t *ix);
int index_pos(const index_t *ix, const char *path, size_t *pos);  /* 1 if found */
ientry *index_find(const index_t *ix, const char *path);
void index_put(index_t *ix, ientry *e);              /* takes ownership of e->path */
void index_append(index_t *ix, ientry *e);           /* caller guarantees sort order */
void index_remove(index_t *ix, const char *path);
uint32_t mode_from_stat(mode_t m);
void fill_stat(ientry *e, const struct stat *st);
int entry_wt_clean(const index_t *ix, const ientry *e);  /* 1 clean, 0 modified, -1 missing */
int wt_read(const char *path, const struct stat *st, void **data, size_t *len); /* file or symlink */

/* ----------------------------------------------------------------- tree */
typedef struct { uint32_t mode; char *name; oid_t oid; } tentry;
typedef struct { tentry *e; size_t n; } tree_t;
int tree_parse(const void *data, size_t len, tree_t *t);
void tree_free(tree_t *t);
void index_write_tree(index_t *ix, oid_t *out);
void tree_flatten(const oid_t *tree, index_t *out);  /* stat fields zeroed */

/* --------------------------------------------------------------- commit */
typedef struct {
    oid_t oid, tree;
    oid_t *parents; size_t nparents;
    char *author, *committer;       /* "Name <mail> ts tz" */
    long author_ts, committer_ts;
    char *message;
} commit_t;
commit_t *commit_load(const oid_t *oid);
void commit_free(commit_t *c);
char *ident_string(int author);
void format_ident_date(const char *ident, sbuf *out);
size_t ident_name_len(const char *ident);            /* length of "Name <mail>" part */
void commit_create(const oid_t *tree, const oid_t *parents, size_t np, const char *msg,
                   const char *author_override, oid_t *out);
int peel_to_commit(oid_t *oid);                      /* 0 ok, -1 not commit-ish */

typedef struct { oid_t *k; size_t n, cap; } oidset;
int oidset_add(oidset *s, const oid_t *o);           /* 1 if newly added */
int oidset_has(const oidset *s, const oid_t *o);
void oidset_free(oidset *s);

typedef struct { commit_t **q; size_t n, cap; oidset seen; } revwalk;
void revwalk_init(revwalk *w, const oid_t *start);
commit_t *revwalk_next(revwalk *w);                  /* newest first; caller frees */
void revwalk_free(revwalk *w);
int is_ancestor(const oid_t *anc, const oid_t *desc);
int merge_base(const oid_t *a, const oid_t *b, oid_t *out);

/* ----------------------------------------------------------------- refs */
int ref_read(const char *name, oid_t *out);          /* follows symrefs; 0 ok, -1 missing */
char *head_branch(void);                             /* "refs/heads/x" or NULL when detached */
int head_oid(oid_t *out);                            /* -1 when unborn */
void ref_update(const char *refname, const oid_t *oid);
int ref_delete(const char *refname);
void head_set_symbolic(const char *refname);
void head_set_detached(const oid_t *oid);
int check_refname(const char *name);                 /* 1 valid */
typedef struct { char *name; oid_t oid; } refent;
typedef struct { refent *v; size_t n, cap; } reflist;
void refs_list(const char *prefix, reflist *out);    /* sorted; names are full */
void reflist_free(reflist *l);
int resolve_rev(const char *spec, oid_t *out);       /* 0 ok, -1 failure (quiet) */
int resolve_commit(const char *spec, oid_t *out);
int resolve_tree(const char *spec, oid_t *out);
void rev_or_die(const char *spec, oid_t *out);
void commit_or_die(const char *spec, oid_t *out);
void tree_or_die(const char *spec, oid_t *out);

/* --------------------------------------------------------------- config */
char *config_get(const char *key);                   /* malloc'd or NULL */
void config_set(const char *key, const char *value);

/* --------------------------------------------------------------- ignore */
int ignore_check(const char *path, int is_dir);

/* ----------------------------------------------------------------- diff */
void diff_blobs(sbuf *out, const char *path,
                uint32_t omode, const oid_t *ooid, const void *odata, size_t olen,
                uint32_t nmode, const oid_t *noid, const void *ndata, size_t nlen);
void diff_indexes(sbuf *out, const index_t *a, const index_t *b, const strvec *specs);
int diff_binary(const void *d, size_t n);

/* ------------------------------------------------------------ worktree  */
int tree_switch(const oid_t *from, const oid_t *to);        /* safe 2-way checkout; 0 ok */
void reset_hard(const oid_t *to_tree);
void write_entry_to_wt(ientry *e);                          /* writes blob, fills stat */
void remove_from_wt(const char *path);

/* ------------------------------------------------------------- commands */
int cmd_init(int, char **);
int cmd_hash_object(int, char **);
int cmd_cat_file(int, char **);
int cmd_ls_files(int, char **);
int cmd_ls_tree(int, char **);
int cmd_write_tree(int, char **);
int cmd_rev_parse(int, char **);
int cmd_config(int, char **);
int cmd_add(int, char **);
int cmd_rm(int, char **);
int cmd_commit(int, char **);
int cmd_log(int, char **);
int cmd_show(int, char **);
int cmd_status(int, char **);
int cmd_diff(int, char **);
int cmd_branch(int, char **);
int cmd_tag(int, char **);
int cmd_checkout(int, char **);
int cmd_reset(int, char **);
int cmd_merge(int, char **);

#endif
