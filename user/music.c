#include "ui.h"

#define WIDTH 460
#define HEIGHT 360
#define HEADER 96
#define ROW 32
#define TRACKS_MAX 32
#define OUTPUT_RATE 44100
#define CHUNK_FRAMES 2048

struct track {
    char path[FLINT_NAME_MAX];
};

struct wave {
    uint8_t *data;
    size_t data_length;
    int channels;
    int rate;
    int bits;
};

static struct surface canvas;
static int window_id;
static struct track tracks[TRACKS_MAX];
static int track_count;
static int current = -1;
static struct wave wave;
static uint8_t *file_data;
static uint64_t source_frame;
static uint64_t frame_count;
static int16_t chunk[CHUNK_FRAMES * 2];
static size_t chunk_bytes;
static size_t chunk_sent;
static bool playing;
static bool draining;
static char status[96] = "Pick a song to play";
static int buttons_down;

static bool wav_file(const char *name)
{
    size_t length = strlen(name);
    if (length < 5)
        return false;
    const char *ext = name + length - 4;
    return ext[0] == '.' && (ext[1] | 32) == 'w' && (ext[2] | 32) == 'a' && (ext[3] | 32) == 'v';
}

static void load_tracks(void)
{
    track_count = 0;
    char name[FLINT_NAME_MAX];
    for (int i = 0; track_count < TRACKS_MAX && readdir(i, name, sizeof(name)) >= 0; i++)
        if (wav_file(name))
            str_copy(tracks[track_count++].path, name, FLINT_NAME_MAX);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static bool parse_wave(uint8_t *data, size_t length, struct wave *out)
{
    if (length < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4))
        return false;
    bool have_format = false;
    size_t offset = 12;
    while (offset + 8 <= length) {
        uint32_t size = get32(data + offset + 4);
        const uint8_t *body = data + offset + 8;
        if (!memcmp(data + offset, "fmt ", 4) && size >= 16) {
            if (get16(body) != 1)
                return false;
            out->channels = get16(body + 2);
            out->rate = (int)get32(body + 4);
            out->bits = get16(body + 14);
            have_format = true;
        } else if (!memcmp(data + offset, "data", 4) && have_format) {
            out->data = data + offset + 8;
            out->data_length = size <= length - offset - 8 ? size : length - offset - 8;
            return out->channels >= 1 && out->channels <= 2 && (out->bits == 8 || out->bits == 16) &&
                   out->rate >= 4000 && out->rate <= 96000;
        }
        offset += 8 + size + (size & 1);
    }
    return false;
}

static void stop_playing(const char *message)
{
    playing = false;
    draining = false;
    audio_stop();
    free(file_data);
    file_data = 0;
    if (message)
        str_copy(status, message, sizeof(status));
}

static uint8_t *read_whole(const char *path, size_t *length)
{
    int fd = open(path, 0);
    if (fd < 0)
        return 0;
    size_t capacity = 1 << 20;
    uint8_t *data = malloc(capacity);
    size_t used = 0;
    long count;
    while (data && (count = read(fd, data + used, capacity - used)) > 0) {
        used += (size_t)count;
        if (used == capacity) {
            uint8_t *bigger = realloc(data, capacity * 2);
            if (!bigger) {
                free(data);
                data = 0;
                break;
            }
            data = bigger;
            capacity *= 2;
        }
    }
    close(fd);
    *length = used;
    return data;
}

static void play(int index)
{
    stop_playing(0);
    size_t length = 0;
    file_data = read_whole(tracks[index].path, &length);
    if (!file_data || !parse_wave(file_data, length, &wave)) {
        stop_playing("That file is not a WAV flint can play");
        return;
    }
    current = index;
    source_frame = 0;
    frame_count = wave.data_length / (size_t)(wave.channels * wave.bits / 8);
    chunk_bytes = chunk_sent = 0;
    playing = true;
    if (audio_pending() < 0) {
        stop_playing("No sound card found");
        return;
    }
    format(status, sizeof(status), "Playing %s", tracks[index].path);
}

static int16_t sample_at(uint64_t frame, int channel)
{
    int source_channel = wave.channels == 2 ? channel : 0;
    size_t bytes = (size_t)(wave.bits / 8);
    const uint8_t *p = wave.data + (frame * (uint64_t)wave.channels + (uint64_t)source_channel) * bytes;
    if (wave.bits == 8)
        return (int16_t)((p[0] - 128) << 8);
    return (int16_t)get16(p);
}

