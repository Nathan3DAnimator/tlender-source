// Debug tool: prints the blocks and SDNA structs of a .blend file.
//   blend_dump file.blend            block summary (codes, struct types, counts)
//   blend_dump file.blend Struct     member layout of a struct
//   blend_dump file.blend attrs      mesh attributes (5.x AttributeStorage)
//   blend_dump file.blend ids        the ID blocks with their names
//   blend_dump file.blend id NAME    an ID block and the DATA blocks after it, member by member ("OBCube"); "*" = all
//   blend_dump file.blend glob       the header blocks (GLOB, REND, ...) member by member
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blend_read.h"

static void code_str(uint32_t code, char out[5]) {
    memset(out, 0, 5);
    memcpy(out, &code, 4);
    for (int c = 0; c < 4; c++)
        if (out[c] && (out[c] < 32 || out[c] > 126)) out[c] = '?';
}

static bool is_id_block(uint32_t code) {
    char c[5];
    code_str(code, c);
    return code != BLEND_CODE('D', 'A', 'T', 'A') && code != BLEND_CODE('D', 'N', 'A', '1') &&
           code != BLEND_CODE('G', 'L', 'O', 'B') && code != BLEND_CODE('R', 'E', 'N', 'D') &&
           code != BLEND_CODE('T', 'E', 'S', 'T') && code != BLEND_CODE('E', 'N', 'D', 'B') &&
           code != BLEND_CODE('U', 'S', 'E', 'R');
}

static void print_value(const BlendFile* f, const BlendField* fd, const uint8_t* p, int indent);

static void print_struct(const BlendFile* f, const BlendStruct* st, const uint8_t* p, int indent) {
    for (int k = 0; k < st->field_count; k++) print_value(f, &st->fields[k], p + st->fields[k].offset, indent);
}

static bool all_zero(const uint8_t* p, int n) {
    for (int i = 0; i < n; i++)
        if (p[i]) return false;
    return true;
}

static void print_value(const BlendFile* f, const BlendField* fd, const uint8_t* p, int indent) {
    const char* tn = blend_type_name(f, fd->type);
    if (all_zero(p, fd->size)) return; // zeros are the common case: skip them
    printf("%*s%s %s = ", indent, "", tn, fd->decl);
    if (fd->ptr_level || fd->func) {
        for (int i = 0; i < fd->count; i++) {
            uint64_t a = blend_read_ptr(f, p + (size_t)i * (size_t)f->ptr_size);
            size_t off = 0;
            const BlendBlock* b = blend_block_at(f, a, &off);
            char c[5] = "----";
            if (b) code_str(b->code, c);
            printf("%s%llx(%s %s nr%zu%s)", i ? ", " : "", (unsigned long long)a, c,
                   b ? blend_block_struct(f, b)->name : "?", b ? b->nr : 0, off ? "+off" : "");
        }
        printf("\n");
        return;
    }
    int s = f->struct_of_type[fd->type];
    if (s >= 0) {
        printf("{\n");
        const BlendStruct* sub = &f->structs[s];
        for (int i = 0; i < fd->count; i++) {
            const uint8_t* q = p + (size_t)i * (size_t)sub->size;
            if (all_zero(q, sub->size)) continue;
            if (fd->count > 1) printf("%*s[%d]\n", indent + 2, "", i);
            print_struct(f, sub, q, indent + 4);
        }
        printf("%*s}\n", indent, "");
        return;
    }
    if (strcmp(tn, "char") == 0 && fd->count > 1) {
        printf("\"");
        for (int i = 0; i < fd->count && p[i]; i++) putchar(p[i] >= 32 && p[i] < 127 ? p[i] : '?');
        printf("\"\n");
        return;
    }
    BlendRef r = { f, NULL, NULL, NULL };
    (void)r;
    int n = fd->count > 24 ? 24 : fd->count;
    for (int i = 0; i < n; i++) {
        const uint8_t* q = p + (size_t)i * (size_t)fd->elem_size;
        double v = 0;
        if (strcmp(tn, "float") == 0) v = blend_read_f32(f, q);
        else if (strcmp(tn, "double") == 0) memcpy(&v, q, 8);
        else if (fd->elem_size == 1) v = (tn[0] == 'u' || strcmp(tn, "bool") == 0) ? q[0] : (int8_t)q[0];
        else if (fd->elem_size == 2) v = tn[0] == 'u' ? *(const uint16_t*)q : *(const int16_t*)q;
        else if (fd->elem_size == 4) v = tn[0] == 'u' ? *(const uint32_t*)q : *(const int32_t*)q;
        else if (fd->elem_size == 8) v = (double)*(const int64_t*)q;
        printf("%s%.9g", i ? " " : "", v);
    }
    if (n < fd->count) printf(" ...(%d)", fd->count);
    printf("\n");
}

