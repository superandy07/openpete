/* games/common/guest_cover.c - see guest_cover.h. */
#include "guest_cover.h"
#include "openpete_crash.h"
#include "openpete_env_rows.h"
#include "openpete_game_runtime.h"
#include "spyro_overlay_table.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Open-addressed table of (overlay id << 32 | address) keys. A game holds
 * about 1000 main-executable functions and up to about 40 overlays, and a
 * main-executable function gains one key per overlay resident while it
 * runs, so the key population stays far below the slot count; a key that
 * finds no free slot within COVER_PROBE probes is counted as dropped. */
#define COVER_SLOTS (1u << 18)
#define COVER_PROBE 64u

typedef struct {
    uint64_t key;    /* 0: free; else (overlay id << 32) | address */
    uint64_t count;
} cover_slot_t;

struct guest_cover_state {
    const char*   path;
    uint64_t      entries;
    uint64_t      dropped;
    cover_slot_t* last;    /* the slot of the previous entry */
    cover_slot_t  slots[COVER_SLOTS];
};

OP_ROLE_ATOMIC(guest_cover_state_t*) guest_cover_state = NULL;

/** @brief Find or claim the slot of a key by linear probing.
 *
 * @param st The state.
 * @param key The nonzero key.
 * @return The slot, or NULL when COVER_PROBE probes found neither the key nor a free slot. */
static cover_slot_t* cover_slot(guest_cover_state_t* st, uint64_t key) {
    const uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 46) & (COVER_SLOTS - 1u);
    for (uint32_t i = 0; i < COVER_PROBE; ++i) {
        cover_slot_t* s = &st->slots[(h + i) & (COVER_SLOTS - 1u)];
        if (s->key == key) return s;
        if (s->key == 0u) {
            s->key = key;
            return s;
        }
    }
    return NULL;
}

void guest_cover_note(guest_cover_state_t* st, uint32_t addr) {
    const uint64_t key = ((uint64_t)spyro_get_active_overlay_magic() << 32) | addr;
    st->entries++;
    if (st->last && st->last->key == key) {
        st->last->count++;
        return;
    }
    cover_slot_t* s = cover_slot(st, key);
    if (!s) {
        st->dropped++;
        return;
    }
    s->count++;
    st->last = s;
}

void guest_cover_write(void) {
    const guest_cover_state_t* st = atomic_load_explicit(&guest_cover_state, memory_order_acquire);
    if (!st) return;
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.tmp", st->path);
    FILE* f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "[guest-cover] cannot open %s\n", tmp);
        return;
    }
    const openpete_game_runtime_t* rt = openpete_game_runtime();
    const char* game = rt && rt->identity && rt->identity->id ? rt->identity->id : "-";
    uint32_t keys = 0u;
    for (uint32_t i = 0; i < COVER_SLOTS; ++i) keys += st->slots[i].key != 0u;
    fprintf(f, "# openpete guest-cover 1\ngame\t%s\nentries\t%llu\ndropped\t%llu\nkeys\t%u\n",
            game, (unsigned long long)st->entries, (unsigned long long)st->dropped, keys);
    for (uint32_t i = 0; i < COVER_SLOTS; ++i) {
        const cover_slot_t* s = &st->slots[i];
        if (!s->key) continue;
        const uint32_t magic = (uint32_t)(s->key >> 32);
        const spyro_overlay_entry_t* e = magic ? spyro_overlay_find(magic) : NULL;
        fprintf(f, "%X\t%s\t0x%08X\t%llu\n", magic, e ? e->name : "-",
                (uint32_t)s->key, (unsigned long long)s->count);
    }
    const int bad = ferror(f);
    if (fclose(f) != 0 || bad || rename(tmp, st->path) != 0) {
        fprintf(stderr, "[guest-cover] write of %s failed\n", st->path);
        return;
    }
    fprintf(stderr, "[guest-cover] %u keys, %llu entries, %llu dropped -> %s\n", keys,
            (unsigned long long)st->entries, (unsigned long long)st->dropped, st->path);
}

void guest_cover_install(void) {
    if (atomic_load_explicit(&guest_cover_state, memory_order_acquire)) return;
    const char* path = op_envrow_get("OPENPETE_GUEST_COVER");
    if (!path || !*path) return;
    guest_cover_state_t* st = (guest_cover_state_t*)calloc(1, sizeof *st);
    if (!st) {
        fprintf(stderr, "[guest-cover] out of memory; instrument off\n");
        return;
    }
    st->path = path;
    atomic_store_explicit(&guest_cover_state, st, memory_order_release);
    atexit(guest_cover_write);
    openpete_crash_set_exit_flush(OP_EXIT_FLUSH_COVER, guest_cover_write);
    fprintf(stderr, "[guest-cover] armed -> %s\n", path);
}
