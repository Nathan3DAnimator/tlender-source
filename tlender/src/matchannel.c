#include "matchannel.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

#include "i18n.h"

const char* mat_channel_name(int ch) {
    static const char* names[MCH_COUNT] = {
        N_("Imagem"), N_("Cor base"), N_("Metálico"), N_("Rugosidade"), N_("Normal"), N_("Emissão"), N_("Alfa"),
        N_("Oclusão de ambiente"), N_("Especular"), N_("Transmissão"), N_("Revestimento"), N_("Subsuperfície"),
        N_("Altura"),
    };
    return ch >= 0 && ch < MCH_COUNT ? names[ch] : names[0];
}

static int input_named(const NodeTree* t, int node, const char* name) {
    if (node < 0 || node >= t->node_count) return -1;
    const NodeDef* d = node_def(t->nodes[node].type);
    if (!d) return -1;
    for (int i = 0; i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0 || strcmp(socket_ident(&d->in[i]), name) == 0) return i;
    return -1;
}

static int link_from(const NodeTree* t, int node, int sock, int* from_sock) {
    if (node < 0 || sock < 0) return -1;
    int l = nodetree_input_link(t, node, sock);
    if (l < 0) return -1;
    *from_sock = t->links[l].from_sock;
    return t->links[l].from;
}

// The first real shader behind a shader input (through Mix / Add Shader), -1 without one.
static int shader_behind(const NodeTree* t, int node, int sock, int depth) {
    int fs = 0, n = link_from(t, node, sock, &fs);
    if (n < 0 || depth > 32) return -1;
    int type = t->nodes[n].type;
    if (type == NODE_MIX_SHADER || type == NODE_ADD_SHADER) {
        const NodeDef* d = node_def(type);
        for (int i = 0; d && i < d->nin; i++) {
            if (d->in[i].type != SOCK_SHADER) continue;
            int s = shader_behind(t, n, i, depth + 1);
            if (s >= 0) return s;
        }
        return -1;
    }
    return n;
}

int mat_channel_shader(const NodeTree* t) {
    if (!t) return -1;
    int out = nodetree_output_node(t);
    return out >= 0 ? shader_behind(t, out, 0, 0) : -1;
}

static void set_const(MatChannelSource* s, float r, float g, float b) {
    s->node = s->sock = -1;
    s->value[0] = r, s->value[1] = g, s->value[2] = b;
}

// The socket's link as the source, else its own value as the constant.
static void from_socket(const NodeTree* t, int node, int sock, MatChannelSource* s) {
    int fs = 0, n = link_from(t, node, sock, &fs);
    if (n >= 0) {
        s->node = n;
        s->sock = fs;
        return;
    }
    const NodeDef* d = node_def(t->nodes[node].type);
    const float* v = t->nodes[node].in[sock];
    if (d && d->in[sock].type == SOCK_FLOAT) set_const(s, v[0], v[0], v[0]);
    else set_const(s, v[0], v[1], v[2]);
}

