// Scene evaluation graph, object level (scene_eval.h): statistics, the per-node profiler and the islands.
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "modifier.h"
#include "rig.h"
#include "scene.h"
#include "scene_eval.h"

typedef struct NodeProf {
    float ms[SCENE_NODE_KINDS];
    float last_ms[SCENE_NODE_KINDS];
    uint32_t runs[SCENE_NODE_KINDS];
    uint32_t name_hash; // the object the numbers are of (objects are removed and reordered)
} NodeProf;

typedef struct SceneEvalRt {
    int parallel_mode;
    SceneEvalStats st;
    float stage_ms[SCENE_STAGE_COUNT];
    uint32_t stage_runs[SCENE_STAGE_COUNT];
    NodeProf* node;
    int node_cap;
    // scene_eval_mods_index: CSR of the stack's item indices per object, and what it was built for
    int* mi_start;
    int* mi_list;
    int mi_scap, mi_lcap;
    const void* mi_items;
    int mi_count, mi_objects;
    uint32_t mi_rev;
    bool mi_ok;
} SceneEvalRt;

static SceneEvalRt* rt_get(Scene* s) {
    if (!s->eval_rt) s->eval_rt = calloc(1, sizeof *s->eval_rt);
    return s->eval_rt;
}

void scene_eval_free(Scene* s) {
    if (!s->eval_rt) return;
    free(s->eval_rt->node);
    free(s->eval_rt->mi_start);
    free(s->eval_rt->mi_list);
    free(s->eval_rt);
    s->eval_rt = NULL;
}

const char* scene_stage_name(int stage) {
    static const char* names[SCENE_STAGE_COUNT] = {
        N_("Transformações e rig"), N_("Curvas"), N_("Corpos rígidos"), N_("Deformações"), N_("Modificadores"),
        N_("Tecidos e corpos moles"), N_("Cabelo"), N_("Partículas"), N_("Fumaça e líquidos"),
    };
    return stage >= 0 && stage < SCENE_STAGE_COUNT ? names[stage] : "";
}

void scene_eval_set_parallel(Scene* s, int mode) {
    SceneEvalRt* rt = rt_get(s);
    if (rt) rt->parallel_mode = mode < SCENE_PARALLEL_AUTO || mode > SCENE_PARALLEL_ON ? SCENE_PARALLEL_AUTO : mode;
}

int scene_eval_parallel_mode(const Scene* s) { return s->eval_rt ? s->eval_rt->parallel_mode : SCENE_PARALLEL_AUTO; }

SceneEvalStats scene_eval_stats(const Scene* s) {
    if (s->eval_rt) return s->eval_rt->st;
    SceneEvalStats z;
    memset(&z, 0, sizeof z);
    return z;
}

static void smooth(float* p, uint32_t* runs, double seconds) {
    float ms = (float)(seconds * 1000.0);
    *p = *runs ? *p + 0.1f * (ms - *p) : ms;
    (*runs)++;
}

void scene_eval_begin(Scene* s) {
    SceneEvalRt* rt = rt_get(s);
    if (!rt) return;
    rt->st.deform_nodes = rt->st.deformed = rt->st.deferred = 0;
    rt->st.parallel = false;
    memset(rt->st.stage_ms, 0, sizeof rt->st.stage_ms);
}

void scene_eval_stage(Scene* s, int stage, double seconds) {
    SceneEvalRt* rt = s->eval_rt;
    if (!rt || stage < 0 || stage >= SCENE_STAGE_COUNT) return;
    rt->st.stage_ms[stage] = seconds * 1000.0;
    if (seconds > 2e-6) smooth(&rt->stage_ms[stage], &rt->stage_runs[stage], seconds); // an idle stage is not a sample
}

