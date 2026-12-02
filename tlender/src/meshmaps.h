// Mapas da malha de um texture set (o Bake Mesh Maps do Substance Painter), sem UI. Contrato da onda de
// texturização: implementado pela sessão "baker" (meshmaps.c), usado pela "texturing".
#pragma once
#include <stdbool.h>
#include <stddef.h>
struct Scene;

// Imagem float linear, intercalada, linha 0 = v 0 (embaixo, como as imagens do Tlender). data NULL = vazia.
typedef struct TexImage { int width, height, channels; float* data; } TexImage;

typedef enum MeshMapType {
    MESHMAP_NORMAL,       // normal em espaço tangente vinda do high poly (RGB 0..1, OpenGL; normal_directx inverte o G), 3 canais
    MESHMAP_WORLD_NORMAL, // normal em espaço do objeto do low poly, 3
    MESHMAP_ID,           // ID por cor (material, objeto, face set, cor aleatória por parte solta), 3
    MESHMAP_AO,           // oclusão de ambiente, 1
    MESHMAP_CURVATURE,    // 0,5 = plano, > 0,5 convexo, < 0,5 côncavo, 1
    MESHMAP_POSITION,     // posição no objeto normalizada pela caixa (0..1), 3
    MESHMAP_THICKNESS,    // espessura (0 fino .. 1 grosso), 1
    MESHMAP_HEIGHT,       // distância high-low, 0,5 = sobre o low poly, 1
    MESHMAP_BENT_NORMAL,  // 3
    MESHMAP_OPACITY,      // cobertura das ilhas UV (1 dentro), 1
    MESHMAP_COUNT
} MeshMapType;

typedef struct MeshMapSettings {
    int width, height;          // 128..8192
    int uv_tile;                // tile UDIM (1001...), 0 = o quadrado 0..1
    int material_slot;          // só as faces desse slot (um texture set), -1 = todas
    unsigned map_mask;          // bits (1u << MeshMapType)
    int high_objects[64];       // objetos high poly (índices da cena); high_count 0 = o próprio low poly
    int high_count;
    bool match_by_name;         // "By Mesh Name" do Substance (_low/_high)
    float max_frontal, max_rear;// distância dos raios, relativa à diagonal da caixa (padrão 0,01 / 0,01)
    int antialiasing;           // amostras por lado do pixel: 1, 2, 4, 8
    int ao_rays;                // 64
    float ao_distance;          // relativa à diagonal, 0 = sem limite
    int dilation;               // pixels de margem além das ilhas (16)
    int id_source;              // 0 cor do material, 1 objeto, 2 face set, 3 parte solta
    bool normal_directx;
    // Acrescentados pela sessão baker (no fim: quem só usa meshmaps_settings_default não muda).
    float thickness_distance;   // raios da espessura, relativa à diagonal (0,25): 1 = tão grosso quanto isso ou mais
    float curvature_scale;      // curvatura: 0,5 + 0,5 · κ · escala · diagonal, presa a 0..1 (0,02)
    unsigned seed;              // padrão dos raios de AO / espessura (0)
    bool cpu_rays;              // raios de AO / espessura na CPU mesmo com GPU (padrão: GPU quando há ray query)
    // I34: gaiola pintável (como a do Substance Painter 12.2): um grupo de vértices do low poly pintado no Weight Paint
    // aumenta a distância dos raios onde tem peso: distância × (1 + peso × (cage_reach − 1)). "" = sem gaiola pintada.
    char cage_group[64];
    float cage_reach;           // o alcance com peso 1, em vezes a distância (4)
} MeshMapSettings;

typedef struct MeshMapSet { TexImage map[MESHMAP_COUNT]; } MeshMapSet;

void meshmaps_settings_default(MeshMapSettings* set);
// Assa os mapas pedidos do objeto low_object (malha avaliada). task_id: tarefa do tasks.h para o progresso
// (0 = nenhuma; checa task_cancel_requested). false com err em caso de erro ou cancelamento.
bool meshmaps_bake(const struct Scene* s, int low_object, const MeshMapSettings* set, MeshMapSet* out,
                   int task_id, char* err, size_t err_cap);
void meshmaps_free(MeshMapSet* maps);
void teximage_free(TexImage* im);
bool teximage_alloc(TexImage* im, int w, int h, int channels); // zera os dados

int meshmaps_channels(MeshMapType t); // canais de cada mapa (3 ou 1)
