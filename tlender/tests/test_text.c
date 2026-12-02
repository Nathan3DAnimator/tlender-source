// The Text Editor's and the Console's parts that need no window (plan item M1c): the syntax colors of Python, the
// texts (new, open, edit, save, run), the console's lines and history, and the console and completion in Python.

static int text_kind_at(const PySpan* sp, int n, int byte) {
    for (int i = 0; i < n; i++)
        if (byte >= sp[i].start && byte < sp[i].start + sp[i].len) return sp[i].kind;
    return -1;
}

static void test_text_syntax(void) {
    printf("texto: cores de sintaxe do Python\n");
    PySpan sp[64];
    int st = PYS_STATE_NONE;
    const char* l = "def soma(a, b):  # junta";
    int n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    int total = 0;
    for (int i = 0; i < n; i++) total += sp[i].len;
    CHECK(total == (int)strlen(l) && sp[0].start == 0, "os trechos cobrem a linha inteira, em ordem");
    CHECK(text_kind_at(sp, n, 0) == PYS_KEYWORD && text_kind_at(sp, n, 4) == PYS_DEFNAME && text_kind_at(sp, n, 9) == PYS_PLAIN &&
          text_kind_at(sp, n, 18) == PYS_COMMENT && st == PYS_STATE_NONE,
          "def, o nome da função, os argumentos e o comentário");
    l = "x = print('a # b', 3.5e-2, 0x1F, None) if ok else \"\"";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    CHECK(text_kind_at(sp, n, 4) == PYS_BUILTIN && text_kind_at(sp, n, 12) == PYS_STRING && text_kind_at(sp, n, 20) == PYS_NUMBER &&
          text_kind_at(sp, n, 28) == PYS_NUMBER && text_kind_at(sp, n, 33) == PYS_BUILTIN && text_kind_at(sp, n, 39) == PYS_KEYWORD &&
          text_kind_at(sp, n, 50) == PYS_STRING,
          "builtin, texto com # dentro, números, None, if / else, texto vazio");
    l = "obj.print = f\"{a}\" + r'\\d'";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    CHECK(text_kind_at(sp, n, 4) == PYS_PLAIN && text_kind_at(sp, n, 12) == PYS_STRING && text_kind_at(sp, n, 21) == PYS_STRING,
          "um atributo com nome de builtin fica comum; prefixos f e r entram no texto");
    // a triple-quoted string over three lines
    st = PYS_STATE_NONE;
    l = "s = \"\"\"primeira";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    bool open = st == PYS_IN_TRIPLE_DOUBLE && text_kind_at(sp, n, 0) == PYS_PLAIN && text_kind_at(sp, n, 8) == PYS_STRING;
    l = "def nao_e_codigo():";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    bool mid = st == PYS_IN_TRIPLE_DOUBLE && n == 1 && sp[0].kind == PYS_STRING;
    l = "fim\"\"\" + 1";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    CHECK(open && mid && st == PYS_STATE_NONE && text_kind_at(sp, n, 0) == PYS_STRING && text_kind_at(sp, n, 9) == PYS_NUMBER,
          "texto de três aspas atravessa as linhas e termina");
    l = "    @decorador.x";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    CHECK(text_kind_at(sp, n, 4) == PYS_DECORATOR && text_kind_at(sp, n, 15) == PYS_DECORATOR, "decorador");
    n = py_syntax_line("", 0, &st, sp, 64);
    CHECK(n == 0, "linha vazia: nenhum trecho");
    l = "a = 'sem fim";
    n = py_syntax_line(l, (int)strlen(l), &st, sp, 64);
    CHECK(st == PYS_STATE_NONE && text_kind_at(sp, n, 11) == PYS_STRING, "aspa sem fechar: o texto vai até o fim da linha e não vaza");
    CHECK(py_word_start("x = tlender.ops.obj", 19) == 4 && py_word_start("abc", 3) == 0 && py_word_start("a (", 3) == 3,
          "a palavra antes do cursor (com os pontos)");
}

