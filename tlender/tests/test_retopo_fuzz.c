// The Retopology tools driven the way the app drives them (included by test_retopo.c): a scene with a target and a
// retopo mesh, a View3D, and synthetic mouse frames into retopo_tool_input (retopo_tools.h, the same code the app's
// input calls): every tool pressed, dragged and released, short, still, long, outside the view, double clicks, with
// Shift and Ctrl, the mesh undone or swapped in the middle of a press, the tool changed in the middle, without a
// target, with the mirror and the Mirror modifier, a target with modifiers and a large target. After each step the
// mesh must be valid (indices, counts, finite positions), the modifier stack must evaluate, and undo (mesh snapshots,
// as the app's undo) must bring each earlier state back exactly. Modes: retopo-fuzz [seed] [steps] [large].
#include "mesh_undo.h"
#include "modifier.h"
#include "modifier_types.h"
#include "retopo_tools.h"

typedef struct FuzzRng {
    uint64_t s;
} FuzzRng;

static uint32_t fz_u32(FuzzRng* r) { // splitmix64
    uint64_t z = (r->s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return (uint32_t)((z ^ (z >> 31)) >> 32);
}
static float fz_f(FuzzRng* r) { return (float)(fz_u32(r) >> 8) / 16777216.0f; }
static int fz_i(FuzzRng* r, int n) { return n > 0 ? (int)(fz_u32(r) % (uint32_t)n) : 0; }

// A mesh as the rest of the program expects it; the first problem in *why.
static bool fz_mesh_valid(const Mesh* m, const char** why) {
    *why = "";
    uint32_t loops = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        if (n < 3) return (*why = "face com menos de 3 cantos"), false;
        if (s != loops) return (*why = "face_start fora de ordem"), false;
        loops += n;
        if (loops > m->loop_count) return (*why = "faces além dos loops"), false;
        for (uint32_t i = 0; i < n; i++) {
            if (m->loops[s + i] >= m->vert_count) return (*why = "loop com vértice inexistente"), false;
            for (uint32_t k = i + 1; k < n; k++)
                if (m->loops[s + i] == m->loops[s + k]) return (*why = "vértice repetido numa face"), false;
        }
    }
    if (loops != m->loop_count) return (*why = "loop_count diferente da soma das faces"), false;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (m->edges[e][0] >= m->vert_count || m->edges[e][1] >= m->vert_count || m->edges[e][0] == m->edges[e][1])
            return (*why = "aresta inválida"), false;
    for (uint32_t e = 0; e < m->loose_count; e++)
        if (m->loose[e][0] >= m->vert_count || m->loose[e][1] >= m->vert_count || m->loose[e][0] == m->loose[e][1])
            return (*why = "aresta solta inválida"), false;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (!isfinite(m->co[v].x) || !isfinite(m->co[v].y) || !isfinite(m->co[v].z))
            return (*why = "posição não finita"), false;
    if (m->vert_count > m->vert_cap) return (*why = "vert_count > vert_cap"), false;
    return true;
}

static bool fz_mesh_equal(const Mesh* a, const Mesh* b) {
    if (a->vert_count != b->vert_count || a->face_count != b->face_count || a->loop_count != b->loop_count ||
        a->loose_count != b->loose_count)
        return false;
    if (a->vert_count && memcmp(a->co, b->co, sizeof *a->co * a->vert_count)) return false;
    if (a->loop_count && memcmp(a->loops, b->loops, sizeof *a->loops * a->loop_count)) return false;
    if (a->face_count && memcmp(a->face_size, b->face_size, sizeof *a->face_size * a->face_count)) return false;
    for (uint32_t e = 0; e < a->loose_count; e++)
        if (a->loose[e][0] != b->loose[e][0] || a->loose[e][1] != b->loose[e][1]) return false;
    return true;
}

typedef struct FuzzWorld {
    Scene s;
    View3D v;
    RetopoSurface surf;
    RetopoState r;
    int target, retopo;
    bool have_target;
    MeshSnap* snaps[64]; // the undo stack of the retopo mesh (mesh_snap_capture, as the app's undo_push)
    Mesh copies[64];     // what each snapshot must restore
    int nsnap;
    int presses, undos, cancels, pushes, invalid, eval_bad, undo_bad, stale_hover;
    const char* last_why;
    char last_case[96];
} FuzzWorld;

