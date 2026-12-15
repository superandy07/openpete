/* mod_link_prefetch.c - the link-cache prefetch (see mod_link_prefetch.h). */

#include "mod_link_prefetch.h"
#include "mod_glsl.h"
#include "mod_prepare.h"
#include "openpete_thread_roles.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* An entry's state. A reader takes a PF_DONE entry's bytes, claims a
 * PF_QUEUED one (it reads the file itself) and waits out a PF_READING one;
 * every entry a reader asked for, and every dropped one, is PF_GONE. */
enum { PF_QUEUED, PF_READING, PF_DONE, PF_FAILED, PF_GONE };

typedef struct {
    char*  path;
    int    state;   /* PF_* */
    char*  data;    /* PF_DONE: the file's bytes and a NUL */
    size_t len;
} pf_ent_t;

typedef struct {
    pf_ent_t* e;
    int       n, cap;
    int       next;     /* the worker's cursor: no entry before it is PF_QUEUED */
    char**    dirs;     /* the mod directories to list */
    int       n_dirs;
    int       refs;     /* the publication, the worker's job and each waiting reader */
    int       ended;    /* withdrawn: the worker starts no further read */
    openpete_mod_link_prefetch_stats_t st;
} pf_table_t;

/* Created by the first start, before the hook can call in, and kept for the
 * process; atomic, since drop and end read them from any thread. */
static _Atomic(SDL_Mutex*)     s_pf_mx;   /* the lock s_pf_lock names */
static _Atomic(SDL_Condition*) s_pf_cv;   /* broadcast when an entry leaves PF_READING */
static const op_lock_cap_t     s_pf_lock; /* s_pf_mx: guards s_pf and every table */
static pf_table_t*             s_pf OP_GUARDED_BY_CAP(s_pf_lock);   /* the published table, or NULL */
static _Thread_local int t_pf_worker;   /* the worker's own reads go to the file */

/** @brief Lock s_pf_mx, which openpete_mod_link_prefetch_start created. */
static void pf_lock(void) OP_ACQUIRE_CAP(s_pf_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_LockMutex(s_pf_mx);
}

/** @brief Unlock s_pf_mx. */
static void pf_unlock(void) OP_RELEASE_CAP(s_pf_lock) OP_NO_THREAD_SAFETY_ANALYSIS {
    SDL_UnlockMutex(s_pf_mx);
}

/** @brief Free a table, its entries and their unread bytes. */
static void pf_free(pf_table_t* t) {
    for (int i = 0; i < t->n; i++) {
        free(t->e[i].path);
        free(t->e[i].data);
    }
    for (int i = 0; i < t->n_dirs; i++) free(t->dirs[i]);
    free(t->dirs);
    free(t->e);
    free(t);
}

/** @brief Drop one hold on a table under s_pf_lock, freeing it at the last. */
static void pf_release_locked(pf_table_t* t) OP_REQUIRES_CAP(s_pf_lock) {
    if (--t->refs == 0) pf_free(t);
}

/** @brief Return whether a string ends with a suffix. */
static int pf_ends_with(const char* s, const char* suffix) {
    const size_t n = strlen(s), k = strlen(suffix);
    return n >= k && memcmp(s + n - k, suffix, k) == 0;
}

/** @brief Return whether a path names a one-member link cache file: a `.link.hash` stamp or a `.link.spv` module. */
static int pf_is_link_file(const char* path) {
    return pf_ends_with(path, ".link.hash") || pf_ends_with(path, ".link.spv");
}

/** @brief Return a path's entry index in a table, or -1. */
static int pf_find(const pf_table_t* t, const char* path) {
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->e[i].path, path) == 0) return i;
    return -1;
}