static bool fill_chunk(void)
{
    int frames = 0;
    while (frames < CHUNK_FRAMES) {
        uint64_t frame = source_frame * (uint64_t)wave.rate / OUTPUT_RATE;
        if (frame >= frame_count)
            break;
        chunk[frames * 2] = sample_at(frame, 0);
        chunk[frames * 2 + 1] = sample_at(frame, 1);
        frames++;
        source_frame++;
    }
    chunk_bytes = (size_t)frames * 4;
    chunk_sent = 0;
    return frames > 0;
}

static void pump(void)
{
    if (!playing)
        return;
    if (draining) {
        if (audio_pending() <= 0)
            stop_playing("Finished");
        return;
    }
    for (int round = 0; round < 8; round++) {
        if (chunk_sent == chunk_bytes && !fill_chunk()) {
            draining = true;
            audio_pending();
            return;
        }
        long accepted = audio_write((uint8_t *)chunk + chunk_sent, chunk_bytes - chunk_sent);
        if (accepted <= 0)
            return;
        chunk_sent += (size_t)accepted;
    }
}

static void draw(void)
{
    gfx_fill(&canvas, 0, 0, WIDTH, HEIGHT, 0xffffff);
    gfx_fill(&canvas, 0, 0, WIDTH, HEADER, 0xfde7ef);
    ui_text(&canvas, 20, 16, "Music", &face_h2, 0x1d1d1f);
    ui_text(&canvas, 20, 48, status, &face_small, 0x6e6e73);
    if (playing && frame_count) {
        uint64_t done = source_frame * (uint64_t)wave.rate / OUTPUT_RATE;
        int bar = (int)((uint64_t)(WIDTH - 140) * (done < frame_count ? done : frame_count) / frame_count);
        ui_round_rect(&canvas, 20, 72, WIDTH - 140, 6, 3, 0xf5c2d3);
        ui_round_rect(&canvas, 20, 72, bar > 6 ? bar : 6, 6, 3, 0xe11d63);
    }
    ui_button(&canvas, WIDTH - 104, 22, 84, playing ? "Stop" : "Refresh", playing);
    if (!track_count)
        ui_text_center(&canvas, 0, HEADER + 60, WIDTH, "No .wav files yet. Save some to the FLINT disk.", &face_ui,
                       0x86868b);
    for (int i = 0; i < track_count; i++) {
        int y = HEADER + 8 + i * ROW;
        if (y + ROW > HEIGHT)
            break;
        if (i == current && playing)
            ui_round_rect(&canvas, 10, y, WIDTH - 20, ROW - 4, 8, 0xfce7f3);
        ui_text(&canvas, 24, y + 6, tracks[i].path, &face_ui, 0x1d1d1f);
    }
    win_present(window_id, canvas.pixels);
}

static void click(int x, int y)
{
    if (x >= WIDTH - 104 && x < WIDTH - 20 && y >= 22 && y < 22 + UI_FIELD_HEIGHT) {
        if (playing)
            stop_playing("Stopped");
        else
            load_tracks();
        return;
    }
    int index = (y - HEADER - 8) / ROW;
    if (y >= HEADER + 8 && index >= 0 && index < track_count)
        play(index);
}

int main(int argc, char **argv)
{
    canvas = (struct surface){ malloc(WIDTH * HEIGHT * 4), WIDTH, HEIGHT, WIDTH };
    window_id = win_create("music", WIDTH, HEIGHT);
    if (!canvas.pixels || window_id < 0)
        return 1;
    load_tracks();
    if (argc > 1) {
        for (int i = 0; i < track_count; i++)
            if (!strcmp(tracks[i].path, argv[1]))
                play(i);
    }
    uint64_t last_draw = 0;
    draw();
    for (;;) {
        struct flint_event event;
        bool changed = false;
        while (win_poll(window_id, &event) > 0) {
            if (event.type == EVENT_CLOSE) {
                stop_playing(0);
                win_destroy(window_id);
                return 0;
            }
            if (event.type == EVENT_MOUSE) {
                if ((event.buttons & MOUSE_LEFT) && !(buttons_down & MOUSE_LEFT))
                    click(event.x, event.y);
                buttons_down = event.buttons;
            }
            changed = true;
        }
        bool was_playing = playing;
        pump();
        if (changed || was_playing != playing || (playing && uptime_ms() - last_draw > 250)) {
            draw();
            last_draw = uptime_ms();
        }
        sleep_ms(5);
    }
}
