// Pivot points and transform orientations (xform.c): every case of tests/xform_ref.inc (made by tools/xform_ref.py:
// Blender 5.1's transform operators in a 3D View) rebuilt here and compared, plus the constraint keys' orientation
// cycle, the View / Cursor axes, a manipulator drag with Local axes and .tlend v22 (included by test_core.c).

#include "uv_edit.h"
#include "xform.h"

typedef struct XfRefCase {
    const char* name;
    int scene, sel, op, pivot, only, orient, axis;
    float value;
    int count;
    float r[64];
} XfRefCase;

#include "xform_ref.inc"

static const vec3 XF_VERTS[11] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 }, { 3, 0, 0 },   { 4, 0, 0.5f },
                                   { 4, 2, 1 }, { 3, 2, 0.5f }, { 2, -2, 0 }, { 2.5f, -2, 0 }, { 6, 1, 1 } };

// The mesh selections of tools/xform_ref.py (vertices; the select mode; the active element).
typedef struct XfSel {
    SelectMode mode;
    int verts[8], count;
    int active_kind;
    uint32_t active;
} XfSel;

static const XfSel XF_SELS[8] = {
    { SELECT_FACE, { 0, 1, 2, 3, 4, 5, 6, 7 }, 8, XF_ACTIVE_FACE, 1 },
    { SELECT_VERTEX, { 0, 1, 2, 3, 8, 9, 10 }, 7, XF_ACTIVE_VERT, 10 },
    { SELECT_EDGE, { 0, 1, 2, 8, 9 }, 5, XF_ACTIVE_NONE, 0 },
    { SELECT_FACE, { 4, 5, 6, 7 }, 4, XF_ACTIVE_NONE, 0 },
    { SELECT_FACE, { 0, 1, 2, 3, 4, 5, 6, 7 }, 8, XF_ACTIVE_NONE, 0 },
    { SELECT_EDGE, { 5, 6 }, 2, XF_ACTIVE_NONE, 0 },
    { SELECT_VERTEX, { 6 }, 1, XF_ACTIVE_NONE, 0 },
    { SELECT_VERTEX, { 4, 5, 6 }, 3, XF_ACTIVE_NONE, 0 },
};

static int xf_empty(Scene* s, const char* name, vec3 loc, vec3 rot, vec3 scale) {
    int i = scene_add_empty(s, loc);
    Object* o = &s->objects[i];
    snprintf(o->name, sizeof o->name, "%s", name);
    o->rot = rot;
    o->scale = scale;
    return i;
}

