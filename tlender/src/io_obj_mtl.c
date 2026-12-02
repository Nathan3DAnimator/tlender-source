// Wavefront MTL: reading a library into Principled BSDF materials the way Blender's importer converts them
// (obj_import_mtl.cc), and writing one the way its exporter does (obj_export_mtl.cc).
#include "io_obj_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "nodes.h"
#include "shgroup.h"

// --- Reading -----------------------------------------------------------------------------------

static bool word_is(const char* p, int n, const char* w) {
    int m = (int)strlen(w);
    if (n != m) return false;
    for (int i = 0; i < n; i++) {
        char a = p[i], b = w[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static void mtl_default(MtlMat* m, const char* name) {
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name);
    for (int i = 0; i < 3; i++) {
        m->kd[i] = 0.8f;
        m->ka[i] = m->ks[i] = m->ke[i] = m->tf[i] = -1.0f;
    }
    m->ns = m->ni = m->d = m->tr = m->pr = m->pm = m->ps = m->pc = m->pcr = m->aniso = m->anisor = -1.0f;
    m->illum = -1;
    m->bump = -1.0f;
    for (int t = 0; t < MTL_TEX_COUNT; t++) {
        m->tex[t].scale[0] = m->tex[t].scale[1] = m->tex[t].scale[2] = 1.0f;
    }
}

// Up to 3 numbers after p into v (the ones missing keep their value); returns the end.
static const char* read_floats(const char* p, float* v, int max) {
    for (int i = 0; i < max; i++) {
        float x;
        const char* e = iom_parse_float(p, &x);
        if (!e) break;
        v[i] = x;
        p = e;
    }
    return p;
}

static void read_color(const char* p, float* c) {
    float v[3] = { -1, -1, -1 };
    p = iom_skip_space(p);
    if (strncmp(p, "spectral", 8) == 0 || strncmp(p, "xyz", 3) == 0) return; // not RGB
    int n = 0;
    for (; n < 3; n++) {
        const char* e = iom_parse_float(p, &v[n]);
        if (!e) break;
        p = e;
    }
    if (n == 0) return;
    if (n == 1) v[1] = v[2] = v[0]; // "Kd 0.5" is grey
    if (n == 2) v[2] = v[1];
    memcpy(c, v, sizeof v);
}

// "map_Kd -s 1 1 1 -o 0 0 0 -bm 0.5 file name.png": options, then the rest of the line is the path.
static void read_map(const char* p, const char* end, const char* dir, MtlMat* m, int kind) {
    MtlTex* t = &m->tex[kind];
    for (;;) {
        p = iom_skip_space(p);
        if (*p != '-' || p >= end) break;
        const char* o = p + 1;
        int n = iom_word_len(o);
        const char* a = o + n;
        if (word_is(o, n, "o")) a = read_floats(a, t->offset, 3);
        else if (word_is(o, n, "s")) a = read_floats(a, t->scale, 3);
        else if (word_is(o, n, "bm")) {
            float bm = 1.0f;
            a = read_floats(a, &bm, 1);
            if (kind == MT_NORMAL) m->bump = bm;
        } else if (word_is(o, n, "clamp")) {
            a = iom_skip_space(a);
            t->clamp = strncmp(a, "on", 2) == 0;
            a += iom_word_len(a);
        } else if (word_is(o, n, "t")) {
            float tmp[3];
            a = read_floats(a, tmp, 3);
        } else if (word_is(o, n, "mm")) {
            float tmp[2];
            a = read_floats(a, tmp, 2);
        } else if (word_is(o, n, "blendu") || word_is(o, n, "blendv") || word_is(o, n, "cc") ||
                   word_is(o, n, "imfchan") || word_is(o, n, "type")) {
            a = iom_skip_space(a);
            if (word_is(o, n, "type") && strncmp(a, "sphere", 6) == 0) t->sphere = true;
            while (a < end && !iom_is_space(*a) && *a != '\n') a++;
        } else {
            float tmp; // -boost, -texres and unknown options: one number when there is one
            const char* e = iom_parse_float(a, &tmp);
            if (e) a = e;
        }
        p = a;
    }
    const char* q = end;
    while (q > p && iom_is_space(q[-1])) q--;
    if (q <= p) return;
    char stored[TL_IMAGE_PATH_LEN];
    snprintf(stored, sizeof stored, "%.*s", (int)(q - p), p);
    io_resolve_path(dir, stored, t->path, sizeof t->path);
    if (!iom_file_exists(t->path)) { // like Blender: also the file name next to the MTL
        const char* base = stored;
        for (const char* c = stored; *c; c++)
            if (*c == '/' || *c == '\\') base = c + 1;
        char alt[TL_IMAGE_PATH_LEN];
        snprintf(alt, sizeof alt, "%s/%s", dir, base);
        if (iom_file_exists(alt)) snprintf(t->path, sizeof t->path, "%s", alt);
    }
    t->valid = true;
}

bool mtl_read(const char* path, MtlLib* lib) {
    IomFile f;
    if (!iom_read_file(path, &f)) return false;
    char dir[TL_IMAGE_PATH_LEN];
    io_dirname(path, dir, sizeof dir);
    MtlMat* cur = NULL;
    const char* p = f.data;
    const char* end = f.data + f.size;
    while (p < end) {
        const char* le = p;
        while (*le != '\n') le++;
        const char* s = iom_skip_space(p);
        int n = iom_word_len(s);
        const char* a = s + n;
        if (word_is(s, n, "newmtl")) {
            a = iom_skip_space(a);
            const char* q = le;
            while (q > a && iom_is_space(q[-1])) q--;
            char name[TL_MAT_NAME_LEN];
            snprintf(name, sizeof name, "%.*s", (int)(q - a), a);
            if (lib->count == lib->cap) {
                int cap = lib->cap ? lib->cap * 2 : 16;
                MtlMat* m = realloc(lib->mats, sizeof *m * (size_t)cap);
                if (!m) break;
                lib->mats = m;
                lib->cap = cap;
            }
            cur = &lib->mats[lib->count++];
            mtl_default(cur, name);
        } else if (cur && n) {
            if (word_is(s, n, "Kd")) read_color(a, cur->kd);
            else if (word_is(s, n, "Ka")) read_color(a, cur->ka);
            else if (word_is(s, n, "Ks")) read_color(a, cur->ks);
            else if (word_is(s, n, "Ke")) read_color(a, cur->ke);
            else if (word_is(s, n, "Tf")) read_color(a, cur->tf);
            else if (word_is(s, n, "Ns")) read_floats(a, &cur->ns, 1);
            else if (word_is(s, n, "Ni")) read_floats(a, &cur->ni, 1);
            else if (word_is(s, n, "d")) read_floats(a, &cur->d, 1);
            else if (word_is(s, n, "Tr")) read_floats(a, &cur->tr, 1);
            else if (word_is(s, n, "Pr")) read_floats(a, &cur->pr, 1);
            else if (word_is(s, n, "Pm")) read_floats(a, &cur->pm, 1);
            else if (word_is(s, n, "Ps")) read_floats(a, &cur->ps, 1);
            else if (word_is(s, n, "Pc")) read_floats(a, &cur->pc, 1);
            else if (word_is(s, n, "Pcr")) read_floats(a, &cur->pcr, 1);
            else if (word_is(s, n, "aniso")) read_floats(a, &cur->aniso, 1);
            else if (word_is(s, n, "anisor")) read_floats(a, &cur->anisor, 1);
            else if (word_is(s, n, "illum")) {
                int64_t v;
                if (iom_parse_int(a, &v)) cur->illum = (int)v;
            } else if (word_is(s, n, "map_Kd")) read_map(a, le, dir, cur, MT_COLOR);
            else if (word_is(s, n, "map_Pm")) read_map(a, le, dir, cur, MT_METALLIC);
            else if (word_is(s, n, "map_Ks")) read_map(a, le, dir, cur, MT_SPECULAR);
            else if (word_is(s, n, "map_Ns")) read_map(a, le, dir, cur, MT_SPEC_EXP);
            else if (word_is(s, n, "map_Pr")) read_map(a, le, dir, cur, MT_ROUGHNESS);
            else if (word_is(s, n, "map_Ps")) read_map(a, le, dir, cur, MT_SHEEN);
            else if (word_is(s, n, "map_refl") || word_is(s, n, "refl")) read_map(a, le, dir, cur, MT_REFLECTION);
            else if (word_is(s, n, "map_Bump") || word_is(s, n, "bump") || word_is(s, n, "norm") ||
                     word_is(s, n, "map_norm"))
                read_map(a, le, dir, cur, MT_NORMAL);
            else if (word_is(s, n, "map_d")) read_map(a, le, dir, cur, MT_ALPHA);
            else if (word_is(s, n, "map_Ke")) read_map(a, le, dir, cur, MT_EMISSION);
            else if (word_is(s, n, "map_Ka") || word_is(s, n, "disp") || word_is(s, n, "decal") ||
                     word_is(s, n, "map_disp"))
                cur->ignored_maps++;
        }
        p = le + 1;
    }
    iom_file_free(&f);
    return true;
}

void mtl_lib_free(MtlLib* lib) {
    free(lib->mats);
    memset(lib, 0, sizeof *lib);
}

const MtlMat* mtl_find(const MtlLib* lib, const char* name) {
    for (int i = 0; i < lib->count; i++)
        if (strcmp(lib->mats[i].name, name) == 0) return &lib->mats[i];
    return NULL;
}

static int principled_sock(const char* name) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    if (d)
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static void set_tex(IoTexture* t, const MtlTex* m, bool non_color) {
    io_texture_default(t);
    snprintf(t->path, sizeof t->path, "%s", m->path);
    t->offset[0] = m->offset[0];
    t->offset[1] = m->offset[1];
    t->scale[0] = m->scale[0];
    t->scale[1] = m->scale[1];
    t->non_color = non_color;
    if (m->clamp) t->extension = IMAGE_EXT_EXTEND;
}

int mtl_make_material(Scene* s, const MtlMat* src, const char* name, MtlStats* st) {
    MtlMat def;
    if (!src) {
        mtl_default(&def, name);
        src = &def;
    }
    const MtlMat* m = src;
    // Blender's set_bsdf_socket_values: what each illumination model turns on
    bool highlight = false, transparency = false, reflection = false, glass = false;
    switch (m->illum) {
    case 2: highlight = true; break;
    case 3: case 5: case 8: reflection = true; break;
    case 4: glass = reflection = transparency = true; break;
    case 6: case 7: reflection = transparency = true; break;
    case 9: glass = transparency = true; break;
    default: break;
    }
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "%s", name);
    float specular = m->ks[0] >= 0.0f ? (m->ks[0] + m->ks[1] + m->ks[2]) / 3.0f : -1.0f;
    if (specular < 0.0f) specular = highlight ? 1.0f : 0.0f;
    float roughness = m->pr;
    if (roughness < 0.0f) {
        if (m->ns < 0.0f) roughness = highlight ? 0.0f : 1.0f;
        else roughness = 1.0f - sqrtf(fminf(fmaxf(m->ns, 0.0f), 1000.0f) / 1000.0f);
    }
    float metallic = m->pm;
    if (metallic < 0.0f) {
        metallic = 0.0f;
        if (reflection) {
            metallic = m->ka[0] >= 0.0f ? (m->ka[0] + m->ka[1] + m->ka[2]) / 3.0f : -1.0f;
            if (metallic < 0.0f) metallic = 1.0f;
        }
    }
    float ior = m->ni;
    if (ior < 0.0f) {
        if (transparency) ior = 1.0f;
        if (glass) ior = 1.5f;
    }
    float alpha = m->d;
    if (alpha < 0.0f && m->tr >= 0.0f) alpha = 1.0f - m->tr; // Tr only without d (Blender keeps d)
    if (transparency && alpha < 0.0f) alpha = 1.0f;
    if (m->kd[0] >= 0.0f && m->kd[1] >= 0.0f && m->kd[2] >= 0.0f) memcpy(p.base_color, m->kd, sizeof m->kd);
    if (m->ke[0] >= 0.0f && m->ke[1] >= 0.0f && m->ke[2] >= 0.0f) {
        memcpy(p.emission_color, m->ke, sizeof m->ke);
        p.emission_strength = 1.0f;
    }
    if (m->tex[MT_EMISSION].valid) p.emission_strength = 1.0f;
    p.specular_ior_level = specular;
    p.roughness = roughness;
    p.metallic = metallic;
    if (ior >= 0.0f) p.ior = ior;
    if (alpha >= 0.0f) p.alpha = alpha;
    p.base_color[3] = p.alpha;
    if (m->ps >= 0.0f) p.sheen = m->ps;
    if (m->pc >= 0.0f) p.coat = 0.25f * m->pc; // Blender: Clearcoat used to have an implicit 0.25 factor
    if (m->pcr >= 0.0f) p.coat_roughness = m->pcr;
    if (m->tf[0] >= 0.0f) p.transmission = (m->tf[0] + m->tf[1] + m->tf[2]) / 3.0f;
    // Textures (Blender's tex_map_type_to_socket_id); data maps are Non-Color here (Blender leaves them sRGB)
    if (m->tex[MT_COLOR].valid) set_tex(&p.base_color_tex, &m->tex[MT_COLOR], false);
    if (m->tex[MT_METALLIC].valid) set_tex(&p.metallic_tex, &m->tex[MT_METALLIC], true);
    else if (m->tex[MT_REFLECTION].valid) set_tex(&p.metallic_tex, &m->tex[MT_REFLECTION], true);
    if (m->tex[MT_ROUGHNESS].valid) set_tex(&p.roughness_tex, &m->tex[MT_ROUGHNESS], true);
    else if (m->tex[MT_SPEC_EXP].valid) set_tex(&p.roughness_tex, &m->tex[MT_SPEC_EXP], true);
    if (m->tex[MT_ALPHA].valid) {
        set_tex(&p.alpha_tex, &m->tex[MT_ALPHA], true);
        p.alpha_tex.channel = 3;
        p.alpha_blend = true;
    }
    if (m->tex[MT_EMISSION].valid) set_tex(&p.emission_tex, &m->tex[MT_EMISSION], false);
    if (m->tex[MT_NORMAL].valid) {
        set_tex(&p.normal_tex, &m->tex[MT_NORMAL], true);
        p.normal_strength = m->bump >= 0.0f ? m->bump : 1.0f;
    }
    int mi = io_material_from_pbr(s, &p);
    if (mi < 0) return -1;
    // What IoPbr does not carry: anisotropy and the Specular IOR Level map
    NodeTree* t = s->materials[mi].tree;
    int b = t ? nodetree_surface_principled(t) : -1;
    if (b >= 0) {
        int an = principled_sock("Anisotropic"), ar = principled_sock("Anisotropic Rotation");
        if (m->aniso >= 0.0f && an >= 0) t->nodes[b].in[an][0] = m->aniso;
        if (m->anisor >= 0.0f && ar >= 0) t->nodes[b].in[ar][0] = m->anisor;
    }
    if (st) {
        for (int k = 0; k < MTL_TEX_COUNT; k++)
            if (m->tex[k].valid && !iom_file_exists(m->tex[k].path)) st->missing_images++;
        if (m->tex[MT_SPECULAR].valid) st->specular_maps++;
        if (m->tex[MT_SHEEN].valid) st->sheen_maps++;
        if (m->tex[MT_COLOR].sphere || m->tex[MT_NORMAL].sphere) st->sphere_maps++;
        st->ignored_maps += m->ignored_maps;
    }
    return mi;
}

// --- Writing -------------------------------------------------------------------------------------

static void put_vec(IomBuf* b, const char* key, float x, float y, float z) {
    char* o = iom_buf_need(b, 160);
    if (!o) return;
    char* e = o;
    size_t kl = strlen(key);
    memcpy(e, key, kl);
    e += kl;
    *e++ = ' ';
    e = iom_put_fixed(e, x, 6);
    *e++ = ' ';
    e = iom_put_fixed(e, y, 6);
    *e++ = ' ';
    e = iom_put_fixed(e, z, 6);
    *e++ = '\n';
    b->len += (size_t)(e - o);
}

static void put_num(IomBuf* b, const char* key, float x) {
    char* o = iom_buf_need(b, 80);
    if (!o) return;
    char* e = o;
    size_t kl = strlen(key);
    memcpy(e, key, kl);
    e += kl;
    *e++ = ' ';
    e = iom_put_fixed(e, x, 6);
    *e++ = '\n';
    b->len += (size_t)(e - o);
}

static void put_map(IomBuf* b, const char* key, const IoTexture* t, const char* mtl_path, int path_mode, float bm,
                    int* copy_failed) {
    if (!t->path[0]) return;
    char path[TL_IMAGE_PATH_LEN * 2];
    if (!io_image_path_for_export(t->path, mtl_path, path_mode == IO_PATH_EMBED ? IO_PATH_AUTO : path_mode, path,
                                  sizeof path))
        (*copy_failed)++;
    for (char* c = path; *c; c++)
        if (*c == '\\') *c = '/';
    iom_buf_puts(b, key);
    if (bm >= 0.0f) iom_buf_printf(b, " -bm %.6f", bm);
    if (t->offset[0] != 0.0f || t->offset[1] != 0.0f) iom_buf_printf(b, " -o %.6f %.6f %.6f", t->offset[0], t->offset[1], 0.0);
    if (t->scale[0] != 1.0f || t->scale[1] != 1.0f) iom_buf_printf(b, " -s %.6f %.6f %.6f", t->scale[0], t->scale[1], 1.0);
    iom_buf_printf(b, " %s\n", path);
}

void mtl_write_material(IomBuf* b, const Material* mat, bool pbr, const char* mtl_path, int path_mode, MtlStats* st) {
    IoPbr p;
    io_pbr_from_material(mat, &p);
    if (st && p.approximated) st->approximated++;
    iom_buf_printf(b, "\nnewmtl %s\n", mat->name);
    // Blender's obj_export_mtl.cc conversions
    float ke[3] = { p.emission_color[0] * p.emission_strength, p.emission_color[1] * p.emission_strength,
                    p.emission_color[2] * p.emission_strength };
    if (!pbr) {
        float r = 1.0f - p.roughness;
        put_num(b, "Ns", r * r * 1000.0f);
        float ka = p.metallic > 0.0f ? p.metallic : 1.0f;
        put_vec(b, "Ka", ka, ka, ka);
    }
    if (!p.base_color_tex.path[0]) put_vec(b, "Kd", p.base_color[0], p.base_color[1], p.base_color[2]);
    put_vec(b, "Ks", p.specular_ior_level, p.specular_ior_level, p.specular_ior_level);
    put_vec(b, "Ke", ke[0], ke[1], ke[2]);
    put_num(b, "Ni", p.ior);
    put_num(b, "d", p.alpha);
    int illum = 2;
    bool transparent = p.alpha < 1.0f;
    if (p.specular_ior_level == 0.0f) illum = 1;
    else if (p.metallic > 0.0f) illum = transparent ? 6 : 3;
    else if (transparent) illum = 9;
    iom_buf_printf(b, "illum %d\n", illum);
    if (pbr) {
        put_num(b, "Pr", p.roughness);
        put_num(b, "Pm", p.metallic);
        put_num(b, "Ps", p.sheen);
        put_num(b, "Pc", p.coat);
        put_num(b, "Pcr", p.coat_roughness);
        float an = 0.0f, ar = 0.0f;
        NodeTree* flat = NULL; // the node groups expanded
        const NodeTree* t = mat->tree ? shgroup_view(mat->tree, &flat) : NULL;
        int bi = t ? nodetree_surface_principled(t) : -1;
        if (bi >= 0) {
            int s1 = principled_sock("Anisotropic"), s2 = principled_sock("Anisotropic Rotation");
            if (s1 >= 0) an = t->nodes[bi].in[s1][0];
            if (s2 >= 0) ar = t->nodes[bi].in[s2][0];
        }
        free(flat);
        put_num(b, "aniso", an);
        put_num(b, "anisor", ar);
        if (p.transmission > 0.0f) put_vec(b, "Tf", p.transmission, p.transmission, p.transmission);
    }
    int failed = 0;
    put_map(b, "map_Kd", &p.base_color_tex, mtl_path, path_mode, -1.0f, &failed);
    put_map(b, pbr ? "map_Pm" : "map_refl", &p.metallic_tex, mtl_path, path_mode, -1.0f, &failed);
    put_map(b, pbr ? "map_Pr" : "map_Ns", &p.roughness_tex, mtl_path, path_mode, -1.0f, &failed);
    put_map(b, "map_d", &p.alpha_tex, mtl_path, path_mode, -1.0f, &failed);
    put_map(b, "map_Ke", &p.emission_tex, mtl_path, path_mode, -1.0f, &failed);
    put_map(b, "map_Bump", &p.normal_tex, mtl_path, path_mode, p.normal_strength, &failed);
    if (st) st->copy_failed += failed;
}
