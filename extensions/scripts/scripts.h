/* SPDX-License-Identifier: GPL-3.0-only */

/* The service of the Scripts extension, for rv_extension_service(SCRIPTS_ID). */

#pragma once

#define SCRIPTS_ID "scripts"

struct scripts_service {
    /* 1 when Scripts draws `script`, an ISO 15924 code such as "Hebr". */
    int (*supports)(const char *script);
};
