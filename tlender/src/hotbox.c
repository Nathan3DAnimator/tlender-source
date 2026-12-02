#include "hotbox.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "marking_menu.h"

static const char* const CODES[HB_ZONES] = { "N", "E", "S", "W", "C" };

const char* hotbox_zone_code(int zone) { return zone >= 0 && zone < HB_ZONES ? CODES[zone] : ""; }

int hotbox_zone_from_code(const char* code) {
    for (int i = 0; code && i < HB_ZONES; i++)
        if (strcmp(CODES[i], code) == 0) return i;
    return -1;
}

int hotbox_zone_at(float dx, float dy, float center_r) {
    if (dx * dx + dy * dy <= center_r * center_r) return HB_C;
    if (fabsf(dy) >= fabsf(dx)) return dy < 0 ? HB_N : HB_S;
    return dx > 0 ? HB_E : HB_W;
}

const JsonValue* hotbox_zone_menu(const JsonValue* hotbox, int zone) {
    for (size_t i = 0; i < json_len(hotbox); i++)
        if (hotbox_zone_from_code(json_get_str(json_at(hotbox, i), "zona", "")) == zone) return json_at(hotbox, i);
    return NULL;
}

static void say(UiProfileLog* log, const char* who, const char* text) {
    if (!log) return;
    log->errors++;
    if (log->count < (int)(sizeof log->line / sizeof log->line[0])) snprintf(log->line[log->count++], sizeof log->line[0], "%s: %s", who, text);
}

bool hotbox_check(const JsonValue* hotbox, const char* who, UiProfileLog* log) {
    if (!hotbox) return true;
    char text[200];
    if (hotbox->type != JSON_ARRAY || hotbox->count > HB_ZONES) {
        snprintf(text, sizeof text, TR("menus.hotbox precisa ser uma lista de até %d zonas"), HB_ZONES);
        say(log, who, text);
        return false;
    }
    bool ok = true, seen[HB_ZONES] = { false };
    for (uint32_t i = 0; i < hotbox->count; i++) {
        const char* code = json_get_str(&hotbox->items[i], "zona", "");
        int z = hotbox_zone_from_code(code);
        if (z < 0 || seen[z]) {
            snprintf(text, sizeof text, z < 0 ? TR("menus.hotbox[%d]: zona desconhecida \"%s\" (N, E, S, W, C)") : TR("menus.hotbox[%d]: a zona \"%s\" aparece duas vezes"),
                     (int)i, code);
            say(log, who, text);
            ok = false;
            continue;
        }
        seen[z] = true;
        if (json_get(&hotbox->items[i], "quando")) {
            snprintf(text, sizeof text, TR("menus.hotbox[%d]: uma zona não tem \"quando\" (abre com o botão esquerdo dentro dela)"), (int)i);
            say(log, who, text);
            ok = false;
        }
    }
    return mm_check(hotbox, who, log) && ok; // each zone is a marking menu
}
