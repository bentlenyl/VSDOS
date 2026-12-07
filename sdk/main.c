#include "vsdos.h"

static const unsigned char font[8][7] = {
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 },
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F },
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F },
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A },
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 },
    { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
};

static int glyph_index(char character)
{
    switch (character) {
    case 'H': return 0;
    case 'E': return 1;
    case 'L': return 2;
    case 'O': return 3;
    case 'W': return 4;
    case 'R': return 5;
    case 'D': return 6;
    case ' ': return 7;
    default: return -1;
    }
}

static int draw_text(const char *text, vsdos_u32 x, vsdos_u32 y,
    unsigned char color, vsdos_u32 scale)
{
    vsdos_u32 character_index;

    for (character_index = 0; text[character_index] != '\0';
         ++character_index) {
        int glyph = glyph_index(text[character_index]);
        vsdos_u32 row;

        if (glyph < 0) {
            return 0;
        }
        for (row = 0; row < 7; ++row) {
            vsdos_u32 column;
            for (column = 0; column < 5; ++column) {
                vsdos_u32 scale_y;
                if ((font[glyph][row] & (1u << (4 - column))) == 0) {
                    continue;
                }
                for (scale_y = 0; scale_y < scale; ++scale_y) {
                    vsdos_u32 scale_x;
                    for (scale_x = 0; scale_x < scale; ++scale_x) {
                        vsdos_u32 pixel_x =
                            x + character_index * 6 * scale +
                            column * scale + scale_x;
                        vsdos_u32 pixel_y = y + row * scale + scale_y;
                        if (vsdos_video_put_pixel(pixel_x, pixel_y, color) != 0) {
                            return 0;
                        }
                    }
                }
            }
        }
    }
    return 1;
}

int main(void)
{
    static const char mode_error[] =
        "Unable to enter 320x200 graphics mode.\r\n";
    static const char draw_error[] = "Unable to draw Hello World.\r\n";
    static const char exit_message[] = "Hello World demo finished.\r\n";

    if (vsdos_video_set_mode(VSDOS_VIDEO_MODE_320X200_256) != 0) {
        vsdos_print(mode_error, sizeof(mode_error) - 1);
        return 1;
    }
    if (vsdos_video_clear(1) != 0 ||
        !draw_text("HELLO WORLD", 65, 92, 0, 3) ||
        !draw_text("HELLO WORLD", 62, 89, 14, 3)) {
        vsdos_video_set_mode(VSDOS_VIDEO_MODE_TEXT);
        vsdos_print(draw_error, sizeof(draw_error) - 1);
        return 1;
    }

    for (;;) {
        vsdos_u32 scan_code = vsdos_read_key();
        if (scan_code != 0 && (scan_code & 0x80) == 0) {
            break;
        }
    }

    if (vsdos_video_set_mode(VSDOS_VIDEO_MODE_TEXT) != 0) {
        vsdos_print(mode_error, sizeof(mode_error) - 1);
        return 1;
    }
    vsdos_print(exit_message, sizeof(exit_message) - 1);
    return 0;
}
