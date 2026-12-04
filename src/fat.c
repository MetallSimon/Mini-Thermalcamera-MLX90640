#include "fat.h"
#include "spiflash.h"

#define SEC        512u
#define FAT1_OFF   (8u * SEC)
#define FAT2_OFF   (24u * SEC)
#define FAT_BYTES  (16u * SEC)
#define ROOT_OFF   (40u * SEC)
#define ROOT_ENT   512
#define DATA_OFF   (72u * SEC)
#define CL_ADDR(c) (DATA_OFF + ((uint32_t)(c) - 2u) * 4096u)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, (uint16_t)v); wr16(p + 2, (uint16_t)(v >> 16)); }

static uint16_t fat_get(int c) { uint8_t b[2]; sf_read(FAT1_OFF + (uint32_t)c * 2, b, 2); return rd16(b); }

int fat_mount(void)
{
    uint8_t b[64]; uint8_t sig[2];
    sf_read(0, b, 64); sf_read(510, sig, 2);
    if (sig[0] != 0x55 || sig[1] != 0xAA) return -1;
    if (rd16(b + 11) != 512 || b[13] != 8 || rd16(b + 14) != 8 || b[16] != 2 ||
        rd16(b + 17) != ROOT_ENT || rd16(b + 19) != 32768 || rd16(b + 22) != 16) return -1;
    return 0;
}

void fat_format(void)
{
    static const uint8_t boot[62] = {
        0xEB, 0x3C, 0x90, 'T', 'H', 'R', 'M', 'C', 'A', 'M', ' ', 0x00, 0x02, 8, 8, 0, 2, 0x00, 0x02,
        0x00, 0x80, 0xF8, 16, 0, 32, 0, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0x29, 0x26, 0x12, 0x03, 0x20,
        'T', 'H', 'E', 'R', 'M', 'A', 'L', 'C', 'A', 'M', ' ', 'F', 'A', 'T', '1', '6', ' ', ' ', ' ' };
    for (int i = 0; i < 4096; i++) g_blk[i] = 0;
    for (int i = 0; i < 62; i++) g_blk[i] = boot[i];
    g_blk[510] = 0x55; g_blk[511] = 0xAA;
    sf_write_block(0, g_blk);
    for (int i = 0; i < 512; i++) g_blk[i] = 0;
    for (uint32_t a = FAT1_OFF; a < DATA_OFF; a += 4096) {         /* FATs + root */
        g_blk[0] = g_blk[1] = g_blk[2] = g_blk[3] = 0;
        if (a == FAT1_OFF || a == FAT2_OFF) { g_blk[0] = 0xF8; g_blk[1] = g_blk[2] = g_blk[3] = 0xFF; }
        if (a == ROOT_OFF) {                                          /* volume label */
            const char *l = "THERMALCAM ";
            for (int i = 0; i < 11; i++) g_blk[i] = (uint8_t)l[i];
            g_blk[11] = 0x08;
        } else for (int i = 4; i < 32; i++) g_blk[i] = 0;
        sf_write_block(a, g_blk);
        for (int i = 0; i < 32; i++) g_blk[i] = 0;
    }
}

int fat_free_clusters(void)
{
    int n = 0;
    for (uint32_t a = 0; a < FAT_BYTES; a += 4096) {
        sf_read(FAT1_OFF + a, g_blk, 4096);
        for (int i = 0; i < 2048; i++) {
            int c = (int)(a / 2) + i;
            if (c >= 2 && c < FAT_CLUSTERS + 2 && rd16(g_blk + i * 2) == 0) n++;
        }
    }
    return n;
}

static int is_bmp(const uint8_t *e)
{
    return e[0] != 0 && e[0] != 0xE5 && !(e[11] & 0x18) && e[8] == 'B' && e[9] == 'M' && e[10] == 'P';
}

int fat_list_bmp(uint16_t *idx, int max)
{
    int n = 0; uint8_t e[32];
    for (int i = 0; i < ROOT_ENT && n < max; i++) {
        sf_read(ROOT_OFF + i * 32u, e, 32);
        if (e[0] == 0) break;
        if (is_bmp(e)) idx[n++] = (uint16_t)i;
    }
    return n;
}

int fat_next_img_number(void)
{
    int mx = 0; uint8_t e[32];
    for (int i = 0; i < ROOT_ENT; i++) {
        sf_read(ROOT_OFF + i * 32u, e, 32);
        if (e[0] == 0) break;
        if (is_bmp(e) && e[0] == 'I' && e[1] == 'M' && e[2] == 'G' && e[3] == '_') {
            int v = 0;
            for (int k = 4; k < 8; k++) v = v * 10 + (e[k] >= '0' && e[k] <= '9' ? e[k] - '0' : 0);
            if (v > mx) mx = v;
        }
    }
    return mx + 1;
}

int fat_open(int di, fat_file_t *f)
{
    uint8_t e[32];
    sf_read(ROOT_OFF + di * 32u, e, 32);
    int k = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) f->name[k++] = (char)e[i];
    f->name[k++] = '.';
    for (int i = 8; i < 11 && e[i] != ' '; i++) f->name[k++] = (char)e[i];
    f->name[k] = 0;
    f->size = rd32(e + 28);
    uint16_t c = rd16(e + 26);
    f->n = 0;
    while (c >= 2 && c < FAT_CLUSTERS + 2 && f->n < FAT_MAXCHAIN) { f->cl[f->n++] = c; c = fat_get(c); }
    return f->n ? 0 : -1;
}

