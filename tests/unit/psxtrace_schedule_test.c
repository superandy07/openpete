/* tests/unit/psxtrace_schedule_test.c - the schedule's account of a CdRead
 * or waited VSync that its sidecars have no row left for.
 *
 * The schedule replays the reference capture's sidecars (`.loads`,
 * `.vsync`) against the trace's per-record stamps. A call past the
 * sidecar's rows after the trace's last record is one the capture stopped
 * before: it is counted as past the trace end and the schedule stays
 * live. The same read inside the records is a call the reference never
 * made, a schedule failure. The bounds cases load the bitmap and card
 * sidecars: a row naming a VBLANK past the bitmap bound, or a card row
 * whose step count would wrap the step table's size, fails that sidecar's
 * load (bounds), and the same sidecars with rows inside the bounds load
 * (bounds-ok). A synchronous read's charge ends at the reference's first
 * VSync call after its completion clock (sync-sample), except in record 0
 * (sync-sample-boot). Under the clock replay an in-work VBLANK whose
 * first game entry is the anchor is due at the anchor hit (vblpos-anchor).
 * A synchronous read's charge stops before the first in-work VBLANK after
 * its completion that the reference took outside the read's spin
 * (sync-spin), and a `.vblpos` row the position already covers does not
 * hold back a later row's gate (vblpos-covered).
 * The schedule keeps its state in file statics, so each case runs in its
 * own process (argv[1]: past-end, inside, bounds, bounds-ok, sync-sample,
 * sync-sample-boot, vblpos-anchor, sync-spin or vblpos-covered).
 */
#include "openpete_psxtrace.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The trace verifier's anchor counters, which the schedule reads for the
 * current record (record = hits - target + 1), and the anchor address. */
uint32_t openpete_psxtrace_anchor_hits = 0;
uint32_t openpete_psxtrace_anchor_hit_target = 1;
uint32_t openpete_psxtrace_anchor_pc = 0;

/** @brief Accept the root counter 2 reader the schedule installs for an `.rcnt2` sidecar; the cases carry none.
 *
 * @param reader The reader, ignored. */
void openpete_psx_set_root_counter2_reader(int (*reader)(uint16_t*)) { (void)reader; }

static int g_fail = 0;

/** @brief Print a failed check and mark the case failed.
 *
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        g_fail = 1;
    }
}

/** @brief Write text to the file path + ext.
 *
 * @param path Trace path the sidecar sits beside.
 * @param ext Sidecar suffix.
 * @param text File contents.
 * @return 1 when written, else 0. */
static int write_file(const char* path, const char* ext, const char* text) {
    char p[512];
    snprintf(p, sizeof(p), "%s%s", path, ext);
    FILE* fp = fopen(p, "wb");
    if (!fp) return 0;
    fputs(text, fp);
    fclose(fp);
    return 1;
}

/** @brief Remove the sidecars and the captured log of a case. */
static void cleanup(const char* path) {
    const char* exts[] = { ".loads", ".vsync", ".padcmd", ".sio0", ".card", ".vblpos", ".spuq", ".log" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        char p[512];
        snprintf(p, sizeof(p), "%s%s", path, exts[i]);
        remove(p);
    }
}

/** @brief Run one case and return its exit status.
 *
 * Two records stamped at VBLANK 10 and 20; `.loads` holds one read issued
 * in record 1, `.vsync` one waited row of record 1. The first read and wait
 * consume those rows. The second read is made in record 2 (past-end) or
 * again in record 1 (inside).
 * @param past_end 1 for the past-end case, 0 for the inside case.
 * @return 0 when every check passed, else 1. */
