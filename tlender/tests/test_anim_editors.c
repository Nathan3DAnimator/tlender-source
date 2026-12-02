// Tests of the animation editors' core (included by test_core.c; `tlender_tests anim-editors` runs only these): the
// Graph Editor's Normalize against Blender (tests/anim_norm_ref.inc, tools/anim_norm_ref.py), editing with it on, the
// channel list (click / Ctrl / Shift / Ctrl+Shift selection, keys of a channel, visibility, H / Shift+H / Alt+H,
// delete), the key selection of the timeline (box, Select Left / Right), Auto Keying Replace and the .tlend v25 line.
#include "anim_channels.h"
#include "anim_norm_ref.inc"

static bool ae_near(float a, float b, float rel) { return fabsf(a - b) <= rel * fmaxf(1.0f, fmaxf(fabsf(a), fabsf(b))); }

static void ae_curve_from_ref(FCurve* c, const NormRefCase* rc) {
    fcurve_init(c, "", CH_LOC_X, NULL);
    for (int k = 0; k < rc->count; k++) {
        const NormRefKey* r = &rc->keys[k];
        int i = fcurve_insert(c, r->frame, r->value);
        BezKey* key = &c->keys[i];
        key->interp = (uint8_t)r->interp;
        key->easing = (uint8_t)r->easing;
        if (r->back > 0.0f) key->back = r->back;
    }
    // Blender's handles as they are (FREE: no recalculation)
    for (int k = 0; k < rc->count; k++) {
        const NormRefKey* r = &rc->keys[k];
        BezKey* key = &c->keys[k];
        key->hl = key->hr = HANDLE_FREE;
        key->lx = r->lx;
        key->ly = r->ly;
        key->rx = r->rx;
        key->ry = r->ry;
    }
}

static void test_anim_normalize(void) {
    printf("editores de animação: Normalize contra o Blender\n");
    int n = (int)(sizeof NORM_REF / sizeof NORM_REF[0]);
    for (int i = 0; i < n; i++) {
        const NormRefCase* rc = &NORM_REF[i];
        FCurve c;
        ae_curve_from_ref(&c, rc);
        float off = 0.0f;
        float fac = fcurve_normalization(&c, rc->preview ? FCURVE_NORM_PREVIEW : 0, (float)rc->ps, (float)rc->pe, &off);
        CHECK(ae_near(fac, rc->factor, 1e-4f) && ae_near(off, rc->offset, 1e-4f), "%s: fator %.6g (Blender %.6g), offset %.6g (%.6g)",
              rc->name, fac, rc->factor, off, rc->offset);
        fcurve_free(&c);
    }

    // The range goes to -1..1 and is centered: the drawn curve covers exactly [-1, 1].
    FCurve c;
    ae_curve_from_ref(&c, &NORM_REF[0]);
    float off, fac = fcurve_normalization(&c, 0, 0, 0, &off), lo = 1e9f, hi = -1e9f;
    for (float f = 1.0f; f <= 30.0f; f += 0.05f) {
        float y = (fcurve_eval(&c, f) + off) * fac;
        lo = fminf(lo, y);
        hi = fmaxf(hi, y);
    }
    CHECK(lo >= -1.001f && hi <= 1.001f && lo < -0.99f && hi > 0.99f, "curva normalizada em -1..1 (%.4f .. %.4f)", lo, hi);

    // Editing with Normalize on: a drag of dy in drawn units moves the key by dy / factor (the factor frozen while it
    // moves), so the key lands where the mouse is; after the edit the curve is normalized again.
    c.keys[1].select = KEY_SEL;
    float before = (c.keys[1].value + off) * fac, dy = 0.4f;
    fcurve_translate_selected(&c, 0.0f, dy / fac);
    float frozen_off, frozen = fcurve_normalization(&c, FCURVE_NORM_FREEZE, 0, 0, &frozen_off);
    CHECK(frozen == fac && frozen_off == off, "congelado durante o arraste (fator %.4f)", frozen);
    CHECK(ae_near((c.keys[1].value + frozen_off) * frozen, before + dy, 1e-5f), "a key segue o mouse: %.4f -> %.4f",
          before, (c.keys[1].value + frozen_off) * frozen);
    CHECK(ae_near(c.keys[1].value, 5.0f + dy / fac, 1e-5f), "valor de volta: %.4f", c.keys[1].value);
    float off2, fac2 = fcurve_normalization(&c, 0, 0, 0, &off2);
    CHECK(fac2 != fac, "recalculada depois da edição (%.4f -> %.4f)", fac, fac2);
    // A value read from the graph: y / factor - offset.
    float y = 0.25f, v = y / fac2 - off2;
    CHECK(ae_near((v + off2) * fac2, y, 1e-6f), "valor de um y do gráfico");
    fcurve_free(&c);

    // Never computed and frozen (Auto Normalization off from the start): Blender shows the curve as is.
    FCurve e;
    fcurve_init(&e, "", CH_LOC_Z, NULL);
    fcurve_insert(&e, 1, 3);
    fcurve_insert(&e, 9, 7);
    float eo = 5.0f, ef = fcurve_normalization(&e, FCURVE_NORM_FREEZE, 0, 0, &eo);
    CHECK(ef == 1.0f && eo == 0.0f, "nunca calculada: fator 1, offset 0");
    // An empty curve: no keys in range, nothing moves.
    FCurve z;
    fcurve_init(&z, "", CH_LOC_Z, NULL);
    float zo = 5.0f, zf = fcurve_normalization(&z, 0, 0, 0, &zo);
    CHECK(zf == 1.0f && zo == 0.0f, "curva vazia: fator 1, offset 0");
    fcurve_free(&e);
}

