// MKW_PASS_HAZARDS (default 1; 0, "ab", "census"): no full barrier before a pass that has nothing to do with what was
// recorded since the last one. The replay puts one before every pass (715 a frame in a four-player race), besides the
// game's own; each empties the GPU and its caches. Without any (MKW_PASS_NOBARRIER, a measurement) the GPU took 2.0 ms a
// frame less there (RX 6700 XT). Left out only when, since the last full barrier, nothing but passes and image clears
// were recorded in this command buffer, none of their draws stored into a buffer or an image, and the pass's targets
// meet neither what they rendered or cleared nor what they sampled. Then every texture its draws sample is checked
// against what was rendered without a barrier: at the first that meets (or that stores anywhere), the pass ends and begins again behind the
// barrier (as a feedback loop does), and the targets are remembered, so the next pass on them gets its barrier at once.
// Four players, in-run A/B (plain and inverted, RX 6700 XT, RADV): GPU -1.6 ms a frame.
// On by default since 05/12/2026: GTX 1050 Ti in-run A/B neutral (w60hz: frame -0.14 ±0.18, GPU -0.34 ±0.9 ms, ~22 of
// ~170 pass barriers a frame left out, no restart) and race4pl replayed with and without identical (70 frames, 0.0000).
// Images over a physical pool may share memory: any two different ones count as meeting. "census" keeps every barrier
// and counts what would have happened.
//
// MKW_BARRIER_STAGES (default 0: with 1 shadow masks came out in blocks and once the whole scene white; "ab"): the barriers before passes and dispatches name who waits. A full
// one also holds back the next pass's vertex work until the fragments before it are done; a tile-based GPU runs the two
// on queues of their own, and with a full barrier a pass they took turns (Mali-G615, a Grand Prix: compute 45 %, fragment
// 40 % and vertex 19 % of the time, nothing at once). So a barrier before a pass reaches the fragment stages only, as
// long as what was drawn since the last one that reached the vertex stages is attachments and none of the pass's draws
// samples one of those in its vertex stage (followed here beside the rest, the v* fields; one that does gets the full
// barrier and is remembered). What compute wrote gets its own barrier to every stage. The game's own barriers
// (OP_BARRIER) wait for what comes next to know it (VkExec.owed).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_exec_internal.h"
#include "vk_passhz.h"
#include "platform/platform.h"

#define PH_W 48
#define PH_R 384
#define PH_LEARN 4096
#define PH_SEEN 1024
#define PH_VW 128

static _Thread_local struct {
    const VkExec *ex;
    VkCommandBuffer cb;
    int at;                          // ex->recorded after the last command followed
    uint8_t dirty;                   // a draw stored somewhere, or a list is full: the next pass gets the barrier
    uint8_t force;                   // the pass beginning was ended for the barrier
    uint8_t elided;                  // the open pass has no barrier before it
    uint8_t drew;                    // a draw of the open pass was checked
    uint8_t bound_w, bound_r;        // some image over a physical pool was written, sampled
    int nw, nr, w0;                  // w0: the first write of the open pass
    uint64_t key;
    PhRange w[PH_W], r[PH_R];
    uint64_t learn[PH_LEARN];
    uint16_t seen[PH_SEEN];          // where in r a sampled range was found last, by its hash; checked before it counts
    // MKW_BARRIER_STAGES: since the last barrier that reached the vertex stages
    const VkExec *vex;
    VkCommandBuffer vcb;
    int vat, nvw, vw0;               // as at, nw, w0
    uint8_t vdirty, vbound;          // a draw stored somewhere, or the list is full; a target over a physical pool
    uint8_t vcs;                     // compute wrote
    uint8_t vforce;                  // the pass beginning was ended for the full barrier
    uint8_t narrow;                  // the barrier of the pass beginning: 0 full, 1 fragment stages, 3 compute's first
    uint8_t partial;                 // what P follows began at such a barrier: transfers (clears) have not waited for it
    PhRange vw[PH_VW];
    uint64_t vlearn[PH_LEARN];
} *P;

_Thread_local uint32_t ph_gen = 1;   // bumped at every command buffer this thread begins (ph_new_cb)

