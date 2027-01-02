#include <furi.h>
#include <gui/gui.h>
#include <input/input.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ====================== SOLVER CORE ======================
// Thistlethwaite's four stages. Each one restricts the moves allowed later:
//   1: orient all edges            then no F or B quarter turns
//   2: orient corners, E slice     then no R or L quarter turns
//   3: sort into half-turn group   then half turns only
//   4: solve
// Tables are built for one stage at a time and freed, to save RAM.

// Faces are F R B L U D. Stickers are face * 9 + position, 4 is the center.
// Corners: UFR UFL UBL UBR DFR DFL DBL DBR
// Edges:   UR UF UL UB DR DF DL DB FR FL BL BR

static const uint8_t corner_stickers[8][3] = {
    {44, 9, 2}, 
    {42, 0, 29}, 
    {36, 27, 20}, 
    {38, 18, 11}, 
    {47, 8, 15}, 
    {45, 35, 6}, 
    {51, 26, 33}, 
    {53, 17, 24}
};

static const uint8_t edge_stickers[12][2] = {
    {41, 10}, 
    {43, 1}, 
    {39, 28}, 
    {37, 19}, 
    {50, 16}, 
    {46, 7}, 
    {48, 34}, 
    {52, 25}, 
    {5, 12}, 
    {3, 32}, 
    {23, 30}, 
    {21, 14}
};

static const uint8_t corner_from[6][8] = {
    {1, 5, 2, 3, 0, 4, 6, 7}, 
    {4, 1, 2, 0, 7, 5, 6, 3}, 
    {0, 1, 3, 7, 4, 5, 2, 6}, 
    {0, 2, 6, 3, 4, 1, 5, 7}, 
    {3, 0, 1, 2, 4, 5, 6, 7}, 
    {0, 1, 2, 3, 5, 6, 7, 4}
};

static const uint8_t corner_add[6][8] = {
    {1, 2, 0, 0, 2, 1, 0, 0}, 
    {2, 0, 0, 1, 1, 0, 0, 2}, 
    {0, 0, 1, 2, 0, 0, 2, 1}, 
    {0, 1, 2, 0, 0, 2, 1, 0}, 
    {0, 0, 0, 0, 0, 0, 0, 0}, 
    {0, 0, 0, 0, 0, 0, 0, 0}
};

static const uint8_t edge_from[6][12] = {
    {0, 9, 2, 3, 4, 8, 6, 7, 1, 5, 10, 11}, 
    {8, 1, 2, 3, 11, 5, 6, 7, 4, 9, 10, 0}, 
    {0, 1, 2, 11, 4, 5, 6, 10, 8, 9, 3, 7}, 
    {0, 1, 10, 3, 4, 5, 9, 7, 8, 2, 6, 11}, 
    {3, 0, 1, 2, 4, 5, 6, 7, 8, 9, 10, 11}, 
    {0, 1, 2, 3, 5, 6, 7, 4, 8, 9, 10, 11}
};

static const uint8_t edge_add[6][12] = {
    {0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0}, 
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 
    {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1}, 
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
};

typedef struct {
    uint8_t cp[8], co[8], ep[12], eo[12];
} Cube;

typedef enum {
    CubeOk,
    CubeUnfilled,
    CubeBadCenters,
    CubeBadCount,
    CubeBadPiece,
    CubeBadTwist,
    CubeBadFlip,
    CubeBadParity,
} CubeError;

#define MAX_MOVES 48
#define NONE 0xFF

// A move is face * 3 + (quarter turns - 1)
static void turn_cube(Cube* c, int face, int turns) {
    while(turns--) {
        Cube old = *c;
        for(int i = 0; i < 8; i++) {
            int from = corner_from[face][i];
            c->cp[i] = old.cp[from];
            c->co[i] = (old.co[from] + corner_add[face][i]) % 3;
        }
        for(int i = 0; i < 12; i++) {
            int from = edge_from[face][i];
            c->ep[i] = old.ep[from];
            c->eo[i] = old.eo[from] ^ edge_add[face][i];
        }
    }
}