static void print_block(const BlendFile* f, const BlendBlock* b) {
    char c[5];
    code_str(b->code, c);
    const BlendStruct* st = blend_block_struct(f, b);
    printf("== %s %s nr %zu len %zu old %llx\n", c, st->name, b->nr, b->len, (unsigned long long)b->old);
    if (b->sdna == 0 && b->code == BLEND_CODE('D', 'A', 'T', 'A')) { // raw data: a few bytes
        size_t n = b->len < 64 ? b->len : 64;
        printf("   raw:");
        for (size_t i = 0; i < n; i++) printf(" %02x", b->data[i]);
        printf("%s\n", n < b->len ? " ..." : "");
        return;
    }
    size_t count = st->size ? b->len / (size_t)st->size : 0;
    if (count > 8) count = 8;
    for (size_t i = 0; i < count; i++) {
        if (b->nr > 1) printf("  [%zu]\n", i);
        print_struct(f, st, b->data + i * (size_t)st->size, 4);
    }
    if (b->nr > count) printf("  ... %zu more\n", b->nr - count);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("uso: blend_dump arquivo.blend [Struct | attrs | ids | id NOME | glob]\n");
        return 1;
    }
    BlendFile f;
    char err[256];
    if (!blend_open(&f, argv[1], err, sizeof err)) {
        printf("erro: %s\n", err);
        return 1;
    }
    printf("versão %d.%d, ponteiros %d, %s, %d blocos, %d structs%s\n", f.version, f.subversion, f.ptr_size,
           f.big_endian ? "big-endian" : "little-endian", f.block_count, f.struct_count, f.compressed ? ", zstd" : "");
    if (argc >= 3 && strcmp(argv[2], "ids") == 0) {
        for (int i = 0; i < f.block_count; i++) {
            const BlendBlock* b = &f.blocks[i];
            if (!is_id_block(b->code)) continue;
            BlendRef r = blend_ref_block(&f, b, 0);
            char name[300];
            int ndata = 0;
            for (int j = i + 1; j < f.block_count && f.blocks[j].code == BLEND_CODE('D', 'A', 'T', 'A'); j++) ndata++;
            printf("%-24s %-12s data blocks %d\n", blend_str(blend_member(r, "id"), "name", name, sizeof name), r.st->name,
                   ndata);
        }
    } else if (argc >= 4 && strcmp(argv[2], "id") == 0) {
        bool all = strcmp(argv[3], "*") == 0;
        for (int i = 0; i < f.block_count; i++) {
            const BlendBlock* b = &f.blocks[i];
            if (!is_id_block(b->code)) continue;
            BlendRef r = blend_ref_block(&f, b, 0);
            char name[300];
            blend_str(blend_member(r, "id"), "name", name, sizeof name);
            if (!all && strcmp(name, argv[3]) != 0) continue;
            print_block(&f, b);
            for (int j = i + 1; j < f.block_count && f.blocks[j].code == BLEND_CODE('D', 'A', 'T', 'A'); j++)
                print_block(&f, &f.blocks[j]);
        }
    } else if (argc >= 3 && strcmp(argv[2], "glob") == 0) {
        for (int i = 0; i < f.block_count; i++) {
            const BlendBlock* b = &f.blocks[i];
            if (b->code == BLEND_CODE('G', 'L', 'O', 'B') || b->code == BLEND_CODE('R', 'E', 'N', 'D') ||
                b->code == BLEND_CODE('T', 'E', 'S', 'T'))
                print_block(&f, b);
        }
    } else if (argc >= 3 && strcmp(argv[2], "attrs") == 0) {
        for (int i = 0; i < f.block_count; i++) {
            BlendRef me = blend_ref_block(&f, &f.blocks[i], 0);
            if (!blend_is(me, "Mesh")) continue;
            char name[300];
            printf("Mesh %s\n", blend_str(blend_member(me, "id"), "name", name, sizeof name));
            BlendRef as = blend_member(me, "attribute_storage");
            int n = blend_int(as, "dna_attributes_num", 0);
            for (int k = 0; k < n; k++) {
                BlendRef a = blend_deref_index(as, "dna_attributes", (size_t)k);
                BlendRef arr = blend_deref(a, "data");
                char an[128];
                printf("  %-24s type %d domain %d storage %d size %lld\n", blend_str(a, "name", an, sizeof an),
                       blend_int(a, "data_type", -1), blend_int(a, "domain", -1), blend_int(a, "storage_type", -1),
                       (long long)blend_num(arr, "size", 0, -1));
            }
            static const char* domains[4] = { "vdata", "edata", "pdata", "ldata" };
            for (int d = 0; d < 4; d++) {
                BlendRef cd = blend_member(me, domains[d]);
                int nl = blend_int(cd, "totlayer", 0);
                for (int k = 0; k < nl; k++) {
                    BlendRef l = blend_deref_index(cd, "layers", (size_t)k);
                    char ln[128];
                    printf("  %s %-24s cd type %d active %d active_rnd %d flag %d\n", domains[d],
                           blend_str(l, "name", ln, sizeof ln), blend_int(l, "type", -1), blend_int(l, "active", -1),
                           blend_int(l, "active_rnd", -1), blend_int(l, "flag", -1));
                }
            }
            char uv[128];
            printf("  active_uv %s", blend_str(me, "active_uv_map_attribute", uv, sizeof uv));
            printf(" default_uv %s\n", blend_str(me, "default_uv_map_attribute", uv, sizeof uv));
        }
    } else if (argc >= 3) {
        for (int a = 2; a < argc; a++) {
            const BlendStruct* st = blend_struct_by_name(&f, argv[a]);
            if (!st) {
                printf("struct %s não encontrada\n", argv[a]);
                continue;
            }
            printf("struct %s (%d bytes)\n", st->name, st->size);
            for (int k = 0; k < st->field_count; k++) {
                const BlendField* fd = &st->fields[k];
                printf("  %5d %-24s %s\n", fd->offset, blend_type_name(&f, fd->type), fd->decl);
            }
        }
    } else {
        for (int i = 0; i < f.block_count; i++) {
            const BlendBlock* b = &f.blocks[i];
            char code[5];
            code_str(b->code, code);
            printf("%-4s %-28s nr %-8zu len %-10zu old %llx\n", code, blend_block_struct(&f, b)->name, b->nr, b->len,
                   (unsigned long long)b->old);
        }
    }
    blend_close(&f);
    return 0;
}