enum { C_FRESH, C_CHAIN, C_DIRTY, C_TARGET_W, C_TARGET_R, C_BOUND, C_LEARNED, C_LEFT_OUT, C_RESTART_FIRST, C_RESTART_LATER,
       C_CLEAR_KEPT, C_CLEAR_OUT, C_FORCED, C_N };
static const char *const c_name[C_N] = {
    "right after a barrier", "after something else", "after a store", "its target was written", "its target was sampled",
    "physical pool memory", "learned", "LEFT OUT", "restarted at the first draw", "restarted later", "clears kept",
    "clears LEFT OUT", "forced"};
static int64_t cnt[C_N];

static void count(int c) { __atomic_add_fetch(&cnt[c], 1, __ATOMIC_RELAXED); }

int ph_mode(void) {   // 0 off, 1 on, 2 in the B blocks, 3 census
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_RELAXED);
    if (m < 0) {
        const char *e = cfg_get("MKW_PASS_HAZARDS");
        m = e && !strcmp(e, "census") ? 3 : rt_knob("PASS_HAZARDS", "1");
        if (m) rt_log("vk: no barrier before passes independent of what came before%s (MKW_PASS_HAZARDS)",
                      m == 2 ? " in the B blocks" : m == 3 ? ": counted only" : "");
        __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
    }
    return m;
}

static int64_t n_held, n_merged;   // MKW_BARRIER_MERGE: ph_held
static int64_t vcnt[4];   // barriers before passes: full, fragment stages, those with compute's; restarts for a vertex stage

static int bs_mode(void) {
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_RELAXED);
    if (m < 0) {
        m = rt_knob("BARRIER_STAGES", "0");
        if (!ph_mode() || ph_mode() == 3) m = 0;
        if (m) rt_log("vk: barriers before passes hold the fragment stages only, where nothing else has to wait%s "
                      "(MKW_BARRIER_STAGES)", m == 2 ? " (in the B blocks)" : "");
        __atomic_store_n(&mode, m, __ATOMIC_RELAXED);
    }
    return m;
}

static int on(void) {
    int m = ph_mode();
    return m == 3 ? 1 : RT_KNOB_ON(m);
}

void ph_log(void) {
    if (!ph_mode()) return;
    char b[512];
    int k = 0;
    for (int i = 0; i < C_N; i++)
        k += snprintf(b + k, sizeof b - (size_t)k, "%s%s %lld", i ? ", " : "", c_name[i],
                      (long long)__atomic_exchange_n(&cnt[i], 0, __ATOMIC_RELAXED));
    rt_log("vk: pass barriers since the last line: %s (MKW_PASS_HAZARDS)", b);
    vk_exec_mesh_ahead_log();
    if (n_held | n_merged)
        rt_log("vk: the game's barriers inside a pass: %lld draws went on in it, %lld behind the barrier (MKW_BARRIER_MERGE)",
               (long long)__atomic_exchange_n(&n_merged, 0, __ATOMIC_RELAXED), (long long)__atomic_exchange_n(&n_held, 0, __ATOMIC_RELAXED));
    if (bs_mode())
        rt_log("vk: of them full %lld, fragment stages only %lld, those behind compute's own %lld; passes begun again for a "
               "vertex stage %lld (MKW_BARRIER_STAGES)", (long long)__atomic_exchange_n(&vcnt[0], 0, __ATOMIC_RELAXED),
               (long long)__atomic_exchange_n(&vcnt[1], 0, __ATOMIC_RELAXED), (long long)__atomic_exchange_n(&vcnt[2], 0, __ATOMIC_RELAXED),
               (long long)__atomic_exchange_n(&vcnt[3], 0, __ATOMIC_RELAXED));
}

static int meets(const PhRange *a, const PhRange *b) {
    return a->image == b->image && a->l0 < b->l1 && b->l0 < a->l1 && a->a0 < b->a1 && b->a0 < a->a1;
}

static PhRange target(const VkExecTarget *t) {
    PhRange r = {t->image, t->level, t->level + 1, t->base_layer, t->base_layer + t->layers, t->img && t->img->bound};
    if (t->is3d) r.a0 = 0, r.a1 = ~0u;   // views of a 3D level have one layer
    return r;
}