static int permutation_parity(const uint8_t* p, int n) {
    int parity = 0;
    for(int i = 0; i < n; i++)
        for(int j = i + 1; j < n; j++) parity ^= p[j] < p[i];
    return parity;
}

static CubeError parse_cube(const char st[54], Cube* cube) {
    static const char colors[] = "WRGYOB";
    uint8_t c[54], face_of[6];
    int count[6] = {0};
    for(int i = 0; i < 54; i++) {
        const char* found = st[i] ? strchr(colors, st[i]) : NULL;
        if(!found) return CubeUnfilled;
        c[i] = found - colors;
        count[c[i]]++;
    }
    memset(face_of, NONE, sizeof(face_of));
    for(int f = 0; f < 6; f++) {
        if(face_of[c[f * 9 + 4]] != NONE) return CubeBadCenters;
        face_of[c[f * 9 + 4]] = f;
    }
    for(int i = 0; i < 6; i++)
        if(count[i] != 9) return CubeBadCount;
    for(int i = 0; i < 54; i++) c[i] = face_of[c[i]]; // color -> home face

    int used = 0, twist = 0, flip = 0;
    for(int pos = 0; pos < 8; pos++) {
        bool found = false;
        for(int piece = 0; piece < 8 && !found; piece++) {
            for(int ori = 0; ori < 3 && !found; ori++) {
                bool match = true;
                for(int n = 0; n < 3; n++)
                    if(c[corner_stickers[pos][(n + ori) % 3]] != corner_stickers[piece][n] / 9)
                        match = false;
                if(match) {
                    cube->cp[pos] = piece;
                    cube->co[pos] = ori;
                    found = true;
                }
            }
        }
        if(!found || (used & (1 << cube->cp[pos]))) return CubeBadPiece;
        used |= 1 << cube->cp[pos];
        twist += cube->co[pos];
    }
    used = 0;
    for(int pos = 0; pos < 12; pos++) {
        bool found = false;
        for(int piece = 0; piece < 12 && !found; piece++) {
            for(int ori = 0; ori < 2 && !found; ori++) {
                if(c[edge_stickers[pos][ori]] == edge_stickers[piece][0] / 9 &&
                   c[edge_stickers[pos][ori ^ 1]] == edge_stickers[piece][1] / 9) {
                    cube->ep[pos] = piece;
                    cube->eo[pos] = ori;
                    found = true;
                }
            }
        }
        if(!found || (used & (1 << cube->ep[pos]))) return CubeBadPiece;
        used |= 1 << cube->ep[pos];
        flip += cube->eo[pos];
    }
    if(twist % 3) return CubeBadTwist;
    if(flip % 2) return CubeBadFlip;
    if(permutation_parity(cube->cp, 8) != permutation_parity(cube->ep, 12)) return CubeBadParity;
    return CubeOk;
}

// ---------- generic table search ----------
// quarter[f] is the smallest turn a stage allows on face f: 1, or 2 for half turns.
// Move tables hold that smallest turn only; the others are repeats of it.
typedef struct {
    int coords;
    const uint16_t* move[4]; // move[i][value * 6 + face]
    uint8_t quarter[6];
    int (*estimate)(const void* data, const uint16_t* state); // 0 only when solved
    const void* data;
} Stage;

static bool search(
    const Stage* s,
    const uint16_t* state,
    int left,
    int last,
    uint8_t* path) {
    int need = s->estimate(s->data, state);
    if(left == 0) return need == 0;
    if(need > left) return false;
    for(int face = 0; face < 6; face++) {
        // no repeated face, and opposite faces (F/B, R/L, U/D) in one order only
        if(face == last) continue;
        if(last >= 0 && face == (last < 4 ? last ^ 2 : last ^ 1) && face < last) continue;
        uint16_t next[4];
        memcpy(next, state, sizeof(next));
        int q = s->quarter[face];
        for(int turns = q; turns < 4; turns += q) {
            for(int i = 0; i < s->coords; i++) next[i] = s->move[i][next[i] * 6 + face];
            *path = face * 3 + turns - 1;
            if(search(s, next, left - 1, face, path + 1)) return true;
        }
    }
    return false;
}