static void test_text_docs(void) {
    printf("texto: os textos (novo, editar, salvar, abrir, fechar)\n");
    text_doc_close_all();
    CHECK(text_doc_count() == 0 && text_doc_active() == -1, "nenhum texto no começo");
    int a = text_doc_new(NULL), b = text_doc_new(NULL);
    CHECK(a >= 0 && b >= 0 && a != b && strcmp(text_doc_at(a)->name, text_doc_at(b)->name) != 0 && text_doc_active() == b,
          "dois textos novos com nomes diferentes; o último fica ativo");
    CHECK(text_doc_set(a, "x = 1\ny = 2\n\nz = 3") && text_doc_at(a)->dirty && text_doc_line_count(text_doc_at(a)) == 4, "texto posto: 4 linhas, marcado como alterado");
    int line, col;
    text_doc_line_col(text_doc_at(a), 8, &line, &col);
    CHECK(line == 1 && col == 2, "linha e coluna de uma posição (%d, %d)", line, col);
    char err[400] = "";
    CHECK(!text_doc_save(a, NULL, err, sizeof err) && err[0], "salvar sem caminho é recusado: %s", err);
    char path[512];
    const char* tmp = getenv("TEMP");
    snprintf(path, sizeof path, "%s/tlender_text_test.py", tmp ? tmp : ".");
    CHECK(text_doc_save(a, path, err, sizeof err) && !text_doc_at(a)->dirty && !strcmp(text_doc_at(a)->name, "tlender_text_test.py"),
          "salvo: deixa de estar alterado e ganha o nome do arquivo");
    text_doc_close(a);
    CHECK(text_doc_count() == 1 && text_doc_active() == b, "fechado: o outro fica ativo");
    FILE* f = tl_fopen(path, "wb");
    if (f) {
        fputs("\xEF\xBB\xBF" "a = 1\r\nb = 'ção'\r\n", f);
        fclose(f);
    }
    int o = text_doc_open(path, err, sizeof err);
    CHECK(o >= 0 && !strcmp(text_doc_at(o)->buf, "a = 1\nb = 'ção'\n") && !text_doc_at(o)->dirty, "abrir: sem BOM e sem \\r, com os acentos");
    CHECK(text_doc_open(path, err, sizeof err) == o && text_doc_count() == 2, "abrir o mesmo arquivo de novo dá o mesmo texto");
    CHECK(text_doc_open("nao/existe.py", err, sizeof err) < 0 && err[0], "arquivo que não existe: %s", err);
    // the field grows the buffer and edits in place
    TextDoc* d = text_doc_at(o);
    unsigned rev = d->revision;
    CHECK(text_doc_reserve(d, 5000) && d->cap >= 5000, "o buffer cresce");
    strcat(d->buf, "c = 3\n");
    text_doc_touched(d, strlen(d->buf));
    CHECK(d->dirty && d->revision == rev + 1 && text_doc_line_count(d) == 4, "edição no lugar: alterado, revisão nova");
    // through the operators
    static Scene s;
    scene_init_empty(&s);
    OpContext c;
    memset(&c, 0, sizeof c);
    c.scene = &s;
    char line_buf[700];
    CHECK(op_call_line(&c, "text.new name=Rascunho", err, sizeof err) == OP_NOTHING && !strcmp(c.message, "Rascunho") && text_doc_count() == 3,
          "text.new cria um texto com nome");
    CHECK(op_call_line(&c, "text.save", err, sizeof err) == OP_REFUSED, "text.save sem caminho num texto novo é recusado");
    snprintf(line_buf, sizeof line_buf, "text.open path=\"%s\"", path);
    CHECK(op_call_line(&c, line_buf, err, sizeof err) == OP_NOTHING && text_doc_active() == o, "text.open ativa o texto do arquivo");
    CHECK(op_call_line(&c, "text.save", err, sizeof err) == OP_NOTHING && !text_doc_at(o)->dirty, "text.save grava o texto ativo");
    char why[300];
    if (script_available(why, sizeof why)) {
        text_doc_set(o, "import tlender\ntlender.ops.object.add(type='cube', name='DoTexto')\nprint('rodou')\n");
        CHECK(op_call_line(&c, "text.run", err, sizeof err) == OP_DONE && s.object_count == 1 && !strcmp(c.message, "rodou"),
              "text.run executa o texto ativo como script: %s%s", err, c.message);
        text_doc_set(o, "x = 1\nraise ValueError('linha dois')\n");
        CHECK(op_call_line(&c, "text.run", err, sizeof err) == OP_REFUSED && strstr(err, "ValueError") && strstr(script_last_output(), "line 2"),
              "erro no texto: recusado com a exceção e a linha (%s)", err);
    } else {
        CHECK(op_call_line(&c, "text.run", err, sizeof err) == OP_REFUSED && err[0], "sem Python, text.run é recusado e diz por quê");
    }
    remove(path);
    text_doc_close_all();
    CHECK(op_call_line(&c, "text.run", err, sizeof err) == OP_REFUSED, "sem texto aberto, text.run é recusado");
    scene_clear(&s);
}