int ph_stages_on(void) { return P && RT_KNOB_ON(bs_mode()); }

static void vreset(const VkExec *ex) {
    P->vex = ex, P->vcb = ex->cb, P->vat = ex->recorded;
    P->nvw = P->vw0 = 0, P->vdirty = P->vbound = P->vcs = 0;
}

static int vfollowed(const VkExec *ex) { return P->vex == ex && P->vcb == ex->cb && P->vat == ex->recorded; }

static void vadd(const PhRange *t) {
    P->vbound |= (uint8_t)t->bound;
    for (int i = 0; i < P->nvw; i++) {
        const PhRange *w = &P->vw[i];
        if (w->image == t->image && w->l0 <= t->l0 && w->l1 >= t->l1 && w->a0 <= t->a0 && w->a1 >= t->a1) return;
    }
    if (P->nvw == PH_VW) P->vdirty = 1;
    else P->vw[P->nvw++] = *t;
}

static void reset(const VkExec *ex) {
    P->ex = ex, P->cb = ex->cb, P->at = ex->recorded;
    P->nw = P->nr = P->w0 = 0, P->dirty = 0, P->bound_w = P->bound_r = 0;
}

// A command buffer begins: nothing of it is followed yet. Handles are recycled and recorded starts at 0 again, so the last
// one's state could pass for this one's; a chunk copies the walk's serials, so the draw memo (ph_draw) could as well.
void ph_new_cb(void) {
    ph_gen++;
    if (P) P->ex = P->vex = NULL, P->cb = P->vcb = VK_NULL_HANDLE, P->force = P->elided = P->vforce = P->narrow = 0;
}

void ph_barrier(const VkExec *ex) {   // a full barrier was recorded
    if (!ph_mode()) return;
    if (!P && !(P = calloc(1, sizeof *P))) rt_fatal("vk: out of memory (pass hazards)");
    reset(ex), vreset(ex);
}

// The game's barrier, left for the next pass (1): it gets one, and so does a clear. 0: not followed here, record it now.
int ph_owed(const VkExec *ex) {
    if (!ph_stages_on() || !vfollowed(ex)) return 0;
    P->dirty = 1;
    return 1;
}

// Compute work: ph_compute_begin before it (1: followed), ph_compute_end with that once it is recorded, with its own
// barriers.
int ph_compute_begin(const VkExec *ex) { return P && bs_mode() && vfollowed(ex); }
void ph_compute_end(const VkExec *ex, int was) {
    if (was && P->vex == ex && P->vcb == ex->cb) P->vat = ex->recorded, P->vcs = 1;
}

int ph_narrow(void) { return P ? P->narrow : 0; }

static int followed(const VkExec *ex) { return P && P->ex == ex && P->cb == ex->cb && P->at == ex->recorded; }

// What writing t would meet: 0 nothing, or why (C_*).
static int write_meets(const PhRange *t) {
    for (int i = 0; i < P->nw; i++)
        if (meets(t, &P->w[i])) return C_TARGET_W;
    for (int i = 0; i < P->nr; i++)
        if (meets(t, &P->r[i])) return C_TARGET_R;
    if (t->bound && (P->bound_w || P->bound_r)) return C_BOUND;   // another image over the same memory, perhaps
    return 0;
}

static void add_write(const PhRange *t) {
    if (P->nw == PH_W) P->dirty = 1;
    else P->w[P->nw++] = *t;
    P->bound_w |= t->bound;
}

