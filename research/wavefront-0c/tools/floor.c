// The cheapest process that a compile of one file can be: no libc start, read the last argument's file, write as many bytes as
// OBJ_BYTES to its .o in the working directory, exit. Mode by argv[0]'s last character: e exit only, r read, w read and write.
static long sc(long n, long a, long b, long c, long d, long e, long f) { long r; register long r10 __asm__("r10") = d; register long r8 __asm__("r8") = e; register long r9 __asm__("r9") = f; __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return r; }
static char buf[1 << 20] __attribute__((aligned(4096)));
__attribute__((noreturn, used)) void go(long* sp) {
    long c = sp[0]; char** v = (char**)(sp + 1); char* n = v[0]; while (*n) n++; char m = n[-1];
    if (m != 'e') { long fd = sc(2, (long)v[c - 1], 0, 0, 0, 0, 0); long g = sc(0, fd, (long)buf, sizeof buf, 0, 0, 0); (void)g;
        if (m == 'w') { char* b = v[c - 1]; char* q = b; for (; *q; q++) if (*q == '/') b = q + 1; char o[256]; int i = 0; for (; b[i] && i < 250; i++) o[i] = b[i]; o[i - 1] = 'o'; o[i] = 0; long w = sc(2, (long)o, 0101, 0644, 0, 0, 0); sc(1, w, (long)buf, 2048, 0, 0, 0); } }
    sc(231, 0, 0, 0, 0, 0, 0); __builtin_unreachable();
}
__asm__(".globl _start\n_start:\n mov %rsp,%rdi\n and $-16,%rsp\n call go\n");
