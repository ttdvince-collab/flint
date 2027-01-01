#include "kernel.h"

#define WINDOW_SLOTS 8
#define EVENT_QUEUE 128

struct window {
    int id;
    int owner;
    int width;
    int height;
    char title[WINDOW_TITLE_MAX];
    uint64_t phys;
    size_t pages;
    uint32_t *pixels;
    uint32_t version;
    struct flint_event events[EVENT_QUEUE];
    unsigned head;
    unsigned tail;
};

static struct window windows[WINDOW_SLOTS];
static int next_id = 1;
static struct spinlock window_lock;

static struct window *find(int id)
{
    for (int i = 0; i < WINDOW_SLOTS; i++)
        if (windows[i].id == id && id)
            return &windows[i];
    return 0;
}

static struct window *owned_window(int id, int owner)
{
    struct window *window = find(id);
    return window && window->owner == owner ? window : 0;
}

static int create_locked(int owner, const char *title, int width, int height)
{
    struct surface *screen = fb_surface();
    if (width < 16 || height < 16 || width > screen->width || height > screen->height)
        return -1;
    for (int i = 0; i < WINDOW_SLOTS; i++) {
        struct window *window = &windows[i];
        if (window->id)
            continue;
        size_t pages = ((size_t)width * height * 4 + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t phys = pmm_alloc_contiguous(pages);
        if (!phys)
            return -1;
        memset(window, 0, sizeof(*window));
        window->id = next_id++;
        window->owner = owner;
        window->width = width;
        window->height = height;
        window->phys = phys;
        window->pages = pages;
        window->pixels = phys_to_virt(phys);
        str_copy(window->title, title, sizeof(window->title));
        return window->id;
    }
    return -1;
}

static void release(struct window *window)
{
    for (size_t i = 0; i < window->pages; i++)
        pmm_free(window->phys + i * PAGE_SIZE);
    memset(window, 0, sizeof(*window));
}

static int destroy_locked(int id, int owner)
{
    struct window *window = owned_window(id, owner);
    if (!window)
        return -1;
    release(window);
    return 0;
}

static void release_owner_locked(int owner)
{
    for (int i = 0; i < WINDOW_SLOTS; i++)
        if (windows[i].id && windows[i].owner == owner)
            release(&windows[i]);
}

static int present_locked(int id, int owner, const uint32_t *pixels)
{
    struct window *window = owned_window(id, owner);
    if (!window)
        return -1;
    memcpy(window->pixels, pixels, (size_t)window->width * window->height * 4);
    window->version++;
    return 0;
}

static size_t pixel_bytes_locked(int id)
{
    struct window *window = find(id);
    return window ? (size_t)window->width * window->height * 4 : 0;
}

static int poll_locked(int id, int owner, struct flint_event *event)
{
    struct window *window = owned_window(id, owner);
    if (!window)
        return -1;
    if (window->head == window->tail)
        return 0;
    *event = window->events[window->tail++ % EVENT_QUEUE];
    return 1;
}

static int send_locked(int id, const struct flint_event *event)
{
    struct window *window = find(id);
    if (!window)
        return -1;
    if (window->head - window->tail == EVENT_QUEUE)
        return 0;
    window->events[window->head++ % EVENT_QUEUE] = *event;
    return 1;
}

static int list_locked(struct flint_window_info *out, int max)
{
    int count = 0;
    for (int i = 0; i < WINDOW_SLOTS && count < max; i++) {
        struct window *window = &windows[i];
        if (!window->id)
            continue;
        out[count] = (struct flint_window_info){ window->id, window->owner, window->width, window->height,
                                                 window->version, { 0 } };
        str_copy(out[count].title, window->title, WINDOW_TITLE_MAX);
        count++;
    }
    return count;
}

static int blit_locked(int id, uint32_t *dest, int dest_width, int dest_height, int x, int y)
{
    struct window *window = find(id);
    if (!window)
        return -1;
    int64_t left = x < 0 ? -(int64_t)x : 0;
    int64_t top = y < 0 ? -(int64_t)y : 0;
    int64_t right = (int64_t)x + window->width > dest_width ? (int64_t)dest_width - x : window->width;
    int64_t bottom = (int64_t)y + window->height > dest_height ? (int64_t)dest_height - y : window->height;
    if (right <= left)
        return 0;
    for (int64_t row = top; row < bottom; row++) {
        memcpy(dest + (size_t)(y + row) * dest_width + (size_t)(x + left), window->pixels + (size_t)row * window->width + left,
               (size_t)(right - left) * 4);
    }
    return 0;
}

int window_create(int owner, const char *title, int width, int height)
{
    spin_lock(&window_lock);
    int result = create_locked(owner, title, width, height);
    spin_unlock(&window_lock);
    return result;
}

int window_destroy(int id, int owner)
{
    spin_lock(&window_lock);
    int result = destroy_locked(id, owner);
    spin_unlock(&window_lock);
    return result;
}

void window_release_owner(int owner)
{
    spin_lock(&window_lock);
    release_owner_locked(owner);
    spin_unlock(&window_lock);
}

int window_present(int id, int owner, const uint32_t *pixels)
{
    spin_lock(&window_lock);
    int result = present_locked(id, owner, pixels);
    spin_unlock(&window_lock);
    return result;
}

size_t window_pixel_bytes(int id)
{
    spin_lock(&window_lock);
    size_t result = pixel_bytes_locked(id);
    spin_unlock(&window_lock);
    return result;
}

int window_poll(int id, int owner, struct flint_event *event)
{
    spin_lock(&window_lock);
    int result = poll_locked(id, owner, event);
    spin_unlock(&window_lock);
    return result;
}

int window_send(int id, const struct flint_event *event)
{
    spin_lock(&window_lock);
    int result = send_locked(id, event);
    spin_unlock(&window_lock);
    return result;
}

int window_list(struct flint_window_info *out, int max)
{
    spin_lock(&window_lock);
    int result = list_locked(out, max);
    spin_unlock(&window_lock);
    return result;
}

int window_blit(int id, uint32_t *dest, int dest_width, int dest_height, int x, int y)
{
    spin_lock(&window_lock);
    int result = blit_locked(id, dest, dest_width, dest_height, x, y);
    spin_unlock(&window_lock);
    return result;
}
