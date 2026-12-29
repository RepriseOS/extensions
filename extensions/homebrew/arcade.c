/* SPDX-License-Identifier: GPL-3.0-only */

#include "arcade.h"

#include "carts.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

/* What eapp-pack writes for a package, with the engine as the only file. The
 * cart's id names its folder for saves. HeapSize is HEAP_KIB of
 * arcade/Makefile. */
#define PLATFORM(id)                                     \
    "<dict><key>PlatformID</key><integer>" id "</integer>" \
    "<key>PlatformVersion</key><integer>1</integer>"     \
    "<key>BuildID</key><integer>1</integer>"             \
    "<key>ExecutablePath</key><string>arcade.eapp</string>" \
    "<key>LaunchingArtwork</key><string>" CART_ICON_LEAF "</string></dict>"
static const char manifest[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
    "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
    "<plist version=\"1.0\"><dict>"
    "<key>Name</key><string>Arcade</string>"
    "<key>BuildIdentifier</key><string>arcade</string>"
    "<key>GUID</key><string>arcade</string>"
    "<key>Version</key><string>1.0</string>"
    "<key>HeapSize</key><integer>1024</integer>"
    "<key>UserDataPath</key><string>%s</string>"
    "<key>Files</key><array><dict>"
    "<key>Path</key><string>arcade.eapp</string>"
    "<key>Size</key><integer>0</integer>"
    "<key>DRM</key><false/><key>Verify</key><false/></dict></array>"
    "<key>Platforms</key><array>" PLATFORM("2") PLATFORM("3") "</array>"
    "</dict></plist>\n";

int arcade_read_manifest(rv_extension_handle self, const char *id, void *out_manifest)
{
    uint32_t parser[GameManifestParser_bytes / sizeof(uint32_t)];
    uint32_t bytes = sizeof manifest + strlen(id);
    char *text = rv_alloc(self, bytes);
    if (!text)
        return 0;
    bytes = rv_format(text, bytes, manifest, id);
    /* The parser reads the text in place until it returns. */
    GameManifestParser_Init(parser, text, bytes);
    int read = GameManifestParser_Parse(parser, out_manifest);
    GameManifestParser_Destroy(parser);
    rv_free(self, text);
    return read;
}

int arcade_read_program(rv_extension_handle self, void *buffer, uint32_t capacity,
                        uint32_t *out_bytes)
{
    struct rv_file *file;
    uint32_t bytes = 0, got = 0;
    if (rv_file_open(self, "asset:arcade", RV_FILE_READ, &file) != RV_OK)
        return 0;
    int read = rv_file_size(self, file, &bytes) == RV_OK && bytes && bytes <= capacity &&
               rv_file_read(self, file, buffer, bytes, &got) == RV_OK && got == bytes;
    rv_file_close(self, file);
    *out_bytes = read ? bytes : 0;
    return read;
}
