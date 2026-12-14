/* SPDX-License-Identifier: GPL-3.0-only */

/* The service of the Languages extension, for rv_extension_service(LANGUAGES_ID). */

#pragma once

#define LANGUAGES_ID "languages"

struct languages_service {
    /* The ISO 15924 script of the chosen language when its file names one,
     * such as "Hebr", else "". Any task. */
    const char *(*script)(void);
};