static Mesh* fz_mesh(FuzzWorld* w) { return &w->s.meshes[w->s.objects[w->retopo].mesh]; }

static void fz_env(FuzzWorld* w, RetopoEnv* e, bool with_mesh) {
    memset(e, 0, sizeof *e);
    e->view = &w->v;
    e->ui_scale = 1.0f;
    e->m = with_mesh ? fz_mesh(w) : NULL;
    e->obj = object_matrix(&w->s.objects[w->retopo]);
    e->surf = w->have_target ? &w->surf : NULL;
    e->project = w->s.retopo.project;
    e->mirror_x = w->s.retopo.mirror_x;
}

static void fz_push(FuzzWorld* w) {
    Mesh* m = fz_mesh(w);
    if (w->nsnap == 64) { // the oldest goes, as the app's limited undo
        mesh_snap_free(w->snaps[0]);
        mesh_free(&w->copies[0]);
        memmove(w->snaps, w->snaps + 1, sizeof *w->snaps * 63);
        memmove(w->copies, w->copies + 1, sizeof *w->copies * 63);
        w->nsnap--;
    }
    w->snaps[w->nsnap] = mesh_snap_capture(m, w->nsnap ? w->snaps[w->nsnap - 1] : NULL);
    memset(&w->copies[w->nsnap], 0, sizeof w->copies[w->nsnap]);
    mesh_copy(&w->copies[w->nsnap], m);
    w->nsnap++;
    w->pushes++;
}

static void fz_undo(FuzzWorld* w) {
    if (w->nsnap < 2) return;
    mesh_snap_free(w->snaps[w->nsnap - 1]);
    mesh_free(&w->copies[w->nsnap - 1]);
    w->nsnap--;
    Mesh* m = fz_mesh(w);
    if (mesh_snap_restore(m, w->snaps[w->nsnap - 1]) < 0) return;
    w->undos++;
    if (!fz_mesh_equal(m, &w->copies[w->nsnap - 1])) w->undo_bad++;
}

// After a step: the mesh valid, the hover's indices only when they are of this mesh, the stack evaluates.
static void fz_check(FuzzWorld* w) {
    Mesh* m = fz_mesh(w);
    const char* why;
    if (!fz_mesh_valid(m, &why)) {
        if (!w->invalid) printf("  malha inválida depois de %s: %s\n", w->last_case, why);
        w->invalid++;
        w->last_why = why;
    }
    RetopoState* r = &w->r;
    if (retopo_hover_valid(r, m)) {
        if ((r->hover_vert != UINT32_MAX && r->hover_vert >= m->vert_count) ||
            (r->hover_edge != UINT32_MAX && r->hover_edge >= m->edge_count))
            w->stale_hover++;
        for (int i = 0; i < r->fill_n; i++)
            if (r->fill[i] >= m->vert_count) w->stale_hover++;
    }
    scene_evaluate(&w->s, 0);
    const Mesh* ev = object_eval_mesh(&w->s, &w->s.objects[w->retopo]);
    if (ev && ev != m && !fz_mesh_valid(ev, &why)) {
        if (!w->eval_bad) printf("  malha avaliada (modificadores) inválida depois de %s: %s\n", w->last_case, why);
        w->eval_bad++;
    }
}

