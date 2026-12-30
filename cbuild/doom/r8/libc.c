/* FREEDOOM app, the C library the engine needs (DDR): a first-fit malloc on a fixed arena, the string and character
   functions, printf-family formatting, a small sscanf, and stdio on files kept in memory (saved games last until
   power-off; nothing is written to the card). mem* and strlen/strcmp/strcpy come from cbuild/r8lib.c. */
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>
/* not <string.h>: TI's header defines some of these inline, and we define them all out of line here */
void *memcpy(void *, const void *, size_t); void *memset(void *, int, size_t);
size_t strlen(const char *); int strcmp(const char *, const char *); char *strcpy(char *, const char *);
int strncmp(const char *, const char *, size_t); int strcasecmp(const char *, const char *);
#include "r8doom.h"
void r8_console(const char *s);
void I_Quit(void);

/* ---------- malloc: blocks of { size, free } headers in one arena, first fit, merged with the next on free */
typedef struct blk { u32 size; u32 free; } blk;             /* size includes the header; 8-byte aligned */
static int heap_ready;
static blk *next_blk(blk *b) { return (blk *)((u8 *)b + b->size); }
static void heap_init(void) { blk *b = (blk *)HEAP_BASE; b->size = HEAP_SIZE; b->free = 1; heap_ready = 1; }
void *malloc(size_t n)
{
    if (!heap_ready) heap_init();
    u32 need = ((u32)n + 7u & ~7u) + sizeof(blk);
    for (blk *b = (blk *)HEAP_BASE; (u8 *)b < HEAP_BASE + HEAP_SIZE; b = next_blk(b)) {
        if (!b->free) continue;
        while ((u8 *)next_blk(b) < HEAP_BASE + HEAP_SIZE && next_blk(b)->free) b->size += next_blk(b)->size;
        if (b->size < need) continue;
        if (b->size - need >= 32) { blk *r = (blk *)((u8 *)b + need); r->size = b->size - need; r->free = 1; b->size = need; }
        b->free = 0;
        return b + 1;
    }
    return NULL;
}
void free(void *p) { if (p) ((blk *)p - 1)->free = 1; }
void *calloc(size_t a, size_t b) { void *p = malloc(a * b); if (p) memset(p, 0, a * b); return p; }
void *realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    u32 have = ((blk *)p - 1)->size - sizeof(blk);
    if (n <= have) return p;
    void *q = malloc(n);
    if (q) { memcpy(q, p, have); free(p); }
    return q;
}