// Builds the case's scene; returns the object in Edit / Pose Mode (or -1) and sets the mode and selection.
static int xf_build(Scene* s, const XfRefCase* r, int* mode, XfSel* sel) {
    scene_init_empty(s);
    s->cursor = v3(2, 1, 3);
    s->cursor_rot = v3(0.2f, 0.4f, 0.6f);
    *mode = MODE_OBJECT;
    memset(sel, 0, sizeof *sel);
    if (r->scene == 0) {
        xf_empty(s, "A", v3(1, 0, 0), v3(0, 0, 0), v3(1, 1, 1));
        xf_empty(s, "B", v3(3, 2, 0), v3(0.3f, 0.2f, 0.1f), v3(1, 2, 1));
        xf_empty(s, "C", v3(0, 4, 1), v3(0, 0.5f, 0), v3(1, 1, 1));
        for (int i = 0; i < 3; i++) s->objects[i].selected = true;
        s->active = 1;
        scene_update_world(s);
        return -1;
    }
    if (r->scene == 1) {
        int p = xf_empty(s, "P", v3(1, 0, 0), v3(0.3f, 0, 0.8f), v3(2, 1, 1));
        int c = xf_empty(s, "Ch", v3(0, 3, 0), v3(0, 0.4f, 0), v3(1, 1, 1));
        s->objects[c].parent = p;
        s->objects[c].parent_type = PARENT_OBJECT;
        s->objects[c].parent_inv = mat4_identity();
        s->objects[p].selected = false;
        s->objects[c].selected = true;
        s->active = c;
        scene_update_world(s);
        return -1;
    }
    if (r->scene == 2) {
        int mi = scene_alloc_mesh(s);
        Mesh* m = &s->meshes[mi];
        for (int i = 0; i < 11; i++) mesh_add_vert(m, XF_VERTS[i]);
        uint32_t f0[4] = { 0, 1, 2, 3 }, f1[4] = { 4, 5, 6, 7 };
        mesh_add_face(m, f0, 4);
        mesh_add_face(m, f1, 4);
        mesh_add_loose_edge(m, 8, 9);
        mesh_rebuild(m);
        m->refcount = 1;
        Object* o = scene_new_object(s, OBJ_MESH, "M", v3(1, 1, 0));
        o->mesh = mi;
        o->rot = v3(0, 0, 0.5f);
        o->scale = v3(1, 1, 2);
        o->selected = true;
        s->active = s->object_count - 1;
        scene_update_world(s);
        *sel = XF_SELS[r->sel];
        mesh_select_all(m, false);
        for (int k = 0; k < sel->count; k++) m->vsel[sel->verts[k]] = true;
        *mode = MODE_EDIT;
        return s->active;
    }
    int oi = scene_add_armature(s, v3(1, 1, 0));
    Object* o = &s->objects[oi];
    o->rot = v3(0, 0, 0.5f);
    Armature* a = object_armature(s, o);
    a->bone_count = 0;
    static const struct {
        const char* name;
        vec3 head, tail;
        float roll;
        int parent;
        bool connected;
    } bones[4] = { { "b0", { 0, 0, 0 }, { 0, 0, 1 }, 0.0f, -1, false },
                   { "b1", { 0, 0, 1 }, { 0, 1, 2 }, 0.3f, 0, true },
                   { "b2", { 2, 0, 0 }, { 2, 0.5f, 1 }, -0.2f, 0, false },
                   { "b3", { 3, 1, 0 }, { 4, 1, 0 }, 0.0f, -1, false } };
    for (int i = 0; i < 4; i++) {
        int b = armature_add_bone(a, bones[i].name, bones[i].head, bones[i].tail);
        Bone* bone = &a->bones[b];
        bone->roll = bones[i].roll;
        bone->parent = bones[i].parent;
        bone->connected = bones[i].connected;
        bone->select = bone->select_head = bone->select_tail = true;
    }
    a->active = 2;
    if (r->scene == 4) {
        vec3 e2 = v3(0.2f, 0.1f, 0.4f), e3 = v3(0, 0.6f, 0);
        quat_from_mat4(mat4_euler_xyz(e2), a->bones[2].quat);
        quat_from_mat4(mat4_euler_xyz(e3), a->bones[3].quat);
        a->bones[3].loc = v3(0.1f, 0.2f, 0.3f);
    }
    a->revision++;
    armature_update(a);
    scene_update_world(s);
    *mode = r->scene == 4 ? MODE_POSE : MODE_EDIT;
    return oi;
}

static int xf_result(const Scene* s, const XfRefCase* r, int obj, float* out) {
    int n = 0;
    if (r->scene == 0 || r->scene == 1) {
        for (int i = 0; i < s->object_count; i++) {
            if (r->scene == 1 && i == 0) continue;
            mat4 m = object_matrix(&s->objects[i]);
            for (int k = 0; k < 16; k++) out[n++] = m.m[k];
        }
    } else if (r->scene == 2) {
        const Object* o = &s->objects[obj];
        const Mesh* m = &s->meshes[o->mesh];
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            out[n++] = p.x, out[n++] = p.y, out[n++] = p.z;
        }
    } else {
        const Object* o = &s->objects[obj];
        const Armature* a = object_armature_c(s, o);
        mat4 w = object_matrix(o);
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            if (r->scene == 4) {
                mat4 m = mat4_mul(w, bone->pose);
                for (int k = 0; k < 16; k++) out[n++] = m.m[k];
                continue;
            }
            vec3 h = mat4_mul_point(w, bone->head), t = mat4_mul_point(w, bone->tail);
            mat4 rest = bone_rest_matrix(bone->head, bone->tail, bone->roll);
            vec3 z = v3_norm(mat4_mul_dir(w, v3(rest.m[8], rest.m[9], rest.m[10])));
            float v9[9] = { h.x, h.y, h.z, t.x, t.y, t.z, z.x, z.y, z.z };
            for (int k = 0; k < 9; k++) out[n++] = v9[k];
        }
    }
    return n;
}

