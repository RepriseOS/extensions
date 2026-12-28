/* SPDX-License-Identifier: GPL-3.0-only */

/* The string functions the Arcade engine calls. memcpy, memmove, memset and
 * memcmp are the eApp runtime's, the others string.c's. */
#ifndef ARCADE_STRING_H
#define ARCADE_STRING_H

#include <stddef.h>

void *memcpy(void *to, const void *from, size_t bytes);
void *memmove(void *to, const void *from, size_t bytes);
void *memset(void *to, int value, size_t bytes);
int memcmp(const void *a, const void *b, size_t bytes);
void *memchr(const void *from, int value, size_t bytes);
size_t strlen(const char *text);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t bytes);
char *strcpy(char *to, const char *from);
char *strcat(char *to, const char *from);
char *strchr(const char *text, int value);

#endif
