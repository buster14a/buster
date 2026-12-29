// place SYMS ORDER OUT SECONDS THREADS SPAN TRACE=WEIGHT... : looks for an order of the functions that misses a 32 KiB, 8-way L1I the least over the traces.
// Functions start on 64 bytes. SYMS: "address size name" of all functions, by address. ORDER: the order file now. SPAN: how far (bytes) a function may go from its place. Weight 0: only told.
#include <immintrin.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef struct { uint32_t addr, size; char name[120]; int heat; uint32_t home; } Fn;
typedef struct { uint16_t f, a, b; } Pc;
typedef struct { Pc* p; size_t n; double w; char name[64]; double miss0; } Tr;
static Fn* F; static int N; static Tr T[16]; static int NT; static int* best; static int H; static double bestc; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static double t_end; static uint32_t span; static uint32_t base0; static uint64_t evals;
static __m256i idx[9];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static uint64_t sim(const uint32_t* b16, const Tr* t)
{
    static __thread __m256i S[64]; memset(S, 0, sizeof S); uint64_t miss = 0;
    for (size_t i = 0; i < t->n; i++) { const Pc q = t->p[i]; const uint32_t b = b16[q.f]; uint32_t l = (b + q.a) >> 2; const uint32_t e = (b + q.b) >> 2;
        do { __m256i v = S[l & 63]; const __m256i x = _mm256_set1_epi32((int)(l + 1)); const uint32_t m = _mm256_cmpeq_epi32_mask(v, x); miss += m == 0; const uint32_t p = _tzcnt_u32(m | 0x80); v = _mm256_permutexvar_epi32(idx[p], v); S[l & 63] = _mm256_mask_mov_epi32(v, 1, x); } while (++l <= e); }
    return miss;
}
static void place(const int* o, uint32_t* b16) { uint32_t at = base0; for (int i = 0; i < H; i++) { b16[o[i]] = at >> 4; at += (F[o[i]].size + 63u) & ~63u; } for (int i = 0; i < N; i++) if (!F[i].heat) b16[i] = (at + F[i].addr) >> 4; }
static double cost(const uint32_t* b16, double* per) { double c = 0; for (int t = 0; t < NT; t++) if (T[t].w > 0 || per) { const double m = (double)sim(b16, &T[t]); if (per) per[t] = m; c += T[t].w * m / T[t].miss0; } return c; }
static void* run(void* arg)
{
    uint64_t r = 88172645463325252ull + (uint64_t)(uintptr_t)arg * 1234567; int* o = malloc(sizeof(int) * H); uint32_t* b = malloc(4 * N); uint32_t* bb = malloc(4 * N); double cur;
    pthread_mutex_lock(&mu); memcpy(o, best, sizeof(int) * H); cur = bestc; pthread_mutex_unlock(&mu); int since = 0; int* s = malloc(sizeof(int) * H);
#define R (r ^= r << 13, r ^= r >> 7, r ^= r << 17, r)
    while (now() < t_end) {
        memcpy(s, o, sizeof(int) * H); const int k = 1 + (int)(R % 3);
        for (int q = 0; q < k; q++) { const int i = (int)(R % H); int d = (R & 1) ? 1 + (int)(R % 12) : 1 + (int)(R % 200); if (R & 1) d = -d; int j = i + d; if (j < 0) j = 0; if (j >= H) j = H - 1; const int f = s[i]; if (i < j) memmove(s + i, s + i + 1, sizeof(int) * (j - i)); else memmove(s + j + 1, s + j, sizeof(int) * (i - j)); s[j] = f; }
        place(s, b); bool_ok: ; int ok = 1; for (int i = 0; i < H && ok; i++) { const int64_t d = (int64_t)(b[s[i]] << 4) - (int64_t)F[s[i]].home; ok = d <= (int64_t)span && -d <= (int64_t)span; }
        if (!ok) continue;
        const double c = cost(b, NULL); __atomic_add_fetch(&evals, 1, __ATOMIC_RELAXED);
        const double temp = 0.0006 * (t_end - now()) / 600.0; if (c < cur || (temp > 0 && (double)(R % 1000000) / 1e6 < exp((cur - c) / temp))) { cur = c; int* z = o; o = s; s = z; }
        pthread_mutex_lock(&mu); if (cur < bestc) { bestc = cur; memcpy(best, o, sizeof(int) * H); since = 0; } else if (++since > 400) { memcpy(o, best, sizeof(int) * H); cur = bestc; since = 0; } pthread_mutex_unlock(&mu);
    }
    return NULL;
}
int main(int c, char** v)
{
    for (int p = 0; p < 9; p++) { int32_t x[8]; for (int i = 0; i < 8; i++) x[i] = i == 0 ? (p < 8 ? p : 7) : i <= p ? i - 1 : i; idx[p] = _mm256_loadu_si256((void*)x); }
    F = calloc(8192, sizeof(Fn)); FILE* f = fopen(v[1], "r"); while (fscanf(f, "%x %x %119s", &F[N].addr, &F[N].size, F[N].name) == 3) N++; fclose(f);
    const double secs = atof(v[4]); const int nth = atoi(v[5]); span = (uint32_t)atoi(v[6]);
    for (int i = 7; i < c; i++) { Tr* t = &T[NT++]; char p[300]; const char* q = strchr(v[i], '='); snprintf(p, sizeof p, "%.*s", (int)(q - v[i]), v[i]); t->w = atof(q + 1); const char* z = strrchr(p, '/'); snprintf(t->name, sizeof t->name, "%s", z ? z + 1 : p);
        f = fopen(p, "r"); fseek(f, 0, SEEK_END); const size_t n = (size_t)ftell(f) / 8; rewind(f); uint32_t* w = malloc(n * 8); if (fread(w, 8, n, f) != n) return 1; fclose(f); t->p = malloc(n * sizeof(Pc)); uint32_t last[7] = { 0 }; uint32_t lf = 0, li = 0;
        for (size_t k = 0; k < n; k++) { const uint32_t a = w[2 * k] + 0x400000u, e = a + w[2 * k + 1] - 1u; uint32_t x = li; if (!(a >= F[x].addr && a < F[x].addr + F[x].size)) { int lo = 0, hi = N - 1; while (lo < hi) { int m = (lo + hi + 1) / 2; if (F[m].addr <= a) lo = m; else hi = m - 1; } x = (uint32_t)lo; li = x; }
            if (a >= F[x].addr + ((F[x].size + 15u) & ~15u)) continue; // stubs without a symbol
            int fresh = 0; for (uint32_t l = a >> 6; l <= e >> 6; l++) { int j = 0; while (j < 7 && last[j] != l) j++; if (j == 7) { fresh = 1; j = 6; } for (; j > 0; j--) last[j] = last[j - 1]; last[0] = l; }
            F[x].heat = 1; if (!fresh) continue; const uint32_t o = F[x].addr & ~15u; Pc q2 = { (uint16_t)x, (uint16_t)((a - o) >> 4), (uint16_t)((e - o) >> 4) }; (void)lf; t->p[t->n++] = q2; }
        free(w); fprintf(stderr, "%s: %zu pieces, %zu kept\n", t->name, n, t->n); }
    if (strcmp(v[2], "-") != 0) { f = fopen(v[2], "r"); char nm[160]; while (fscanf(f, "%159s", nm) == 1) for (int i = 0; i < N; i++) if (strcmp(F[i].name, nm) == 0) F[i].heat = 1; fclose(f); }
    best = malloc(sizeof(int) * N); for (int i = 0; i < N; i++) if (F[i].heat) best[H++] = i; base0 = F[best[0]].addr & ~63u; for (int i = 0; i < N; i++) F[i].home = F[i].addr;
    uint32_t* b = malloc(4 * N); uint32_t at = base0; for (int i = 0; i < H; i++) { F[best[i]].home = at; at += (F[best[i]].size + 63u) & ~63u; } fprintf(stderr, "%d functions run, %u KB\n", H, (at - base0) >> 10);
    for (int t = 0; t < NT; t++) T[t].miss0 = 1; for (int i = 0; i < N; i++) b[i] = F[i].addr >> 4; double per[16]; cost(b, per); for (int t = 0; t < NT; t++) { T[t].miss0 = per[t]; printf("%s: %.0fK misses as it is\n", T[t].name, per[t] / 1e3); }
    if (strcmp(v[2], "-") != 0) { f = fopen(v[2], "r"); char nm[160]; int k = 0; int* z = malloc(sizeof(int) * N); char* used = calloc(N, 1); while (fscanf(f, "%159s", nm) == 1) for (int i = 0; i < N; i++) if (!used[i] && F[i].heat && strcmp(F[i].name, nm) == 0) { z[k++] = i; used[i] = 1; break; } for (int i = 0; i < H; i++) if (!used[best[i]]) z[k++] = best[i]; memcpy(best, z, sizeof(int) * H); fclose(f); }
    double W = 0; for (int t = 0; t < NT; t++) W += T[t].w; for (int t = 0; t < NT; t++) T[t].w /= W; double t0 = now(); place(best, b); bestc = cost(b, per); printf("packed %.4f (%.0f ms):", bestc, (now() - t0) * 1e3); for (int t = 0; t < NT; t++) printf(" %.3f", per[t] / T[t].miss0); puts("");
    { srand(1); int* s = malloc(sizeof(int) * H); double A = 0, M = 9; for (int k = 0; k < 12; k++) { memcpy(s, best, sizeof(int) * H); for (int i = 0; i + 1 < H; i++) { int j = i + rand() % 8; if (j < H) { int z = s[i]; s[i] = s[j]; s[j] = z; } } place(s, b); const double x = cost(b, NULL); A += x / 12; M = x < M ? x : M; } printf("12 orders with neighbours exchanged: mean %.4f, best %.4f\n", A, M); }
    fflush(stdout); t_end = now() + secs; pthread_t th[64]; for (int i = 0; i < nth; i++) pthread_create(&th[i], NULL, run, (void*)(uintptr_t)(i + 1));
    for (int i = 0; i < nth; i++) pthread_join(th[i], NULL); place(best, b); cost(b, per); printf("found %.4f after %lu orders:", bestc, (unsigned long)evals); for (int t = 0; t < NT; t++) printf(" %s %.3f", T[t].name, per[t] / T[t].miss0); puts("");
    f = fopen(v[3], "w"); for (int i = 0; i < H; i++) fprintf(f, "%s\n", F[best[i]].name); fclose(f); return 0;
}