// The modal transform as the constraint keys and the mouse would set it: the axis in the scene's orientation (one
// key press), then the amount.
static void xf_set(View3D* v, const XfRefCase* r) {
    if (r->axis >= 0) view3d_modal_toggle_axis(v, r->axis);
    v->xf_delta = v3(0, 0, 0);
    v->xf_rot = mat4_identity();
    v->xf_factor = 1.0f;
    v->xf_scale = v3(1, 1, 1);
    v->xf_axes = false;
    v->xf_coord = v3(0, 0, 0);
    v->xf_rot_axis[0] = v->xf_rot_axis[1] = -1;
    if (r->op == 0) {
        v->xf_axes = true;
        v3_set(&v->xf_coord, r->axis, r->value);
        v->xf_delta = v3_scale(v->orient[r->axis], r->value);
    } else if (r->op == 1) {
        v->xf_axes = true;
        v->xf_rot_axis[0] = r->axis;
        v->xf_ang[0] = r->value;
        v->xf_rot = mat4_rot_axis(v->orient[r->axis], r->value);
    } else if (r->axis < 0) {
        v->xf_factor = r->value;
        v->xf_scale = v3(r->value, r->value, r->value);
    } else {
        v->xf_axes = true;
        v->xf_factor = r->value;
        v3_set(&v->xf_scale, r->axis, r->value);
    }
}

static void test_xform_blender(void) {
    printf("pivô e orientações contra o Blender 5.1 (%d casos)\n", (int)(sizeof XF_REF / sizeof XF_REF[0]));
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    int bad = 0;
    for (size_t i = 0; i < sizeof XF_REF / sizeof XF_REF[0]; i++) {
        const XfRefCase* r = &XF_REF[i];
        static Scene s;
        int mode;
        XfSel sel;
        int obj = xf_build(&s, r, &mode, &sel);
        s.pivot_point = r->pivot;
        s.pivot_only_loc = r->only != 0;
        s.orientation = r->orient;
        XformCtx c = { &s, mode, obj, sel.mode, &v, sel.active_kind, sel.active };
        Xform x;
        memset(&x, 0, sizeof x);
        static const ModalMode modes[3] = { MODAL_GRAB, MODAL_ROTATE, MODAL_SCALE };
        bool ok = xform_begin(&x, &c, modes[r->op]);
        CHECK(ok, "%s: transformação começa", r->name);
        if (ok) {
            view3d_modal_begin(&v, modes[r->op], x.center, 0, 0);
            int types[2];
            vec3 axes[2][3];
            xform_orientation_slots(&c, types, axes);
            view3d_modal_set_orientations(&v, types, axes);
            xf_set(&v, r);
            if (getenv("TLENDER_XFORM_VERBOSE"))
                printf("  %s: eixos (%.4f %.4f %.4f) (%.4f %.4f %.4f) (%.4f %.4f %.4f)\n", r->name, axes[0][0].x, axes[0][0].y,
                       axes[0][0].z, axes[0][1].x, axes[0][1].y, axes[0][1].z, axes[0][2].x, axes[0][2].y, axes[0][2].z);
            xform_apply(&x, &c, &v);
            view3d_modal_finish(&v);
            float out[64];
            int n = xf_result(&s, r, obj, out);
            float worst = 0.0f;
            int at = 0;
            for (int k = 0; k < n && k < r->count; k++)
                if (fabsf(out[k] - r->r[k]) > worst) {
                    worst = fabsf(out[k] - r->r[k]);
                    at = k;
                }
            CHECK(n == r->count && worst < 2e-4f, "%s: igual ao Blender (diferença %.5f no valor %d: %.5f, Blender %.5f)", r->name,
                  worst, at, out[at], r->r[at]);
            if (n != r->count || worst >= 2e-4f) bad++;
            if ((n != r->count || worst >= 2e-4f) && getenv("TLENDER_XFORM_VERBOSE"))
                for (int k = 0; k < n; k++)
                    printf("    [%d] %.5f  Blender %.5f%s\n", k, out[k], r->r[k], fabsf(out[k] - r->r[k]) > 2e-4f ? "  *" : "");
        }
        xform_free(&x);
        scene_clear(&s);
    }
    if (bad) printf("  %d casos diferentes do Blender\n", bad);
}