// "ao" as a word of the text (between non-alphanumerics), or "occlusion" anywhere.
static bool names_ao(const char* text) {
    char low[TL_IMAGE_PATH_LEN];
    size_t n = 0;
    for (; text[n] && n + 1 < sizeof low; n++) low[n] = (char)tolower((unsigned char)text[n]);
    low[n] = '\0';
    if (strstr(low, "occlusion")) return true;
    for (const char* p = strstr(low, "ao"); p; p = strstr(p + 1, "ao")) {
        bool before = p == low || !isalnum((unsigned char)p[-1]);
        bool after = !isalnum((unsigned char)p[2]);
        if (before && after) return true;
    }
    return false;
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

void mat_channel_source(const NodeTree* t, int ch, MatChannelSource* out) {
    memset(out, 0, sizeof *out);
    out->scale = 1.0f;
    out->display = MCH_SHOW_DATA;
    int sh = mat_channel_shader(t);
    int sock = -1;
    switch (ch) {
    case MCH_BASE_COLOR:
        out->display = MCH_SHOW_COLOR;
        set_const(out, 0.8f, 0.8f, 0.8f);
        sock = input_named(t, sh, "Base Color");
        if (sock < 0) sock = input_named(t, sh, "Color");
        break;
    case MCH_METALLIC: set_const(out, 0, 0, 0), sock = input_named(t, sh, "Metallic"); break;
    case MCH_ROUGHNESS: set_const(out, 0.5f, 0.5f, 0.5f), sock = input_named(t, sh, "Roughness"); break;
    case MCH_ALPHA: set_const(out, 1, 1, 1), sock = input_named(t, sh, "Alpha"); break;
    case MCH_SPECULAR: set_const(out, 0.5f, 0.5f, 0.5f), sock = input_named(t, sh, "Specular IOR Level"); break;
    case MCH_TRANSMISSION: set_const(out, 0, 0, 0), sock = input_named(t, sh, "Transmission Weight"); break;
    case MCH_COAT: set_const(out, 0, 0, 0), sock = input_named(t, sh, "Coat Weight"); break;
    case MCH_SUBSURFACE: set_const(out, 0, 0, 0), sock = input_named(t, sh, "Subsurface Weight"); break;
    case MCH_EMISSION: {
        out->display = MCH_SHOW_COLOR;
        set_const(out, 0, 0, 0);
        bool principled = sh >= 0 && t->nodes[sh].type == NODE_BSDF_PRINCIPLED;
        sock = input_named(t, sh, principled ? "Emission Color" : "Color");
        if (sock >= 0 && !principled && t->nodes[sh].type != NODE_EMISSION) sock = -1; // a BSDF's Color is not emission
        int str = input_named(t, sh, principled ? "Emission Strength" : "Strength");
        if (sock >= 0 && str >= 0 && nodetree_input_link(t, sh, str) < 0) out->scale = t->nodes[sh].in[str][0];
        break;
    }
    case MCH_NORMAL: {
        set_const(out, 0.5f, 0.5f, 1.0f); // a flat tangent-space normal map
        int ns = input_named(t, sh, "Normal");
        int fs = 0, n = link_from(t, sh, ns, &fs);
        if (n >= 0 && t->nodes[n].type == NODE_NORMAL_MAP) {
            int c = input_named(t, n, "Color");
            if (c >= 0) from_socket(t, n, c, out);
        } else if (n >= 0) {
            out->node = n, out->sock = fs, out->display = MCH_SHOW_NORMAL;
        }
        return;
    }
    case MCH_HEIGHT: {
        set_const(out, 0, 0, 0);
        int o = t ? nodetree_output_node(t) : -1;
        int fs = 0, n = link_from(t, o, input_named(t, o, "Displacement"), &fs);
        if (n >= 0 && t->nodes[n].type == NODE_DISPLACEMENT) {
            int h = input_named(t, n, "Height");
            if (h >= 0) from_socket(t, n, h, out);
        } else if (n >= 0) {
            out->node = n, out->sock = fs;
        }
        return;
    }
    case MCH_AO: {
        set_const(out, 1, 1, 1);
        for (int i = 0; t && i < t->node_count; i++) {
            const Node* n = &t->nodes[i];
            if (n->type != NODE_TEX_IMAGE) continue;
            if ((n->label[0] && names_ao(n->label)) || (n->image[0] && names_ao(base_name(n->image)))) {
                out->node = i, out->sock = 0;
                break;
            }
        }
        return;
    }
    default: break;
    }
    if (sock >= 0) from_socket(t, sh, sock, out);
}

static float srgb_encode(float c) {
    if (!(c > 0.0f)) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return c < 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

void mat_channel_display_value(const MatChannelSource* s, const float v[3], float out[3]) {
    for (int k = 0; k < 3; k++) {
        float x = v[k] * s->scale;
        out[k] = s->display == MCH_SHOW_COLOR ? srgb_encode(x) : s->display == MCH_SHOW_NORMAL ? x * 0.5f + 0.5f : x;
    }
}
