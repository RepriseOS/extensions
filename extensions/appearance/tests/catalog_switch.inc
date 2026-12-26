/* Hand-written for the host tests, in the shape tools/catalog_inc.py writes.
 * The checksums are filled in once the bank is built. */
#define CATALOG_FILE_OFFSET 0x1000u
static uint16_t catalog_crcs[CATALOG_COUNT];
static const struct accent_art accent_art[] = {{5, ACCENT_PLAYBACK},
                                               {3, RVT_ROLE_ON_ACCENT},
                                               {7, ACCENT_HUE},
                                               {8, RVT_ROLE_ACCENT_TEXT}};