// Breadth-first distances over up to three combined coordinates
static void fill_distances(
    uint8_t* dist,
    const Stage* s,
    int coords,
    const uint16_t* const* move,
    const int* size,
    const int* goal) {
    int total = 1, start = 0;
    for(int i = 0; i < coords; i++) {
        total *= size[i];
        start = start * size[i] + goal[i];
    }
    memset(dist, NONE, total);
    dist[start] = 0;
    bool changed = true;
    for(int depth = 0; changed; depth++) {
        changed = false;
        for(int index = 0; index < total; index++) {
            if(dist[index] != depth) continue;
            for(int face = 0; face < 6; face++) {
                int v[3], rest = index;
                for(int i = coords - 1; i >= 0; i--) {
                    v[i] = rest % size[i];
                    rest /= size[i];
                }
                int q = s->quarter[face];
                for(int turns = q; turns < 4; turns += q) {
                    int next = 0;
                    for(int i = 0; i < coords; i++) {
                        v[i] = move[i][v[i] * 6 + face];
                        next = next * size[i] + v[i];
                    }
                    if(dist[next] == NONE) {
                        dist[next] = depth + 1;
                        changed = true;
                    }
                }
            }
        }
    }
}

// Searches one stage, applies the moves to the cube and records them
static bool run_stage(const Stage* s, const uint16_t* state, Cube* cube, uint8_t* out, int* count) {
    uint8_t path[20];
    for(int len = 0; len <= 18; len++) {
        if(!search(s, state, len, -1, path)) continue;
        for(int i = 0; i < len; i++) {
            turn_cube(cube, path[i] / 3, path[i] % 3 + 1);
            out[(*count)++] = path[i];
        }
        return true;
    }
    return false;
}

// ---------- coordinates ----------
static uint16_t flip_coord(const Cube* c) {
    uint16_t v = 0;
    for(int i = 0; i < 11; i++) v |= c->eo[i] << i;
    return v;
}

static uint16_t twist_coord(const Cube* c) {
    uint16_t v = 0;
    for(int i = 0; i < 7; i++) v = v * 3 + c->co[i];
    return v;
}

// Ranks which k of n positions are set in mask
static uint16_t choose_rank(uint16_t mask, int n, int k) {
    uint16_t rank = 0;
    for(int i = n - 1; i >= 0 && k; i--) {
        if(!(mask & (1 << i))) continue;
        int combos = 1; // i choose k
        for(int j = 1; j <= k; j++) combos = combos * (i - k + j) / j;
        rank += combos;
        k--;
    }
    return rank;
}

static uint16_t slice_coord(const Cube* c) {
    uint16_t mask = 0;
    for(int i = 0; i < 12; i++)
        if(c->ep[i] >= 8) mask |= 1 << i;
    return choose_rank(mask, 12, 4);
}

// Which of the 8 U/D layer edge positions hold M slice (odd numbered) edges
static uint16_t mslice_coord(const Cube* c) {
    uint16_t mask = 0;
    for(int i = 0; i < 8; i++)
        if(c->ep[i] & 1) mask |= 1 << i;
    return choose_rank(mask, 8, 4);
}

// ---------- stage 1 ----------
static int estimate_table(const void* data, const uint16_t* state) {
    return ((const uint8_t*)data)[state[0]];
}

static bool stage1(Cube* cube, uint8_t* out, int* count) {
    uint16_t* move = malloc(2048 * 6 * sizeof(uint16_t));
    uint8_t* dist = malloc(2048);
    for(int v = 0; v < 2048; v++) {
        Cube c = {0};
        int sum = 0;
        for(int i = 0; i < 11; i++) sum += c.eo[i] = (v >> i) & 1;
        c.eo[11] = sum & 1;
        for(int f = 0; f < 6; f++) {
            Cube next = c;
            turn_cube(&next, f, 1);
            move[v * 6 + f] = flip_coord(&next);
        }
    }
    Stage s = {1, {move}, {1, 1, 1, 1, 1, 1}, estimate_table, dist};
    const uint16_t* moves[1] = {move};
    const int size[1] = {2048}, goal[1] = {0};
    fill_distances(dist, &s, 1, moves, size, goal);
    uint16_t state[4] = {flip_coord(cube)};
    bool ok = run_stage(&s, state, cube, out, count);
    free(dist);
    free(move);
    return ok;
}

