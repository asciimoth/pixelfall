#include "game_play.h"
#include "frontier.h"
#include "game_assets.h"
#include "game_helpers.h"
#include "game_input.h"
#include "map.h"
#include "regions.h"

#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static const char *const materials[] = {"air", "rock", "wood",  "sand",  "water", "blood",
                                        "oil", "fuse", "ember", "smoke", "fire",  NULL};

const char *game_play_cell_name(uint8_t cell) {
    return materials[cell >= FIRE ? SMOKE + 1 : cell >= SMOKE ? SMOKE : cell];
}

uint8_t game_play_material(lua_State *L, int i) {
    luaL_checktype(L, i, LUA_TSTRING);
    luaL_argcheck(L, strlen(lua_tostring(L, i)) == lua_objlen(L, i), i, "invalid material");
    int index = luaL_checkoption(L, i, NULL, materials);
    return index == SMOKE + 1 ? NEW_FIRE : index == SMOKE ? NEW_SMOKE : index;
}

static void number(lua_State *L, const char *name, double n) {
    lua_pushnumber(L, n);
    lua_setfield(L, -2, name);
}

static void flag(lua_State *L, const char *name, bool value) {
    lua_pushboolean(L, value);
    lua_setfield(L, -2, name);
}

static void position(lua_State *L, double x, double y) {
    number(L, "x", x);
    number(L, "y", y);
}

static int read_lobby(lua_State *L) {
    GameContext *c = game_play_context(L);
    const char *key = game_helpers_string(L, 2);
    if (!key)
        return 0;
    if (!strcmp(key, "slot"))
        lua_pushinteger(L, c->slot);
    else if (!strcmp(key, "count"))
        lua_pushinteger(L, work_count(c->members));
    else if (!strcmp(key, "tick"))
        game_helpers_push_seed(L, c->tick);
    else if (!strcmp(key, "seed") && c->session)
        game_helpers_push_seed(L, c->session->world.seeds.game);
    else
        return 0;
    return 1;
}

static int push_input(lua_State *L, const GameContext *c, int slot) {
    const StreamState *view = c->view ? &c->view->state : NULL;
    Input in = view ? view->frame.slots[slot] : c->frame->slots[slot];
    if (!in.radius)
        return 0;
    game_input_push(L, in, view ? view->origin : (Origin){0}, !view);
    return 1;
}

static int read_input(lua_State *L) {
    GameContext *c = game_play_context(L);
    int slot = game_play_integer(L, 2, 0, PLAYERS - 1);
    return c->members & (1u << slot) ? push_input(L, c, slot) : 0;
}

static int write_input(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GameContext *c = game_play_context(L);
    int slot = game_play_integer(L, 2, 0, PLAYERS - 1);
    if (!(c->members & (1u << slot)) || (c->view && slot != c->slot))
        return luaL_error(L, "unavailable player slot");
    Input in = game_input_read(L, 3, game, c->view ? &c->view->manifest : NULL, false);
    if (c->session && !c->session->frontier && !frame_local_slot(in))
        return luaL_error(L, "input.x and input.y must be inside the room");
    if (c->view) {
        if (!game->submit || !game->submit(game->controller, in, c->view->state.accepted))
            return luaL_error(L, "client controls unavailable or queue full");
    } else
        c->frame->slots[slot] = in;
    return 0;
}

static Origin rectangle_position(lua_State *L, const GameContext *c, int index, int width,
                                 int height) {
    if (!c->session)
        luaL_error(L, "expected a host gameplay callback");
    bool endless = c->session->frontier != NULL;
    int min = endless ? INT32_MIN : 0;
    int x = game_play_integer(L, index, min, endless ? INT32_MAX - width + 1 : ROOM_W - width);
    int y =
        game_play_integer(L, index + 1, min, endless ? INT32_MAX - height + 1 : ROOM_H - height);
    return (Origin){x, y};
}