// The pass about to begin, its targets resolved: 1 when it needs no barrier. fresh: nothing was recorded since one.
int ph_pass_begin(VkExec *ex, int fresh) {
    if (!ph_mode()) return 0;
    if (!P && !(P = calloc(1, sizeof *P))) rt_fatal("vk: out of memory (pass hazards)");
    int why = -1;
    uint64_t key = 0x9E3779B97F4A7C15ull;
    PhRange t[9];
    int n = 0;
    for (uint32_t i = 0; i < 9; i++) {
        const VkExecTarget *v = i < 8 ? &ex->color[i] : &ex->depth;
        if ((i < 8 && i >= ex->pass_ncolor) || !v->image) continue;
        t[n++] = target(v);
        key = (key ^ (uint64_t)(uintptr_t)v->image ^ (uint64_t)v->level << 40 ^ (uint64_t)v->base_layer << 48) * 0x9E3779B97F4A7C15ull;
    }
    P->key = key | 1;
    if (fresh && !P->force) why = C_FRESH;   // the state was reset at that barrier
    else if (P->force) why = C_FORCED;
    else if (!on()) why = C_CHAIN;
    else if (!followed(ex)) why = C_CHAIN;
    else if (P->dirty) why = C_DIRTY;
    for (int i = 0; i < n && why < 0; i++) {
        int w = write_meets(&t[i]);
        if (w) why = w;
    }
    if (why < 0 && P->learn[(key >> 40) % PH_LEARN] == P->key) why = C_LEARNED;
    int out = why < 0;
    count(out ? C_LEFT_OUT : why);
    const int vkey = (int)((key >> 40) % PH_LEARN);
    P->narrow = 0;
    if (!out && !fresh) {
        if (ph_stages_on() && vfollowed(ex) && !P->vdirty && !P->vforce && P->vlearn[vkey] != P->key)
            P->narrow = P->vcs ? 3 : 1, P->vcs = 0;
        else vreset(ex);
        if (bs_mode()) __atomic_add_fetch(&vcnt[P->narrow == 3 ? 2 : P->narrow], 1, __ATOMIC_RELAXED);
    }
    P->vforce = 0;
    if (!out) reset(ex), P->partial = P->narrow != 0;
    P->force = 0, P->elided = (uint8_t)out, P->drew = 0;
    P->w0 = P->nw;
    for (int i = 0; i < n; i++) add_write(&t[i]);
    P->vw0 = P->nvw;
    if (bs_mode())
        for (int i = 0; i < n; i++) vadd(&t[i]);
    P->ex = P->vex = ex, P->cb = P->vcb = ex->cb;
    return out && ph_mode() != 3;
}

void ph_pass_end(VkExec *ex) {   // right after vkCmdEndRendering was counted
    if (P && P->ex == ex && P->cb == ex->cb) P->at = ex->recorded;
    if (P && P->vex == ex && P->vcb == ex->cb) P->vat = ex->recorded;
}

int ph_following(void) { return P && ph_mode(); }

// MKW_BARRIER_MERGE: the open pass may go on over a barrier of the game's: what it writes and samples is followed here,
// and nothing in it stored anywhere else.
int ph_can_hold(const VkExec *ex) {
    return P && (ph_mode() == 1 || ph_mode() == 2) && P->ex == ex && P->cb == ex->cb && !P->dirty;
}
void ph_held(int merged) {   // a draw came after such a barrier: 1 in the same pass, 0 behind the barrier after all
    __atomic_add_fetch(merged ? &n_merged : &n_held, 1, __ATOMIC_RELAXED);
}
void ph_owe(void) { if (P) P->dirty = 1; }   // the pass ended with its barrier still owed: before whatever comes next

static int covers(const PhRange *r, const PhRange *s) {
    return r->image == s->image && r->l0 <= s->l0 && r->l1 >= s->l1 && r->a0 <= s->a0 && r->a1 >= s->a1;
}

// A draw of the open pass samples s: 1 when it was rendered or cleared since the last barrier, outside this pass.
static int sample(const PhRange *s) {
    for (int i = 0; i < P->w0; i++)
        if (meets(s, &P->w[i])) return 1;
    if (s->bound && P->bound_w) {
        for (int i = 0; i < P->w0; i++)
            if (P->w[i].bound && P->w[i].image != s->image) return 1;
    }
    // The same texture again, nearly always: where it was found last, and the list only when that is something else now
    // (the list is emptied at a barrier and only grows between two, so an entry that covers s is as good as the scan's).
    // The scan alone was 18 % of the chunk threads' instructions in a 4-player race (pf-b1, 22/12/2026).
    uint16_t *at = &P->seen[((uint64_t)(uintptr_t)s->image ^ (uint64_t)s->l0 << 44 ^ (uint64_t)s->a0 << 52) * 0x9E3779B97F4A7C15ull >> 54];
    if (*at < P->nr && covers(&P->r[*at], s)) return 0;
    for (int i = P->nr; i--;)
        if (covers(&P->r[i], s)) return *at = (uint16_t)i, 0;
    if (P->nr == PH_R) P->dirty = 1;
    else *at = (uint16_t)P->nr, P->r[P->nr++] = *s;
    P->bound_r |= s->bound;
    return 0;
}