void fat_read(const fat_file_t *f, uint32_t off, void *buf, uint32_t n)
{
    uint8_t *p = buf;
    while (n) {
        uint32_t ci = off / 4096, co = off % 4096, chunk = 4096 - co;
        if (chunk > n) chunk = n;
        if (ci < f->n) sf_read(CL_ADDR(f->cl[ci]) + co, p, chunk);
        else for (uint32_t i = 0; i < chunk; i++) p[i] = 0;
        p += chunk; off += chunk; n -= chunk;
    }
}

/* set FAT entries in both copies; list is processed block by block (read-modify-write) */
static void fat_set(const uint16_t *cl, const uint16_t *val, int n)
{
    for (int copy = 0; copy < 2; copy++) {
        uint32_t base = copy ? FAT2_OFF : FAT1_OFF, cur = 0xFFFFFFFF;
        for (int i = 0; i <= n; i++) {
            uint32_t blk = i < n ? (base + cl[i] * 2u) & ~0xFFFu : 0xFFFFFFFF;
            if (blk != cur) {
                if (cur != 0xFFFFFFFF) sf_write_block(cur, g_blk);
                if (blk == 0xFFFFFFFF) break;
                sf_read(blk, g_blk, 4096); cur = blk;
            }
            wr16(g_blk + ((base + cl[i] * 2u) & 0xFFFu), val[i]);
        }
    }
}

static void dir_update(int di, const uint8_t *entry)     /* entry = NULL: mark deleted */
{
    uint32_t a = ROOT_OFF + di * 32u, blk = a & ~0xFFFu;
    sf_read(blk, g_blk, 4096);
    if (entry) for (int i = 0; i < 32; i++) g_blk[(a & 0xFFF) + i] = entry[i];
    else g_blk[a & 0xFFF] = 0xE5;
    sf_write_block(blk, g_blk);
}

int fat_delete(int di)
{
    fat_file_t f;
    if (fat_open(di, &f) == 0) {
        static uint16_t zero[FAT_MAXCHAIN];
        fat_set(f.cl, zero, f.n);
    }
    dir_update(di, 0);
    return 0;
}

/* ---- streaming writer ---- */
static uint16_t w_cl[FAT_MAXCHAIN], w_n, w_next;
static uint32_t w_fill, w_size;
static uint8_t w_entry[32];
static int w_err;

int fat_create(const char *name83)
{
    for (int i = 0; i < 32; i++) w_entry[i] = 0;
    for (int i = 0; i < 11; i++) w_entry[i] = (uint8_t)name83[i];
    w_entry[11] = 0x20;                                   /* archive */
    wr16(w_entry + 24, (uint16_t)(((2026 - 1980) << 9) | (1 << 5) | 1));
    wr16(w_entry + 16, rd16(w_entry + 24));
    w_n = 0; w_next = 2; w_fill = 0; w_size = 0; w_err = 0;
    return 0;
}

static int alloc_cluster(void)
{
    while (w_next < FAT_CLUSTERS + 2) {
        uint16_t c = w_next++;
        if (fat_get(c) == 0) return c;
    }
    return -1;
}

static void flush_block(void)
{
    if (w_n >= FAT_MAXCHAIN) { w_err = 1; return; }
    int c = alloc_cluster();
    if (c < 0) { w_err = 1; return; }
    for (uint32_t i = w_fill; i < 4096; i++) g_blk[i] = 0;
    sf_write_block(CL_ADDR(c), g_blk);
    w_cl[w_n++] = (uint16_t)c;
    w_fill = 0;
}

int fat_write(const void *data, uint32_t n)
{
    const uint8_t *p = data;
    while (n && !w_err) {
        uint32_t k = 4096 - w_fill; if (k > n) k = n;
        for (uint32_t i = 0; i < k; i++) g_blk[w_fill + i] = p[i];
        w_fill += k; p += k; n -= k; w_size += k;
        if (w_fill == 4096) flush_block();
    }
    return w_err ? -1 : 0;
}

int fat_close(void)
{
    if (w_fill && !w_err) flush_block();
    if (w_err || !w_n) return -1;
    /* find a free directory entry */
    int di = -1; uint8_t e[32];
    for (int i = 0; i < ROOT_ENT; i++) {
        sf_read(ROOT_OFF + i * 32u, e, 32);
        if (e[0] == 0 || e[0] == 0xE5) { di = i; break; }
    }
    if (di < 0) return -1;
    static uint16_t val[FAT_MAXCHAIN];
    for (int i = 0; i < w_n; i++) val[i] = i + 1 < w_n ? w_cl[i + 1] : 0xFFFF;
    fat_set(w_cl, val, w_n);                              /* chain first, then the directory entry */
    wr16(w_entry + 26, w_cl[0]);
    wr32(w_entry + 28, w_size);
    dir_update(di, w_entry);
    return 0;
}

int fat_find(const char *name83)
{
    uint8_t e[32];
    for (int i = 0; i < ROOT_ENT; i++) {
        sf_read(ROOT_OFF + i * 32u, e, 32);
        if (e[0] == 0) break;
        if (e[0] == 0xE5 || (e[11] & 0x0F) == 0x0F) continue;
        int k = 0; while (k < 11 && e[k] == (uint8_t)name83[k]) k++;
        if (k == 11) return i;
    }
    return -1;
}

int fat_exists(const char *name83) { return fat_find(name83) >= 0; }

int fat_rename(int di, const char *name83)
{
    uint8_t e[32];
    sf_read(ROOT_OFF + di * 32u, e, 32);
    for (int i = 0; i < 11; i++) e[i] = (uint8_t)name83[i];
    dir_update(di, e);
    return 0;
}

int fat_write_file(const char *name83, const void *data, uint32_t n)
{
    fat_create(name83);
    fat_write(data, n);
    return fat_close();
}
