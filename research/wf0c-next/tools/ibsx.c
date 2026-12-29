// ibsx op|fetch PERF.DATA > OUT: 24 bytes for each sample with a user address below 1 << 32.
// op: u32 ip, u16 tag to retire, u16 completion to retire, u32 op_data >> 32, u32 op_data3 low, u16 miss latency, u16 tlb latency, u32 branch target
// fetch: u32 address, u16 latency, u16 0, u32 fetch control >> 32, u32 0, u64 extended control
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static uint64_t r8(const unsigned char* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t r4(const unsigned char* p) { uint32_t v; memcpy(&v, p, 4); return v; }
int main(int c, char** v)
{
    if (c != 3) return 2;
    int fetch = v[1][0] == 'f', fd = open(v[2], O_RDONLY); struct stat st; if (fd < 0 || fstat(fd, &st)) return 2;
    const unsigned char* b = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    uint64_t at_off = r8(b + 24), doff = r8(b + 40), dsize = r8(b + 48), type = r8(b + at_off + 24);
    uint64_t n = 0, kept = 0, lost = 0;
    if (type & (16 | 32)) { fprintf(stderr, "unexpected sample type %llx\n", (unsigned long long)type); return 1; }
    for (const unsigned char* p = b + doff; p < b + doff + dsize; p += *(const uint16_t*)(p + 6))
    {
        if (*(const uint16_t*)(p + 6) == 0) break;
        uint32_t t = r4(p); if (t == 2) lost += r8(p + 16); if (t != 9) continue;
        n++; const unsigned char* q = p + 8;
        static const uint32_t before[] = {1u << 16, 1, 2, 4, 8, 64, 512, 128, 256};
        for (int i = 0; i < 9; i++) if (type & before[i]) q += 8;
        uint32_t size = r4(q); q += 8; // size, caps
        unsigned char o[24]; memset(o, 0, 24);
        if (!fetch)
        {
            // registers: op_ctl, op_rip, op_data, op_data2, op_data3, dc_linad, dc_physad, brtarget
            uint64_t rip = r8(q + 8), d = r8(q + 16), d3 = r8(q + 32), bt = size >= 4 + 64 ? r8(q + 56) : 0; if (rip >> 32) continue;
            uint32_t a = (uint32_t)rip, dh = (uint32_t)(d >> 32), dl = (uint32_t)d3, tl = (uint32_t)bt; uint16_t cr = (uint16_t)d, tr = (uint16_t)(d >> 16), ml = (uint16_t)(d3 >> 32), tt = (uint16_t)(d3 >> 48);
            memcpy(o, &a, 4); memcpy(o + 4, &tr, 2); memcpy(o + 6, &cr, 2); memcpy(o + 8, &dh, 4); memcpy(o + 12, &dl, 4); memcpy(o + 16, &ml, 2); memcpy(o + 18, &tt, 2); memcpy(o + 20, &tl, 4);
        }
        else
        {
            // registers: fetch_ctl, linad, physad, extended control
            uint64_t ctl = r8(q), la = r8(q + 8), ext = size >= 4 + 32 ? r8(q + 24) : 0; if (la >> 32) continue;
            uint32_t a = (uint32_t)la, h = (uint32_t)(ctl >> 32); uint16_t l = (uint16_t)(ctl >> 32);
            memcpy(o, &a, 4); memcpy(o + 4, &l, 2); memcpy(o + 8, &h, 4); memcpy(o + 16, &ext, 8);
        }
        fwrite(o, 24, 1, stdout); kept++;
    }
    fprintf(stderr, "%s: %llu samples, %llu kept, %llu lost, type %llx\n", v[2], (unsigned long long)n, (unsigned long long)kept, (unsigned long long)lost, (unsigned long long)type);
    return 0;
}