/* ---------- characters and strings */
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isprint(int c) { return c >= 32 && c < 127; }
int isalpha(int c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
int toupper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
int tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int abs(int v) { return v < 0 ? -v : v; }
int strncmp(const char *a, const char *b, size_t n)
{ for (; n; n--, a++, b++) { if (*a != *b) return (u8)*a - (u8)*b; if (!*a) break; } return 0; }
int strcasecmp(const char *a, const char *b)
{ for (;; a++, b++) { int d = tolower((u8)*a) - tolower((u8)*b); if (d || !*a) return d; } }
int strncasecmp(const char *a, const char *b, size_t n)
{ for (; n; n--, a++, b++) { int d = tolower((u8)*a) - tolower((u8)*b); if (d || !*a) return d; } return 0; }
char *strncpy(char *d, const char *s, size_t n)
{ char *r = d; while (n && *s) { *d++ = *s++; n--; } while (n--) *d++ = 0; return r; }
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
char *strrchr(const char *s, int c) { const char *r = NULL; for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char *)r; } }
char *strstr(const char *h, const char *n)
{ size_t l = strlen(n); if (!l) return (char *)h; for (; *h; h++) if (*h == *n && !strncmp(h, n, l)) return (char *)h; return NULL; }
char *strdup(const char *s) { char *p = malloc(strlen(s) + 1); if (p) strcpy(p, s); return p; }
long strtol(const char *s, char **end, int base)
{
    while (isspace((u8)*s)) s++;
    int neg = 0; if (*s == '-' || *s == '+') neg = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') { s += 2; base = 16; }
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    long v = 0;
    for (;; s++) {
        int d = isdigit((u8)*s) ? *s - '0' : isalpha((u8)*s) ? (*s | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
double atof(const char *s)
{
    while (isspace((u8)*s)) s++;
    int neg = 0; if (*s == '-' || *s == '+') neg = *s++ == '-';
    double v = 0, f = 1;
    while (isdigit((u8)*s)) v = v * 10 + (*s++ - '0');
    if (*s == '.') for (s++; isdigit((u8)*s); s++) { f /= 10; v += f * (*s - '0'); }
    return neg ? -v : v;
}
char *getenv(const char *n) { (void)n; return NULL; }
int mkdir(const char *path, int mode) { (void)path; (void)mode; return 0; }
void exit(int code) { (void)code; I_Quit(); for (;;) ; }

/* ---------- formatting: %[-0][width|*][.precision|*][h|l|z] d i u x X c s p % (no floating point) */
int vsnprintf(char *buf, size_t size, const char *f, va_list ap)
{
    size_t n = 0;
#define OUT(ch) do { if (n + 1 < size) buf[n] = (char)(ch); n++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { OUT(*f); continue; }
        int left = 0, zero = 0, width = 0, prec = -1;
        for (f++; *f == '-' || *f == '0' || *f == '+' || *f == ' ' || *f == '#'; f++) { if (*f == '-') left = 1; if (*f == '0') zero = 1; }
        if (*f == '*') { width = va_arg(ap, int); f++; } else while (isdigit((u8)*f)) width = width * 10 + *f++ - '0';
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(ap, int); f++; } else while (isdigit((u8)*f)) prec = prec * 10 + *f++ - '0'; }
        while (*f == 'h' || *f == 'l' || *f == 'z') f++;        /* int, long and size_t are all 32 bits here */
        char tmp[16]; const char *s = tmp; int len = 0, neg = 0;
        switch (*f) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'p': {
            unsigned v = va_arg(ap, unsigned), base = *f == 'x' || *f == 'X' || *f == 'p' ? 16 : 10;
            if ((*f == 'd' || *f == 'i') && (int)v < 0) { neg = 1; v = 0u - v; }
            char *e = tmp + sizeof tmp; const char *dig = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            do *--e = dig[v % base]; while (v /= base);
            s = e; len = (int)(tmp + sizeof tmp - e);
            int digits = prec > len ? prec : len;
            if (prec >= 0) zero = 0;
            int pad = width - digits - neg;
            if (!left && !zero) for (; pad > 0; pad--) OUT(' ');
            if (neg) OUT('-');
            if (!left && zero) for (; pad > 0; pad--) OUT('0');
            for (int i = digits - len; i > 0; i--) OUT('0');
            for (int i = 0; i < len; i++) OUT(s[i]);
            for (; pad > 0; pad--) OUT(' ');
            continue; }
        case 'c': tmp[0] = (char)va_arg(ap, int); len = 1; break;
        case 's': s = va_arg(ap, const char *); if (!s) s = "(null)"; len = (int)strlen(s); if (prec >= 0 && len > prec) len = prec; break;
        case '%': tmp[0] = '%'; len = 1; break;
        case 0: f--; continue;
        default: tmp[0] = '?'; len = 1; break;
        }
        int pad = width - len;
        if (!left) for (; pad > 0; pad--) OUT(' ');
        for (int i = 0; i < len; i++) OUT(s[i]);
        for (; pad > 0; pad--) OUT(' ');
    }
#undef OUT
    if (size) buf[n < size ? n : size - 1] = 0;
    return (int)n;
}
int snprintf(char *buf, size_t size, const char *f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(buf, size, f, ap); va_end(ap); return r; }
int sprintf(char *buf, const char *f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(buf, 0x7FFFFFFF, f, ap); va_end(ap); return r; }
int vprintf(const char *f, va_list ap) { static char b[256]; int r = vsnprintf(b, sizeof b, f, ap); r8_console(b); return r; }
int printf(const char *f, ...) { va_list ap; va_start(ap, f); int r = vprintf(f, ap); va_end(ap); return r; }
int puts(const char *s) { r8_console(s); r8_console("\n"); return 0; }
int putchar(int c) { char b[2] = { (char)c, 0 }; r8_console(b); return c; }

/* ---------- sscanf: white space, literal characters, %d %i %x %o (what the engine's number parsing uses) */
int sscanf(const char *s, const char *f, ...)
{
    va_list ap; va_start(ap, f); int got = 0;
    for (; *f; f++) {
        if (isspace((u8)*f)) { while (isspace((u8)*s)) s++; continue; }
        if (*f != '%') { if (*s != *f) break; s++; continue; }
        f++;
        int base = *f == 'd' ? 10 : *f == 'x' || *f == 'X' ? 16 : *f == 'o' ? 8 : *f == 'i' ? 0 : -1;
        if (base < 0) break;
        char *e; long v = strtol(s, &e, base);
        if (e == s) break;
        *va_arg(ap, int *) = (int)v; got++; s = e;
    }
    va_end(ap);
    return got;
}