static int run_case(int past_end) {
    const char* trace = past_end ? "psxtrace_schedule_test.past-end" : "psxtrace_schedule_test.inside";
    cleanup(trace);
    static const uint32_t stamps[2] = { 10, 20 };
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", "psxtrace-vsync v1\n0 1 0 15 16 1500 1600 0\n"), "write .vsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);

    uint32_t issue = 0, done = 0, done_rec = 0, target = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && issue == 12,
          "the first read takes the sidecar's row");
    check(openpete_sched_next_vsync(0, &target) == 1 && target == 16, "the first wait takes the sidecar's row");

    if (past_end) openpete_psxtrace_anchor_hits = 2;   /* record 2: past the last stamp */
    check(openpete_sched_read(4, 0x80020000u, &issue, &done, &done_rec, &sync) == 0, "the second read finds no row");
    const char* reason = NULL;
    const int failed = openpete_sched_failed(&reason);
    if (past_end) {
        check(!failed, "a read past the trace end is no failure");
        check(openpete_sched_next_vsync(0, &target) == 0, "a wait past the trace end finds no row");
        check(!openpete_sched_failed(NULL), "a wait past the trace end is no failure");
    } else {
        check(failed && reason && strstr(reason, "CdRead 1 beyond the sidecar's 1 reads") != NULL,
              "a read beyond the sidecar inside the records fails the schedule");
    }

    /* The summary line names the counts; capture stderr to read it. */
    char logp[512];
    snprintf(logp, sizeof(logp), "%s.log", trace);
    fflush(stderr);
    check(freopen(logp, "w", stderr) != NULL, "redirect stderr");
    openpete_sched_summary();
    fflush(stderr);
    FILE* fp = fopen(logp, "rb");
    char buf[8192] = { 0 };
    size_t got = 0;
    if (fp) { got = fread(buf, 1, sizeof(buf) - 1, fp); fclose(fp); }
    check(got > 0, "the summary line was written");
    if (past_end) {
        check(strstr(buf, "1 VSync call(s) and 1 read(s) past the trace end") != NULL,
              "the summary counts one wait and one read past the trace end");
        check(strstr(buf, "FAILED") == NULL, "the summary names no failure");
    } else {
        check(strstr(buf, "0 VSync call(s) and 0 read(s) past the trace end") != NULL,
              "the summary counts nothing past the trace end");
        check(strstr(buf, "FAILED: CdRead 1 beyond") != NULL, "the summary names the failure");
    }
    cleanup(trace);
    printf("%s: %s\n", past_end ? "past-end" : "inside", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run a bounds case and return its exit status.
 *
 * `.sio0` holds runs inside the bound in both cases, the engaged control.
 * In the refused case `.padcmd` names VBLANK 2^31, whose bitmap growth
 * overflowed a 32-bit size, and the second `.card` row carries 2^32 - 2
 * steps, which wrapped the step table's size past its first row's two;
 * each load fails and its sidecar reads as not loaded. In the accepted
 * case both carry rows inside the bounds and load.
 * @param refused 1 for the out-of-bound rows, 0 for the in-bound rows.
 * @return 0 when every check passed, else 1. */
static int run_bounds(int refused) {
    const char* trace = refused ? "psxtrace_schedule_test.bounds" : "psxtrace_schedule_test.bounds-ok";
    cleanup(trace);
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", "psxtrace-vsync v1\n0 1 0 15 16 1500 1600 0\n"), "write .vsync");
    check(write_file(trace, ".sio0", "psxtrace-sio0 v1\n0 1 100 3\n1 1 200 2\n"), "write .sio0");
    check(write_file(trace, ".padcmd", refused ? "psxtrace-padcmd v1\n0 1 300 0 42\n1 1 2147483648 0 42\n"
                                               : "psxtrace-padcmd v1\n0 1 300 0 42\n1 1 301 0 42\n"), "write .padcmd");
    check(write_file(trace, ".card", refused ? "psxtrace-card v2\n0 1 400 7 2 10 20\n1 1 500 9 4294967294 30 40 50\n"
                                             : "psxtrace-card v2\n0 1 400 7 2 10 20\n1 1 500 9 3 30 40 50\n"), "write .card");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");

    int known = 0;
    (void)openpete_sched_sio0_served(101, &known);
    check(known == 1, "the in-bound .sio0 loads");
    known = 0;
    (void)openpete_sched_padcmd_at(300, &known);
    check(known == !refused, refused ? "a .padcmd row past the VBLANK bound fails the load"
                                     : "an in-bound .padcmd loads");
    uint32_t off = 0, n = 0;
    const int started = openpete_sched_card_start(400, &off);
    const uint32_t* steps = openpete_sched_card_steps(500, &n);
    if (refused) {
        check(!started && !steps, "a .card step count that wraps the table fails the load");
    } else {
        check(started && off == 7, "the in-bound .card start loads");
        check(steps && n == 3 && steps[0] == 30 && steps[2] == 50, "the in-bound .card steps load");
    }
    cleanup(trace);
    printf("%s: %s\n", refused ? "bounds" : "bounds-ok", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the sync-sample case and return its exit status.
 *
 * One record stamped at VBLANK 20 (record 1). `.loads` holds a read issued
 * at VBLANK 12 that completes at VBLANK 14, clock 1400. `.vsync` holds no
 * waited row in the record, only queries: a library poll at VBLANK 14 whose
 * entry clock 1390 precedes the completion, and the game's first counter
 * sample after the completion at VBLANK 16. The read is synchronous and
 * its charge ends at that sample (16), not at the record's stamp (20); the
 * poll before the completion clock does not end it at 14. The boot variant
 * puts the read and the rows in record 0 (stamps 20 and 30): the first
 * anchor assigns the position without a charge, so the read charges
 * through to the stamp (20).
 * @param boot 1 for the record-0 variant, 0 for record 1.
 * @return 0 when every check passed, else 1. */
static int run_sync_sample(int boot) {
    const char* trace = boot ? "psxtrace_schedule_test.sync-sample-boot" : "psxtrace_schedule_test.sync-sample";
    cleanup(trace);
    static const uint32_t stamps[2] = { 10, 20 };
    static const uint32_t boot_stamps[2] = { 20, 30 };
    const char* loads = boot ? "psxtrace-loads v1\n0 0 12 1200 0 4 80010000 80 0 14 1400\n"
                             : "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n";
    const char* vsync = boot ? "psxtrace-vsync v3\n"
                               "0 0 -1 14 14 1390 1395 4 1 8005D5B0\n"
                               "1 0 -1 16 16 1600 1605 6 1 800755C8\n"
                             : "psxtrace-vsync v3\n"
                               "0 1 -1 14 14 1390 1395 4 1 8005D5B0\n"
                               "1 1 -1 16 16 1600 1605 6 1 8001E89C\n";
    check(write_file(trace, ".loads", loads), "write .loads");
    check(write_file(trace, ".vsync", vsync), "write .vsync");
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(boot ? boot_stamps : stamps, 2);

    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = boot ? 0 : 1;   /* record 0 (before the first anchor) or record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1, "the read takes the sidecar's row");
    check(sync == 1, "a read with no waited row inside it is synchronous");
    const uint32_t want = boot ? 20u : 16u;
    if (done != want) printf("done VBLANK %u, expected %u\n", done, want);
    check(done == want, boot ? "a record-0 read charges through to the first stamp"
                             : "the charge ends at the first query after the completion clock");
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    cleanup(trace);
    printf("%s: %s\n", boot ? "sync-sample-boot" : "sync-sample", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the vblpos-anchor case and return its exit status.
 *
 * The clock replay is on (`.vblpos` and `.spuq`); the read issued at
 * VBLANK 12 in record 1 sets the position. Record 2's `.vblpos` rows: an
 * interrupt at VBLANK 14 whose first game entry is the anchor itself (k 1)
 * and one at VBLANK 15 whose first entry is another function. At the
 * anchor hit that opens record 2 the first is due (it landed before the
 * hash); the second waits for its function's entry gate.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_anchor(void) {
    const char* trace = "psxtrace_schedule_test.vblpos-anchor";
    cleanup(trace);
    static const uint32_t stamps[3] = { 10, 20, 30 };
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 13 1300\n"), "write .loads");
    check(write_file(trace, ".vblpos", "psxtrace-vblpos 2\n"
                                       "0 1 14 irq 0x80000000 0x80000000 1 0x80055400 2 1 1400 - -\n"
                                       "1 2 15 irq 0x80000000 0x80000000 1 0x80001000 2 1 1500 - -\n"), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);   /* putenv: declared by both glibc and the MinGW CRT, unlike setenv */
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 3);
    openpete_psxtrace_anchor_pc = 0x80055400u;

    uint32_t issue = 0, done = 0, done_rec = 0, target = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && openpete_sched_pos() == 12,
          "the read sets the position");
    openpete_psxtrace_anchor_hits = 2;   /* the anchor hit that opens record 2 */
    const uint32_t late = openpete_sched_vblpos_late(0u);
    if (late != 14) printf("late VBLANK %u at the anchor, expected 14\n", late);
    check(late == 14, "the row whose first entry is the anchor is due at the anchor");
    check(openpete_sched_vblpos_gate(0x80055400u, &target) == 0, "the anchor's entry gate finds no row left");
    check(openpete_sched_vblpos_gate(0x80001000u, &target) == 1 && target == 15,
          "the other function's row stays for its entry gate");
    cleanup(trace);
    printf("vblpos-anchor: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Open a clock-replay case: one read issued at VBLANK 12 in record 1 completing at VBLANK 14 (clock 1400), the given `.vblpos` rows and one query row at VBLANK sample_vbl after the completion clock.
 *
 * Records are stamped at VBLANK 10 and 20. The read is synchronous; the
 * position is advanced to its charge, as the CdRead thunk's charge does.
 * @param trace Trace path the sidecars sit beside.
 * @param vblpos The `.vblpos` rows, after the header.
 * @param sample_vbl The query row's VBLANK.
 * @return The VBLANK the read is charged to. */
static uint32_t open_clock_read(const char* trace, const char* vblpos, uint32_t sample_vbl) {
    static const uint32_t stamps[2] = { 10, 20 };
    char vp[1024], vs[256];
    snprintf(vp, sizeof(vp), "psxtrace-vblpos 2\n%s", vblpos);
    snprintf(vs, sizeof(vs), "psxtrace-vsync v3\n0 1 -1 %u %u 1600 1605 6 1 8001E89C\n", sample_vbl, sample_vbl);
    check(write_file(trace, ".loads", "psxtrace-loads v1\n0 1 12 1200 0 4 80010000 80 1 14 1400\n"), "write .loads");
    check(write_file(trace, ".vsync", vs), "write .vsync");
    check(write_file(trace, ".vblpos", vp), "write .vblpos");
    check(write_file(trace, ".spuq", "psxtrace-spuq 1\n0 1 10 allkeys 80000000 80000000 1000 0 0\n"), "write .spuq");
    static char clock_env[] = "OPENPETE_PSXTRACE_CLOCK_REPLAY=1";
    putenv(clock_env);
    check(openpete_sched_open(trace) == 1, "schedule opens the sidecars");
    openpete_sched_set_stamps(stamps, 2);
    uint32_t issue = 0, done = 0, done_rec = 0;
    int sync = 0;
    openpete_psxtrace_anchor_hits = 1;   /* record 1 */
    check(openpete_sched_read(4, 0x80010000u, &issue, &done, &done_rec, &sync) == 1 && sync == 1,
          "the read takes the sidecar's row, synchronously");
    openpete_sched_advance_pos(done - openpete_sched_pos());   /* the CdRead thunk's charge */
    return done;
}

/** @brief Run the sync-spin case and return its exit status.
 *
 * Under the clock replay the read's in-work VBLANKs 13 and 14 have their
 * first game entry at the spin function 0x80001000; VBLANK 15, after the
 * completion, is still the spin's; VBLANK 16 is another function's (k 1);
 * the game's first counter sample after the completion is at VBLANK 17.
 * The charge ends at 15, the last VBLANK the reference took inside the
 * spin, not at the sample: 16 is due at its function's entry gate.
 * @return 0 when every check passed, else 1. */
static int run_sync_spin(void) {
    const char* trace = "psxtrace_schedule_test.sync-spin";
    cleanup(trace);
    const uint32_t done = open_clock_read(trace,
        "0 1 13 irq 0x80000000 0x80000000 1 0x80001000 1 40 1300 - -\n"
        "1 1 14 irq 0x80000000 0x80000000 1 0x80001000 1 80 1390 - -\n"
        "2 1 15 irq 0x80000000 0x80000000 1 0x80001000 1 90 1500 - -\n"
        "3 1 16 irq 0x80000000 0x80000000 1 0x80002000 1 1 1550 - -\n", 17);
    if (done != 15) printf("done VBLANK %u, expected 15\n", done);
    check(done == 15, "the charge ends at the last VBLANK inside the spin");
    uint32_t target = 0;
    check(openpete_sched_vblpos_gate(0x80002000u, &target) == 1 && target == 16,
          "the VBLANK after the spin is due at its function's entry gate");
    check(!openpete_sched_failed(NULL), "the schedule stays live");
    cleanup(trace);
    printf("sync-spin: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the vblpos-covered case and return its exit status.
 *
 * Under the clock replay the read's in-work VBLANK 13 is due at the 40th
 * entry of the spin function, which openpete, whose read completes at
 * once, never reaches; the charge (to the sample at 14) covers it. VBLANK
 * 15 is due at another function's first entry. The covered row does not
 * hold the cursor: the second row is delivered at its gate.
 * @return 0 when every check passed, else 1. */
static int run_vblpos_covered(void) {
    const char* trace = "psxtrace_schedule_test.vblpos-covered";
    cleanup(trace);
    const uint32_t done = open_clock_read(trace,
        "0 1 13 irq 0x80000000 0x80000000 1 0x80001000 1 40 1300 - -\n"
        "1 1 15 irq 0x80000000 0x80000000 1 0x80002000 1 1 1500 - -\n", 14);
    check(done == 14, "the charge ends at the sample");
    uint32_t target = 0;
    check(openpete_sched_vblpos_gate(0x80001000u, &target) == 0, "the spin's first entry finds no row due");
    const int hit = openpete_sched_vblpos_gate(0x80002000u, &target);
    if (!hit || target != 15) printf("gate hit=%d target %u, expected 1 and 15\n", hit, target);
    check(hit == 1 && target == 15, "a row behind a covered row is delivered at its gate");
    cleanup(trace);
    printf("vblpos-covered: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}

/** @brief Run the case argv[1] names (past-end, inside, bounds, bounds-ok, sync-sample, sync-sample-boot, vblpos-anchor, sync-spin or vblpos-covered).
 *
 * @param argc Argument count.
 * @param argv Arguments.
 * @return 0 on PASS, 1 on a failed check, 64 on a usage error. */
int main(int argc, char** argv) {
    if (argc != 2) { fprintf(stderr, "usage: psxtrace_schedule_test past-end|inside|bounds|bounds-ok|sync-sample|sync-sample-boot|vblpos-anchor|sync-spin|vblpos-covered\n"); return 64; }
    if (strcmp(argv[1], "past-end") == 0) return run_case(1);
    if (strcmp(argv[1], "inside") == 0) return run_case(0);
    if (strcmp(argv[1], "bounds") == 0) return run_bounds(1);
    if (strcmp(argv[1], "bounds-ok") == 0) return run_bounds(0);
    if (strcmp(argv[1], "sync-sample") == 0) return run_sync_sample(0);
    if (strcmp(argv[1], "sync-sample-boot") == 0) return run_sync_sample(1);
    if (strcmp(argv[1], "vblpos-anchor") == 0) return run_vblpos_anchor();
    if (strcmp(argv[1], "sync-spin") == 0) return run_sync_spin();
    if (strcmp(argv[1], "vblpos-covered") == 0) return run_vblpos_covered();
    fprintf(stderr, "psxtrace_schedule_test: unknown case %s\n", argv[1]);
    return 64;
}