// X / Y / Z cycle the scene's orientation, the alternate one (Global, or Local when the scene's is Global) and off;
// another axis keeps the orientation (Blender's transform_event_xyz_constraint).
static void test_xform_keys(void) {
    printf("pivô e orientações: teclas X / Y / Z e eixos das orientações\n");
    static Scene s;
    scene_init_empty(&s);
    int a = xf_empty(&s, "A", v3(1, 2, 3), v3(0, 0, TL_PI * 0.5f), v3(1, 1, 1));
    s.objects[a].selected = true;
    s.active = a;
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    XformCtx c = { &s, MODE_OBJECT, -1, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    for (int scene_o = 0; scene_o < 2; scene_o++) {
        s.orientation = scene_o ? ORIENT_LOCAL : ORIENT_GLOBAL;
        view3d_modal_begin(&v, MODAL_GRAB, v3(1, 2, 3), 0, 0);
        int types[2];
        vec3 axes[2][3];
        xform_orientation_slots(&c, types, axes);
        view3d_modal_set_orientations(&v, types, axes);
        view3d_modal_toggle_axis(&v, 0);
        CHECK(v.axis == 0 && view3d_modal_orientation(&v) == s.orientation, "X uma vez: a orientação da cena (%d)", scene_o);
        bool local_x = fabsf(v.orient[0].y - 1.0f) < 1e-5f;
        CHECK(local_x == (scene_o == 1), "eixo X da orientação escolhida (%d)", scene_o);
        view3d_modal_toggle_axis(&v, 1);
        CHECK(v.axis == 1 && view3d_modal_orientation(&v) == s.orientation, "Y depois: mesma orientação");
        view3d_modal_toggle_axis(&v, 1);
        int alt = scene_o ? ORIENT_GLOBAL : ORIENT_LOCAL;
        CHECK(v.axis == 1 && view3d_modal_orientation(&v) == alt, "Y de novo: a alternativa (%d)", view3d_modal_orientation(&v));
        view3d_modal_toggle_axis(&v, 1);
        CHECK(v.axis < 0 && v.orient_cur == 0, "Y pela terceira vez: sem restrição");
        view3d_modal_finish(&v);
    }
    vec3 ax[3];
    xform_axes(&c, ORIENT_VIEW, ax);
    CHECK(v3_len(v3_sub(ax[0], v.right)) < 1e-6f && v3_len(v3_sub(ax[2], v3_scale(v.forward, -1.0f))) < 1e-6f,
          "Vista: X à direita, Z para quem olha");
    s.cursor_rot = v3(0.2f, 0.4f, 0.6f);
    xform_axes(&c, ORIENT_CURSOR, ax);
    mat4 cr = mat4_euler_xyz(s.cursor_rot);
    CHECK(fabsf(ax[1].x - cr.m[4]) < 1e-6f && fabsf(ax[1].z - cr.m[6]) < 1e-6f, "Cursor: a rotação do cursor 3D");
    xform_axes(&c, ORIENT_GIMBAL, ax);
    CHECK(fabsf(ax[0].y - 1.0f) < 1e-5f && fabsf(ax[2].z - 1.0f) < 1e-6f, "Gimbal: X girado por Z, Z do mundo");
    xform_axes(&c, ORIENT_PARENT, ax);
    CHECK(fabsf(ax[0].x - 1.0f) < 1e-6f, "Pai: sem pai, Global");
    // Individual Origins: the manipulator sits at the median
    vec3 p;
    s.pivot_point = PIVOT_INDIVIDUAL;
    CHECK(xform_center(&c, s.pivot_point, &p) && v3_len(v3_sub(p, v3(1, 2, 3))) < 1e-6f, "Origens individuais: o mediano");
    s.pivot_point = PIVOT_CURSOR;
    s.cursor = v3(5, 5, 5);
    CHECK(xform_center(&c, s.pivot_point, &p) && p.x == 5.0f, "Cursor 3D como pivô");
    scene_clear(&s);
}

// A manipulator drag on the X arrow with Local and two objects: each one moves along its own X (Blender's).
static void test_xform_manip_local(void) {
    printf("pivô e orientações: manipulador em Local com dois objetos\n");
    static Scene s;
    scene_init_empty(&s);
    int a = xf_empty(&s, "A", v3(0, 0, 0), v3(0, 0, 0), v3(1, 1, 1));
    int b = xf_empty(&s, "B", v3(3, 0, 0), v3(0, 0, TL_PI * 0.5f), v3(1, 1, 1));
    s.objects[a].selected = s.objects[b].selected = true;
    s.active = a;
    s.orientation = ORIENT_LOCAL;
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    XformCtx c = { &s, MODE_OBJECT, -1, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    Xform x;
    memset(&x, 0, sizeof x);
    CHECK(xform_begin(&x, &c, MODAL_GRAB), "começa");
    vec3 axes[3];
    xform_axes(&c, ORIENT_LOCAL, axes);
    Manip g;
    manip_setup(&g, &v, MANIP_MOVE, x.center, axes, 75.0f, 9.0f);
    float x0, y0, x1, y1;
    view3d_project(&v, v3_add(x.center, v3_scale(axes[0], 0.8f * g.unit)), &x0, &y0);
    view3d_project(&v, v3_add(x.center, v3_scale(axes[0], 0.8f * g.unit + 1.0f)), &x1, &y1);
    view3d_modal_begin(&v, MODAL_GRAB, x.center, x0, y0);
    int types[2];
    vec3 slots[2][3];
    xform_orientation_slots(&c, types, slots);
    view3d_modal_set_orientations(&v, types, slots);
    manip_drag_begin(&v, &g, MP_MOVE_X, x0, y0);
    manip_drag_update(&v, x1, y1, false);
    xform_apply(&x, &c, &v);
    CHECK(fabsf(s.objects[a].loc.x - 1.0f) < 0.05f && fabsf(s.objects[a].loc.y) < 1e-4f, "A anda no X dele (%.3f %.3f)",
          s.objects[a].loc.x, s.objects[a].loc.y);
    CHECK(fabsf(s.objects[b].loc.y - 1.0f) < 0.05f && fabsf(s.objects[b].loc.x - 3.0f) < 1e-4f, "B anda no X dele (= Y do mundo)");
    view3d_modal_finish(&v);
    xform_restore(&x, &c);
    CHECK(s.objects[b].loc.y == 0.0f, "cancelar volta ao início");
    xform_free(&x);
    scene_clear(&s);
}

static void test_xform_file(void) {
    printf("pivô e orientações: .tlend v22\n");
    static Scene s, r;
    scene_init_default(&s);
    View3D v;
    view3d_init(&v);
    CHECK(s.pivot_point == PIVOT_MEDIAN && s.orientation == ORIENT_GLOBAL && !s.pivot_only_loc, "padrões do Blender");
    s.pivot_point = PIVOT_INDIVIDUAL;
    s.pivot_only_loc = true;
    s.orientation = ORIENT_CURSOR;
    s.cursor_rot = v3(0.1f, -0.2f, 0.3f);
    char err[256] = "";
    const char* path = "tlender_test_xform.tlend";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    scene_init_empty(&r);
    ok = ok && scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok && r.pivot_point == PIVOT_INDIVIDUAL && r.pivot_only_loc && r.orientation == ORIENT_CURSOR &&
              fabsf(r.cursor_rot.y + 0.2f) < 1e-6f,
          "ida e volta (%s)", err);
    scene_clear(&r);
    // Without the lines (an older file): the defaults
    FILE* f = fopen(path, "rb");
    char* text = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = malloc((size_t)n + 1);
        n = (long)fread(text, 1, (size_t)n, f);
        text[n] = 0;
        fclose(f);
    }
    f = text ? fopen(path, "wb") : NULL;
    if (f) {
        for (char* line = text; *line;) {
            char* end = strchr(line, '\n');
            size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
            if (line == text) fputs("TLENDER 20\n", f);
            else if (strncmp(line, "cursorrot ", 10) != 0 && strncmp(line, "pivot ", 6) != 0) fwrite(line, 1, len, f);
            line += len;
        }
        fclose(f);
    }
    free(text);
    scene_init_empty(&r);
    ok = scene_load_file(&r, &v, path, err, sizeof err);
    CHECK(ok && r.pivot_point == PIVOT_MEDIAN && !r.pivot_only_loc && r.orientation == ORIENT_GLOBAL && r.cursor_rot.x == 0.0f,
          "v20 abre com os padrões (%s)", err);
    scene_clear(&r);
    scene_clear(&s);
    tl_remove_file(path);
}