static void test_text_console(void) {
    printf("texto: console (linhas, histórico, Python)\n");
    console_clear();
    console_add(CONSOLE_INPUT, "1 + 1", false);
    console_add(CONSOLE_OUTPUT, "2\n", false);
    console_add(CONSOLE_ERROR, "Traceback\n  File x\nNameError: y\n", false);
    CHECK(console_line_count() == 5 && console_line(0)->kind == CONSOLE_INPUT && !strcmp(console_line(1)->text, "2") &&
          console_line(4)->kind == CONSOLE_ERROR && !strcmp(console_line(4)->text, "NameError: y"),
          "uma entrada por linha; a quebra do fim não cria linha vazia");
    unsigned rev = console_revision();
    for (int i = 0; i < CONSOLE_LINES_MAX + 10; i++) console_add(CONSOLE_OUTPUT, "x", false);
    CHECK(console_line_count() == CONSOLE_LINES_MAX && console_revision() != rev && !strcmp(console_line(0)->text, "x"),
          "o limite de linhas tira as mais antigas");
    console_clear();
    CHECK(console_line_count() == 0, "limpar");
    console_history_add("a = 1");
    console_history_add("a = 1");
    console_history_add("");
    console_history_add("b = 2");
    CHECK(console_history_count() == 2 && !strcmp(console_history(1), "b = 2") && !strcmp(console_history(2), "a = 1") && !console_history(3),
          "histórico: sem linha vazia nem repetida, a última primeiro");

    char why[300];
    if (!script_available(why, sizeof why)) {
        printf("  (sem Python: a parte do console que roda foi pulada)\n");
        return;
    }
    static Scene s;
    scene_init_empty(&s);
    OpContext c;
    memset(&c, 0, sizeof c);
    c.scene = &s;
    ScriptResult r;
    bool more = true;
    script_console_reset();
    CHECK(script_console(&c, "valor = 6 * 7", &r, &more) && !more && !r.output, "uma atribuição não imprime nada");
    script_result_free(&r);
    CHECK(script_console(&c, "valor", &r, &more) && r.output && !strcmp(r.output, "42\n"), "uma expressão mostra o valor, com a variável da linha anterior");
    script_result_free(&r);
    CHECK(script_console(&c, "tlender.ops.object.add(type='cube', name='DoConsole')", &r, &more) && s.object_count == 1 && r.output &&
          strstr(r.output, "DoConsole"), "o módulo tlender já está no console: %s", r.output ? r.output : r.error);
    script_result_free(&r);
    bool m1 = false, m2 = false, m3 = true;
    bool ok = script_console(&c, "for i in range(3):", &r, &m1);
    script_result_free(&r);
    ok = ok && script_console(&c, "    print(i * 2)", &r, &m2);
    script_result_free(&r);
    ok = ok && script_console(&c, "", &r, &m3);
    CHECK(ok && m1 && m2 && !m3 && r.output && !strcmp(r.output, "0\n2\n4\n"), "um bloco continua nas linhas seguintes e roda na linha vazia");
    script_result_free(&r);
    CHECK(!script_console(&c, "nao_existe", &r, &more) && strstr(r.error, "NameError"), "erro no console: %s", r.error);
    script_result_free(&r);
    CHECK(!script_console(&c, "x = = 1", &r, &more) && strstr(r.error, "SyntaxError") && !more, "erro de sintaxe no console");
    script_result_free(&r);
    CHECK(script_console(&c, "valor + 1", &r, &more) && r.output && !strcmp(r.output, "43\n"), "depois dos erros o console segue com as variáveis");
    script_result_free(&r);
    // completion
    char out[4096];
    int n = script_complete(&c, "tlender.ops.obj", out, sizeof out);
    CHECK(n == 1 && !strcmp(out, "tlender.ops.object"), "completar um grupo de operadores: %s", out);
    n = script_complete(&c, "tlender.ops.object.tr", out, sizeof out);
    CHECK(n == 1 && !strcmp(out, "tlender.ops.object.translate"), "completar um operador: %s", out);
    n = script_complete(&c, "tlender.data.objects[0].loc", out, sizeof out);
    CHECK(n == 1 && !strcmp(out, "tlender.data.objects[0].location"), "completar uma propriedade dos dados: %s", out);
    n = script_complete(&c, "tlender.data.", out, sizeof out);
    CHECK(n >= 6 && strstr(out, "tlender.data.objects") && strstr(out, "tlender.data.scene"), "as coleções dos dados (%d)", n);
    n = script_complete(&c, "val", out, sizeof out);
    CHECK(n >= 1 && strstr(out, "valor"), "completar uma variável do console: %s", out);
    n = script_complete(&c, "zzz_nada", out, sizeof out);
    CHECK(n == 0 && out[0] == '\0', "nada para completar");
    script_console_reset();
    CHECK(!script_console(&c, "valor", &r, &more) && strstr(r.error, "NameError"), "reiniciar esquece as variáveis");
    script_result_free(&r);
    scene_clear(&s);
}

static void test_text_all(void) {
    test_text_syntax();
    test_text_docs();
    test_text_console();
}