// ---------- stage 2 ----------
typedef struct {
    uint8_t twist[2187];
    uint8_t slice[495];
} Dist2;

static int estimate2(const void* data, const uint16_t* state) {
    const Dist2* d = data;
    int a = d->twist[state[0]], b = d->slice[state[1]];
    return a > b ? a : b;
}

static bool stage2(Cube* cube, uint8_t* out, int* count) {
    uint16_t* twist = malloc(2187 * 6 * sizeof(uint16_t));
    uint16_t* slice = malloc(495 * 6 * sizeof(uint16_t));
    Dist2* dist = malloc(sizeof(Dist2));
    Stage s = {2, {twist, slice}, {2, 1, 2, 1, 1, 1}, estimate2, dist};
    for(int v = 0; v < 2187; v++) {
        Cube c = {0};
        int rest = v, sum = 0;
        for(int i = 6; i >= 0; i--) {
            sum += c.co[i] = rest % 3;
            rest /= 3;
        }
        c.co[7] = (3 - sum % 3) % 3;
        for(int f = 0; f < 6; f++) {
            Cube next = c;
            turn_cube(&next, f, s.quarter[f]);
            twist[v * 6 + f] = twist_coord(&next);
        }
    }
    for(int mask = 0; mask < 4096; mask++) {
        if(__builtin_popcount(mask) != 4) continue;
        Cube c = {0};
        for(int i = 0; i < 12; i++) c.ep[i] = (mask >> i) & 1 ? 8 : 0;
        int v = slice_coord(&c);
        for(int f = 0; f < 6; f++) {
            Cube next = c;
            turn_cube(&next, f, s.quarter[f]);
            slice[v * 6 + f] = slice_coord(&next);
        }
    }
    const int goal_twist[1] = {0}, goal_slice[1] = {choose_rank(0xF00, 12, 4)};
    const int twist_size[1] = {2187}, slice_size[1] = {495};
    const uint16_t* twist_move[1] = {twist};
    const uint16_t* slice_move[1] = {slice};
    fill_distances(dist->twist, &s, 1, twist_move, twist_size, goal_twist);
    fill_distances(dist->slice, &s, 1, slice_move, slice_size, goal_slice);
    uint16_t state[4] = {twist_coord(cube), slice_coord(cube)};
    bool ok = run_stage(&s, state, cube, out, count);
    free(dist);
    free(slice);
    free(twist);
    return ok;
}

// ---------- stages 3 and 4 share the half-turn corner group ----------
// The 96 corner arrangements reachable with half turns, 3 bits per position
typedef struct {
    uint32_t code[96];
} Group;

static uint32_t pack(const uint8_t p[8]) {
    uint32_t code = 0;
    for(int i = 0; i < 8; i++) code = (code << 3) | p[i];
    return code;
}

static void unpack(uint32_t code, uint8_t p[8]) {
    for(int i = 7; i >= 0; i--) {
        p[i] = code & 7;
        code >>= 3;
    }
}

static int find(const uint32_t* list, int n, uint32_t code) {
    for(int i = 0; i < n; i++)
        if(list[i] == code) return i;
    return -1;
}

static void turn_corners(const uint8_t in[8], int face, int turns, uint8_t out[8]) {
    uint8_t cur[8];
    memcpy(out, in, 8);
    while(turns--) {
        memcpy(cur, out, 8);
        for(int i = 0; i < 8; i++) out[i] = cur[corner_from[face][i]];
    }
}

