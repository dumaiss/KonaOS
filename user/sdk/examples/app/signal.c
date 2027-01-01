/** Signal Run reads a maze and sound sequence from its running package. */
#include "kos.h"
#include "kos/app.h"
#include "kos/gfx.h"
#include "kos/keyboard.h"
#include "kos/kres_konaos.h"
#include "kos/sound.h"
#include "kos/timer.h"

#define COLS 12
#define ROWS 8
#define TRACK 4u

static const char save_path[] = "/fs/SIGNAL.SAV";
static const struct gfx_text_style ink = {0xFF, 0x04, 0, GFX_FONT_6X8};
static char map[ROWS][COLS + 1], notes[TRACK][3];
static uint8_t x, y, remaining;
static uint16_t moves, record;

/** Require a resource's exact payload size and release its borrowed cursor. */
static int resource(kres_container *app, const char *name, void *data, uint16_t length)
{
    kres_resource r;
    int got, rc = kres_get(app, name, &r, KRES_OPEN_READ);
    char extra;

    if (rc < 0) return rc;
    got = kres_read_direct(&r, data, length);
    if (got == (int)length) {
        rc = kres_read_direct(&r, &extra, 1);
        if (rc > 0) rc = -KOS_EINVAL;
    } else {
        rc = got < 0 ? got : -KOS_EIO;
    }
    (void)kres_rclose(&r);
    return rc;
}

