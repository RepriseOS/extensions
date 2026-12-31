// SPDX-License-Identifier: GPL-3.0-only
/* test_fat IMAGE: list every folder and its extent. test_fat IMAGE SEED: damage a copy in memory. */
#include "fat.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *image;
static uint32_t sectors, reads;
static struct fat_volume volume;

static int read_image(void *handle, uint32_t sector, void *out, uint32_t count)
{
    (void)handle;
    reads++;
    if (sector > sectors || count > sectors - sector) {
        return 1;
    }
    memcpy(out, image + (size_t)sector * FAT_SECTOR, (size_t)count * FAT_SECTOR);
    return 0;
}

struct folder {
    char path[4096];
    uint32_t cluster;
};
static struct folder pending[4096];
static unsigned count, quiet;

static int show(void *ctx, const struct fat_entry *e)
{
    const struct folder *f = ctx;
    if (!quiet) {
        printf("%c\t%s/%s\t%u\t%u\n",
               e->foreign  ? '?'
               : e->folder ? 'd'
                           : 'f',
               f->path, e->name, e->size, e->modified);
    }
    if (e->folder && count < 4096 && strlen(f->path) + strlen(e->name) + 2 < sizeof f->path) {
        snprintf(pending[count].path, sizeof f->path, "%s/%s", f->path, e->name);
        pending[count++].cluster = e->cluster;
    }
    return 0;
}

static int extent(void *ctx, uint32_t sector, uint32_t n)
{
    if (!quiet) {
        printf("x\t%s\t%u\t%u\n", ((struct folder *)ctx)->path, sector, n);
    }
    return 0;
}

static enum fat_result walk(void)
{
    enum fat_result result = fat_open(&volume, (struct fat_disk){NULL, read_image});
    if (result != FAT_OK) {
        return result;
    }
    pending[0].path[0] = 0;
    pending[0].cluster = volume.root;
    count = 1;
    for (unsigned i = 0; i < count && i < 4096; i++) {
        struct folder f = pending[i];
        struct fat_visitor visitor = {&f, show, extent};
        enum fat_result listed = fat_list(&volume, f.cluster, &visitor);
        if (listed != FAT_OK) {
            result = listed;
        }
    }
    return result;
}

int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb");
    assert(argc > 1 && f && !fseek(f, 0, SEEK_END));
    long bytes = ftell(f);
    rewind(f);
    image = malloc((size_t)bytes);
    assert(image && fread(image, 1, (size_t)bytes, f) == (size_t)bytes);
    fclose(f);
    sectors = (uint32_t)(bytes / FAT_SECTOR);
    if (argc == 2) {
        enum fat_result result = walk();
        fprintf(stderr, "result=%d reads=%u\n", result, reads);
        return result;
    }
    quiet = 1;
    assert(walk() == FAT_OK);
    uint32_t data = volume.data, fat = volume.fat;
    unsigned char *whole = malloc((size_t)bytes);
    assert(whole);
    memcpy(whole, image, (size_t)bytes);
    srand((unsigned)atoi(argv[2]));
    unsigned results[5] = {0};
    for (unsigned round = 0; round < 400; round++) {
        size_t base = round % 4 == 0 ? 0 : round % 4 == 1 ? fat * 512u : data * 512u;
        size_t span = round % 4 == 0 ? 90 : round % 4 == 1 ? 8192 : 262144;
        for (unsigned i = 0; i < 1u + round % 40; i++) {
            image[base + (size_t)rand() % span] = (unsigned char)rand();
        }
        results[walk()]++;
        memcpy(image, whole, (size_t)bytes);
    }
    printf("damaged volumes: %u read, %u damaged, %u unreadable, %u unsupported\n", results[0], results[1],
           results[2], results[4]);
    free(whole);
    free(image);
}