// UV Editor pivots: bounding box center, the median of the distinct UV points, each island's median.
static void test_xform_uv(void) {
    printf("pivô e orientações: Editor de UV\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    static const vec3 vs[9] = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 },
                                { 2, 1, 0 }, { 5, 0, 0 }, { 6, 0, 0 }, { 5, 1, 0 } };
    static const float uvs[9][2] = { { 0.1f, 0.1f }, { 0.3f, 0.1f }, { 0.6f, 0.1f }, { 0.1f, 0.3f }, { 0.3f, 0.3f },
                                     { 0.6f, 0.4f }, { 0.7f, 0.7f }, { 0.9f, 0.7f }, { 0.7f, 0.95f } };
    for (int i = 0; i < 9; i++) mesh_add_vert(&m, vs[i]);
    uint32_t f0[4] = { 0, 1, 4, 3 }, f1[4] = { 1, 2, 5, 4 }, f2[3] = { 6, 7, 8 };
    mesh_add_face(&m, f0, 4);
    mesh_add_face(&m, f1, 4);
    mesh_add_face(&m, f2, 3);
    mesh_rebuild(&m);
    for (uint32_t l = 0; l < m.loop_count; l++) {
        m.uv[l][0] = uvs[m.loops[l]][0];
        m.uv[l][1] = uvs[m.loops[l]][1];
    }
    uint32_t loops[11];
    for (uint32_t l = 0; l < m.loop_count; l++) loops[l] = l;
    float centers[11][2], common[2];
    CHECK(uvedit_pivots(&m, loops, m.loop_count, PIVOT_BOUNDS, centers, common) && fabsf(common[0] - 0.5f) < 1e-6f &&
              fabsf(common[1] - 0.525f) < 1e-6f && centers[3][0] == common[0],
          "caixa delimitadora (%.4f %.4f)", common[0], common[1]);
    // The median counts each UV point once: 9 points (the shared corners of the two quads are the same points)
    float mu = 0, mv = 0;
    for (int i = 0; i < 9; i++) mu += uvs[i][0] / 9.0f, mv += uvs[i][1] / 9.0f;
    CHECK(uvedit_pivots(&m, loops, m.loop_count, PIVOT_MEDIAN, centers, common) && fabsf(common[0] - mu) < 1e-6f &&
              fabsf(common[1] - mv) < 1e-6f,
          "ponto mediano dos pontos distintos");
    CHECK(uvedit_pivots(&m, loops, m.loop_count, PIVOT_INDIVIDUAL, centers, common), "origens individuais");
    float iu = (0.1f + 0.3f + 0.6f + 0.1f + 0.3f + 0.6f) / 6.0f, tu = (0.7f + 0.9f + 0.7f) / 3.0f;
    CHECK(fabsf(centers[0][0] - iu) < 1e-6f && fabsf(centers[5][0] - iu) < 1e-6f && fabsf(centers[9][0] - tu) < 1e-6f,
          "cada ilha em torno da própria média (%.4f %.4f)", centers[0][0], centers[9][0]);
    float orig[11][2], delta[2] = { 0, 0 }, scale[2] = { 1, 1 };
    memcpy(orig, m.uv, sizeof orig);
    uvedit_transform_each(&m, loops, (const float(*)[2])orig, m.loop_count, (const float(*)[2])centers, delta, TL_PI * 0.5f, scale);
    float cv = (0.7f + 0.7f + 0.95f) / 3.0f;
    CHECK(fabsf(m.uv[8][0] - (tu - (0.7f - cv))) < 1e-5f && fabsf(m.uv[8][1] - (cv + (0.7f - tu))) < 1e-5f,
          "o triângulo gira em torno do próprio centro");
    mesh_free(&m);
}