// The complete signed cell range spans 2^32 cells. Validate the inclusive
// endpoint before narrowing, even when the extent itself would not fit in int.
static int zone_last(lua_State *L, int index, int start, int limit) {
    uint64_t extent;
    luaL_checktype(L, index, LUA_TNUMBER);
    luaL_argcheck(L,
                  game_helpers_read_seed(L, index, &extent) && extent &&
                      extent <= (uint64_t)((int64_t)limit - start + 1),
                  index, "invalid zone extent");
    return start + (int64_t)extent - 1;
}

// Copy on the first edit. Keep the committed list until all grids and
// their damage handlers have finished the tick.
static ActiveZones *edit_zones(lua_State *L, ScriptState *state, size_t needed) {
    ActiveZones *edits = &state->pending_zones;
    if (needed <= edits->capacity)
        return edits;
    const ActiveZones *current = session_zones(state);
    size_t capacity = current->count;
    if (capacity < needed) {
        if (capacity > SIZE_MAX / 2)
            luaL_error(L, "active zone storage overflow");
        capacity = capacity ? capacity * 2 : 1;
    }
    if (capacity > SIZE_MAX / sizeof(ActiveZone))
        luaL_error(L, "active zone storage overflow");
    ActiveZone *items = realloc(edits->items, capacity * sizeof *items);
    if (!items)
        luaL_error(L, "cannot allocate active zones");
    if (current != edits) {
        if (current->count)
            memcpy(items, current->items, current->count * sizeof *items);
        edits->serial = current->serial;
        edits->count = current->count;
    }
    edits->items = items;
    edits->capacity = capacity;
    return edits;
}

static int add_active_zone(lua_State *L) {
    GameContext *c = game_play_context(L);
    Origin first = rectangle_position(L, c, 1, 1, 1);
    bool endless = c->session->frontier != NULL;
    int x = zone_last(L, 3, first.x, endless ? INT32_MAX : ROOM_W - 1);
    int y = zone_last(L, 4, first.y, endless ? INT32_MAX : ROOM_H - 1);
    Position lo = regions_tile(first.x, first.y), hi = regions_tile(x, y);
    ScriptState *state = c->session->script_state;
    const ActiveZones *zones = session_zones(state);
    if (zones->serial == ZONE_ID_MAX)
        return luaL_error(L, "active zone IDs exhausted");
    if (zones->count == SIZE_MAX)
        return luaL_error(L, "active zone storage overflow");
    ActiveZones *edits = edit_zones(L, state, zones->count + 1);
    uint64_t id = ++edits->serial;
    edits->items[edits->count++] = (ActiveZone){id, {lo.x, lo.y, hi.x + 1, hi.y + 1}};
    lua_pushnumber(L, id);
    return 1;
}

