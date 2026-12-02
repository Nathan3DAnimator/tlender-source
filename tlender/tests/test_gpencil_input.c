// The ring behind platform_pointer_* (pointer_queue.c; test mode gpencil-entrada). Included by test_gpencil.c.
#include "pointer_queue.h"

static PlatformPointerSample gpt_ptr(int i) {
    PlatformPointerSample p = { (float)i, (float)(2 * i), 0.5f, PLATFORM_PTR_PEN, 0, 0, 0.001 * (double)i };
    return p;
}

#ifdef _WIN32
bool test_pointer_win(PlatformPointerSample* real, int* n_real, PlatformPointerSample* again, int* n_again, int cap);
// The Windows hook records a mouse drag in client pixels and skips the mouse messages made from a pen or a finger
static void test_gpencil_input_win32(void) {
    static PlatformPointerSample a[64], b[64];
    int na = 0, nb = 0;
    if (!test_pointer_win(a, &na, b, &nb, 64)) {
        printf("    sem janela: gancho do Windows não testado\n");
        return;
    }
    static const float want[5][2] = { { 10, 20 }, { 30, 40 }, { -5, -7 }, { 50, 60 }, { 70, 80 } };
    int wrong = 0;
    for (int i = 0; i < na && i < 5; i++)
        wrong += a[i].x != want[i][0] || a[i].y != want[i][1] || a[i].kind != PLATFORM_PTR_MOUSE || a[i].pressure != -1.0f;
    CHECK(na == 5 && !wrong && a[0].flags == PLATFORM_PTR_DOWN && a[4].flags == PLATFORM_PTR_UP,
          "gancho do Windows: %d amostras, %d erradas", na, wrong);
    CHECK(nb == na && !memcmp(a, b, sizeof a[0] * (size_t)na), "mouse promovido de caneta/toque não é gravado: %d", nb);
}
#endif

static void test_gpencil_input(void) {
    printf("grease pencil: amostras da entrada (anel)\n");
    static PointerQueue q;
    static PlatformPointerSample out[2100];
    ptrq_reset(&q);
    CHECK(!ptrq_begin(&q) && ptrq_take(&q, out, 16) == 0, "sem contato: begin false");
    ptrq_move(&q, gpt_ptr(1));
    ptrq_up(&q, gpt_ptr(2), false);
    CHECK(q.head == 0 && !ptrq_begin(&q), "movimento e soltura fora de um contato não entram");

    // 1000 samples taken in 16 reads: all of them, in order, once
    ptrq_down(&q, gpt_ptr(0));
    CHECK(ptrq_begin(&q), "begin");
    int pushed = 1, got = 0, wrong = 0;
    for (int read = 0; read < 16; read++) {
        int upto = (read + 1) * 1000 / 16;
        for (; pushed < upto; pushed++) {
            if (pushed == 999) ptrq_up(&q, gpt_ptr(pushed), false);
            else ptrq_move(&q, gpt_ptr(pushed));
        }
        int n = ptrq_take(&q, out, 64);
        for (int i = 0; i < n; i++, got++) {
            uint8_t flags = got == 0 ? PLATFORM_PTR_DOWN : got == 999 ? PLATFORM_PTR_UP : 0;
            wrong += out[i].x != (float)got || out[i].y != (float)(2 * got) || out[i].flags != flags;
        }
    }
    CHECK(got == 1000 && !wrong && q.dropped == 0, "1000 em 16 leituras: %d (%d fora de ordem)", got, wrong);
    CHECK(ptrq_take(&q, out, 64) == 0, "depois do UP: nada");
    ptrq_end(&q);

    // an exact repeat of the last sample is dropped; a down over an open contact closes it with UP | CANCEL
    ptrq_reset(&q);
    ptrq_down(&q, gpt_ptr(0));
    ptrq_begin(&q);
    ptrq_move(&q, gpt_ptr(1));
    ptrq_move(&q, gpt_ptr(1));
    ptrq_down(&q, gpt_ptr(50)); // a later contact while this one is read
    ptrq_move(&q, gpt_ptr(51));
    int n = ptrq_take(&q, out, 64);
    CHECK(n == 3 && out[1].x == 1.0f && out[2].x == 1.0f && out[2].flags == (PLATFORM_PTR_UP | PLATFORM_PTR_CANCEL),
          "repetida some e o contato aberto é cancelado: %d", n);
    CHECK(ptrq_take(&q, out, 64) == 0, "o contato novo não aparece para este leitor");
    ptrq_end(&q);
    CHECK(ptrq_take(&q, out, 64) == 0, "sem leitor: nada");
    CHECK(ptrq_begin(&q) && ptrq_take(&q, out, 64) == 2 && out[0].x == 50.0f && out[0].flags == PLATFORM_PTR_DOWN,
          "begin pega o último contato");
    ptrq_up(&q, gpt_ptr(52), true);
    CHECK(ptrq_take(&q, out, 64) == 1 && out[0].flags == (PLATFORM_PTR_UP | PLATFORM_PTR_CANCEL), "cancelado");
    ptrq_end(&q);

    // 2000 samples with no read: 976 lost, the reading goes on from the oldest kept
    ptrq_reset(&q);
    ptrq_down(&q, gpt_ptr(0));
    ptrq_begin(&q);
    for (int i = 1; i < 2000; i++) ptrq_move(&q, gpt_ptr(i));
    n = ptrq_take(&q, out, 2100);
    wrong = 0;
    for (int i = 0; i < n; i++) wrong += out[i].x != (float)(976 + i);
    CHECK(q.dropped == 976 && n == PTRQ_CAP && !wrong, "perdidas %u, lidas %d a partir de %g", q.dropped, n, n ? out[0].x : -1);
    ptrq_end(&q);
    CHECK(!ptrq_begin(&q), "o DOWN saiu do anel: begin false");

    // the reader's UP overwritten by a later contact: it never sees that contact
    ptrq_reset(&q);
    ptrq_down(&q, gpt_ptr(0));
    ptrq_begin(&q);
    ptrq_up(&q, gpt_ptr(1), false);
    ptrq_down(&q, gpt_ptr(100));
    for (int i = 0; i < 1500; i++) ptrq_move(&q, gpt_ptr(101 + i));
    CHECK(ptrq_take(&q, out, 2100) == 0 && q.dropped == 2, "UP sobrescrito: o leitor para (%u)", q.dropped);
    ptrq_end(&q);

    // Windows' histories: newest first, windows of 64 overlapping by 48 give the original sequence
    ptrq_reset(&q);
    ptrq_down(&q, gpt_ptr(0));
    ptrq_begin(&q);
    got = 0, wrong = 0;
    int added = 0;
    static PlatformPointerSample hist[64];
    for (int newest = 16; newest <= 960; newest += 16) {
        int count = 0;
        for (int i = newest; i >= 1 && count < 64; i--) hist[count++] = gpt_ptr(i);
        added += ptrq_move_history(&q, hist, count);
        int m = ptrq_take(&q, out, 2100);
        for (int i = 0; i < m; i++, got++) wrong += out[i].x != (float)got;
    }
    CHECK(added == 960 && got == 961 && !wrong, "histórico: %d entraram, %d lidas, %d fora", added, got, wrong);
    CHECK(ptrq_move_history(&q, hist, 64) == 0, "o mesmo histórico de novo não entra");
    ptrq_up(&q, gpt_ptr(961), false);
    CHECK(ptrq_move_history(&q, hist, 64) == 0, "sem contato aberto o histórico não entra");
    ptrq_end(&q);
#ifdef _WIN32
    test_gpencil_input_win32();
#endif
}