// One press of the tool: frames from (x0, y0) along a random path, released at the end.
static void fz_press(FuzzWorld* w, FuzzRng* g, int tool, bool shift, bool ctrl, int frames, float x0, float y0, float len,
                     int disturb) {
    RetopoState* r = &w->r;
    r->tool = tool;
    RetopoEnv e;
    fz_env(w, &e, true);
    RetopoInput in = { 0 };
    in.hover = true;
    in.keys_ok = true;
    in.shift = shift;
    in.ctrl = ctrl;
    float ang = fz_f(g) * 6.2831853f, x = x0, y = y0;
    float step = frames > 1 ? len / (float)(frames - 1) : 0.0f;
    // the hover before the press (as the frames before the click)
    in.mx = x;
    in.my = y;
    RetopoEvent ev;
    retopo_tool_input(r, &e, &in, &ev);
    for (int f = 0; f < frames; f++) {
        if (f) {
            ang += (fz_f(g) - 0.5f) * 1.2f;
            float s = fz_i(g, 6) == 0 ? 0.0f : step; // sometimes the mouse stays still
            x += cosf(ang) * s;
            y += sinf(ang) * s;
        }
        in.mx = x;
        in.my = y;
        in.clicked = f == 0;
        in.down = f + 1 < frames;
        in.hover = view3d_contains(&w->v, x, y) && !(fz_i(g, 9) == 0 && f + 1 == frames); // released over a panel
        if (f == frames / 2 && disturb == 1) { // undo in the middle of the press
            fz_undo(w);
            snprintf(w->last_case, sizeof w->last_case, "ferramenta %d, desfazer no meio do traço", tool);
        } else if (f == frames / 2 && disturb == 2) { // another tool picked in the middle
            r->tool = 1 + fz_i(g, RT_TOOL_COUNT - 1);
            retopo_state_reset_press(r);
        } else if (f == frames / 2 && disturb == 3) { // left Edit Mode in the middle
            fz_env(w, &e, false);
        } else if (f == frames / 2 && disturb == 4) { // the target gone in the middle (deleted, renamed)
            e.surf = NULL;
        }
        bool took = retopo_tool_input(r, &e, &in, &ev);
        (void)took;
        if (ev.msg == RT_MSG_PRESS_CANCELLED) w->cancels++;
        if (ev.undo) fz_push(w);
        if (ev.guide && r->stroke_n >= 2) scene_retopo_add_guide(&w->s.retopo, r->stroke, (uint32_t)r->stroke_n);
        if (disturb == 3 && f == frames / 2) fz_env(w, &e, true);
    }
    w->presses++;
}

static void fz_op(FuzzWorld* w, FuzzRng* g) {
    RetopoEnv e;
    fz_env(w, &e, true);
    RetopoCtx c;
    if (!retopo_env_ctx(&e, &c)) return;
    Mesh* m = c.m;
    switch (fz_i(g, 6)) {
    case 0: // Patch (whatever is selected)
        snprintf(w->last_case, sizeof w->last_case, "Remendo");
        if (retopo_patch(&c)) fz_push(w);
        break;
    case 1: {
        snprintf(w->last_case, sizeof w->last_case, "Projetar");
        if (!c.surf) c.surf = e.surf;
        retopo_project_verts(&c, NULL, 0);
        fz_push(w);
        break;
    }
    case 2: {
        snprintf(w->last_case, sizeof w->last_case, "Relaxar a seleção");
        float* wt = calloc(m->vert_count + 1, sizeof *wt);
        if (!wt) break;
        for (uint32_t v = 0; v < m->vert_count; v++) wt[v] = 1.0f;
        if (!c.surf) c.surf = e.surf;
        retopo_relax(&c, wt, 6, 0.6f, true);
        free(wt);
        fz_push(w);
        break;
    }
    case 3: // a random selection (a boundary loop, a chain or anything)
        snprintf(w->last_case, sizeof w->last_case, "seleção aleatória");
        for (uint32_t v = 0; v < m->vert_count; v++) m->vsel[v] = fz_i(g, 3) == 0;
        break;
    case 4: // select a boundary loop: the vertices of the boundary edges
    {
        snprintf(w->last_case, sizeof w->last_case, "seleção da borda");
        uint8_t* eb = retopo_boundary_edges(m);
        mesh_select_all(m, false);
        if (eb)
            for (uint32_t k = 0; k < m->edge_count; k++)
                if (eb[k]) m->vsel[m->edges[k][0]] = m->vsel[m->edges[k][1]] = true;
        free(eb);
        break;
    }
    default:
        snprintf(w->last_case, sizeof w->last_case, "desfazer");
        fz_undo(w);
        break;
    }
}

