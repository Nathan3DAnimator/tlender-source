// Scripts in Python (script.h, plan item M1b): the test script of the M1 group (makes a scene, changes it, renders and
// saves), errors that stay in the script, handlers, the interface registry, and the program without Python.

static void script_ctx(OpContext* c, Scene* s) {
    memset(c, 0, sizeof *c);
    c->scene = s;
}

static bool script_has(const ScriptResult* r, const char* text) { return r->output && strstr(r->output, text) != NULL; }

// Without Python: everything answers, nothing runs, nothing breaks. (Checked before the interpreter is loaded; in the
// run with TLENDER_PYTHON=none this is the whole test.)
static void test_script_without_python(void) {
    printf("script: sem o Python\n");
    static Scene s;
    scene_init_empty(&s);
    OpContext c;
    script_ctx(&c, &s);
    CHECK(!script_loaded() && script_python_version()[0] == '\0', "nada carregado antes de um script rodar");
    ScriptResult r;
    CHECK(script_event(&c, "frame_change", &r) && r.ok && !script_loaded(), "evento sem script: nada a fazer, nada carregado");
    CHECK(script_menu_count() == 0 && script_panel_count() == 0, "nenhum menu nem painel de script");
    CHECK(op_find("script.run") && op_find("script.exec") && op_find("file.save") && op_find("render.image"),
          "os operadores de script, arquivo e render estão no registro");
    char why[300] = "";
    if (!script_available(why, sizeof why)) {
        char err[300] = "";
        int code = op_call_line(&c, "script.exec code=\"x = 1\"", err, sizeof err);
        CHECK(code == OP_REFUSED && err[0], "sem Python o operador é recusado e diz por quê: %s", err);
        CHECK(!script_run(&c, "x = 1", "<t>", &r) && !r.ok && r.error[0] && !r.output, "script_run falha com o motivo");
        CHECK(op_call_line(&c, "object.add type=cube", err, sizeof err) == OP_DONE && s.object_count == 1,
              "o resto do programa segue funcionando");
        printf("  (sem Python: %s)\n", why);
    }
    scene_clear(&s);
}

static const char* const SCRIPT_M1 =
    "import tlender\n"
    "ops, data = tlender.ops, tlender.data\n"
    "ops.object.add(type='cube', name='Caixa')\n"
    "ops.object.add(type='light', z=4.0)\n"
    "ops.object.add(type='camera', y=-6.0, z=1.0)\n"
    "cam = data.objects[2]\n"
    "cam.rotation_euler = (1.4, 0.0, 0.0)\n"
    "ops.object.select(name='Caixa')\n"
    "ops.object.translate(x=0.5)\n"
    "ops.object.scale(x=1.5, y=1.5, z=0.5)\n"
    "box = data.objects['Caixa']\n"
    "assert abs(box.location[0] - 0.5) < 1e-6, box.location\n"
    "box.location = (0.0, 0.0, 0.25)\n"
    "data.scene.frame_current = 3\n"
    "print('objetos', int(data.scene.object_count), 'quadro', int(data.scene.frame_current))\n"
    "print(ops.render.image(path=OUT + '.png', samples=4, percent=10))\n"
    "print(ops.file.save(path=OUT + '.tlend'))\n";

static bool file_size_over(const char* path, long min) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n > min;
}