/** @brief Append a PF_QUEUED entry for the first @p len bytes of a path under s_pf_lock, unless the table holds it or an allocation fails. */
static void pf_add_locked(pf_table_t* t, const char* path, size_t len) OP_REQUIRES_CAP(s_pf_lock) {
    char* dup = (char*)malloc(len + 1);
    if (!dup) return;
    memcpy(dup, path, len);
    dup[len] = '\0';
    if (pf_find(t, dup) >= 0) { free(dup); return; }
    if (t->n == t->cap) {
        const int cap = t->cap ? t->cap * 2 : 64;
        pf_ent_t* e = (pf_ent_t*)realloc(t->e, (size_t)cap * sizeof *e);
        if (!e) { free(dup); return; }
        t->e = e;
        t->cap = cap;
    }
    t->e[t->n++] = (pf_ent_t){ dup, PF_QUEUED, NULL, 0 };
    t->st.listed++;
}

/** @brief List every one-member link cache file under `<mod_dir>/.build/shaders` into a table, named as the resolve names it.
 *
 * @param t The table.
 * @param mod_dir The mod's directory. */
static void pf_list_dir(pf_table_t* t, const char* mod_dir) {
    char dir[OPENPETE_MOD_GLSL_PATH_MAX * 2];
    snprintf(dir, sizeof dir, "%s/.build/shaders", mod_dir);
    DIR* d = opendir(dir);
    if (!d) return;
    const struct dirent* de;
    while ((de = readdir(d)) != NULL) {
        char path[sizeof dir + 256];
        const int n = snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (n <= 0 || n >= (int)sizeof path || !pf_is_link_file(de->d_name)) continue;
        pf_lock();
        pf_add_locked(t, path, (size_t)n);
        pf_unlock();
    }
    closedir(d);
}

/** @brief Append each hashed dependency a stamp lists (its `<sha256 hex> <path>` lines) to a table under s_pf_lock.
 *
 * The stamp's first two lines (the key, `deps <n>`) and its `- <path>`
 * lines, which name files probed absent, list nothing.
 * @param t The table.
 * @param text The stamp's text, NUL-terminated. */
static void pf_add_deps_locked(pf_table_t* t, const char* text) OP_REQUIRES_CAP(s_pf_lock) {
    const char* nl = strchr(text, '\n');
    nl = nl ? strchr(nl + 1, '\n') : NULL;
    while (nl && nl[1]) {
        const char* line = nl + 1;
        nl = strchr(line, '\n');
        const size_t n = nl ? (size_t)(nl - line) : strlen(line);
        if (n > 65 && line[64] == ' ' && line[0] != '-') pf_add_locked(t, line + 65, n - 65);
    }
}

/** @brief Read one PF_READING entry's file on the worker and publish the bytes, or mark it failed; a stamp's dependencies join the table.
 *
 * An entry dropped while it was read is left PF_GONE and the bytes freed.
 * @param t The table, held by the worker.
 * @param i The entry.
 * @param path Its path. */
static void pf_read_one(pf_table_t* t, int i, const char* path) {
    size_t len = 0;
    char* data = openpete_mod_glsl_read_file(path, &len);
    pf_lock();
    pf_ent_t* e = &t->e[i];
    if (e->state == PF_READING && data) {
        *e = (pf_ent_t){ e->path, PF_DONE, data, len };
        t->st.files++;
        t->st.bytes += len;
        if (pf_ends_with(path, ".hash")) pf_add_deps_locked(t, data);   /* may move t->e */
        data = NULL;
    } else if (e->state == PF_READING) {
        e->state = PF_FAILED;
    }
    SDL_BroadcastCondition(s_pf_cv);
    pf_unlock();
    free(data);
}

/** @brief Prepare-worker step: list the table's link cache files, then read every PF_QUEUED entry in table order until none is left or the table is withdrawn.
 *
 * @param arg The table, held by the job.
 * @return 0. */
static int pf_run(void* arg) {
    pf_table_t* t = (pf_table_t*)arg;
    t_pf_worker = 1;
    for (int d = 0; d < t->n_dirs; d++) pf_list_dir(t, t->dirs[d]);
    for (;;) {
        pf_lock();
        while (t->next < t->n && t->e[t->next].state != PF_QUEUED) t->next++;
        const int i = t->ended || t->next >= t->n ? -1 : t->next;
        if (i >= 0) t->e[i].state = PF_READING;
        const char* path = i >= 0 ? t->e[i].path : NULL;   /* the string outlives a move of t->e */
        pf_unlock();
        if (i < 0) break;
        pf_read_one(t, i, path);
    }
    t_pf_worker = 0;
    return 0;
}