/* ---------- stdio on files in memory */
#define NFILES 16
#define NOPEN 8
typedef struct { char name[64]; u8 *data; u32 size, cap; } mfile;
typedef struct { mfile *f; u32 pos; int open, eof; } mhandle;
static mfile files[NFILES];
static mhandle handles[NOPEN];
FILE _ftable[_NFILE];                       /* stdin, stdout, stderr live here: anything written to them is text */
static mhandle *H(FILE *fp) { mhandle *h = (mhandle *)fp; return h >= handles && h < handles + NOPEN && h->open ? h : NULL; }
static mfile *find(const char *name)
{
    if (dm_wad_size && !strcasecmp(name, "freedoom1.wad")) {       /* the data file, for "does it exist" */
        static mfile wad; wad.data = WAD_BASE; wad.size = wad.cap = dm_wad_size; return &wad;
    }
    for (int i = 0; i < NFILES; i++) if (files[i].name[0] && !strcasecmp(files[i].name, name)) return &files[i];
    return NULL;
}
FILE *fopen(const char *name, const char *mode)
{
    mfile *f = find(name);
    if (mode[0] == 'r') { if (!f) return NULL; }
    else {
        if (f && f->data == WAD_BASE) return NULL;
        if (!f) {
            for (int i = 0; i < NFILES && !f; i++) if (!files[i].name[0]) f = &files[i];
            if (!f || strlen(name) >= sizeof f->name) return NULL;
            strcpy(f->name, name); f->data = NULL; f->cap = 0;
        }
        if (mode[0] == 'w') f->size = 0;
    }
    for (int i = 0; i < NOPEN; i++) if (!handles[i].open) {
        handles[i].f = f; handles[i].pos = mode[0] == 'a' ? f->size : 0; handles[i].open = 1; handles[i].eof = 0;
        return (FILE *)&handles[i];
    }
    return NULL;
}
int fclose(FILE *fp) { mhandle *h = H(fp); if (h) h->open = 0; return 0; }
int fflush(FILE *fp) { (void)fp; return 0; }
size_t fread(void *p, size_t sz, size_t n, FILE *fp)
{
    mhandle *h = H(fp); if (!h || !sz) return 0;
    u32 want = (u32)(sz * n), have = h->pos < h->f->size ? h->f->size - h->pos : 0;
    if (want > have) { want = have - have % (u32)sz; h->eof = 1; }
    memcpy(p, h->f->data + h->pos, want); h->pos += want;
    return want / sz;
}
size_t fwrite(const void *p, size_t sz, size_t n, FILE *fp)
{
    mhandle *h = H(fp);
    if (!h) {                                               /* stdout, stderr */
        const char *s = p; char b[2] = { 0, 0 };
        for (size_t i = 0; i < sz * n; i++) { b[0] = s[i]; r8_console(b); }
        return n;
    }
    mfile *f = h->f; u32 end = h->pos + (u32)(sz * n);
    if (f->data == WAD_BASE) return 0;
    if (end > f->cap) {
        u32 cap = f->cap ? f->cap : 4096; while (cap < end) cap *= 2;
        u8 *d = realloc(f->data, cap); if (!d) return 0;
        f->data = d; f->cap = cap;
    }
    memcpy(f->data + h->pos, p, sz * n); h->pos = end;
    if (end > f->size) f->size = end;
    return n;
}
int fseek(FILE *fp, long off, int whence)
{
    mhandle *h = H(fp); if (!h) return -1;
    long p = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)h->pos + off : (long)h->f->size + off;
    if (p < 0) return -1;
    h->pos = (u32)p; h->eof = 0;
    return 0;
}
long ftell(FILE *fp) { mhandle *h = H(fp); return h ? (long)h->pos : -1; }
int feof(FILE *fp) { mhandle *h = H(fp); return h ? h->eof : 1; }
int fgetc(FILE *fp) { unsigned char c; return fread(&c, 1, 1, fp) == 1 ? c : EOF; }
int fputc(int c, FILE *fp) { unsigned char b = (unsigned char)c; fwrite(&b, 1, 1, fp); return c; }
int fputs(const char *s, FILE *fp) { fwrite(s, 1, strlen(s), fp); return 0; }
char *fgets(char *s, int n, FILE *fp)
{
    int i = 0, c = EOF;
    while (i < n - 1 && (c = fgetc(fp)) != EOF) { s[i++] = (char)c; if (c == '\n') break; }
    s[i] = 0;
    return i || c != EOF ? s : NULL;
}
int vfprintf(FILE *fp, const char *f, va_list ap)
{
    static char b[512]; int r = vsnprintf(b, sizeof b, f, ap);
    fwrite(b, 1, r < (int)sizeof b ? r : (int)sizeof b - 1, fp);
    return r;
}
int fprintf(FILE *fp, const char *f, ...) { va_list ap; va_start(ap, f); int r = vfprintf(fp, f, ap); va_end(ap); return r; }
int fscanf(FILE *fp, const char *f, ...) { (void)fp; (void)f; return EOF; }     /* only for a settings file: there is none */
int remove(const char *name)
{
    mfile *f = find(name); if (!f || f->data == WAD_BASE) return -1;
    free(f->data); f->data = NULL; f->size = f->cap = 0; f->name[0] = 0;
    return 0;
}
int rename(const char *from, const char *to)
{
    mfile *f = find(from); if (!f || f->data == WAD_BASE || strlen(to) >= sizeof f->name) return -1;
    remove(to); strcpy(f->name, to);
    return 0;
}

/* ---------- odds and ends the engine's files refer to */
static int the_errno;
int *__c6xabi_errno_addr(void) { return &the_errno; }
double strtod(const char *s, char **end) { if (end) *end = (char *)s + strlen(s); return atof(s); }