// #178: a bone with Child Of (the Mangle's IKHead following Body, its inverse set at the bind) grabbed in Pose Mode
// after Body moved: the bone stays under the mouse (it jumped away, Body's motion counted twice), as Blender's.
static void test_xform_childof_grab(void) {
    printf("Modo Pose: G num osso com Child Of fica embaixo do mouse (#178)\n");
    static Scene s;
    scene_init_empty(&s);
    int ao = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ao]);
    int root = 0;
    snprintf(a->bones[root].name, sizeof a->bones[root].name, "Root");
    int body = armature_add_bone(a, "Body", v3(0, 0, 1), v3(0, 0, 2));
    int head = armature_add_bone(a, "IKHead", v3(0, 0, 2.5f), v3(0, 0, 3));
    armature_set_bone_parent(a, body, root, false);
    armature_set_bone_parent(a, head, root, false);
    BoneConstraint* c = &a->bones[head].cons[bone_constraint_add(&a->bones[head], CON_CHILD_OF)];
    snprintf(c->target, sizeof c->target, "Body");
    a->revision++;
    armature_update(a);
    scene_evaluate(&s, -1);
    rig_childof_set_inverse(&s, ao, head, 0); // bound with Body at rest
    scene_evaluate(&s, -1);
    // Body moved and turned: IKHead follows it
    a->bones[body].loc = v3(0.6f, 0.2f, -0.3f);
    float q[4];
    quat_from_mat4(mat4_euler_xyz(v3(0.3f, 0.0f, 0.5f)), q);
    memcpy(a->bones[body].quat, q, sizeof q);
    armature_update(a);
    scene_evaluate(&s, -1);
    vec3 h0 = mat4_mul_point(object_matrix(&s.objects[ao]), bone_pose_head(&a->bones[head]));
    // Pose Mode, IKHead alone selected, G toward the right by 120 px
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = b == head;
    a->active = head;
    s.active = ao;
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    XformCtx xc = { &s, MODE_POSE, ao, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    Xform x;
    memset(&x, 0, sizeof x);
    CHECK(xform_begin(&x, &xc, MODAL_GRAB), "começa");
    float sx = 0, sy = 0;
    view3d_project(&v, h0, &sx, &sy);
    view3d_modal_begin(&v, MODAL_GRAB, x.center, sx, sy);
    view3d_modal_compute(&v, sx + 120.0f, sy, false);
    xform_apply(&x, &xc, &v);
    scene_evaluate(&s, -1); // the Child Of again over the new channels
    vec3 h1 = mat4_mul_point(object_matrix(&s.objects[ao]), bone_pose_head(&a->bones[head]));
    float px = 0, py = 0;
    view3d_project(&v, h1, &px, &py);
    CHECK(fabsf(px - (sx + 120.0f)) < 0.5f && fabsf(py - sy) < 0.5f,
          "a cabeça do IKHead fica embaixo do mouse (%.1f, %.1f; o mouse em %.1f, %.1f)", px, py, sx + 120.0f, sy);
    view3d_modal_finish(&v);
    xform_restore(&x, &xc);
    scene_evaluate(&s, -1);
    vec3 h2 = mat4_mul_point(object_matrix(&s.objects[ao]), bone_pose_head(&a->bones[head]));
    CHECK(v3_len(v3_sub(h2, h0)) < 1e-4f, "cancelar volta ao lugar");
    xform_free(&x);
    scene_clear(&s);
}

