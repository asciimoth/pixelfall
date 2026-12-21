#include "game_play.h"
#include "frontier.h"
#include "game_assets.h"
#include "game_helpers.h"
#include "regions.h"

#include <lauxlib.h>
#include <string.h>

static const char *const materials[] = {"air", "rock", "wood",  "sand",  "water", "blood",
                                        "oil", "fuse", "ember", "smoke", "fire",  NULL};

static const char *cell_name(uint8_t cell) {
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

static int lobby(lua_State *L) {
    GameContext *c = game_play_context(L);
    lua_createtable(L, 0, 8);
    number(L, "slot", c->slot);
    number(L, "capacity", PLAYERS);
    number(L, "count", work_count(c->members));
    number(L, "hz", HZ);
    number(L, "chunk_size", TILE);
    lua_pushstring(L, c->view ? "client" : "host");
    lua_setfield(L, -2, "role");
    game_helpers_push_seed(L, c->tick);
    lua_setfield(L, -2, "tick");
    if (c->session) {
        game_helpers_push_seed(L, c->session->world.seeds.game);
        lua_setfield(L, -2, "seed");
    }
    return 1;
}

static const char *const tools[] = {"idle",
                                    "sand",
                                    "water",
                                    "rock",
                                    "wood",
                                    "ignite",
                                    "oil",
                                    "erase",
                                    "cut",
                                    "dig",
                                    "jump",
                                    "toggle_flight",
                                    "grab",
                                    "toss",
                                    "drag",
                                    "kick",
                                    "spray",
                                    "paint",
                                    "paint_end",
                                    "blood",
                                    "return_to_spawn",
                                    "shoot_arrow",
                                    "shoot_fire_arrow",
                                    NULL};
_Static_assert(sizeof tools / sizeof *tools == DESPAWN + 1, "one name per player tool");
static const char *const fields[] = {"left", "right", "hide_cursor", "up",     "down", "background",
                                     "x",    "y",     "tool",        "radius", "tap",  NULL};

static int field(lua_State *L, const char *key, int fallback, int min, int max) {
    lua_getfield(L, 2, key);
    int result = lua_isnil(L, -1) ? fallback : game_play_integer(L, -1, min, max);
    lua_pop(L, 1);
    return result;
}

static bool boolean(lua_State *L, const char *key, bool fallback) {
    lua_getfield(L, 2, key);
    if (!lua_isnil(L, -1))
        luaL_checktype(L, -1, LUA_TBOOLEAN);
    bool result = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

static int input(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GameContext *c = game_play_context(L);
    int slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    if (!(c->members & (1u << slot)) || (c->view && slot != c->slot))
        return luaL_error(L, "unavailable player slot");
    game_validate_fields(L, 2, fields);
    Input in = {.x = field(L, "x", 0, INT32_MIN, INT32_MAX),
                .y = field(L, "y", 0, INT32_MIN, INT32_MAX),
                .radius = field(L, "radius", DEFAULT_RADIUS, 1, MAX_RADIUS)};
    for (unsigned i = 0; i < 6; ++i)
        if (boolean(L, fields[i], false))
            in.controls |= 1u << i;
    lua_getfield(L, 2, "tool");
    if (lua_type(L, -1) == LUA_TNUMBER) {
        in.tool = game_play_integer(L, -1, TOOL_FIRST_CUSTOM, TOOL_LAST_CUSTOM);
        bool background = in.controls & BACKGROUND_PROP;
        if (c->view) {
            const StreamTool *tool = &c->view->manifest.tools[in.tool];
            if (!tool->count || (background && !tool->allow_background))
                return luaL_error(L, "unavailable placement");
        } else {
            const PropDef *def = prop_tool_variant(game->textures, in.tool, in.radius);
            if (!def || (background && !def->allow_background))
                return luaL_error(L, "unavailable placement");
        }
    } else if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TSTRING);
        if (strlen(lua_tostring(L, -1)) != lua_objlen(L, -1))
            return luaL_error(L, "invalid tool");
        in.tool = luaL_checkoption(L, -1, NULL, tools);
    }
    lua_pop(L, 1);
    in.action = boolean(
        L, "tap", in.tool >= CUT && in.tool != DRAG && in.tool != PAINT && in.tool != POUR_BLOOD);
    if (!(c->session && !c->session->frontier ? frame_local_slot(in) : frame_valid_slot(in)))
        return luaL_error(L, "invalid player input");
    if (c->view) {
        if (!game->submit || !game->submit(game->controller, in, c->view->state.accepted))
            return luaL_error(L, "client controls unavailable or queue full");
    } else
        c->frame->slots[slot] = in;
    return 0;
}