/** Decode a score digit, with FFh distinguishing invalid input. */
static uint8_t hex(char c)
{
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
    if (c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
    return 0xFF;
}

/** Validate both resources and initialize the new round. */
static int init_round(void)
{
    uint8_t row, col, starts = 0, exits = 0;

    remaining = 0;
    moves = 0;
    for (row = 0; row < TRACK; ++row) {
        if (hex(notes[row][0]) > 3 || hex(notes[row][1]) > 15 || notes[row][2] != '\n')
            return -KOS_EINVAL;
    }
    for (row = 0; row < ROWS; ++row) {
        if (map[row][COLS] != '\n') return -KOS_EINVAL;
        for (col = 0; col < COLS; ++col) {
            switch (map[row][col]) {
            case 'P':
                x = col;
                y = row;
                map[row][col] = '.';
                ++starts;
                break;
            case 'E': ++exits; break;
            case '*': ++remaining; break;
            case '#': case '.': break;
            default: return -KOS_EINVAL;
            }
        }
    }
    return starts == 1 && exits == 1 && remaining ? 0 : -KOS_EINVAL;
}

/** Reopen by origin and release the file before drawing the next round. */
static int load_round(void)
{
    kres_container app;
    int closed, rc = app_open_self(&app);

    if (rc < 0) return rc;
    rc = resource(&app, "ARENA.TXT", map, sizeof map);
    if (!rc) rc = resource(&app, "NOTES.TXT", notes, sizeof notes);
    closed = kres_close(&app);
    if (!rc) rc = closed;
    return rc < 0 ? rc : init_round();
}

/** Read or write the standalone score, requiring a full write and sync. */
static int score_file(uint8_t saving)
{
    uint8_t data[2];
    int closed, rc;
    int file = open(save_path, saving ? KFS_O_WRITE | KFS_O_CREATE | KFS_O_TRUNC : KFS_O_READ);

    if (file < 0) return file;
    if (saving) {
        data[0] = (uint8_t)moves;
        data[1] = (uint8_t)(moves >> 8);
        rc = write(file, data, sizeof data);
        if (rc == sizeof data) rc = sync(file);
        else if (rc >= 0) rc = -KOS_EIO;
    } else {
        rc = read(file, data, sizeof data);
        if (rc == sizeof data) {
            record = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
            rc = 0;
        }
    }
    closed = close(file);
    if (!rc) rc = closed;
    if (!rc && saving) record = moves;
    return rc;
}

/** Paint the maze, runner and score through the acquired graphics route. */
static int board(const char *message)
{
    char score[34];
    uint8_t row, col;
    int rc = gfx_clear(0x04);

    if (!rc) rc = gfx_text(56, 18, "SIGNAL RUN", &ink);
    if (!rc) rc = gfx_text(56, 32, "Collect every beacon.", &ink);
    for (row = 0; !rc && row < ROWS; ++row) {
        for (col = 0; !rc && col < COLS; ++col) {
            char c = map[row][col];
            uint16_t left = 56u + 12u * col, top = 50u + 12u * row;
            uint8_t color = c == '#' ? 0x48 : c == 'E' ? 0x31 : 0x21;
            rc = gfx_fill_rect(left, top, 11, 11, color, GFX_OP_COPY);
            if (!rc && c == '*')
                rc = gfx_fill_rect(left + 3u, top + 3u, 5, 5, 0xFD, GFX_OP_COPY);
            if (!rc && col == x && row == y)
                rc = gfx_fill_rect(left + 2u, top + 2u, 7, 7, 0xFF, GFX_OP_COPY);
        }
    }
    (void)snprintf(score, sizeof score, "Moves %u   Saved %u", moves, record);
    if (!rc) rc = gfx_text(56, 157, score, &ink);
    if (!rc) rc = gfx_text(12, 173, "WASD Move  R Restart  Q Quit", &ink);
    if (!rc) rc = gfx_text(12, 189, message, &ink);
    return rc;
}

/** Apply a movement key and indicate a changed board. */
static uint8_t move(int key)
{
    int col = x, row = y;
    char cell;

    switch (key) {
    case 'w': --row; break;
    case 'a': --col; break;
    case 's': ++row; break;
    case 'd': ++col; break;
    default: return 0;
    }
    if (col < 0 || row < 0 || col >= COLS || row >= ROWS) return 0;
    cell = map[row][col];
    if (cell == '#' || (cell == 'E' && remaining)) return 0;
    x = (uint8_t)col;
    y = (uint8_t)row;
    if (moves != 0xFFFFu) ++moves;
    if (cell == '*') {
        map[row][col] = '.';
        --remaining;
    }
    return 1;
}

/** Play a low-volume note from the packaged melody on the first PSG. */
static void note(int sound, uint8_t i)
{
    struct ksound_write writes[3];

    writes[0].target = writes[1].target = writes[2].target = KSOUND_TARGET_PSG0;
    writes[0].value = 0x80 | hex(notes[i][1]);
    writes[1].value = 0x10 | hex(notes[i][0]);
    writes[2].value = 0x96;
    (void)sound_write(sound, writes, 3);
}

/** Process one input at a time while an independent timer steps the soundtrack. */
static int play(int keyboard, int sound, int timer)
{
    uint32_t last = 0, now;
    uint8_t index = 0;
    int rc = board("");

    if (!rc) rc = gfx_display_enable(1);
    while (!rc) {
        uint8_t won = map[y][x] == 'E';
        int key;

        if (sound >= 0 && timer >= 0 && !timer_now(timer, &now) &&
            (uint32_t)(now - last) >= 9800u) {
            note(sound, index);
            index = (index + 1u) & (TRACK - 1u);
            last = now;
        }
        key = keyboard_getc(keyboard);
        if (key == -KOS_EAGAIN) { idle(); continue; }
        if (key < 0) return key;
        if (key >= 'A' && key <= 'Z') key += 'a' - 'A';
        if (key == 'q' || key == 27) break;
        if (key == 'r') {
            rc = load_round();
            if (!rc) rc = board("");
        } else if (won && key == 'p') {
            rc = board(score_file(1) < 0 ? "Save failed. P retries." : "Saved. R plays again.");
        } else if (!won && move(key)) {
            rc = board(map[y][x] == 'E' ? "Beacons linked! P saves your score." : "");
        }
    }
    return rc;
}

/**
 * Implementation walkthrough:
 * 1. Change CWD and use the process origin to reopen its resources.
 * 2. Acquire keyboard, VIDEO and optional audio routes for play.
 * 3. Release the display and input channel before reporting an error.
 */
int main(void)
{
    int rc, keyboard, sound, timer;

    kres_install(&kres_io_konaos_read, 0);
    rc = chdir("/system");
    if (!rc) rc = load_round();
    if (rc < 0) {
        printf("Signal Run: package resources unavailable (%d)\r\n", rc);
        return 1;
    }
    (void)score_file(0);
    keyboard = keyboard_open();
    if (keyboard < 0) return 2;
    rc = gfx_open();
    if (!rc) {
        sound = sound_open(1);
        timer = timer_open();
        rc = gfx_set_mode(GFX_MODE_256x212_256);
        if (!rc) rc = play(keyboard, sound, timer);
        if (timer >= 0) (void)unbind((uint8_t)timer);
        if (sound >= 0) (void)sound_close(sound);
        gfx_close();
    }
    (void)keyboard_close(keyboard);
    if (rc < 0) printf("Signal Run: device or resource error (%d)\r\n", rc);
    return rc < 0 ? 2 : 0;
}