/** @brief Release the job's hold on its table, after its step ran or when the worker dropped it unrun. */
static void pf_job_free(void* arg) {
    pf_lock();
    pf_release_locked((pf_table_t*)arg);
    pf_unlock();
}

/** @brief Hand a reader a path's prefetched bytes under s_pf_lock, waiting out a read in progress; the entry leaves the table.
 *
 * @param t The published table.
 * @param path The path.
 * @param len_out Receives the byte count; may be NULL.
 * @return The bytes, or NULL to read the file. */
static char* pf_take_locked(pf_table_t* t, const char* path, size_t* len_out) OP_REQUIRES_CAP(s_pf_lock) {
    const int i = pf_find(t, path);
    if (i < 0) {
        t->st.fallbacks += pf_is_link_file(path);
        return NULL;
    }
    const int held = t->e[i].state == PF_READING;
    if (held) {
        t->refs++;
        t->st.waits++;
        while (t->e[i].state == PF_READING) SDL_WaitCondition(s_pf_cv, s_pf_mx);
    }
    pf_ent_t* e = &t->e[i];
    char* data = e->state == PF_DONE ? e->data : NULL;
    if (data && len_out) *len_out = e->len;
    t->st.hits += data != NULL;
    t->st.fallbacks += e->state == PF_QUEUED || e->state == PF_FAILED;
    e->data = NULL;
    e->state = PF_GONE;
    if (held) pf_release_locked(t);
    return data;
}

/** @brief The read hook (openpete_mod_glsl_read_hook_fn): a path's bytes from the published table, or NULL to read the file; the worker's own reads always go to the file. */
static char* pf_read_hook(const char* path, size_t* len_out) {
    if (t_pf_worker) return NULL;
    pf_lock();
    char* data = s_pf ? pf_take_locked(s_pf, path, len_out) : NULL;
    pf_unlock();
    return data;
}

void openpete_mod_link_prefetch_start(const char* const* mod_dirs, int n) {
    (void)openpete_mod_link_prefetch_end(NULL);
    if (n <= 0) return;
    if (!s_pf_mx) s_pf_mx = SDL_CreateMutex();
    if (!s_pf_cv) s_pf_cv = SDL_CreateCondition();
    pf_table_t* t = s_pf_mx && s_pf_cv ? (pf_table_t*)calloc(1, sizeof *t) : NULL;
    if (t) t->dirs = (char**)calloc((size_t)n, sizeof *t->dirs);
    if (!t || !t->dirs) { free(t); return; }
    for (int i = 0; i < n; i++)
        if ((t->dirs[t->n_dirs] = strdup(mod_dirs[i])) != NULL) t->n_dirs++;
    t->refs = 2;   /* the publication and the job */
    pf_lock();
    s_pf = t;
    pf_unlock();
    openpete_mod_glsl_read_hook_set(pf_read_hook);
    mod_prep_release(mod_prep_submit("link prefetch", pf_run, t, pf_job_free));
}

void openpete_mod_link_prefetch_drop(const char* path) {
    if (!s_pf_mx) return;
    pf_lock();
    const int i = s_pf ? pf_find(s_pf, path) : -1;
    if (i >= 0) {
        free(s_pf->e[i].data);
        s_pf->e[i].data = NULL;
        s_pf->e[i].state = PF_GONE;
        SDL_BroadcastCondition(s_pf_cv);
    }
    pf_unlock();
}

int openpete_mod_link_prefetch_end(openpete_mod_link_prefetch_stats_t* out) {
    if (out) memset(out, 0, sizeof *out);
    if (!s_pf_mx) return 0;
    openpete_mod_glsl_read_hook_set(NULL);
    pf_lock();
    pf_table_t* t = s_pf;
    s_pf = NULL;
    if (t) {
        t->ended = 1;
        if (out) *out = t->st;
        pf_release_locked(t);
    }
    pf_unlock();
    return t != NULL;
}
