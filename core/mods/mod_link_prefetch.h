/* core/mods/mod_link_prefetch.h - the link-cache prefetch: the files a
 * material link resolve reads, read into memory on the mod prepare worker
 * from mod load on.
 *
 * The resolve decides each pending composition member through its
 * one-member compile cache, `<mod>/.build/shaders/<flat><profile>.link.spv`
 * and its `.link.hash` stamp, and the stamp check hashes every dependency
 * the stamp lists. The prefetch lists every `*.link.hash` and `*.link.spv`
 * under each enabled mod's `.build/shaders`, reads them in that order, and
 * adds each hashed dependency a stamp names when it reads the stamp. While
 * the table is published, openpete_mod_glsl_read_file asks it first (its
 * read hook): a read entry is handed over once and leaves the table; an
 * entry the worker is reading is waited for; an entry it has not started
 * is claimed and read from the file by the asker; a path not in the table
 * is read from the file. The resolve thus reads the same bytes it would
 * have read from the file, and only the time of the first open moves: it
 * runs ahead of the resolve, so a slow first open overlaps the boot work
 * between mod load and the first member-set sync.
 *
 * A compile that rewrites a cache file drops its entry first
 * (openpete_mod_link_prefetch_drop), so a read after the write goes to the
 * file. Engine-internal (mod_loader.c, mod_shader.c). */
#ifndef OPENPETE_MOD_LINK_PREFETCH_H
#define OPENPETE_MOD_LINK_PREFETCH_H

/* Engagement counts of one prefetch table, read by
 * openpete_mod_link_prefetch_end. */
typedef struct {
    int                listed;     /* entries listed: cache files and stamp dependencies */
    int                files;      /* entries read into memory */
    unsigned long long bytes;      /* their bytes */
    int                hits;       /* reads served from memory */
    int                waits;      /* of those and the fallbacks, reads that waited for the worker's read */
    int                fallbacks;  /* reads of a listed entry, or of an unlisted `.link` cache file, that went to the file */
} openpete_mod_link_prefetch_stats_t;

/** @brief Publish a prefetch table for the link caches of a set of mod directories and queue its reads on the mod prepare worker.
 *
 * Ends a table still published first (openpete_mod_link_prefetch_end).
 * Without a worker the reads run on the calling thread before return.
 * Called on the thread that loads mods.
 * @param mod_dirs The enabled mods' directories, as their shaders record them.
 * @param n Their count; 0 publishes nothing. */
void openpete_mod_link_prefetch_start(const char* const* mod_dirs, int n);

/** @brief Drop a path's entry from the published table, so the next read of the path opens the file; no table or no entry does nothing.
 *
 * @param path The path, as a reader names it. */
void openpete_mod_link_prefetch_drop(const char* path);

/** @brief Withdraw the published table: reads go to the file from here, the worker stops after its current read, and the table is freed when the worker lets go of it.
 *
 * @param out Receives the table's engagement counts, zero when none was published; may be NULL.
 * @return 1 when a table was published, else 0. */
int openpete_mod_link_prefetch_end(openpete_mod_link_prefetch_stats_t* out);

#endif
