#include "view_console.h"

#include <pango/pangocairo.h>
#include <string.h>

enum {
    PAD = 10,
    LEFT = 23,
    HEADER = 24,
    ROW = 14,
    MINT = 0x75f1ce,
    WHITE = 0xf2f6ff,
    MUTED = 0xa0b2cb,
    RED = 0xff938d
};

static void clipboard(Console *c, SDL_Scancode key) {
    ConsoleEdit *e = &c->edit;
    if (key == SDL_SCANCODE_V) {
        char *text = SDL_GetClipboardText();
        if (text && *text)
            console_insert(c, text);
        SDL_free(text);
        return;
    }
    int first = MIN(e->anchor, e->cursor), last = MAX(e->anchor, e->cursor);
    if (first == last) {
        if (key == SDL_SCANCODE_C) {
            c->edit = (ConsoleEdit){0};
            c->recalled = 0;
        }
        return;
    }
    char *selection = g_strndup(e->text + first, last - first);
    if (!SDL_SetClipboardText(selection))
        console_write(c, CONSOLE_ERROR, SDL_GetError());
    else if (key == SDL_SCANCODE_X)
        console_insert(c, "");
    g_free(selection);
}

// Layouts are immutable while the text cache holds their rasterized masks.
static PangoLayout *layout(PangoLayout **slot, const char *text, int width, int size) {
    if (*slot && pango_layout_get_width(*slot) == width &&
        !strcmp(pango_layout_get_text(*slot), text))
        return *slot;
    g_clear_object(slot);
    PangoContext *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    PangoLayout *l = pango_layout_new(context);
    g_object_unref(context);
    PangoFontDescription *font = pango_font_description_from_string("monospace");
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(l, font);
    pango_font_description_free(font);
    pango_layout_set_width(l, width);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_auto_dir(l, false);
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_line_height_new_absolute(ROW * PANGO_SCALE));
    pango_layout_set_attributes(l, attrs);
    pango_attr_list_unref(attrs);
    pango_layout_set_text(l, text, -1);
    *slot = l;
    return l;
}

// Keep the intended column when crossing short rows. Refresh the layout
// here because multiple text and key events may precede a single redraw.
static void vertical(ViewConsole *p, Console *c, int delta, bool ctrl, bool shift) {
    ConsoleEdit *e = &c->edit;
    int width = p->field.w ? (p->field.w - LEFT - PAD) * PANGO_SCALE : -1;
    PangoLayout *l = layout(&p->input, e->text, width, 10);
    int rows = pango_layout_get_line_count(l);
    if (ctrl || (rows == 1 && !shift)) {
        p->vertical = false;
        console_recall(c, -delta);
        return;
    }
    int row, x;
    pango_layout_index_to_line_x(l, e->cursor, false, &row, &x);
    if (!p->vertical)
        p->column = x;
    p->vertical = true;
    row += delta;
    if (row < 0 || row >= rows) {
        e->cursor = row < 0 ? 0 : (int)strlen(e->text);
    } else {
        int index, trailing;
        PangoLayoutLine *line = pango_layout_get_line_readonly(l, row);
        pango_layout_line_x_to_index(line, p->column, &index, &trailing);
        e->cursor = g_utf8_offset_to_pointer(e->text + index, trailing) - e->text;
        // A soft wrap shares its last insertion position with the next row.
        if (row + 1 < rows && e->cursor == pango_layout_get_line_readonly(l, row + 1)->start_index)
            e->cursor = index;
    }
    if (!shift)
        e->anchor = e->cursor;
}

