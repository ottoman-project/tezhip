// The test-only oracle (tests/tessellator/check.py, from Kente v1): Microsoft's D3D11 fixed-function
// tessellator reference (pinned by check.py) is compiled into this tool alone; Tezhip's sources
// never include or link it.
//   tezhip-tessellator-oracle <sweep> <out>
// The sweep holds cases of nine little-endian words: the domain (0 triangle, 1 quad, 2 isoline),
// the partitioning (0 integer, 1 pow2, 2 fractional odd, 3 fractional even, the reference's
// order), the output primitive (0 point, 1 line, 2 triangle clockwise, 3 counter-clockwise) and
// six factors' float bits: a triangle's Ueq0, Veq0, Weq0 and inside; a quad's Ueq0, Veq0, Ueq1,
// Veq1, inside U and inside V; an isoline's density and detail. For each case `out` gets its
// point count, each point's u and v bits, its index count and its indices, little-endian words.
#include "tessellator.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static float as_float(uint32_t bits) { float f; std::memcpy(&f, &bits, 4); return f; }
static void put(std::vector<uint32_t> &out, uint32_t w) { out.push_back(w); }

int main(int argc, char **argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: tezhip-tessellator-oracle <sweep> <out>\n"); return 2; }
    FILE *f = std::fopen(argv[1], "rb");
    if (!f) { std::fprintf(stderr, "no sweep %s\n", argv[1]); return 1; }
    std::vector<uint32_t> sweep;
    uint32_t word;
    while (std::fread(&word, 4, 1, f) == 1) sweep.push_back(word);
    std::fclose(f);
    if (sweep.size() % 9 != 0) { std::fprintf(stderr, "a sweep of whole cases\n"); return 1; }
    CHWTessellator *t = new CHWTessellator();
    std::vector<uint32_t> out;
    for (size_t c = 0; c < sweep.size(); c += 9) {
        const uint32_t *w = &sweep[c];
        t->Init((PIPE_TESSELLATOR_PARTITIONING)w[1], (PIPE_TESSELLATOR_OUTPUT_PRIMITIVE)w[2]);
        float x[6];
        for (int k = 0; k < 6; k++) x[k] = as_float(w[3 + k]);
        if (w[0] == 0) t->TessellateTriDomain(x[0], x[1], x[2], x[3]);
        else if (w[0] == 1) t->TessellateQuadDomain(x[0], x[1], x[2], x[3], x[4], x[5]);
        else t->TessellateIsoLineDomain(x[0], x[1]);
        int points = t->GetPointCount();
        const DOMAIN_POINT *p = t->GetPoints();
        put(out, (uint32_t)points);
        for (int k = 0; k < points; k++) {
            uint32_t u, v;
            std::memcpy(&u, &p[k].u, 4); std::memcpy(&v, &p[k].v, 4);
            put(out, u); put(out, v);
        }
        int indices = t->GetIndexCount();
        const int *index = t->GetIndices();
        put(out, (uint32_t)indices);
        for (int k = 0; k < indices; k++) put(out, (uint32_t)index[k]);
    }
    delete t;
    FILE *o = std::fopen(argv[2], "wb");
    if (!o || std::fwrite(out.data(), 4, out.size(), o) != out.size()) { std::fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    std::fclose(o);
    std::printf("tezhip-tessellator-oracle: %zu cases\n", sweep.size() / 9);
    return 0;
}