static void group_init(Group* g) {
    const uint8_t identity[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    int n = 1;
    g->code[0] = pack(identity);
    for(int i = 0; i < n; i++) {
        uint8_t p[8], next[8];
        unpack(g->code[i], p);
        for(int f = 0; f < 6; f++) {
            turn_corners(p, f, 2, next);
            uint32_t code = pack(next);
            if(find(g->code, n, code) < 0 && n < 96) g->code[n++] = code;
        }
    }
}

// Names the set of arrangements that need the same moves to enter the group
static uint32_t coset_code(const Group* g, const uint8_t p[8]) {
    uint32_t best = UINT32_MAX;
    for(int h = 0; h < 96; h++) {
        uint32_t code = 0;
        for(int i = 0; i < 8; i++)
            code = (code << 3) | ((g->code[h] >> (3 * (7 - p[i]))) & 7);
        if(code < best) best = code;
    }
    return best;
}

static int estimate3(const void* data, const uint16_t* state) {
    return ((const uint8_t*)data)[state[0] * 70 + state[1]];
}

static bool stage3(const Group* g, Cube* cube, uint8_t* out, int* count) {
    uint32_t* coset = malloc(420 * sizeof(uint32_t));
    uint16_t* corner = malloc(420 * 6 * sizeof(uint16_t));
    uint16_t* mslice = malloc(70 * 6 * sizeof(uint16_t));
    uint8_t* dist = malloc(420 * 70);
    Stage s = {2, {corner, mslice}, {2, 2, 2, 2, 1, 1}, estimate3, dist};

    const uint8_t identity[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    int n = 1;
    coset[0] = coset_code(g, identity);
    for(int v = 0; v < n; v++) {
        uint8_t p[8], next[8];
        unpack(coset[v], p);
        for(int f = 0; f < 6; f++) {
            turn_corners(p, f, 1, next); // quarter turns find all 420 sets
            uint32_t code = coset_code(g, next);
            int to = find(coset, n, code);
            if(to < 0 && n < 420) {
                to = n;
                coset[n++] = code;
            }
            if(s.quarter[f] == 1) corner[v * 6 + f] = to;
        }
    }
    for(int v = 0; v < 420; v++) {
        uint8_t p[8], next[8];
        unpack(coset[v], p);
        for(int f = 0; f < 4; f++) {
            turn_corners(p, f, 2, next);
            corner[v * 6 + f] = find(coset, 420, coset_code(g, next));
        }
    }
    for(int mask = 0; mask < 256; mask++) {
        if(__builtin_popcount(mask) != 4) continue;
        Cube c = {0};
        for(int i = 0; i < 8; i++) c.ep[i] = (mask >> i) & 1;
        for(int i = 8; i < 12; i++) c.ep[i] = 8;
        int v = mslice_coord(&c);
        for(int f = 0; f < 6; f++) {
            Cube next = c;
            turn_cube(&next, f, s.quarter[f]);
            mslice[v * 6 + f] = mslice_coord(&next);
        }
    }

    // exact distance for the combined coordinate: corner * 70 + mslice
    const uint16_t* moves[2] = {corner, mslice};
    const int size[2] = {420, 70}, goal[2] = {0, choose_rank(0xAA, 8, 4)};
    fill_distances(dist, &s, 2, moves, size, goal);

    uint16_t state[4] = {find(coset, 420, coset_code(g, cube->cp)), mslice_coord(cube)};
    bool ok = run_stage(&s, state, cube, out, count);
    free(dist);
    free(mslice);
    free(corner);
    free(coset);
    return ok;
}

// ---------- stage 4 ----------
// Each edge now stays in its own slice: S (0,2,4,6), M (1,3,5,7), E (8-11)
static const uint8_t slice_edges[3][4] = {{0, 2, 4, 6}, {1, 3, 5, 7}, {8, 9, 10, 11}};

static uint16_t order_rank(const uint8_t* ep, int slice) {
    uint16_t rank = 0;
    for(int i = 0; i < 4; i++) {
        int smaller = 0;
        for(int j = i + 1; j < 4; j++) smaller += ep[slice_edges[slice][j]] < ep[slice_edges[slice][i]];
        rank = rank * (4 - i) + smaller;
    }
    return rank;
}

typedef struct {
    uint16_t corner[96 * 6];
    uint16_t edge[3][24 * 6];
    uint8_t edge_dist[24 * 24 * 24];
    uint8_t mixed_dist[3][96 * 24];
} Tables4;

static int estimate4(const void* data, const uint16_t* state) {
    const Tables4* t = data;
    int best = t->edge_dist[(state[1] * 24 + state[2]) * 24 + state[3]];
    for(int i = 0; i < 3; i++) {
        int d = t->mixed_dist[i][state[0] * 24 + state[i + 1]];
        if(d > best) best = d;
    }
    return best;
}

static bool stage4(const Group* g, Cube* cube, uint8_t* out, int* count) {
    Tables4* t = malloc(sizeof(Tables4));
    Stage s = {4, {t->corner, t->edge[0], t->edge[1], t->edge[2]},
               {2, 2, 2, 2, 2, 2}, estimate4, t};
    for(int v = 0; v < 96; v++) {
        uint8_t p[8], next[8];
        unpack(g->code[v], p);
        for(int f = 0; f < 6; f++) {
            turn_corners(p, f, 2, next);
            t->corner[v * 6 + f] = find(g->code, 96, pack(next));
        }
    }
    for(int slice = 0; slice < 3; slice++) {
        for(int a = 0; a < 256; a++) { // every ordering of the four edges
            int order[4] = {a & 3, (a >> 2) & 3, (a >> 4) & 3, a >> 6};
            if((1 << order[0] | 1 << order[1] | 1 << order[2] | 1 << order[3]) != 15) continue;
            Cube c = {0};
            for(int i = 0; i < 4; i++) c.ep[slice_edges[slice][i]] = slice_edges[slice][order[i]];
            int v = order_rank(c.ep, slice);
            for(int f = 0; f < 6; f++) {
                Cube next = c;
                turn_cube(&next, f, 2);
                t->edge[slice][v * 6 + f] = order_rank(next.ep, slice);
            }
        }
    }
    const uint16_t* edges[3] = {t->edge[0], t->edge[1], t->edge[2]};
    const int edge_size[3] = {24, 24, 24}, edge_goal[3] = {0, 0, 0};
    fill_distances(t->edge_dist, &s, 3, edges, edge_size, edge_goal);
    for(int slice = 0; slice < 3; slice++) {
        const uint16_t* moves[2] = {t->corner, t->edge[slice]};
        const int size[2] = {96, 24}, goal[2] = {0, 0};
        fill_distances(t->mixed_dist[slice], &s, 2, moves, size, goal);
    }
    uint16_t state[4] = {
        find(g->code, 96, pack(cube->cp)),
        order_rank(cube->ep, 0),
        order_rank(cube->ep, 1),
        order_rank(cube->ep, 2)};
    bool ok = run_stage(&s, state, cube, out, count);
    free(t);
    return ok;
}

// Joins turns of the same face, including across the opposite face (U D U)
static int simplify(uint8_t* moves, int n) {
    int out = 0;
    for(int i = 0; i < n; i++) {
        int face = moves[i] / 3, turns = moves[i] % 3 + 1;
        int at = out - 1;
        if(at >= 0 && moves[at] / 3 != face) {
            int other = moves[at] / 3;
            if(face == (other < 4 ? other ^ 2 : other ^ 1)) at--;
        }
        if(at >= 0 && moves[at] / 3 == face) {
            turns = (turns + moves[at] % 3 + 1) % 4;
            if(turns) {
                moves[at] = face * 3 + turns - 1;
            } else {
                memmove(&moves[at], &moves[at + 1], out - at - 1);
                out--;
            }
        } else {
            moves[out++] = moves[i];
        }
    }
    return out;
}

// Returns the number of moves, or -1 on failure
static int solve(Cube cube, uint8_t out[MAX_MOVES]) {
    int count = 0;
    Group* g = malloc(sizeof(Group));
    group_init(g);
    bool ok = stage1(&cube, out, &count) && stage2(&cube, out, &count) &&
              stage3(g, &cube, out, &count) && stage4(g, &cube, out, &count);
    free(g);
    return ok ? simplify(out, count) : -1;
}

// ====================== APP ======================
typedef enum { SceneInput, SceneSolving, SceneSolution } Scene;

enum { SelPrev = 9, SelNext = 10 };
#define PER_PAGE 15

typedef struct {
    FuriMessageQueue* queue;
    Scene scene;
    int face;
    int sel; // 0-8 stickers, then Prev and Next
    int page;
    char stickers[54];
    CubeError error;
    uint8_t moves[MAX_MOVES];
    int length;
} App;

static const char* const face_names[6] = {"Front", "Right", "Back", "Left", "Up", "Down"};
static const char* const face_hints[6] = {"G center front, W center top", "R center front, W center top", "O center front, W center top", "G center front, W center top", "W center front, G center bottom", "Y center front, G center top"};

static const char* error_text(CubeError error) {
    switch(error) {
    case CubeUnfilled: return "Fill every sticker";
    case CubeBadCenters: return "Centers must all differ";
    case CubeBadCount: return "Need 9 of each color";
    case CubeBadPiece: return "Impossible piece";
    case CubeBadTwist: return "A corner is twisted";
    case CubeBadFlip: return "An edge is flipped";
    case CubeBadParity: return "Two pieces are swapped";
    default: return "";
    }
}

// Empty cube with the usual color scheme on the centers
static void reset_cube(App* app) {
    static const char centers[] = "GRBOWY";
    memset(app->stickers, '-', sizeof(app->stickers));
    for(int f = 0; f < 6; f++) app->stickers[f * 9 + 4] = centers[f];
    app->face = 0;
    app->sel = 0;
    app->error = CubeOk;
}

static void draw_input(Canvas* canvas, const App* app) {
    char title[20];
    snprintf(title, sizeof(title), "%s %d/6", face_names[app->face], app->face + 1);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 0, 9, title);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 0, 19, app->error ? error_text(app->error) : face_hints[app->face]);

    for(int i = 0; i < 9; i++) {
        int x = 20 + (i % 3) * 13;
        int y = 23 + (i / 3) * 13;
        char text[2] = {app->stickers[app->face * 9 + i], 0};
        canvas_draw_frame(canvas, x, y, 14, 14);
        if(app->sel == i) canvas_draw_frame(canvas, x + 1, y + 1, 12, 12);
        canvas_draw_str(canvas, x + 4, y + 11, text);
    }

    canvas_draw_str(canvas, 84, 35, "Prev");
    canvas_draw_str(canvas, 84, 55, app->face == 5 ? "Solve" : "Next");
    if(app->sel == SelPrev) canvas_draw_frame(canvas, 80, 25, 34, 14);
    if(app->sel == SelNext) canvas_draw_frame(canvas, 80, 45, 34, 14);
}