static void key_down(ViewConsole *p, GameLocal local, const SDL_KeyboardEvent *key) {
    Console *c = local.game->console;
    ConsoleEdit *e = &c->edit;
    bool ctrl = key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI), shift = key->mod & SDL_KMOD_SHIFT;
    SDL_Scancode code = key->scancode;
    switch (code) {
    case SDL_SCANCODE_TAB:
        if (!key->repeat) {
            p->scroll = 0;
            console_complete(local.game);
        }
        break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        if (key->repeat)
            break;
        p->scroll = 0;
        if (shift)
            console_insert(c, "\n");
        else
            console_submit(local, ctrl);
        break;
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_DOWN:
        vertical(p, c, code == SDL_SCANCODE_UP ? -1 : 1, ctrl, shift);
        break;
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_RIGHT:
        console_move(e, code == SDL_SCANCODE_LEFT ? -1 : 1, ctrl, shift);
        break;
    case SDL_SCANCODE_HOME:
    case SDL_SCANCODE_END:
        if (ctrl) {
            p->scroll = code == SDL_SCANCODE_HOME ? (INT_MAX / 2 / ROW * ROW) : 0;
            break;
        }
        if (code == SDL_SCANCODE_HOME) {
            const char *prev = g_strrstr_len(e->text, e->cursor, "\n");
            e->cursor = prev ? prev + 1 - e->text : 0;
        } else {
            const char *next = strchr(e->text + e->cursor, '\n');
            e->cursor = next ? next - e->text : (int)strlen(e->text);
        }
        if (!shift)
            e->anchor = e->cursor;
        break;
    case SDL_SCANCODE_BACKSPACE:
    case SDL_SCANCODE_DELETE:
        if (e->anchor == e->cursor)
            console_move(e, code == SDL_SCANCODE_BACKSPACE ? -1 : 1, ctrl, true);
        console_insert(c, "");
        break;
    case SDL_SCANCODE_PAGEUP:
    case SDL_SCANCODE_PAGEDOWN:
        p->scroll = CLAMP(p->scroll + (code == SDL_SCANCODE_PAGEUP ? 1 : -1) * (p->page - ROW), 0,
                          (INT_MAX / 2 / ROW * ROW));
        break;
    case SDL_SCANCODE_L:
        if (ctrl)
            c->count = p->scroll = 0;
        break;
    case SDL_SCANCODE_A:
        if (ctrl) {
            e->anchor = 0;
            e->cursor = strlen(e->text);
        }
        break;
    case SDL_SCANCODE_C:
    case SDL_SCANCODE_X:
    case SDL_SCANCODE_V:
        if (ctrl && shift && code == SDL_SCANCODE_C && c->count) {
            const char *text = c->lines[(c->serial - 1) % CONSOLE_LINES].text;
            if (!SDL_SetClipboardText(text))
                console_write(c, CONSOLE_ERROR, SDL_GetError());
        } else if (ctrl && !key->repeat)
            clipboard(c, code);
        break;
    default:
        break;
    }
}

static void hit(ViewConsole *p, ConsoleEdit *e, float x, float y) {
    // Key input and clicks can arrive together before the next presentation.
    if (!p->input || strcmp(e->text, pango_layout_get_text(p->input)))
        return;
    int index, trailing;
    pango_layout_xy_to_index(p->input, (x - LEFT) * PANGO_SCALE, (y - p->input_y) * PANGO_SCALE,
                             &index, &trailing);
    e->cursor = g_utf8_offset_to_pointer(e->text + index, trailing) - e->text;
}

void view_console_event(ViewConsole *p, GameLocal local, const SDL_Event *event) {
    Console *c = local.game->console;
    switch (event->type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        p->dragging = false;
        p->composition[0] = 0;
        return;
    case SDL_EVENT_TEXT_INPUT:
        p->composition[0] = 0;
        p->vertical = false;
        console_insert(c, event->text.text);
        break;
    case SDL_EVENT_TEXT_EDITING:
        SDL_utf8strlcpy(p->composition, event->edit.text, sizeof p->composition);
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event->key.scancode != SDL_SCANCODE_UP && event->key.scancode != SDL_SCANCODE_DOWN)
            p->vertical = false;
        if (!*p->composition)
            key_down(p, local, &event->key);
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        float dy = event->wheel.y * (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
        p->wheel += CLAMP(dy, -100, 100) * 3;
        int steps = (int)p->wheel;
        p->wheel -= steps;
        p->scroll = CLAMP(p->scroll + steps * ROW, 0, INT_MAX / 2 / ROW * ROW);
        return;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        SDL_FPoint point = {event->button.x, event->button.y};
        SDL_FRect area = {p->field.x, p->field.y, p->field.w, p->field.h};
        if (event->button.button == SDL_BUTTON_LEFT && SDL_PointInRectFloat(&point, &area)) {
            p->vertical = false;
            p->dragging = true;
            hit(p, &c->edit, point.x, point.y);
            c->edit.anchor = c->edit.cursor;
        }
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
        if (!p->dragging)
            return;
        hit(p, &c->edit, event->motion.x, event->motion.y);
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        p->dragging = false;
        break;
    default:
        return;
    }
    p->blink = SDL_GetTicks();
}