static uint32_t name_hash(const char* p) {
    uint32_t h = 2166136261u;
    for (; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    return h ? h : 1;
}

void scene_eval_node(Scene* s, int object, int kind, double seconds) {
    SceneEvalRt* rt = s->eval_rt;
    if (!rt || object < 0 || object >= s->object_count || kind < 0 || kind >= SCENE_NODE_KINDS) return;
    if (object >= rt->node_cap) {
        int cap = s->object_count + 16;
        NodeProf* n = realloc(rt->node, sizeof *n * (size_t)cap);
        if (!n) return;
        memset(n + rt->node_cap, 0, sizeof *n * (size_t)(cap - rt->node_cap));
        rt->node = n;
        rt->node_cap = cap;
    }
    NodeProf* n = &rt->node[object];
    uint32_t h = name_hash(s->objects[object].name);
    if (n->name_hash != h) { // another object took the place
        memset(n, 0, sizeof *n);
        n->name_hash = h;
    }
    n->last_ms[kind] = (float)(seconds * 1000.0);
    smooth(&n->ms[kind], &n->runs[kind], seconds);
}

void scene_eval_deform_done(Scene* s, int nodes, int deformed, int deferred, bool parallel) {
    SceneEvalRt* rt = s->eval_rt;
    if (!rt) return;
    rt->st.deform_nodes = nodes;
    rt->st.deformed = deformed;
    rt->st.deferred = deferred;
    rt->st.parallel = parallel;
}

void scene_eval_end(Scene* s, double seconds) {
    SceneEvalRt* rt = s->eval_rt;
    if (!rt) return;
    rt->st.ms = seconds * 1000.0;
    rt->st.evaluations++;
    if (rt->st.deformed > rt->st.deferred) {
        rt->st.busy_deformed = rt->st.deformed - rt->st.deferred;
        rt->st.busy_parallel = rt->st.parallel;
        rt->st.busy_deform_ms = rt->st.stage_ms[SCENE_STAGE_DEFORM];
    }
}

void scene_eval_profile_reset(Scene* s) {
    SceneEvalRt* rt = s->eval_rt;
    if (!rt) return;
    if (rt->node) memset(rt->node, 0, sizeof *rt->node * (size_t)rt->node_cap);
    memset(rt->stage_ms, 0, sizeof rt->stage_ms);
    memset(rt->stage_runs, 0, sizeof rt->stage_runs);
}

float scene_eval_stage_ms(const Scene* s, int stage) {
    const SceneEvalRt* rt = s->eval_rt;
    return rt && stage >= 0 && stage < SCENE_STAGE_COUNT && rt->stage_runs[stage] ? rt->stage_ms[stage] : 0.0f;
}

static int prof_cmp(const void* a, const void* b) {
    const SceneProfItem* x = a;
    const SceneProfItem* y = b;
    if (x->ms != y->ms) return x->ms < y->ms ? 1 : -1;
    if (x->object != y->object) return x->object - y->object;
    return x->kind - y->kind;
}

int scene_eval_profile_items(const Scene* s, SceneProfItem* out, int cap) {
    const SceneEvalRt* rt = s->eval_rt;
    if (!rt || !rt->node || cap <= 0) return 0;
    int total = 0;
    int lim = rt->node_cap < s->object_count ? rt->node_cap : s->object_count;
    for (int i = 0; i < lim; i++)
        for (int k = 0; k < SCENE_NODE_KINDS; k++)
            if (rt->node[i].runs[k] && rt->node[i].name_hash == name_hash(s->objects[i].name)) total++;
    if (!total) return 0;
    SceneProfItem* all = malloc(sizeof *all * (size_t)total);
    if (!all) return 0;
    int n = 0;
    for (int i = 0; i < lim; i++) {
        const NodeProf* p = &rt->node[i];
        if (p->name_hash != name_hash(s->objects[i].name)) continue;
        for (int k = 0; k < SCENE_NODE_KINDS; k++)
            if (p->runs[k]) all[n++] = (SceneProfItem){ i, k, p->ms[k], p->last_ms[k], p->runs[k] };
    }
    qsort(all, (size_t)n, sizeof *all, prof_cmp);
    if (n > cap) n = cap;
    memcpy(out, all, sizeof *out * (size_t)n);
    free(all);
    return n;
}

// ---------------------------------------------------------------------------
// Dependencies between objects
// ---------------------------------------------------------------------------

typedef void (*EdgeFn)(void* arg, int from, int to); // `to` reads `from`

static int object_by_name(const Scene* s, const char* name) {
    if (!name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static void each_edge(const Scene* s, EdgeFn fn, void* arg) {
    int n = s->object_count;
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        if (o->parent >= 0 && o->parent < n && o->parent != i) fn(arg, o->parent, i);
        int ai = object_deform_armature(s, o);
        if (ai >= 0 && ai != i) fn(arg, ai, i);
        const Armature* a = o->type == OBJ_ARMATURE ? object_armature_c(s, o) : NULL;
        for (int b = 0; a && b < a->bone_count; b++)
            for (int c = 0; c < a->bones[b].con_count; c++) {
                int t = object_by_name(s, a->bones[b].cons[c].target_obj);
                if (t >= 0 && t != i) fn(arg, t, i);
            }
    }
    for (int k = 0; k < s->rig.ocon_count; k++) {
        const ObjConstraint* oc = &s->rig.ocons[k];
        int t = object_by_name(s, oc->c.target_obj);
        if (t >= 0 && oc->object >= 0 && oc->object < n && t != oc->object) fn(arg, t, oc->object);
    }
    for (int k = 0; k < s->mods.count; k++) {
        const Modifier* md = &s->mods.items[k];
        if (md->object < 0 || md->object >= n) continue;
        int refs[4];
        int nr = modifier_refs(md, refs);
        for (int r = 0; r < nr; r++)
            if (refs[r] >= 0 && refs[r] < n && refs[r] != md->object) fn(arg, refs[r], md->object);
    }
}

static int uf_root(int* uf, int x) {
    while (uf[x] != x) {
        uf[x] = uf[uf[x]];
        x = uf[x];
    }
    return x;
}

static void edge_union(void* arg, int from, int to) {
    int* uf = arg;
    int a = uf_root(uf, from), b = uf_root(uf, to);
    if (a != b) uf[a > b ? a : b] = a > b ? b : a; // the lowest index is the root
}

int scene_eval_islands(const Scene* s, int* island_of) {
    int n = s->object_count;
    if (n <= 0) return 0;
    int* uf = malloc(sizeof *uf * (size_t)n);
    if (!uf) return 0;
    for (int i = 0; i < n; i++) uf[i] = i;
    each_edge(s, edge_union, uf);
    int count = 0;
    for (int i = 0; i < n; i++) { // roots come first (lowest index of the island)
        int r = uf_root(uf, i);
        island_of[i] = r == i ? count++ : island_of[r];
    }
    free(uf);
    return count;
}

typedef struct EdgeList {
    int (*e)[2];
    int count, cap;
    bool failed;
} EdgeList;

static void edge_collect(void* arg, int from, int to) {
    EdgeList* l = arg;
    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        int (*e)[2] = realloc(l->e, sizeof *e * (size_t)cap);
        if (!e) {
            l->failed = true;
            return;
        }
        l->e = e;
        l->cap = cap;
    }
    l->e[l->count][0] = from;
    l->e[l->count][1] = to;
    l->count++;
}

int scene_eval_dependents(const Scene* s, int object, int* out, int cap) {
    int n = s->object_count;
    if (object < 0 || object >= n) return 0;
    EdgeList l = { 0 };
    each_edge(s, edge_collect, &l);
    uint8_t* seen = calloc((size_t)n, 1);
    int* queue = malloc(sizeof *queue * (size_t)n);
    int found = 0;
    if (seen && queue && !l.failed) {
        int head = 0, tail = 0;
        queue[tail++] = object;
        seen[object] = 1;
        while (head < tail) {
            int x = queue[head++];
            for (int k = 0; k < l.count; k++) {
                int to = l.e[k][1];
                if (l.e[k][0] != x || seen[to]) continue;
                seen[to] = 1;
                queue[tail++] = to;
                if (out && found < cap) out[found] = to;
                found++;
            }
        }
    }
    free(seen);
    free(queue);
    free(l.e);
    return out && found > cap ? cap : found;
}

// --- The modifier stack by object ---

void scene_eval_mods_index(Scene* s) {
    SceneEvalRt* rt = rt_get(s);
    if (!rt) return;
    int no = s->object_count, nm = s->mods.count; // built again every time: a pass over the stack and the objects
    rt->mi_ok = false;
    if (rt->mi_scap < no + 1) {
        int* p = realloc(rt->mi_start, sizeof *p * (size_t)(no + 1));
        if (!p) return;
        rt->mi_start = p;
        rt->mi_scap = no + 1;
    }
    if (rt->mi_lcap < nm || !rt->mi_list) {
        int* p = realloc(rt->mi_list, sizeof *p * (size_t)(nm ? nm : 1));
        if (!p) return;
        rt->mi_list = p;
        rt->mi_lcap = nm ? nm : 1;
    }
    memset(rt->mi_start, 0, sizeof *rt->mi_start * (size_t)(no + 1));
    for (int i = 0; i < nm; i++) {
        int o = s->mods.items[i].object;
        if (o >= 0 && o < no) rt->mi_start[o + 1]++;
    }
    for (int o = 0; o < no; o++) rt->mi_start[o + 1] += rt->mi_start[o];
    // filled in stack order: each object's list is its items as a scan of the stack finds them
    int* fill = malloc(sizeof *fill * (size_t)(no ? no : 1));
    if (!fill) return;
    memcpy(fill, rt->mi_start, sizeof *fill * (size_t)no);
    for (int i = 0; i < nm; i++) {
        int o = s->mods.items[i].object;
        if (o >= 0 && o < no) rt->mi_list[fill[o]++] = i;
    }
    free(fill);
    rt->mi_items = s->mods.items;
    rt->mi_count = nm;
    rt->mi_rev = s->mods.revision;
    rt->mi_objects = no;
    rt->mi_ok = true;
}

const int* scene_eval_mods_of(const Scene* s, int object, int* n) {
    const SceneEvalRt* rt = s->eval_rt;
    if (!rt || !rt->mi_ok || rt->mi_items != (const void*)s->mods.items || rt->mi_count != s->mods.count ||
        rt->mi_rev != s->mods.revision || rt->mi_objects != s->object_count || object < 0 || object >= s->object_count)
        return NULL;
    *n = rt->mi_start[object + 1] - rt->mi_start[object];
    return rt->mi_list + rt->mi_start[object];
}