static void draw_solution(Canvas* canvas, const App* app) {
    static const char* const names[18] = {
        "F", "F2", "F'", "R", "R2", "R'", "B", "B2", "B'",
        "L", "L2", "L'", "U", "U2", "U'", "D", "D2", "D'"};
    char text[32];
    canvas_set_font(canvas, FontPrimary);
    if(app->length == 0) {
        canvas_draw_str(canvas, 0, 9, "Already solved!");
        return;
    }
    int first = app->page * PER_PAGE;
    int last = first + PER_PAGE < app->length ? first + PER_PAGE : app->length;
    snprintf(text, sizeof(text), "Moves %d-%d of %d", first + 1, last, app->length);
    canvas_draw_str(canvas, 0, 9, text);
    for(int i = first; i < last; i++) {
        int n = i - first;
        canvas_draw_str(canvas, 3 + (n % 5) * 25, 24 + (n / 5) * 13, names[app->moves[i]]);
    }
    canvas_set_font(canvas, FontSecondary);
    snprintf(
        text, sizeof(text), "< Front %c, Up %c >", app->stickers[4], app->stickers[4 * 9 + 4]);
    canvas_draw_str(canvas, 16, 62, text);
}

static void draw_callback(Canvas* canvas, void* context) {
    const App* app = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    if(app->scene == SceneInput) {
        draw_input(canvas, app);
    } else if(app->scene == SceneSolving) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 34, 35, "Solving...");
    } else {
        draw_solution(canvas, app);
    }
}