static void push_player(lua_State *L, const GameContext *c, int slot) {
    lua_newtable(L);
    number(L, "slot", slot);
    const Player *p = NULL;
    Origin origin = {0};
    Input in;
    if (c->view) {
        const StreamState *s = &c->view->state;
        origin = s->origin;
        p = &s->players[slot];
        in = s->frame.slots[slot];
        if (in.radius && !(in.controls & HIDE_CURSOR)) {
            in.x += origin.x;
            in.y += origin.y;
        }
    } else {
        in = c->frame->slots[slot];
        for (int i = 0; i < c->count; ++i)
            if (c->worlds[i]->players[slot].spawned) {
                p = &c->worlds[i]->players[slot];
                origin = c->worlds[i]->origin;
                break;
            }
    }
    if (p && p->spawned) {
        position(L, origin.x + p->x / (double)SUBCELL, origin.y + p->y / (double)SUBCELL);
        number(L, "vx", p->vx / (double)SUBCELL);
        number(L, "vy", p->vy / (double)SUBCELL);
        number(L, "damage", p->damage);
        flag(L, "grounded", p->grounded);
        flag(L, "burning", p->burning);
        flag(L, "flying", p->flying);
        flag(L, "swimming", p->swimming);
        flag(L, "facing_left", p->facing_left);
    }
    if (in.radius) {
        lua_newtable(L);
        if (!c->view || !(in.controls & HIDE_CURSOR))
            position(L, in.x, in.y);
        number(L, "radius", in.radius);
        if (frame_places_prop(in.tool))
            lua_pushinteger(L, in.tool);
        else
            lua_pushstring(L, tools[in.tool]);
        lua_setfield(L, -2, "tool");
        flag(L, "tap", in.action != 0);
        for (unsigned i = 0; i < 6; ++i)
            flag(L, fields[i], in.controls & (1u << i));
        lua_setfield(L, -2, "input");
    }
}

static int player(lua_State *L) {
    GameContext *c = game_play_context(L);
    int slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    if (c->members & (1u << slot))
        push_player(L, c, slot);
    else
        lua_pushnil(L);
    return 1;
}

static int players(lua_State *L) {
    GameContext *c = game_play_context(L);
    lua_newtable(L);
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
        int x = o.x / TILE - w->origin.x / TILE, y = o.y / TILE - w->origin.y / TILE;
        if ((unsigned)x >= COLS || (unsigned)y >= ROWS)
            continue;
        int t = y * COLS + x;
        if (sim_marked(&w->excluded, t))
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
        lua_pushstring(L, cell_name(v));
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
    lua_pushstring(L, cell_name(game_play_integer(L, 1, 0, NEW_FIRE)));
    return 1;
}

static void add_piece(void *context, Origin o, const PieceInfo *p) {
    List *list = context;
    lua_State *L = list->L;
    lua_newtable(L);
    position(L, o.x + (double)p->x, o.y + (double)p->y);
    number(L, "vx", p->vx);
    number(L, "vy", p->vy);
    number(L, "omega", p->omega);
    number(L, "sine", p->sine);
    number(L, "cosine", p->cosine);
    number(L, "width", p->width);
    number(L, "height", p->height);
    number(L, "fuse", p->fuse);
    flag(L, "enabled", p->enabled);
    lua_pushstring(L, cell_name(p->material));
    lua_setfield(L, -2, "material");
    number(L, "pixels", p->pixels);
    number(L, "volume", p->volume);
    lua_pushstring(L, cell_name(p->liquid));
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
            uint8_t mask[TILE * TILE] = {0};
            bool any = false;
            for (int i = 0; i < TILE; ++i) {
                WorkSet row = t->foreground[i] | t->background[i];
                while (row) {
                    int bit = work_pop(&row);
                    mask[i * TILE + bit] = ((t->foreground[i] >> bit) & 1) |
                                           (((t->background[i] >> bit) & 1) << 1) |
                                           (((t->pickable[i] >> bit) & 1) << 2);
                    any = true;
                }
            }
            if (any) {
                lua_newtable(L);
                position(L, o.x + x * TILE, o.y + y * TILE);
                lua_pushlstring(L, (const char *)mask, sizeof mask);
                lua_setfield(L, -2, "mask");
                lua_rawseti(L, -2, ++n);
            }
        }
}

static int props(lua_State *L) {
    GameContext *c = game_play_context(L);
    lua_newtable(L);
    if (c->view)
        client_props(L, c->view);
    else {
        List list = {.L = L, .tick = c->frame->tick};
        for (int i = 0; i < c->count; ++i) {
            list.grid = i;
            const World *w = c->worlds[i];
            PieceInfo p;
            for (int j = 0; rigid_piece(w, j, &p); ++j)
                add_piece(&list, w->origin, &p);
        }
        list.tick = 0;
        if (c->cold)
            rigid_frozen(c->cold, add_piece, &list);
    }
    return 1;
}

void game_play_queries(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {{"lobby", lobby},
                                         {"player", player},
                                         {"players", players},
                                         {"input", input},
                                         {"cell", cell},
                                         {"chunk", chunk},
                                         {"chunks", chunks},
                                         {"chunk_request", request_chunk},
                                         {"material_name", material_name},
                                         {"props", props},
                                         {NULL, NULL}};
    luaL_newmetatable(L, GAME_PIECE);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
}