// An empty with location keys and an armature whose bones "Bone" and "hand.L" have location keys, both selected.
static void ae_scene(Scene* s, int* emp, int* arm) {
    scene_init_empty(s);
    *emp = scene_add_empty(s, v3(0, 0, 0));
    *arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[*arm]);
    armature_add_bone(a, "hand.L", v3(1, 0, 1), v3(1.5f, 0, 1));
    armature_update(a);
    for (int f = 1; f <= 21; f += 10) {
        s->objects[*emp].loc = v3((float)f, 0, 0);
        anim_key_object(s, *emp, (float)f, KEY_LOC, 0, 0);
        anim_key_bone(s, *arm, 0, (float)f, KEY_LOC, 0, 0);
        anim_key_bone(s, *arm, 1, (float)f, KEY_LOC, 0, 0);
    }
    for (int i = 0; i < s->object_count; i++) s->objects[i].selected = true;
}

static int ae_row(const AnimChannels* ch, int kind, int object, int bone, int channel) {
    for (int i = 0; i < ch->row_count; i++) {
        const AnimRow* r = &ch->rows[i];
        if (r->kind != kind || r->object != object || r->bone != bone) continue;
        if (kind == AROW_CURVE && r->curve->channel != channel) continue;
        return i;
    }
    return -1;
}

static int ae_selected_curves(const AnimChannels* ch) {
    int n = 0;
    for (int i = 0; i < ch->ref_count; i++) n += ch->refs[i].curve->select;
    return n;
}

static int ae_hidden_curves(const AnimChannels* ch) {
    int n = 0;
    for (int i = 0; i < ch->ref_count; i++) n += ch->refs[i].curve->hide;
    return n;
}

