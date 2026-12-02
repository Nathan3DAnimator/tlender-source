#include "examples.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "platform_files.h"
#include "updater.h"

static const ExampleProject k_examples[] = {
    { "mug", "caneca.tlend", N_("Exemplo: caneca"),
      N_("Uma caneca com material, luz e câmera. Abre sem nome: use Salvar como para guardar a sua cópia.") },
    { "bounce", "bola_quicando.tlend", N_("Exemplo: bola quicando"),
      N_("Um ciclo de animação de 24 quadros que se repete. Abre sem nome: use Salvar como para guardar a sua cópia.") },
};

int examples_count(void) { return (int)(sizeof k_examples / sizeof k_examples[0]); }

const ExampleProject* examples_get(int index) {
    return index >= 0 && index < examples_count() ? &k_examples[index] : NULL;
}

const ExampleProject* examples_find(const char* id) {
    for (int i = 0; id && i < examples_count(); i++)
        if (!strcmp(k_examples[i].id, id)) return &k_examples[i];
    return NULL;
}

bool examples_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_DATA_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s/examples", env);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    char exe[1024];
    if (update_exe_dir(exe, sizeof exe)) {
        snprintf(out, cap, "%s/data/examples", exe);
        if (tl_file_stat(out, NULL, NULL, NULL)) return true;
    }
    return false;
}

bool examples_path(const char* id, char* out, size_t cap) {
    const ExampleProject* e = examples_find(id);
    char dir[1100];
    if (!e || !examples_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/%s", dir, e->file);
    return tl_file_stat(out, NULL, NULL, NULL);
}

static char path_char(char c) {
    if (c == '\\') return '/';
#ifdef _WIN32
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
#endif
    return c;
}

bool examples_inside(const char* dir, const char* path) {
    if (!dir || !dir[0] || !path) return false;
    size_t i = 0;
    for (; dir[i]; i++)
        if (!path[i] || path_char(dir[i]) != path_char(path[i])) return false;
    return path_char(path[i]) == '/' && path[i + 1] != '\0';
}