static int remove_active_zone(lua_State *L) {
    GameContext *c = game_play_context(L);
    if (!c->session)
        return luaL_error(L, "expected a host gameplay callback");
    uint64_t id;
    luaL_checktype(L, 1, LUA_TNUMBER);
    if (!game_helpers_read_seed(L, 1, &id) || !id)
        return luaL_error(L, "expected an active zone ID");
    ScriptState *state = c->session->script_state;
    const ActiveZones *zones = session_zones(state);
    size_t lo = 0, hi = zones->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (zones->items[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    bool found = lo < zones->count && zones->items[lo].id == id;
    if (found) {
        ActiveZones *edits = edit_zones(L, state, zones->count);
        --edits->count;
        memmove(&edits->items[lo], &edits->items[lo + 1], (edits->count - lo) * sizeof(ActiveZone));
    }
    lua_pushboolean(L, found);
    return 1;
}

static CharacterEdit *character_edit(lua_State *L, GameContext *c) {
    int slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    if (!c->session || !(c->members & (1u << slot)))
        luaL_error(L, "expected an available host player slot");
    return &c->characters[slot];
}

static int place_player(lua_State *L) {
    GameContext *c = game_play_context(L);
    CharacterEdit *edit = character_edit(L, c);
    edit->position = rectangle_position(L, c, 2, PLAYER_W, PLAYER_H);
    edit->place = true;
    return 0;
}

static int remove_player(lua_State *L) {
    GameContext *c = game_play_context(L);
    *character_edit(L, c) = (CharacterEdit){.remove = true};
    return 0;
}

static void push_player(lua_State *L, const GameContext *c, int slot) {
    const Player *p = NULL;
    Origin origin = {0};
    if (c->view) {
        const StreamState *s = &c->view->state;
        if (slot == c->slot && s->remote.player.spawned) {
            origin = s->remote.origin;
            p = &s->remote.player;
        } else {
            origin = s->origin;
            p = &s->players[slot];
        }
    } else {
        for (int i = 0; i < c->count; ++i)
            if (c->worlds[i]->players[slot].spawned) {
                p = &c->worlds[i]->players[slot];
                origin = c->worlds[i]->origin;
                break;
            }
    }
    lua_createtable(L, 0, p && p->spawned ? 11 : 2);
    number(L, "slot", slot);
    if (p && p->spawned) {
        position(L, origin.x + p->x / (double)SUBCELL, origin.y + p->y / (double)SUBCELL);
        number(L, "vx", p->vx / (double)SUBCELL);
        number(L, "vy", p->vy / (double)SUBCELL);
        flag(L, "grounded", p->grounded);
        flag(L, "burning", p->burning);
        flag(L, "flying", p->flying);
        flag(L, "swimming", p->swimming);
        flag(L, "facing_left", p->facing_left);
    }
    if (push_input(L, c, slot))
        lua_setfield(L, -2, "input");
}

static int player(lua_State *L) {
    GameContext *c = game_play_context(L);
    int slot = game_play_integer(L, 2, 0, PLAYERS - 1);
    if (c->members & (1u << slot))
        push_player(L, c, slot);
    else
        lua_pushnil(L);
    return 1;
}

static int players(lua_State *L) {
    GameContext *c = game_play_context(L);
    lua_createtable(L, work_count(c->members), 0);
    int n = 0;
    for (int i = 0; i < PLAYERS; ++i)
        if (c->members & (1u << i)) {
            push_player(L, c, i);
            lua_rawseti(L, -2, ++n);
        }
    return 1;
}

typedef struct {
    lua_State *L;
    int count;
    unsigned grid;
    uint64_t tick;
} List;

static void add_chunk(void *context, Origin origin) {
    List *list = context;
    lua_State *L = list->L;
    lua_createtable(L, 0, 2);
    position(L, origin.x, origin.y);
    lua_rawseti(L, -2, ++list->count);
}

static const StreamTile *live_tile(const StreamView *view, int col, int row) {
    if (!stream_contains(view->state.live, col, row))
        return NULL;
    const StreamTile *tile = &view->tiles[stream_index(col, row)];
    return tile->art == LOADING_INK ? NULL : tile;
}

static int chunks(lua_State *L) {
    GameContext *c = game_play_context(L);
    List list = {.L = L};
    lua_newtable(L);
    if (c->view) {
        TileRect r = c->view->state.live;
        Origin o = c->view->state.origin;
        for (int y = r.top; y < r.bottom; ++y)
            for (int x = r.left; x < r.right; ++x)
                if (live_tile(c->view, x, y))
                    add_chunk(&list, (Origin){o.x + x * TILE, o.y + y * TILE});
    } else {
        for (int i = 0; i < c->count; ++i) {
            const World *w = c->worlds[i];
            for (int t = 0; t < TILES; ++t)
                if (!w->activity.wait[t] && !sim_marked(&w->excluded, t))
                    add_chunk(&list, (Origin){w->origin.x + t % COLS * TILE,
                                              w->origin.y + t / COLS * TILE});
        }
        frontier_chunks(c->session, add_chunk, &list);
    }
    return 1;
}

static ChunkStatus read_chunk(const GameContext *c, Origin o, const uint8_t **cells,
                              uint8_t *uniform) {
    if (c->view) {
        Origin base = c->view->state.origin;
        const StreamTile *tile =
            live_tile(c->view, o.x / TILE - base.x / TILE, o.y / TILE - base.y / TILE);
        if (!tile)
            return CHUNK_MISSING;
        *cells = tile->cells;
        return CHUNK_READY;
    }
    for (int i = 0; i < c->count; ++i) {
        const World *w = c->worlds[i];
        int t = map_local_tile(w, o.x / TILE, o.y / TILE);
        if (t < 0)
            continue;
        if (w->activity.wait[t])
            return w->activity.wait[t] == COLD ? CHUNK_MISSING : CHUNK_PENDING;
        *cells = w->cells[t];
        return CHUNK_READY;
    }
    return frontier_chunk(c->session, o, cells, uniform);
}

static Origin chunk_origin(int x, int y) {
    Position tile = regions_tile(x, y);
    return (Origin){tile.x * TILE, tile.y * TILE};
}

static const MapProps *pending_props(const GameContext *c, int col, int row) {
    for (int i = 0; i < c->count; ++i) {
        const World *w = c->worlds[i];
        int t = map_local_tile(w, col, row);
        if (t >= 0)
            return w->pending_props[t];
    }
    return frontier_pending_props(c->session, col, row);
}

static bool props_block(const GameContext *c, Origin position, Position first, Position last) {
    for (int i = 0; i < c->count; ++i) {
        const World *w = c->worlds[i];
        if (!w->rigid)
            continue;
        int64_t left = (int64_t)position.x - w->origin.x;
        int64_t top = (int64_t)position.y - w->origin.y;
        for (int y = 0; y < PLAYER_H; ++y)
            for (int x = 0; x < PLAYER_W; ++x)
                if ((uint64_t)(left + x) < ROOM_W && (uint64_t)(top + y) < ROOM_H &&
                    rigid_foreground_at(w, left + x, top + y))
                    return true;
    }
    if (c->cold && rigid_frozen_blocks(c->cold, position))
        return true;

    // A spanning prop lives in its pivot tile. The pivot is centered
    // horizontally and can be as low as the last row of the prop.
    enum {
        SIDE = (PROP_MAX_WIDTH / 2 + TILE - 1) / TILE,
        ABOVE = (PROP_MAX_HEIGHT / 2 + TILE - 1) / TILE,
        BELOW = (PROP_MAX_HEIGHT - 1 + TILE - 1) / TILE
    };
    for (int row = first.y - ABOVE; row <= last.y + BELOW; ++row)
        for (int col = first.x - SIDE; col <= last.x + SIDE; ++col) {
            const MapProps *props = pending_props(c, col, row);
            if (props && rigid_pending_blocks(props, position.x - (int64_t)col * TILE,
                                              position.y - (int64_t)row * TILE, c->cold != NULL))
                return true;
        }
    return false;
}

static int player_fits(lua_State *L) {
    const GameContext *c = game_play_context(L);
    Origin position = rectangle_position(L, c, 1, PLAYER_W, PLAYER_H);
    Position first = regions_tile(position.x, position.y);
    Position last = regions_tile(position.x + (PLAYER_W - 1), position.y + (PLAYER_H - 1));
    bool clear = true;
    for (int row = first.y; row <= last.y; ++row)
        for (int col = first.x; col <= last.x; ++col) {
            Origin o = {col * TILE, row * TILE};
            const uint8_t *cells;
            uint8_t uniform = 0;
            if (read_chunk(c, o, &cells, &uniform) != CHUNK_READY) {
                lua_pushnil(L);
                return 1;
            }
            int left = position.x - o.x, top = position.y - o.y;
            for (int y = top < 0 ? 0 : top; y < top + PLAYER_H && y < TILE; ++y)
                for (int x = left < 0 ? 0 : left; x < left + PLAYER_W && x < TILE; ++x) {
                    uint8_t cell = cells ? cells[sim_index(x, y)] : uniform;
                    if (sim_blocks_player(cell))
                        clear = false;
                }
        }
    lua_pushboolean(L, clear && !props_block(c, position, first, last));
    return 1;
}

static int terrain(lua_State *L, bool single) {
    GameContext *c = game_play_context(L);
    int x = game_play_integer(L, 1, INT32_MIN, INT32_MAX);
    int y = game_play_integer(L, 2, INT32_MIN, INT32_MAX);
    Origin o = chunk_origin(x, y);
    const uint8_t *cells;
    uint8_t uniform = 0;
    if (read_chunk(c, o, &cells, &uniform) != CHUNK_READY) {
        lua_pushnil(L);
        return 1;
    }
    if (single) {
        uint8_t v = cells ? cells[sim_index(x - o.x, y - o.y)] : uniform;
        lua_pushstring(L, game_play_cell_name(v));
        lua_pushinteger(L, v);
        return 2;
    }
    uint8_t fill[TILE * TILE];
    if (!cells) {
        memset(fill, uniform, sizeof fill);
        cells = fill;
    }
    lua_pushlstring(L, (const char *)cells, TILE * TILE);
    lua_pushinteger(L, o.x);
    lua_pushinteger(L, o.y);
    return 3;
}

static int chunk(lua_State *L) {
    return terrain(L, false);
}

// Smoke and fire encode their remaining lifetime in the material byte.
static int count_span(const uint8_t *cells, int length, uint8_t material) {
    uint8_t first = material == NEW_FIRE ? FIRE : material == NEW_SMOKE ? SMOKE : material;
    int count = 0;
    for (int i = 0; i < length; ++i)
        count += cells[i] >= first && cells[i] <= material;
    return count;
}

// Check large copies before reserving Lua memory. A distant or partially
// loaded rectangle can be much larger than the whole resident world.
static bool rectangle_loaded(const GameContext *c, GameGridBounds r) {
    Position first = regions_tile(r.x, r.y);
    Position last = regions_tile(r.x + (r.width - 1), r.y + (r.height - 1));
    for (int row = first.y; row <= last.y; ++row)
        for (int col = first.x; col <= last.x; ++col) {
            const uint8_t *cells;
            uint8_t uniform;
            Origin origin = {col * TILE, row * TILE};
            if (read_chunk(c, origin, &cells, &uniform) != CHUNK_READY)
                return false;
        }
    return true;
}

// Copy into out or, when out is NULL, count material. Return -1 for any
// missing chunk. Advance offsets so a rectangle can end at INT32_MAX.
static int scan_rectangle(const GameContext *c, GameGridBounds r, uint8_t *out, uint8_t material) {
    int total = 0;
    Origin first = chunk_origin(r.x, r.y);
    for (int row = 0, rows; row < r.height; row += rows) {
        int top = row ? 0 : r.y - first.y;
        rows = TILE - top < r.height - row ? TILE - top : r.height - row;
        for (int col = 0, cols; col < r.width; col += cols) {
            int left = col ? 0 : r.x - first.x;
            cols = TILE - left < r.width - col ? TILE - left : r.width - col;
            Origin origin = {r.x + col - left, r.y + row - top};
            const uint8_t *cells;
            uint8_t uniform = 0;
            if (read_chunk(c, origin, &cells, &uniform) != CHUNK_READY)
                return -1;
            if (!out && !cells) {
                total += rows * cols * count_span(&uniform, 1, material);
                continue;
            }
            // Combine whole rows when both source and destination are contiguous.
            bool contiguous = cols == TILE && (!out || r.width == TILE);
            int length = contiguous ? rows * TILE : cols;
            int lines = contiguous ? 1 : rows;
            for (int i = 0; i < lines; ++i) {
                int src = (top + i) * TILE + left;
                int dst = (row + i) * r.width + col;
                if (!out)
                    total += count_span(cells + src, length, material);
                else if (cells)
                    memcpy(out + dst, cells + src, length);
                else
                    memset(out + dst, uniform, length);
            }
        }
    }
    return total;
}

static int cells(lua_State *L) {
    const GameContext *c = game_play_context(L);
    GameGridBounds r = game_helpers_grid_bounds(L, 1);
    uint8_t local[TILE * TILE];
    size_t size = r.width * r.height;
    if (size > sizeof local && !rectangle_loaded(c, r)) {
        lua_pushnil(L);
        return 1;
    }
    uint8_t *out = size <= sizeof local ? local : lua_newuserdata(L, size);
    if (scan_rectangle(c, r, out, AIR) < 0)
        lua_pushnil(L);
    else
        lua_pushlstring(L, (const char *)out, size);
    return 1;
}

static int count_material(lua_State *L) {
    const GameContext *c = game_play_context(L);
    uint8_t material = game_play_material(L, 1);
    GameGridBounds r = game_helpers_grid_bounds(L, 2);
    int count = scan_rectangle(c, r, NULL, material);
    if (count < 0)
        lua_pushnil(L);
    else
        lua_pushinteger(L, count);
    return 1;
}

static int request_chunk(lua_State *L) {
    GameContext *c = game_play_context(L);
    int x = game_play_integer(L, 1, INT32_MIN, INT32_MAX);
    int y = game_play_integer(L, 2, INT32_MIN, INT32_MAX);
    Origin o = chunk_origin(x, y);
    const uint8_t *cells;
    uint8_t uniform;
    bool accepted = read_chunk(c, o, &cells, &uniform) != CHUNK_MISSING;
    if (!accepted && c->session &&
        (c->session->frontier || ((unsigned)x < ROOM_W && (unsigned)y < ROOM_H))) {
        game_play_queue_chunk(L, o);
        accepted = true;
    }
    lua_pushboolean(L, accepted);
    return 1;
}

static int cell(lua_State *L) {
    return terrain(L, true);
}

static int material_name(lua_State *L) {
    lua_pushstring(L, game_play_cell_name(game_play_integer(L, 1, 0, NEW_FIRE)));
    return 1;
}

static int material_byte(lua_State *L) {
    lua_pushinteger(L, game_play_material(L, 1));
    return 1;
}

static void add_piece(void *context, Origin o, const PieceInfo *p) {
    List *list = context;
    lua_State *L = list->L;
    lua_createtable(L, 0, 23);
    position(L, o.x + (double)p->x, o.y + (double)p->y);
    number(L, "vx", p->vx);
    number(L, "vy", p->vy);
    number(L, "omega", p->omega);
    number(L, "sine", p->sine);
    number(L, "cosine", p->cosine);
    number(L, "width", p->width);
    number(L, "height", p->height);
    number(L, "damage_group", p->damage_group);
    number(L, "fuse", p->fuse);
    flag(L, "enabled", p->enabled);
    lua_pushstring(L, game_play_cell_name(p->material));
    lua_setfield(L, -2, "material");
    number(L, "pixels", p->pixels);
    number(L, "volume", p->volume);
    lua_pushstring(L, game_play_cell_name(p->liquid));
    lua_setfield(L, -2, "liquid");
    flag(L, "background", p->background);
    flag(L, "anchored", p->anchored);
    flag(L, "awake", p->awake);
    flag(L, "temporary", p->tmp);
    flag(L, "frozen", !list->tick);
    if (p->instance) {
        game_helpers_push_seed(L, p->instance);
        lua_setfield(L, -2, "instance");
    }
    if (list->tick) {
        GamePiece *ref = lua_newuserdata(L, sizeof *ref);
        *ref = (GamePiece){list->tick, list->grid, p->id};
        luaL_getmetatable(L, GAME_PIECE);
        lua_setmetatable(L, -2);
        lua_setfield(L, -2, "ref");
    }
    lua_rawseti(L, -2, ++list->count);
}

// A stream carries masks, never solver objects or hidden body identities.
static void client_props(lua_State *L, const StreamView *v) {
    TileRect r = v->state.live;
    Origin o = v->state.origin;
    int n = 0;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            const StreamTile *t = live_tile(v, x, y);
            if (!t)
                continue;
            uint8_t mask[TILE * TILE];
            bool any = false;
            for (int i = 0; i < TILE; ++i) {
                WorkSet row = t->foreground[i] | t->background[i];
                if (row && !any) {
                    memset(mask, 0, sizeof mask);
                    any = true;
                }
                while (row) {
                    int bit = work_pop(&row);
                    mask[i * TILE + bit] = ((t->foreground[i] >> bit) & 1) |
                                           (((t->background[i] >> bit) & 1) << 1) |
                                           (((t->pickable[i] >> bit) & 1) << 2);
                }
            }
            if (any) {
                lua_createtable(L, 0, 3);
                position(L, o.x + x * TILE, o.y + y * TILE);
                lua_pushlstring(L, (const char *)mask, sizeof mask);
                lua_setfield(L, -2, "mask");
                lua_rawseti(L, -2, ++n);
            }
        }
}

static int props(lua_State *L) {
    GameContext *c = game_play_context(L);
    uint8_t group = 0;
    if (!lua_isnoneornil(L, 1)) {
        if (c->view)
            return luaL_error(L, "prop groups require a host gameplay callback");
        group = game_play_group(L, 1);
    }
    lua_newtable(L);
    if (c->view)
        client_props(L, c->view);
    else {
        List list = {.L = L, .tick = c->frame->tick};
        for (int i = 0; i < c->count; ++i) {
            list.grid = i;
            rigid_visit(c->worlds[i], group, add_piece, &list);
        }
        list.tick = 0;
        if (c->cold)
            rigid_frozen(c->cold, group, add_piece, &list);
    }
    return 1;
}

void game_play_queries(lua_State *L, Game *game) {
    static const luaL_Reg members[] = {{"__index", player}, {NULL, NULL}};
    static const luaL_Reg controls[] = {
        {"__index", read_input}, {"__newindex", write_input}, {NULL, NULL}};
    static const luaL_Reg functions[] = {{"players", players},
                                         {"place_player", place_player},
                                         {"remove_player", remove_player},
                                         {"add_active_zone", add_active_zone},
                                         {"remove_active_zone", remove_active_zone},
                                         {"player_fits", player_fits},
                                         {"cell", cell},
                                         {"cells", cells},
                                         {"count_material", count_material},
                                         {"chunk", chunk},
                                         {"chunks", chunks},
                                         {"chunk_request", request_chunk},
                                         {"material_name", material_name},
                                         {"material_byte", material_byte},
                                         {"props", props},
                                         {NULL, NULL}};
    game_helpers_indexed(L, game, "player", members);
    game_helpers_indexed(L, game, "input", controls);
    luaL_newmetatable(L, GAME_PIECE);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
}

void game_play_lobby(lua_State *L, Game *game) {
    lua_newuserdata(L, 0);
    lua_newtable(L);
    // Role and protocol constants never change. Only live fields need a callback.
    lua_createtable(L, 0, 4);
    number(L, "capacity", PLAYERS);
    number(L, "hz", HZ);
    number(L, "chunk_size", TILE);
    lua_pushstring(L, game->role == GAME_HOST ? "host" : "client");
    lua_setfield(L, -2, "role");
    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, read_lobby, 1);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "__index");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "lobby");
}