static void test_script_python(void) {
    char why[300] = "";
    if (!script_available(why, sizeof why)) {
        printf("script: sem Python nesta máquina, a parte que roda scripts foi pulada (%s)\n", why);
        return;
    }
    printf("script: Python embutido\n");
    static Scene s, back;
    scene_init_empty(&s);
    OpContext c;
    script_ctx(&c, &s);
    ScriptResult r;
    char err[300] = "";
    CHECK(script_init(err, sizeof err) && script_loaded(), "o interpretador carrega: %s", err);
    if (!script_loaded()) return;
    printf("  Python %s em %s\n", script_python_version(), script_python_dir());
    int major = 0, minor = 0;
    sscanf(script_python_version(), "%d.%d", &major, &minor);
    CHECK(major == 3 && minor >= 10, "versão 3.10 ou mais nova");

    // the M1 group's script: makes a scene, changes it, renders, saves
    char out[512], src[4096], png[540], tlend[540];
    const char* tmp = getenv("TEMP");
    snprintf(out, sizeof out, "%s/tlender_script_m1", tmp ? tmp : ".");
    for (char* q = out; *q; q++)
        if (*q == '\\') *q = '/';
    snprintf(png, sizeof png, "%s.png", out);
    snprintf(tlend, sizeof tlend, "%s.tlend", out);
    remove(png);
    remove(tlend);
    snprintf(src, sizeof src, "OUT = r'%s'\n%s", out, SCRIPT_M1);
    bool ok = script_run(&c, src, "<m1>", &r);
    CHECK(ok && r.ok, "o script do grupo M1 roda até o fim: %s", r.output ? r.output : r.error);
    CHECK(script_has(&r, "objetos 3 quadro 3"), "ele leu a cena que montou (3 objetos, quadro 3)");
    CHECK(s.object_count == 3 && !strcmp(s.objects[0].name, "Caixa") && fabsf(s.objects[0].loc.z - 0.25f) < 1e-6f &&
          fabsf(s.objects[0].scale.x - 1.5f) < 1e-6f && fabsf(s.objects[2].rot.x - 1.4f) < 1e-5f && s.frame_current == 3,
          "a cena ficou como o script pediu (posição, escala, rotação da câmera, quadro)");
    CHECK(file_size_over(png, 200), "o render saiu em PNG");
    CHECK(file_size_over(tlend, 200), "a cena foi salva");
    script_result_free(&r);
    scene_init_empty(&back);
    char lerr[200] = "";
    CHECK(scene_load_file(&back, NULL, tlend, lerr, sizeof lerr) && back.object_count == 3 && !strcmp(back.objects[0].name, "Caixa"),
          "o arquivo salvo pelo script abre com os 3 objetos: %s", lerr);
    scene_clear(&back);

    // errors stay in the script
    int before = s.object_count;
    ok = script_run(&c, "import tlender\ntlender.ops.object.add(type='cube')\nprint('antes')\nnao_existe()\nprint('depois')\n", "<erro>", &r);
    CHECK(!ok && !r.ok && script_has(&r, "antes") && !script_has(&r, "depois") && strstr(r.error, "NameError") && script_has(&r, "line 4"),
          "erro no script: para ali, com o traceback e a linha (%s)", r.error);
    CHECK(s.object_count == before + 1, "o que o script fez antes do erro fica (e pode ser desfeito)");
    script_result_free(&r);
    ok = script_run(&c, "def f(:\n  pass\n", "<sintaxe>", &r);
    CHECK(!ok && strstr(r.error, "SyntaxError"), "erro de sintaxe: %s", r.error);
    script_result_free(&r);
    ok = script_run(&c, "import tlender\ntlender.ops.object.nao_existe()\n", "<op>", &r);
    CHECK(!ok && strstr(r.error, "OpError"), "operador desconhecido vira exceção: %s", r.error);
    script_result_free(&r);
    ok = script_run(&c, "import tlender\ntry:\n    tlender.ops.object.add(tipo='x')\nexcept tlender.OpError as e:\n    print('pego', e)\n", "<op2>", &r);
    CHECK(ok && script_has(&r, "pego"), "a exceção de um operador pode ser tratada pelo script");
    script_result_free(&r);
    ok = script_run(&c, "import tlender\nprint(tlender.data.objects[0].nao_tem)\n", "<attr>", &r);
    CHECK(!ok && strstr(r.error, "AttributeError"), "propriedade que não existe: %s", r.error);
    script_result_free(&r);
    ok = script_run(&c, "import sys\nsys.exit(3)\n", "<exit>", &r);
    CHECK(ok, "sys.exit termina o script, não o programa");
    script_result_free(&r);
    ok = script_run(&c, "raise SystemError('grave')\n", "<grave>", &r);
    CHECK(!ok && strstr(r.error, "SystemError"), "exceção qualquer fica no script");
    script_result_free(&r);
    script_set_time_limit(0.4);
    double t0 = tl_time_seconds();
    ok = script_run(&c, "while True:\n    pass\n", "<laco>", &r);
    double dt = tl_time_seconds() - t0;
    CHECK(!ok && strstr(r.error, "KeyboardInterrupt") && dt < 5.0, "laço sem fim é interrompido pelo limite de tempo (%.2f s)", dt);
    script_result_free(&r);
    script_set_time_limit(0);
    ok = script_run(&c, "print('de novo')\n", "<depois>", &r);
    CHECK(ok && script_has(&r, "de novo"), "depois de erros e da interrupção o interpretador segue bom");
    script_result_free(&r);

    // operators and data from Python
    ok = script_run(&c,
                    "import tlender\n"
                    "ids = [o[0] for o in tlender.ops.list()]\n"
                    "assert 'object.add' in ids and 'GROUP' in ids and 'script.run' in ids, len(ids)\n"
                    "assert 'location' in ' '.join(tlender.data.properties('objects'))\n"
                    "assert tlender.data.get('objects[0].name') == 'Caixa'\n"
                    "tlender.data.objects[0].name = 'Bloco'\n"
                    "tlender.ops.call('object.select_all action=select')\n"
                    "print(len(ids) > 500, tlender.data.objects['Bloco'].select)\n",
                    "<api>", &r);
    CHECK(ok && script_has(&r, "True True") && !strcmp(s.objects[0].name, "Bloco"), "lista de operadores, propriedades e escrita por atribuição: %s",
          r.output ? r.output : r.error);
    script_result_free(&r);

    // handlers
    ok = script_run(&c,
                    "import tlender\n"
                    "log = []\n"
                    "tlender.handlers.frame_change.append(lambda: log.append('f%d' % tlender.data.scene.frame_current))\n"
                    "tlender.handlers.save_post.append(lambda: print('salvou'))\n"
                    "def ruim():\n    raise ValueError('handler ruim')\n"
                    "tlender.handlers.load_post.append(ruim)\n"
                    "tlender.ops.scene.frame_set(frame=7)\n"
                    "print(log)\n",
                    "<handlers>", &r);
    CHECK(ok && script_has(&r, "['f7']"), "handler de quadro chamado quando o quadro muda: %s", r.output ? r.output : r.error);
    script_result_free(&r);
    CHECK(script_event(&c, "save_post", &r) && script_has(&r, "salvou"), "handler de salvar chamado pelo programa");
    script_result_free(&r);
    CHECK(!script_event(&c, "load_post", &r) && strstr(r.error, "ValueError"), "handler com erro: o erro volta como texto (%s)", r.error);
    script_result_free(&r);

    // interface: menu items and panels
    ok = script_run(&c,
                    "import tlender\n"
                    "tlender.ui.menu_add('Cubo novo', lambda: tlender.ops.object.add(type='cube', name='DoMenu'))\n"
                    "p = tlender.ui.panel('Meu painel')\n"
                    "p.label('Olá').operator('object.add type=cube', 'Cubo').prop('scene.frame_current', 'Quadro')\n"
                    "p.button('Diz', lambda: print('apertou'))\n"
                    "try:\n    p.operator('nao.existe')\nexcept RuntimeError as e:\n    print('recusado')\n",
                    "<ui>", &r);
    CHECK(ok && script_has(&r, "recusado"), "menu e painel registrados; operador desconhecido no painel é recusado: %s",
          r.output ? r.output : r.error);
    script_result_free(&r);
    const ScriptPanel* pn = script_panel(0);
    CHECK(script_menu_count() == 1 && !strcmp(script_menu_label(0), "Cubo novo") && script_panel_count() == 1 && pn &&
          pn->row_count == 4 && pn->rows[0].kind == SCRIPT_ROW_LABEL && pn->rows[1].kind == SCRIPT_ROW_OPERATOR &&
          !strcmp(pn->rows[1].text, "object.add type=cube") && pn->rows[2].kind == SCRIPT_ROW_PROP && pn->rows[3].kind == SCRIPT_ROW_BUTTON,
          "o registro tem 1 item de menu e 1 painel com 4 linhas");
    before = s.object_count;
    CHECK(script_menu_invoke(&c, 0, &r) && s.object_count == before + 1 && !strcmp(s.objects[before].name, "DoMenu"),
          "o item do menu chama a função do script");
    script_result_free(&r);
    CHECK(pn && script_callback(&c, pn->rows[3].callback, &r) && script_has(&r, "apertou"), "o botão do painel chama a função do script");
    script_result_free(&r);
    ok = script_run(&c, "import tlender\ntlender.ui.clear()\n", "<limpa>", &r);
    CHECK(ok && script_menu_count() == 0 && script_panel_count() == 0, "ui.clear tira tudo");
    script_result_free(&r);

    // through the operators (as the command line and the search do), and a file
    char path[540];
    snprintf(path, sizeof path, "%s.py", out);
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        fputs("\xEF\xBB\xBFimport tlender\ntlender.ops.object.add(type='cube', name='DoArquivo')\nprint('feito ção')\n", f);
        fclose(f);
    }
    char line[640];
    snprintf(line, sizeof line, "script.run path=\"%s\"", path);
    before = s.object_count;
    int code = op_call_line(&c, line, err, sizeof err);
    CHECK(code == OP_DONE && s.object_count == before + 1 && !strcmp(c.message, "feito ção"), "script.run roda um arquivo (com BOM e acentos): %s%s",
          err, c.message);
    code = op_call_line(&c, "script.exec code=\"1/0\"", err, sizeof err);
    CHECK(code == OP_REFUSED && strstr(err, "ZeroDivisionError"), "script.exec com erro: recusado com a exceção (%s)", err);
    code = op_call_line(&c, "script.run path=\"nao/existe.py\"", err, sizeof err);
    CHECK(code == OP_REFUSED && err[0], "arquivo que não existe: %s", err);
    remove(path);
    remove(png);
    remove(tlend);

    // many runs: nothing piles up in the interpreter (objects alive before and after)
    ok = script_run(&c, "import gc\ngc.collect()\nprint(len(gc.get_objects()))\n", "<gc>", &r);
    long alive0 = ok && r.output ? atol(r.output) : 0;
    script_result_free(&r);
    for (int i = 0; i < 200; i++) {
        script_run(&c, "import tlender\nx = [tlender.data.objects[0].location for _ in range(50)]\ntlender.ui.panel('P').label('a')\ntlender.ui.clear()\n", "<rep>", &r);
        script_result_free(&r);
    }
    ok = script_run(&c, "import gc\ngc.collect()\nprint(len(gc.get_objects()))\n", "<gc>", &r);
    long alive1 = ok && r.output ? atol(r.output) : 0;
    script_result_free(&r);
    CHECK(alive0 > 0 && alive1 - alive0 < 200, "200 execuções não acumulam objetos no interpretador (%ld -> %ld)", alive0, alive1);
    scene_clear(&s);
}

static void test_script_all(void) {
    test_script_without_python();
    test_script_python();
}
