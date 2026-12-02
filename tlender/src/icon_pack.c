#include "icon_pack.h"

#include <stdio.h>
#include <string.h>

// The packs embedded by the CMake (tools/embed_icons.cmake): one table per profile folder that has "icones/".
#include "icons_pack_maya.inc"

static const struct {
    const char* code;
    const IconPackFile* files;
} PACKS[] = { { "maya", PACK_maya } };
#define PACK_COUNT ((int)(sizeof PACKS / sizeof PACKS[0]))

int icon_pack_count(void) { return PACK_COUNT; }
const char* icon_pack_code(int pack) { return pack >= 0 && pack < PACK_COUNT ? PACKS[pack].code : ""; }

int icon_pack_find(const char* code) {
    for (int i = 0; code && i < PACK_COUNT; i++)
        if (strcmp(PACKS[i].code, code) == 0) return i;
    return -1;
}

const IconPackFile* icon_pack_files(int pack, int* n) {
    *n = 0;
    if (pack < 0 || pack >= PACK_COUNT) return NULL;
    while (PACKS[pack].files[*n].name) (*n)++;
    return PACKS[pack].files;
}

int icon_pack_file_find(int pack, const char* name) {
    int n;
    const IconPackFile* f = icon_pack_files(pack, &n);
    for (int i = 0; name && i < n; i++)
        if (strcmp(f[i].name, name) == 0) return i;
    return -1;
}

IconId icon_id_from_name(const char* name) {
    for (int i = 1; name && i < ICON_COUNT; i++)
        if (strcmp(icon_name((IconId)i), name) == 0) return (IconId)i;
    return ICON_NONE;
}

bool icon_pack_name_is_extra(const char* name) { return name && name[0] >= 'a' && name[0] <= 'z'; }

int icon_pack_set_extra(const IconPackSet* set, const char* name) {
    for (int i = 0; name && i < set->extra_count; i++)
        if (strcmp(set->extra_name[i], name) == 0) return i;
    return -1;
}

bool icon_pack_layer_check(const JsonValue* layer, char* err, size_t cap) {
    if (!layer) return true;
    const JsonValue* v = json_get(layer, "pacote");
    if (!v) return true;
    const char* code = json_str(v, NULL);
    int pack = icon_pack_find(code);
    if (pack < 0) {
        snprintf(err, cap, "icones.pacote: pacote desconhecido \"%s\"", code ? code : "?");
        return false;
    }
    const JsonValue* map = json_get(layer, "mapa");
    if (!map) return true;
    if (map->type != JSON_OBJECT) {
        snprintf(err, cap, "icones.mapa precisa ser um objeto");
        return false;
    }
    for (uint32_t i = 0; i < map->count; i++) {
        const char* id = map->members[i].key;
        const char* file = json_str(&map->members[i].value, NULL);
        if (icon_id_from_name(id) == ICON_NONE) {
            snprintf(err, cap, "icones.mapa: ícone desconhecido \"%s\"", id);
            return false;
        }
        if (icon_pack_file_find(pack, file) < 0) {
            snprintf(err, cap, "icones.mapa: \"%s\" aponta um desenho que o pacote não tem (\"%s\")", id, file ? file : "?");
            return false;
        }
    }
    return true;
}

void icon_pack_set_load(IconPackSet* set, const JsonValue* layer) {
    memset(set, 0, sizeof *set);
    set->pack = layer ? icon_pack_find(json_get_str(layer, "pacote", NULL)) : -1;
    if (set->pack < 0) return;
    int n;
    const IconPackFile* files = icon_pack_files(set->pack, &n);
    const JsonValue* map = json_get(layer, "mapa");
    for (int i = 1; i < ICON_COUNT; i++) {
        const char* name = icon_name((IconId)i);
        const char* to = map && map->type == JSON_OBJECT ? json_get_str(map, name, NULL) : NULL;
        int f = icon_pack_file_find(set->pack, to ? to : name);
        if (f < 0) continue;
        char err[160] = "";
        if (!svg_parse(files[f].text, files[f].len, &set->img[i], err, sizeof err)) {
            if (!set->errors++) snprintf(set->first_error, sizeof set->first_error, "%s.svg: %s", files[f].name, err);
            continue;
        }
        set->from_pack++;
    }
    for (int f = 0; f < n && set->extra_count < ICON_PACK_EXTRA_MAX; f++) { // the drawings only the profile uses
        if (!icon_pack_name_is_extra(files[f].name)) continue;
        char err[160] = "";
        SvgImage* img = &set->extra[set->extra_count];
        if (!svg_parse(files[f].text, files[f].len, img, err, sizeof err)) {
            if (!set->errors++) snprintf(set->first_error, sizeof set->first_error, "%s.svg: %s", files[f].name, err);
            continue;
        }
        set->extra_name[set->extra_count++] = files[f].name;
    }
}

void icon_pack_set_free(IconPackSet* set) {
    for (int i = 0; i < ICON_COUNT; i++) svg_free(&set->img[i]);
    for (int i = 0; i < set->extra_count; i++) svg_free(&set->extra[i]);
    memset(set, 0, sizeof *set);
    set->pack = -1;
}
