// Geradores, procedurais e filtros das camadas de textura (os do Substance Painter): funções puras sobre imagens
// float, sem UI. Contrato da onda de texturização: implementado pela sessão "baker" (texgen*.c), usado pela "texturing".
#pragma once
// The calling thread's texgen loops run on n threads of their own at low priority (0: the shared pool, the default).
// A background evaluation (texgraph's live images) uses it so the main thread keeps the pool.
void texgen_private_threads(int n);
#include "meshmaps.h"

typedef enum TexGenKind {
    TEXGEN_GENERATOR,  // máscara a partir dos mapas da malha (desgaste de borda, sujeira, poeira, ferrugem, gradiente 3D...)
    TEXGEN_PROCEDURAL, // textura procedural em UV ou triplanar (ruídos, grunges, padrões, gradientes, tecido...)
    TEXGEN_FILTER,     // imagem -> imagem (desfoque, nitidez, HSL, níveis, warp, slope blur, MatFX...)
} TexGenKind;

typedef enum TexGenParamType { TGP_FLOAT, TGP_INT, TGP_BOOL, TGP_COLOR, TGP_ENUM, TGP_VEC2 } TexGenParamType;

typedef struct TexGenParam {
    const char* id;          // estável (vai para o arquivo)
    const char* label_msgid; // msgid em português (N_)
    TexGenParamType type;
    float def[4], min, max;
    const char* items;       // TGP_ENUM: msgids separados por '|'
} TexGenParam;

typedef struct TexGenDef {
    const char* id;          // estável, ex. "metal_edge_wear"
    const char* name_msgid;
    const char* category;    // msgid da categoria (para a biblioteca)
    TexGenKind kind;
    int out_channels;        // 1 (máscara/escala de cinza) ou 3/4 (cor)
    const TexGenParam* params;
    int param_count;
    unsigned needs_maps;     // bits (1u << MeshMapType) que o gerador lê
} TexGenDef;

int texgen_count(void);
const TexGenDef* texgen_def(int i);
const TexGenDef* texgen_find(const char* id);
void texgen_params_default(const TexGenDef* d, float* params); // 4 floats por parâmetro

typedef struct TexGenInput {
    int width, height;        // tamanho da saída
    const MeshMapSet* maps;   // pode faltar um mapa (data NULL): o gerador usa um neutro
    const TexImage* src;      // filtros: a imagem filtrada
    unsigned seed;
    float uv_scale;           // procedurais: repetições no quadrado UV
    bool triplanar;           // procedurais: projeção triplanar pela posição (precisa de MESHMAP_POSITION e WORLD_NORMAL)
} TexGenInput;

// Avalia em threads (tl_parallel_for). out é alocada com out_channels se vazia ou de outro tamanho.
bool texgen_eval(const TexGenDef* d, const float* params, const TexGenInput* in, TexImage* out,
                 char* err, size_t err_cap);

// Acrescentados pela sessão baker:
// - filtros de cor (out_channels 4) saem com os canais da imagem de entrada (1, 3 ou 4); os de normal com 3, os de
//   altura e escala de cinza com 1;
// - procedurais: o último par de parâmetros é sempre "contrast" / "balance"; em UV as repetições (escala ·
//   uv_scale) são arredondadas para um inteiro, então a textura repete sem costura no quadrado; os gradientes não
//   repetem e ignoram triplanar;
// - generators lêem os mapas com amostragem bilinear quando o tamanho difere da saída.
int texgen_param_index(const TexGenDef* d, const char* id); // índice do parâmetro pelo id, -1 se não existe
// Um procedural ou gerador num ponto (u, v) qualquer, também fora de 0..1 (os procedurais repetem: f(u + 1, v) =
// f(u, v)), sem threads: amostras isoladas (seletores da UI, testes). Os mapas, se houver, são lidos em (u, v) presos
// ao quadrado. Filtros: 0.
float texgen_sample(const TexGenDef* d, const float* params, const TexGenInput* in, float u, float v);