static void test_anim_channels(void) {
    printf("editores de animação: lista de canais (seleção, visibilidade, H / Shift+H / Alt+H)\n");
    Scene s;
    int emp, arm;
    ae_scene(&s, &emp, &arm);
    AnimFilter f = { true, 0, true, -1 };
    AnimChannels ch;
    anim_channels_init(&ch);
    anim_channels_build(&ch, &s, &f, true, false);
    // Summary, the empty (open) with 3 curves, the armature (open) with its two bones closed.
    CHECK(ch.ref_count == 9 && ch.row_count == 1 + 4 + 3, "linhas %d, curvas %d", ch.row_count, ch.ref_count);
    int bone_row = ae_row(&ch, AROW_BONE, arm, 0, 0);
    CHECK(bone_row >= 0 && !ch.rows[bone_row].expanded && ch.rows[bone_row].count == 3, "osso fechado com 3 curvas");
    anim_channels_toggle_expand(&ch, &ch.rows[bone_row]);
    anim_channels_build(&ch, &s, &f, true, false);
    CHECK(ch.row_count == 11, "osso aberto: %d linhas", ch.row_count);

    int ex = ae_row(&ch, AROW_CURVE, emp, -1, CH_LOC_X), ey = ae_row(&ch, AROW_CURVE, emp, -1, CH_LOC_Y);
    int ez = ae_row(&ch, AROW_CURVE, emp, -1, CH_LOC_Z), bx = ae_row(&ch, AROW_CURVE, arm, 0, CH_LOC_X);
    // Click: that curve only (and it becomes the active one).
    anim_channels_click(&ch, &s, ex, ACH_SELECT_REPLACE, false, true);
    CHECK(ae_selected_curves(&ch) == 1 && ch.rows[ex].curve->select && ch.active_curve == ch.rows[ex].curve, "clique: só a curva");
    // Ctrl+click toggles another one; twice gives it back.
    anim_channels_click(&ch, &s, bx, ACH_SELECT_INVERT, false, true);
    CHECK(ae_selected_curves(&ch) == 2 && ch.rows[bx].curve->select, "Ctrl+clique soma");
    anim_channels_click(&ch, &s, bx, ACH_SELECT_INVERT, false, true);
    CHECK(ae_selected_curves(&ch) == 1 && !ch.rows[bx].curve->select, "Ctrl+clique de novo tira");
    // Shift+click: from the active curve (X) to Z, every curve between.
    anim_channels_click(&ch, &s, ex, ACH_SELECT_REPLACE, false, true);
    anim_channels_click(&ch, &s, ez, ACH_SELECT_RANGE, false, true);
    CHECK(ae_selected_curves(&ch) == 3 && ch.rows[ey].curve->select && ch.active_curve == ch.rows[ex].curve,
          "Shift+clique: faixa X..Z (%d), ativa mantida", ae_selected_curves(&ch));
    // Ctrl+Shift+click on a bone row: its curves only.
    anim_channels_click(&ch, &s, bone_row, ACH_SELECT_CHILDREN, false, true);
    CHECK(ae_selected_curves(&ch) == 3 && ch.rows[bx].curve->select && !ch.rows[ex].curve->select &&
              anim_row_selected(&ch, &s, &ch.rows[bone_row]),
          "Ctrl+Shift+clique no osso: as curvas dele");
    // A bone row click selects the bone too unless the editor shows only the selected ones (map_bones).
    Armature* a = object_armature(&s, &s.objects[arm]);
    a->bones[1].select = true;
    anim_channels_click(&ch, &s, bone_row, ACH_SELECT_REPLACE, true, true);
    CHECK(ae_selected_curves(&ch) == 0 && a->bones[0].select && !a->bones[1].select && a->active == 0, "clique no osso seleciona o osso");
    // An object row selects the object (Object Mode only).
    int er = ae_row(&ch, AROW_OBJECT, emp, -1, 0);
    anim_channels_click(&ch, &s, er, ACH_SELECT_REPLACE, false, true);
    CHECK(s.objects[emp].selected && !s.objects[arm].selected && s.active == emp, "clique no objeto: só ele");
    s.objects[arm].selected = true;
    CHECK(!anim_channels_click(&ch, &s, er, ACH_SELECT_INVERT, false, false) && s.objects[emp].selected, "fora do Modo Objeto: nada");
    // Double-click: the keys of the channel's curves, the others deselected.
    fcurve_select_all(ch.rows[bx].curve, true);
    anim_channels_select_keys(&ch, &s, ey, false);
    CHECK(fcurve_has_selected(ch.rows[ey].curve) && !fcurve_has_selected(ch.rows[bx].curve) && ch.rows[ey].curve->select,
          "duplo clique: keys do canal");

    // Visibility: a row's checkbox sets its curves; an object row all of them.
    anim_row_set_visible(&ch, &ch.rows[er], false);
    CHECK(ae_hidden_curves(&ch) == 3 && !anim_row_visible(&ch, &ch.rows[er]) && !anim_row_visible(&ch, &ch.rows[ex]),
          "ocultar o objeto oculta as 3 curvas");
    anim_row_set_visible(&ch, &ch.rows[ex], true);
    CHECK(anim_row_visible(&ch, &ch.rows[er]) && ae_hidden_curves(&ch) == 2, "uma curva visível: o objeto também");
    anim_channels_reveal(&ch, false);
    // H: the selected curves hidden and deselected.
    anim_channels_select_all(&ch, 1);
    ch.rows[ex].curve->select = ch.rows[ey].curve->select = true;
    CHECK(anim_channels_hide(&ch, false) == 2 && ch.rows[ex].curve->hide && !ch.rows[ex].curve->select && ae_hidden_curves(&ch) == 2,
          "H oculta as selecionadas");
    // Alt+H: every hidden one back, selected; those already visible keep their selection.
    ch.rows[bx].curve->select = false;
    CHECK(anim_channels_reveal(&ch, true) == 2 && ae_hidden_curves(&ch) == 0 && ch.rows[ex].curve->select && !ch.rows[bx].curve->select,
          "Alt+H mostra e seleciona as ocultas");
    // Shift+H: only the selected one stays (the hidden selected ones come back).
    anim_channels_select_all(&ch, 1);
    ch.rows[bx].curve->select = true;
    ch.rows[ez].curve->hide = true;
    ch.rows[ez].curve->select = true;
    anim_channels_hide(&ch, true);
    CHECK(ae_hidden_curves(&ch) == ch.ref_count - 2 && !ch.rows[bx].curve->hide && !ch.rows[ez].curve->hide,
          "Shift+H deixa só as selecionadas (%d ocultas)", ae_hidden_curves(&ch));
    anim_channels_reveal(&ch, false);
    // Select all / invert and the box over rows.
    anim_channels_select_all(&ch, 0);
    CHECK(ae_selected_curves(&ch) == ch.ref_count && anim_row_selected(&ch, &s, &ch.rows[bone_row]), "A seleciona canais");
    anim_channels_select_all(&ch, 2);
    CHECK(ae_selected_curves(&ch) == 0, "Ctrl+I inverte");
    anim_channels_select_rows(&ch, ex, ez, 0);
    CHECK(ae_selected_curves(&ch) == 3 && ch.rows[ey].curve->select, "caixa nas linhas");
    anim_channels_select_rows(&ch, ey, ey, 2);
    CHECK(ae_selected_curves(&ch) == 2 && !ch.rows[ey].curve->select, "caixa com Ctrl tira");
    // X: the selected curves and those of a selected bone row leave their actions.
    anim_channels_select_all(&ch, 1);
    ch.rows[ex].curve->select = true;
    anim_channels_click(&ch, &s, bone_row, ACH_SELECT_INVERT, false, true); // the bone row too (Ctrl keeps the curve)
    Action* ea = scene_action(&s, s.objects[emp].layer_action[0]);
    Action* aa = scene_action(&s, s.objects[arm].layer_action[0]);
    int e_before = ea->curve_count, a_before = aa->curve_count;
    int removed = anim_channels_delete(&ch, &s);
    CHECK(removed == 4 && ea->curve_count == e_before - 1 && aa->curve_count == a_before - 3, "X exclui 4 canais (%d)", removed);
    anim_channels_build(&ch, &s, &f, true, false);
    CHECK(ch.ref_count == 5, "sobram 5 curvas (%d)", ch.ref_count);
    anim_channels_free(&ch);
    scene_clear(&s);
}