static void input_callback(InputEvent* event, void* context) {
    App* app = context;
    // never block the GUI thread while the solver is busy
    furi_message_queue_put(app->queue, event, 0);
}

static void cycle_color(App* app, int step) {
    static const char colors[] = "ROYGBW";
    char* sticker = &app->stickers[app->face * 9 + app->sel];
    const char* found = strchr(colors, *sticker);
    int i = found ? (int)(found - colors) : (step > 0 ? -1 : 0);
    *sticker = colors[(i + step + 6) % 6];
    app->error = CubeOk;
}

static void run_solver(App* app, ViewPort* view_port) {
    Cube cube;
    app->error = parse_cube(app->stickers, &cube);
    if(app->error != CubeOk) return;
    app->scene = SceneSolving;
    view_port_update(view_port);
    app->length = solve(cube, app->moves);
    app->page = 0;
    app->scene = app->length < 0 ? SceneInput : SceneSolution;
    furi_message_queue_reset(app->queue); // drop presses made while waiting
}

static void change_face(App* app, int face) {
    app->face = face;
    app->sel = 0;
    app->error = CubeOk;
}

// Returns false when the app should close
static bool handle_input(App* app, const InputEvent* event, ViewPort* view_port) {
    if(event->key == InputKeyBack && event->type == InputTypeLong) return false;
    if(event->type == InputTypeLong) {
        if(event->key == InputKeyOk && app->scene == SceneInput && app->sel < 9)
            cycle_color(app, -1);
        return true;
    }
    if(event->type != InputTypeShort) return true;

    if(app->scene == SceneSolution) {
        int pages = app->length ? (app->length + PER_PAGE - 1) / PER_PAGE : 1;
        if(event->key == InputKeyLeft && app->page > 0) app->page--;
        if(event->key == InputKeyRight && app->page < pages - 1) app->page++;
        if(event->key == InputKeyBack) app->scene = SceneInput; // entries are kept
        if(event->key == InputKeyOk) { // new cube
            reset_cube(app);
            app->scene = SceneInput;
        }
        return true;
    }

    int sel = app->sel;
    switch(event->key) {
    case InputKeyUp:
        if(sel == SelNext) app->sel = SelPrev;
        else if(sel < 9 && sel >= 3) app->sel -= 3;
        break;
    case InputKeyDown:
        if(sel == SelPrev) app->sel = SelNext;
        else if(sel < 6) app->sel += 3;
        break;
    case InputKeyLeft:
        if(sel == SelPrev) app->sel = 2;
        else if(sel == SelNext) app->sel = 8;
        else if(sel % 3) app->sel--;
        break;
    case InputKeyRight:
        if(sel < 9) {
            if(sel % 3 < 2) app->sel++;
            else app->sel = sel < 6 ? SelPrev : SelNext;
        }
        break;
    case InputKeyOk:
        if(sel < 9) cycle_color(app, 1);
        else if(sel == SelPrev) change_face(app, (app->face + 5) % 6);
        else if(app->face < 5) change_face(app, app->face + 1);
        else run_solver(app, view_port);
        break;
    case InputKeyBack:
        if(app->face == 0) return false;
        change_face(app, app->face - 1);
        break;
    default:
        break;
    }
    return true;
}

int32_t cube3_solver_app(void* p) {
    UNUSED(p);
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));
    reset_cube(app);
    app->queue = furi_message_queue_alloc(8, sizeof(InputEvent));

    ViewPort* view_port = view_port_alloc();
    view_port_draw_callback_set(view_port, draw_callback, app);
    view_port_input_callback_set(view_port, input_callback, app);
    Gui* gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(gui, view_port, GuiLayerFullscreen);

    InputEvent event;
    while(furi_message_queue_get(app->queue, &event, FuriWaitForever) == FuriStatusOk) {
        if(!handle_input(app, &event, view_port)) break;
        view_port_update(view_port);
    }

    gui_remove_view_port(gui, view_port);
    view_port_free(view_port);
    furi_record_close(RECORD_GUI);
    furi_message_queue_free(app->queue);
    free(app);
    return 0;
}