static void fz_world_init(FuzzWorld* w, int level, bool mirror, bool target_mods, bool have_target) {
    memset(w, 0, sizeof *w);
    scene_init_empty(&w->s);
    Mesh m;
    rt_blob(&m, level, 1.0f, 0.12f);
    w->target = rt_add_object(&w->s, &m, "Alvo", v3(0, 0, 0));
    if (target_mods) mods_add(&w->s, w->target, MOD_SUBSURF);
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    mesh_rebuild(&m);
    w->retopo = rt_add_object(&w->s, &m, "Alvo_retopo", v3(0, 0, 0));
    if (mirror) {
        int md = mods_add(&w->s, w->retopo, MOD_MIRROR);
        if (md >= 0) modifier_set_param(&w->s.mods.items[md], "use_clip", "1");
    }
    w->s.retopo.mirror_x = mirror;
    snprintf(w->s.retopo.target, sizeof w->s.retopo.target, "Alvo");
    w->have_target = have_target;
    scene_evaluate(&w->s, 0);
    if (have_target) {
        const Mesh* tm = object_eval_mesh(&w->s, &w->s.objects[w->target]);
        retopo_surface_build(&w->surf, tm, object_matrix(&w->s.objects[w->target]));
    }
    view3d_init(&w->v);
    view3d_set_rect(&w->v, 0, 0, 1000, 700, 1, 1);
    w->v.target = v3(0, 0, 0);
    w->v.dist = 4.0f;
    w->v.yaw = 0.6f;
    w->v.pitch = 0.3f;
    view3d_update(&w->v);
    retopo_state_init(&w->r);
    fz_push(w); // the state before anything
}

static void fz_world_free(FuzzWorld* w) {
    for (int i = 0; i < w->nsnap; i++) {
        mesh_snap_free(w->snaps[i]);
        mesh_free(&w->copies[i]);
    }
    retopo_state_free(&w->r);
    retopo_surface_free(&w->surf);
    scene_clear(&w->s);
}

static const char* const k_fz_tools[RT_TOOL_COUNT] = { "-", "Desenhar", "Faixas", "Contornos", "Traços", "Ajustar",
                                                       "Relaxar", "Guias" };

// steps random presses / operators on one world; the counts reported.
static void fz_run(const char* name, uint64_t seed, int steps, int level, bool mirror, bool target_mods, bool have_target) {
    static FuzzWorld w;
    fz_world_init(&w, level, mirror, target_mods, have_target);
    FuzzRng g = { seed };
    double t0 = tl_time_seconds();
    for (int it = 0; it < steps; it++) {
        if (fz_i(&g, 8) == 0) {
            fz_op(&w, &g);
            fz_check(&w);
            continue;
        }
        int tool = 1 + fz_i(&g, RT_TOOL_COUNT - 1);
        // where: mostly over the target (the middle of the view), sometimes anywhere or off the view
        float x0 = 500.0f + (fz_f(&g) - 0.5f) * 520.0f, y0 = 350.0f + (fz_f(&g) - 0.5f) * 520.0f;
        if (fz_i(&g, 7) == 0) x0 = fz_f(&g) * 1100.0f - 50.0f, y0 = fz_f(&g) * 800.0f - 50.0f;
        int kind = fz_i(&g, 10);
        int frames = kind == 0 ? 1 : kind == 1 ? 2 : kind < 5 ? 3 + fz_i(&g, 8) : 10 + fz_i(&g, 50);
        float len = kind == 1 ? fz_f(&g) * 3.0f : fz_f(&g) * 400.0f; // tiny, or anything up to a long stroke
        bool shift = fz_i(&g, 4) == 0, ctrl = fz_i(&g, 5) == 0;
        int disturb = fz_i(&g, 14) < 4 ? 1 + fz_i(&g, 4) : 0;
        snprintf(w.last_case, sizeof w.last_case, "%s%s%s, %d quadros, %.0f px%s", k_fz_tools[tool], shift ? "+Shift" : "",
                 ctrl ? "+Ctrl" : "", frames, len, disturb ? " (interrompido)" : "");
        fz_press(&w, &g, tool, shift, ctrl, frames, x0, y0, len, disturb);
        if (fz_i(&g, 6) == 0) fz_press(&w, &g, tool, shift, ctrl, 1, x0, y0, 0.0f, 0); // a double click
        fz_check(&w);
    }
    double dt = tl_time_seconds() - t0;
    Mesh* m = fz_mesh(&w);
    printf("  %s: %d passos em %.2f s, %u vértices, %u faces, %d passos de desfazer, %d desfeitos, %d traços cancelados\n",
           name, steps, dt, m->vert_count, m->face_count, w.pushes, w.undos, w.cancels);
    CHECK(w.invalid == 0, "fuzz %s: malha sempre válida (%d inválidas; %s)", name, w.invalid, w.last_why ? w.last_why : "");
    CHECK(w.eval_bad == 0, "fuzz %s: a pilha de modificadores avalia uma malha válida (%d)", name, w.eval_bad);
    CHECK(w.undo_bad == 0, "fuzz %s: desfazer volta exatamente ao estado anterior (%d diferentes)", name, w.undo_bad);
    CHECK(w.stale_hover == 0, "fuzz %s: índices do hover só valem para a malha atual (%d)", name, w.stale_hover);
    if (have_target) CHECK(w.pushes > 1, "fuzz %s: as ferramentas mudaram a malha (%d passos)", name, w.pushes);
    fz_world_free(&w);
}