void view_console_close(ViewConsole *p) {
    view_text_close(&p->text);
    g_clear_object(&p->title);
    g_clear_object(&p->help);
    g_clear_object(&p->hint);
    g_clear_object(&p->prompt);
    g_clear_object(&p->input);
    for (size_t i = 0; i < G_N_ELEMENTS(p->prefix); ++i)
        g_clear_object(&p->prefix[i]);
    for (int i = 0; i < CONSOLE_LINES; ++i)
        g_clear_object(&p->lines[i]);
}

static bool fill(SDL_Renderer *r, int x, int y, int w, int h, uint32_t color, int alpha) {
    return SDL_SetRenderDrawColor(r, color >> 16, color >> 8, color, alpha) &&
           SDL_RenderFillRect(r, &(SDL_FRect){x, y, w, h});
}

static SDL_Rect cursor(PangoLayout *l, int at) {
    PangoRectangle b;
    pango_layout_get_cursor_pos(l, at, &b, NULL);
    return (SDL_Rect){PANGO_PIXELS(b.x), PANGO_PIXELS(b.y), 1, PANGO_PIXELS(b.height)};
}

static bool transcript(ViewConsole *p, Console *c, ViewText *cache, SDL_Renderer *r, int width) {
    static const char *const marks[] = {"›", "=", " ", "!", "·"};
    static const uint32_t colors[] = {0xe5ebfa, MINT, 0xc2cfea, RED, MUTED};
    // Align the viewport to complete lines, including wrapped output.
    p->page = (p->field.y - HEADER - 6) / ROW * ROW;
    int top = HEADER + (p->field.y - HEADER - p->page) / 2;
    int bottom = top + p->page;
    int heights[CONSOLE_LINES], total = 0, rows = 0;
    // Walk backward only as far as needed. Anchor scrolled text when print
    // appends more output, even if the console was closed in the meantime.
    while (rows < c->count && total < p->page + p->scroll) {
        uint64_t serial = c->serial - rows;
        int slot = (serial - 1) % CONSOLE_LINES;
        PangoLayout *l =
            layout(&p->lines[slot], c->lines[slot].text, (width - LEFT - PAD) * PANGO_SCALE, 9);
        heights[rows++] = pango_layout_get_line_count(l) * ROW;
        total += heights[rows - 1];
        if (p->scroll && serial > p->serial)
            p->scroll += heights[rows - 1];
    }
    p->serial = c->serial;
    p->scroll = MIN(p->scroll, MAX(0, total - p->page));
    SDL_Rect clip = {0, top, width, p->page};
    if (!SDL_SetRenderClipRect(r, &clip))
        return false;
    int y = bottom + p->scroll;
    for (int i = 0; i < rows; ++i) {
        y -= heights[i];
        if (y >= bottom)
            continue;
        int slot = (c->serial - i - 1) % CONSOLE_LINES;
        ConsoleKind k = c->lines[slot].kind;
        PangoLayout *mark = layout(&p->prefix[k], marks[k], -1, 9);
        if (!view_text_draw(cache, r, mark, PAD, y, colors[k]) ||
            !view_text_draw(cache, r, p->lines[slot], LEFT, y, colors[k]))
            return false;
    }
    return SDL_SetRenderClipRect(r, NULL);
}