// vertex: in its vertex stage. 2 when no barrier since s was rendered has reached that.
int ph_sample(const PhRange *s, int vertex) {
    if (!s->image) return 0;
    int v = 0;
    for (int i = 0; vertex && !v && i < P->vw0; i++)
        if (meets(s, &P->vw[i]) || (s->bound && P->vw[i].bound && P->vw[i].image != s->image)) v = 2;
    return v | sample(s);
}

// Its vertex stage stores: 2 when the pass's vertex work did not wait for the fragments before it.
int ph_vertex_stores(void) {
    P->vdirty = 1;
    return P->vw0 || P->narrow ? 2 : 0;
}

// A draw of the open pass stores into a buffer or an image, or touches what is not followed (mesh stages, storage
// images): the next pass gets its barrier, and 1 when this one had none, as what it stores into may be in use by a pass
// before it.
int ph_stores(void) {
    P->dirty = P->vdirty = 1;
    return P->elided;
}

// The draw samples what was rendered without a barrier: the pass's targets are remembered. 1: end the pass and begin it
// again (ph_pass_begin then asks for the barrier).
int ph_conflict(int hit) {
    if (hit & 2) {   // its vertex stage: a full barrier, now and before this pass from now on
        P->vlearn[((P->key & ~1ull) >> 40) % PH_LEARN] = P->key;
        P->vforce = 1;
        __atomic_add_fetch(&vcnt[3], 1, __ATOMIC_RELAXED);
        if (!(hit & 1)) return P->force = 1;
    }
    count(P->drew ? C_RESTART_LATER : C_RESTART_FIRST);
    P->learn[((P->key & ~1ull) >> 40) % PH_LEARN] = P->key;
    if (ph_mode() == 3) {   // counted only: as if the barrier had come
        P->elided = 0;
        memmove(P->w, P->w + P->w0, (size_t)(P->nw - P->w0) * sizeof *P->w);   // the open pass's own targets stay
        P->nw -= P->w0, P->w0 = P->nr = 0, P->bound_w = P->bound_r = 0;
        for (int i = 0; i < P->nw; i++) P->bound_w |= (uint8_t)P->w[i].bound;
        return 0;
    }
    P->force = 1;
    return 1;
}

void ph_drew(void) { P->drew = 1; }

// An image clear of [level, layers): 1 when it needs no barrier before it, 0 when it does, -1 when that is not known here
// (not followed, or off).
int ph_clear(VkExec *ex, VkImage img, uint32_t level, uint32_t layer0, uint32_t layers, int bound) {
    if (!P || !ph_mode()) return -1;
    if (!on() || !followed(ex) || ex->in_pass) return count(C_CLEAR_KEPT), -1;
    if (P->partial) return count(C_CLEAR_KEPT), 0;   // a clear after a barrier for the fragment stages: a full one first
    PhRange t = {img, level, level + 1, layer0, layer0 + layers, (uint32_t)bound};
    int out = !P->dirty && !write_meets(&t);
    count(out ? C_CLEAR_OUT : C_CLEAR_KEPT);
    return ph_mode() == 3 ? -1 : out;
}

void ph_cleared(VkExec *ex, VkImage img, uint32_t level, uint32_t layer0, uint32_t layers, int bound) {   // it is recorded
    if (!P || !ph_mode()) return;
    PhRange t = {img, level, level + 1, layer0, layer0 + layers, (uint32_t)bound};
    if (P->vex == ex && P->vcb == ex->cb && P->vat == ex->recorded - 1) vadd(&t), P->vat = ex->recorded;
    if (P->ex != ex || P->cb != ex->cb || P->at != ex->recorded - 1) return;   // not followed: a barrier comes next
    add_write(&t);
    P->at = ex->recorded;
}