// Each tool's plain press-drag-release on an empty mesh and on one with geometry: no crash, a valid mesh, and the
// tools that make geometry make some.
static void fz_each_tool(void) {
    static FuzzWorld w;
    fz_world_init(&w, 4, false, false, true);
    FuzzRng g = { 7 };
    int made[RT_TOOL_COUNT] = { 0 };
    for (int pass = 0; pass < 3; pass++)
        for (int tool = 1; tool < RT_TOOL_COUNT; tool++) {
            uint32_t before = fz_mesh(&w)->vert_count + fz_mesh(&w)->face_count, guides = w.s.retopo.guide_count;
            snprintf(w.last_case, sizeof w.last_case, "%s (passe %d)", k_fz_tools[tool], pass);
            // a horizontal stroke across the target, once each pass a bit lower
            RetopoState* r = &w.r;
            r->tool = tool;
            RetopoEnv e;
            fz_env(&w, &e, true);
            RetopoInput in = { 0 };
            in.hover = in.keys_ok = true;
            for (int f = 0; f <= 30; f++) {
                in.mx = (tool == RT_TOOL_CONTOURS ? 500.0f : 330.0f) + (tool == RT_TOOL_CONTOURS ? 0.0f : 11.0f * f);
                in.my = (tool == RT_TOOL_CONTOURS ? 120.0f + 15.0f * f : 300.0f + 40.0f * pass);
                in.clicked = f == 0;
                in.down = f < 30;
                RetopoEvent ev;
                retopo_tool_input(r, &e, &in, &ev);
                if (ev.undo) fz_push(&w);
                if (ev.guide) scene_retopo_add_guide(&w.s.retopo, r->stroke, (uint32_t)r->stroke_n);
            }
            fz_check(&w);
            uint32_t after = fz_mesh(&w)->vert_count + fz_mesh(&w)->face_count;
            if (after != before || w.s.retopo.guide_count != guides) made[tool]++;
            (void)g;
        }
    CHECK(made[RT_TOOL_DRAW] && made[RT_TOOL_STRIPS] && made[RT_TOOL_CONTOURS] && made[RT_TOOL_STROKES] &&
              made[RT_TOOL_GUIDES],
          "cada ferramenta faz algo (desenhar %d, faixas %d, contornos %d, traços %d, guias %d)", made[RT_TOOL_DRAW],
          made[RT_TOOL_STRIPS], made[RT_TOOL_CONTOURS], made[RT_TOOL_STROKES], made[RT_TOOL_GUIDES]);
    CHECK(w.invalid == 0 && w.eval_bad == 0, "cada ferramenta: malha válida (%s)", w.last_why ? w.last_why : "");
    // undo every step back to the empty mesh
    while (w.nsnap > 1) fz_undo(&w);
    CHECK(w.undo_bad == 0 && fz_mesh(&w)->vert_count == 0 && fz_mesh(&w)->face_count == 0,
          "desfazer tudo volta à malha vazia (%d diferentes, %u vértices)", w.undo_bad, fz_mesh(&w)->vert_count);
    // the crash of the report: undone back to the new, empty retopo mesh, the next stroke wrote through NULL (the
    // restored arrays were NULL with a capacity of 1). Each tool that makes geometry, on the undone mesh.
    int again = 0;
    for (int tool = RT_TOOL_DRAW; tool <= RT_TOOL_STROKES; tool++) {
        while (w.nsnap > 1) fz_undo(&w);
        uint32_t before = fz_mesh(&w)->vert_count;
        snprintf(w.last_case, sizeof w.last_case, "%s depois de desfazer até a malha vazia", k_fz_tools[tool]);
        fz_press(&w, &g, tool, false, false, tool == RT_TOOL_DRAW ? 1 : 30, 420.0f, 330.0f,
                 tool == RT_TOOL_DRAW ? 0.0f : 260.0f, 0);
        fz_check(&w);
        again += fz_mesh(&w)->vert_count > before;
    }
    CHECK(again == 4 && w.invalid == 0, "depois de desfazer até a malha vazia, cada ferramenta desenha de novo (%d de 4)",
          again);
    fz_world_free(&w);
}