static bool editor(ViewConsole *p, Console *c, ViewText *cache, SDL_Renderer *r, SDL_Rect caret) {
    ConsoleEdit *e = &c->edit;
    SDL_Rect field = p->field;
    SDL_Rect inner = {0, field.y + 6, field.w, field.h - 12};
    if (!fill(r, 0, field.y, field.w, field.h, 0x18283b, 255) ||
        !fill(r, 0, field.y + field.h, field.w, 1, MINT, 255) || !SDL_SetRenderClipRect(r, &inner))
        return false;
    if (e->cursor != e->anchor || *p->composition) {
        int start = MIN(e->cursor, e->anchor), end = MAX(e->cursor, e->anchor);
        if (*p->composition)
            end = start + strlen(p->composition);
        PangoLayoutIter *iter = pango_layout_get_iter(p->input);
        bool ok = true;
        do {
            PangoLayoutLine *line = pango_layout_iter_get_line_readonly(iter);
            if (line->start_index >= end)
                break;
            if (line->start_index + line->length <= start)
                continue;
            int *ranges, n, top, bottom;
            pango_layout_iter_get_line_yrange(iter, &top, &bottom);
            pango_layout_line_get_x_ranges(line, start, end, &ranges, &n);
            for (int i = 0; ok && i < n; ++i) {
                int x = ranges[2 * i], right = ranges[2 * i + 1];
                ok = fill(r, LEFT + PANGO_PIXELS(x), p->input_y + PANGO_PIXELS(top),
                          PANGO_PIXELS(right - x), PANGO_PIXELS(bottom - top), 0x365879, 255);
            }
            g_free(ranges);
        } while (ok && pango_layout_iter_next_line(iter));
        pango_layout_iter_free(iter);
        if (!ok)
            return false;
    }
    PangoLayout *prompt = layout(&p->prompt, "›", -1, 11);
    if (!view_text_draw(cache, r, prompt, PAD, inner.y, MINT) ||
        !view_text_draw(cache, r, p->input, LEFT, p->input_y, WHITE))
        return false;
    if (!*e->text && !*p->composition) {
        const char *text = c->count ? "Enter Lua code" : "Try game.name or game.lobby.tick";
        PangoLayout *hint = layout(&p->hint, text, -1, 9);
        if (!view_text_draw(cache, r, hint, LEFT + 4, p->input_y, MUTED))
            return false;
    }
    if ((SDL_GetTicks() - p->blink) % 1100 < 650 &&
        !fill(r, caret.x, caret.y, 1, caret.h, MINT, 255))
        return false;
    return SDL_SetRenderClipRect(r, NULL);
}

bool view_console_draw(ViewConsole *p, Console *c, SDL_Renderer *r, int width, int height,
                       const char *mode, SDL_Rect *caret) {
    ViewText *cache = &p->text;
    int panel = MIN(height / 2, 340);
    ConsoleEdit *e = &c->edit;
    int at = e->cursor;
    char *composed = NULL;
    if (*p->composition) {
        int first = MIN(e->cursor, e->anchor), last = MAX(e->cursor, e->anchor);
        composed = g_strdup_printf("%.*s%s%s", first, e->text, p->composition, e->text + last);
        at = first + strlen(p->composition);
    }
    layout(&p->input, composed ? composed : e->text, (width - LEFT - PAD) * PANGO_SCALE, 10);
    g_free(composed);
    *caret = cursor(p->input, at);
    int rows = pango_layout_get_line_count(p->input);
    int visible = MIN(rows, MAX(1, panel / 3 / ROW));
    int row = (caret->y + caret->h / 2) / ROW;
    p->first_row = CLAMP(p->first_row, MAX(0, row - visible + 1), MIN(row, rows - visible));
    int h = visible * ROW + 12;
    p->field = (SDL_Rect){0, panel - h, width, h};
    p->input_y = p->field.y + 6 - p->first_row * ROW;
    caret->x += LEFT;
    caret->y += p->input_y;

    char title[64];
    SDL_snprintf(title, sizeof title, "LUA CONSOLE   /   %s", mode);
    layout(&p->title, title, -1, 9);
    const char *help =
        width >= 530 ? "Tab Complete   ↑↓ History   PgUp/PgDn Scroll   Ctrl+L Clear   F8 Close"
                     : "Tab Complete   ↑↓ History   F8 Close";
    if (rows > 1)
        help = "Ctrl+↑↓ History   Enter Run   F8 Close";
    if (p->scroll)
        help = "Ctrl+End Latest   F8 Close";
    layout(&p->help, help, -1, 8);
    int w;
    pango_layout_get_pixel_size(p->help, &w, NULL);
    return SDL_SetRenderClipRect(r, NULL) && SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND) &&
           fill(r, 0, 0, width, HEADER, 0x152436, 255) &&
           fill(r, 0, HEADER, width, panel - HEADER, 0x0b121f, 235) &&
           view_text_draw(cache, r, p->title, PAD, 5, MINT) &&
           view_text_draw(cache, r, p->help, width - w - PAD, 5, p->scroll ? MINT : MUTED) &&
           transcript(p, c, cache, r, width) && editor(p, c, cache, r, *caret) &&
           SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
}