// Affect Transform (22/11/2026): a Limit with it stops what G / R / S and the gizmo write at the limit (the channel went
// past it while the bone stood still, and moving back did nothing until the channel came back); off: Blender's default.
static void test_xform_limit_affect(void) {
    printf("Limites com Afetar transformação: G/R/S param no limite\n");
    static Scene s;
    scene_init_empty(&s);
    int ao = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[ao]);
    Bone* bn = &a->bones[0];
    BoneConstraint* c = &bn->cons[bone_constraint_add(bn, CON_LIMIT_LOCATION)];
    CHECK(c->limit_transform && c->owner_space == CON_SPACE_LOCAL, "Limit novo: Afetar transformação ligado, espaço Local");
    for (int k = 0; k < 3; k++) c->axis[k] = true, c->min[k] = -1.5f, c->max[k] = 1.5f;
    BoneConstraint* cr = &bn->cons[bone_constraint_add(bn, CON_LIMIT_ROTATION)];
    cr->axis[1] = true, cr->min[1] = -0.5f, cr->max[1] = 0.5f; // the bone's own Y (along it)
    a->revision++;
    armature_update(a);
    scene_evaluate(&s, -1);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = true;
    a->active = 0;
    s.active = ao;
    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    XformCtx xc = { &s, MODE_POSE, ao, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    for (int pass = 0; pass < 2; pass++) { // pass 1: Affect Transform off
        c->limit_transform = cr->limit_transform = pass == 0;
        bn->loc = v3(0, 0, 0);
        quat_identity(bn->quat);
        armature_update(a);
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &xc, MODAL_GRAB);
        view3d_modal_begin(&v, MODAL_GRAB, x.center, 0, 0);
        v.xf_delta = v3(4, 0, 0); // well past the limit
        xform_apply(&x, &xc, &v);
        float far = fmaxf(fabsf(bn->loc.x), fmaxf(fabsf(bn->loc.y), fabsf(bn->loc.z)));
        if (pass == 0) {
            CHECK(fabsf(far - 1.5f) < 1e-4f, "G além do limite: o canal para em 1,5 (%g %g %g)", bn->loc.x, bn->loc.y, bn->loc.z);
            v.xf_delta = v3(1, 0, 0); // back inside in the same drag: it answers at once
            xform_apply(&x, &xc, &v);
            float back = fmaxf(fabsf(bn->loc.x), fmaxf(fabsf(bn->loc.y), fabsf(bn->loc.z)));
            CHECK(fabsf(back - 1.0f) < 1e-4f, "voltar no mesmo arrasto responde na hora (%g)", back);
        } else {
            CHECK(fabsf(far - 4.0f) < 1e-4f, "desligado: o canal passa do limite como no Blender (%g)", far);
        }
        view3d_modal_finish(&v);
        xform_free(&x);
        // R about the bone's axis (world Z) by 1.2 rad: the Y angle stops at 0.5
        bn->loc = v3(0, 0, 0);
        armature_update(a);
        memset(&x, 0, sizeof x);
        xform_begin(&x, &xc, MODAL_ROTATE);
        view3d_modal_begin(&v, MODAL_ROTATE, x.center, 0, 0);
        v.xf_rot = mat4_rot_axis(v3(0, 0, 1), 1.2f);
        v.xf_turn_axis = v3(0, 0, 1);
        v.xf_turn_angle = 1.2f;
        xform_apply(&x, &xc, &v);
        vec3 e = mat4_to_euler_xyz(mat4_from_quat(bn->quat));
        if (pass == 0) CHECK(fabsf(fabsf(e.y) - 0.5f) < 1e-3f, "R além do limite: o ângulo para em 0,5 (%g)", e.y);
        else CHECK(fabsf(fabsf(e.y) - 1.2f) < 1e-3f, "desligado: o ângulo passa (%g)", e.y);
        view3d_modal_finish(&v);
        xform_free(&x);
    }
    // a channel already past the limit (an older file): moving back answers from what is seen
    c->limit_transform = cr->limit_transform = true;
    quat_identity(bn->quat);
    bn->loc = v3(3, 0, 0);
    armature_update(a);
    scene_evaluate(&s, -1);
    vec3 h0 = mat4_mul_point(object_matrix(&s.objects[ao]), bone_pose_head(bn));
    {
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &xc, MODAL_GRAB);
        view3d_modal_begin(&v, MODAL_GRAB, x.center, 0, 0);
        vec3 back = v3_scale(v3_norm(h0), -0.5f); // half a meter back toward the origin
        v.xf_delta = back;
        xform_apply(&x, &xc, &v);
        scene_evaluate(&s, -1);
        vec3 h1 = mat4_mul_point(object_matrix(&s.objects[ao]), bone_pose_head(bn));
        CHECK(v3_len(v3_sub(h1, v3_add(h0, back))) < 1e-3f && fabsf(bn->loc.x - 1.0f) < 1e-3f,
              "canal já além do limite: voltar meio metro move meio metro (%g; canal %g)", v3_len(v3_sub(h1, h0)), bn->loc.x);
        view3d_modal_finish(&v);
        xform_free(&x);
    }
    // objects: Limit Location in Local Space and Limit Scale
    int eo = scene_add_empty(&s, v3(0, 0, 0));
    int ki = rig_ocon_add(&s, eo, CON_LIMIT_LOCATION);
    BoneConstraint* oc = &s.rig.ocons[ki].c;
    oc->axis[0] = true, oc->min[0] = -1.5f, oc->max[0] = 1.5f;
    int ks = rig_ocon_add(&s, eo, CON_LIMIT_SCALE);
    BoneConstraint* os = &s.rig.ocons[ks].c;
    oc = &s.rig.ocons[ki].c;
    os->axis[0] = true, os->min[0] = 0.5f, os->max[0] = 2.0f;
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == eo;
    s.active = eo;
    scene_evaluate(&s, -1);
    XformCtx oxc = { &s, MODE_OBJECT, -1, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    {
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &oxc, MODAL_GRAB);
        view3d_modal_begin(&v, MODAL_GRAB, x.center, 0, 0);
        v.xf_delta = v3(4, 0, 0);
        xform_apply(&x, &oxc, &v);
        CHECK(fabsf(s.objects[eo].loc.x - 1.5f) < 1e-4f, "objeto: G para em 1,5 (%g)", s.objects[eo].loc.x);
        v.xf_delta = v3(1, 0, 0);
        xform_apply(&x, &oxc, &v);
        CHECK(fabsf(s.objects[eo].loc.x - 1.0f) < 1e-4f, "objeto: voltar responde na hora (%g)", s.objects[eo].loc.x);
        view3d_modal_finish(&v);
        xform_free(&x);
    }
    {
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &oxc, MODAL_SCALE);
        view3d_modal_begin(&v, MODAL_SCALE, x.center, 0, 0);
        int types[2];
        vec3 axes[2][3];
        xform_orientation_slots(&oxc, types, axes);
        view3d_modal_set_orientations(&v, types, axes);
        v.xf_factor = 5.0f;
        v.xf_scale = v3(5, 5, 5);
        xform_apply(&x, &oxc, &v);
        CHECK(fabsf(s.objects[eo].scale.x - 2.0f) < 1e-4f && fabsf(s.objects[eo].scale.y - 5.0f) < 1e-4f,
              "objeto: S para em 2 no X e o Y livre (%g %g)", s.objects[eo].scale.x, s.objects[eo].scale.y);
        view3d_modal_finish(&v);
        xform_free(&x);
    }
    scene_clear(&s);
}

static void test_xform_all(void) {
    test_xform_limit_affect();
    test_xform_blender();
    test_xform_keys();
    test_xform_manip_local();
    test_xform_file();
    test_xform_uv();
    test_xform_childof_grab();
}