// A press that the mesh changes under (undo, another mesh in Edit Mode) is cancelled, not finished on the new geometry.
static void fz_stale_press(void) {
    static FuzzWorld w;
    fz_world_init(&w, 3, false, false, true);
    RetopoState* r = &w.r;
    RetopoEnv e;
    RetopoInput in = { 0 };
    in.hover = in.keys_ok = true;
    RetopoEvent ev;
    // a strip, then press Draw on one of its vertices, undo the strip during the drag, release
    r->tool = RT_TOOL_STRIPS;
    fz_env(&w, &e, true);
    for (int f = 0; f <= 20; f++) {
        in.mx = 350.0f + 15.0f * f;
        in.my = 350.0f;
        in.clicked = f == 0;
        in.down = f < 20;
        retopo_tool_input(r, &e, &in, &ev);
        if (ev.undo) fz_push(&w);
    }
    Mesh* m = fz_mesh(&w);
    CHECK(m->face_count > 0, "faixa: %u faces", m->face_count);
    r->tool = RT_TOOL_DRAW;
    float vx = 0, vy = 0;
    uint32_t last = m->vert_count - 1;
    view3d_project(&w.v, mat4_mul_point(e.obj, m->co[last]), &vx, &vy);
    in.mx = vx;
    in.my = vy;
    in.clicked = false;
    in.down = false;
    retopo_tool_input(r, &e, &in, &ev); // hover over the last vertex
    in.clicked = in.down = true;
    retopo_tool_input(r, &e, &in, &ev); // press: drags it
    CHECK(r->pressed && r->drag_vert == last, "Desenhar pega o vértice %u (%u)", last, r->drag_vert);
    fz_undo(&w); // Ctrl+Z from the menu during the drag: the vertex is gone
    in.clicked = false;
    in.mx += 30.0f;
    retopo_tool_input(r, &e, &in, &ev);
    CHECK(!r->pressed && ev.msg == RT_MSG_PRESS_CANCELLED, "o traço é cancelado quando a malha muda (%d)", ev.msg);
    in.down = false;
    retopo_tool_input(r, &e, &in, &ev);
    const char* why;
    CHECK(fz_mesh_valid(fz_mesh(&w), &why) && !ev.undo, "nada é feito na malha nova (%s)", why);
    // the hover of a mesh is not used on another: hover a vertex, then the mesh is replaced
    fz_press(&w, &(FuzzRng){ 3 }, RT_TOOL_STRIPS, false, false, 20, 300, 300, 300, 0);
    m = fz_mesh(&w);
    view3d_project(&w.v, mat4_mul_point(e.obj, m->co[m->vert_count - 1]), &vx, &vy);
    in.mx = vx;
    in.my = vy;
    in.clicked = in.down = false;
    r->tool = RT_TOOL_DRAW;
    retopo_tool_input(r, &e, &in, &ev);
    CHECK(retopo_hover_valid(r, m) && r->hover_vert != UINT32_MAX, "hover num vértice");
    fz_undo(&w);
    CHECK(!retopo_hover_valid(r, fz_mesh(&w)) || r->hover_vert < fz_mesh(&w)->vert_count,
          "depois de desfazer o hover não vale para a malha nova");
    fz_world_free(&w);
}

static void test_retopo_fuzz(uint64_t seed, int steps, bool large) {
    fz_each_tool();
    fz_stale_press();
    fz_run("alvo simples", seed, steps, 4, false, false, true);
    fz_run("espelho X", seed + 1, steps, 4, true, false, true);
    fz_run("alvo com modificador", seed + 2, steps / 2, 3, false, true, true);
    fz_run("sem alvo", seed + 3, steps / 4, 3, false, false, false);
    if (large) fz_run("alvo grande (1,3 M triângulos)", seed + 4, steps / 4, 8, true, false, true);
}