static void test_timeline_keys(void) {
    printf("editores de animação: seleção de keys da timeline, Substituir\n");
    Scene s;
    int emp, arm;
    ae_scene(&s, &emp, &arm);
    AnimFilter f = { true, 0, true, -1 };
    // Box over frames 5..15: the keys on 11 only; Shift adds, Ctrl removes.
    anim_keys_box(&s, &f, 5, 15, 0);
    CHECK(anim_keys_selected_count(&s, &f) == 9 && anim_keys_any_at(&s, &f, 11), "caixa: keys do quadro 11 (%d)",
          anim_keys_selected_count(&s, &f));
    anim_keys_box(&s, &f, 0, 2, 1);
    CHECK(anim_keys_selected_count(&s, &f) == 18, "Shift+caixa soma");
    anim_keys_box(&s, &f, 10, 12, 2);
    CHECK(anim_keys_selected_count(&s, &f) == 9, "Ctrl+caixa tira");
    // Select Left / Right of frame 11 (the frame itself belongs to both).
    anim_keys_select_side(&s, &f, 11, true, false);
    CHECK(anim_keys_selected_count(&s, &f) == 18, "à direita do 11: 11 e 21");
    anim_keys_select_side(&s, &f, 11, false, false);
    CHECK(anim_keys_selected_count(&s, &f) == 18, "à esquerda do 11: 1 e 11");
    anim_keys_select_side(&s, &f, 12, true, false);
    CHECK(anim_keys_selected_count(&s, &f) == 9, "à direita do 12: só 21");
    anim_keys_select_side(&s, &f, 0, false, true);
    CHECK(anim_keys_selected_count(&s, &f) == 9, "Shift mantém");
    // Click on a key, Shift on a selected one deselects it (timeline: anim_keys_box over that frame).
    anim_keys_select_at(&s, &f, 1, false);
    CHECK(anim_keys_selected_count(&s, &f) == 9, "clique: as keys do quadro");
    anim_keys_box(&s, &f, 0.99f, 1.01f, 2);
    CHECK(anim_keys_selected_count(&s, &f) == 0, "Shift+clique numa selecionada tira");
    // Only the selected objects (Only Keyframes from Selected Channels) unless the filter says otherwise.
    s.objects[arm].selected = false;
    anim_keys_select_all(&s, &f, 0);
    CHECK(anim_keys_selected_count(&s, &f) == 9, "só o objeto selecionado");
    AnimFilter all = f;
    all.selected_only = false;
    CHECK(anim_keys_selected_count(&s, &all) == 9, "todos os objetos: as do outro continuam fora");
    anim_keys_box(&s, &all, 0, 30, 0);
    CHECK(anim_keys_selected_count(&s, &all) == 27, "caixa em todos (%d)", anim_keys_selected_count(&s, &all));

    // Auto Keying Replace: only keys already on the frame change.
    s.objects[emp].loc = v3(5, 6, 7);
    CHECK(anim_key_object(&s, emp, 5, KEY_LOC, 0, KEYF_REPLACE) == 0, "Substituir: sem key no quadro 5, nada");
    CHECK(anim_key_object(&s, emp, 11, KEY_LOC, 0, KEYF_REPLACE) == 3, "Substituir: o quadro 11 muda");
    const Action* ea = scene_action(&s, s.objects[emp].layer_action[0]);
    const FCurve* cy = action_find_curve_c(ea, "", CH_LOC_Y, NULL);
    CHECK(cy && cy->count == 3 && fabsf(fcurve_eval(cy, 11) - 6.0f) < 1e-5f, "valor substituído");
    CHECK(anim_key_object(&s, emp, 11, KEY_SCALE, 0, KEYF_REPLACE) == 0 && !action_find_curve_c(ea, "", CH_SCALE_X, NULL),
          "Substituir não cria curvas");
    scene_clear(&s);

    // .tlend v25: the timeline options ("tlopts", only when not the defaults).
    Scene a, b;
    scene_init_empty(&a);
    a.keys_no_selonly = true;
    a.lock_frame_range = true;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_tlopts.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err), "v25: %s", err);
    CHECK(b.keys_no_selonly && b.lock_frame_range, "v25: opções da timeline");
    scene_clear(&b);
    a.keys_no_selonly = a.lock_frame_range = false;
    CHECK(scene_save_file(&a, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err), "v25 padrão: %s", err);
    CHECK(!b.keys_no_selonly && !b.lock_frame_range, "v25: padrões sem a linha");
    scene_clear(&a);
    scene_clear(&b);
    remove(path);
}

static void test_anim_editors_all(void) {
    test_anim_normalize();
    test_anim_channels();
    test_timeline_keys();
}
