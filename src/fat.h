#pragma once
#include <stdint.h>
/* Minimal FAT16 on the 16 MB SPI flash: 512 B sectors, 4 KB clusters (= flash erase blocks), root dir only.
 * Layout (sectors): 0 boot | 8-23 FAT1 | 24-39 FAT2 | 40-71 root (512 entries) | 72.. data (4087 clusters) */
#define FAT_CLUSTERS 4087
#define FAT_MAXCHAIN 64                    /* files up to 256 KB */

typedef struct {
    char name[13];
    uint32_t size;
    uint16_t n, cl[FAT_MAXCHAIN];
} fat_file_t;

int  fat_mount(void);                      /* 0 = ok, -1 = not formatted for this firmware */
void fat_format(void);
int  fat_free_clusters(void);
int  fat_list_bmp(uint16_t *dir_idx, int max);         /* root entries of *.BMP files */
int  fat_open(int dir_idx, fat_file_t *f);
void fat_read(const fat_file_t *f, uint32_t off, void *buf, uint32_t n);
int  fat_delete(int dir_idx);
int  fat_next_img_number(void);
int  fat_exists(const char *name83);
int  fat_find(const char *name83);                     /* root entry index or -1 */
int  fat_rename(int dir_idx, const char *name83);
int  fat_write_file(const char *name83, const void *data, uint32_t n);   /* 0 = ok */
/* streaming write of one new file */
int  fat_create(const char *name83);       /* 11 chars, e.g. "IMG_0001BMP" */
int  fat_write(const void *data, uint32_t n);
int  fat_close(void);                      /* 0 = ok */
