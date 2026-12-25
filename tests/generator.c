#define _XOPEN_SOURCE 700
#include "checkpoint.h"
#include "material_ids.h"
#include "game_map.h"
#include "game_play.h"
#include "map_loader.h"
#include "session.h"

#include <assert.h>
#include <lauxlib.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { DIRECTORY = 32 };

static void write_file(const char *path, const char *source) {
    FILE *out = fopen(path, "w");
    assert(out);
    int wrote = fputs("dofile('../../tests/materials.lua') ", out);
    assert(wrote >= 0);
    wrote = fputs(source, out);
    int closed = fclose(out);
    assert(wrote >= 0 && !closed);
}

static void start(Game *game, char directory[DIRECTORY], const char *source) {
    strcpy(directory, "build/generator-XXXXXX");
    assert(mkdtemp(directory));
    char host[64];
    snprintf(host, sizeof host, "%s/init.lua", directory);
    write_file(host, source);
    assert(game_load(directory, GAME_HOST, game));
    assert(game_start_world(game, ROOM_SEED));
}

static void finish(Game *game, const char *directory) {
    game_close(game);
    char path[64];
    snprintf(path, sizeof path, "%s/init.lua", directory);
    assert(!unlink(path));
    assert(!rmdir(directory));
}

static uint64_t rules(const char *source) {
    Game game = {0};
    char dir[DIRECTORY];
    start(&game, dir, source);
    uint64_t hash = game_map_hash(&game);
    finish(&game, dir);
    return hash;
}

static void config_rules(void) {
    uint64_t first = rules("game.name='T' world.map_generator {{kind='caves',seed=1,scale=48}}");
    assert(first == rules("game.name='T' world.map_generator {{seed='1',kind='caves'}}"));
    assert(first == rules("game.name='T' world.map_generator {{kind='caves',seed=1,fade=0}}"));
    assert(first != rules("game.name='T' world.map_generator {{kind='caves',seed=1,fade=64}}"));
    assert(rules("game.name='T' world.map_generator {{kind='reservoir'}}") !=
           rules("game.name='T' world.map_generator {{kind='reservoir',sand=1}}"));
    assert(rules("game.name='T' world.map_generator "
                 "{{kind='scatter',prop=asset.prop{width=1,height=1}}}") !=
           rules("game.name='T' world.map_generator "
                 "{{kind='scatter',prop=asset.prop{width=1,height=2}}}"));
    assert(first != rules("game.name='T' world.map_generator {{seed=2,kind='caves'}}"));
    assert(first != rules("game.name='T' world.map_generator {{seed=1,kind='caves',scale=49}}"));
    assert(rules("game.name='T' world.map_generator(asset.image('g',1,1))") !=
           rules("game.name='T' world.map_generator(asset.image('J',1,1))"));
    assert(rules("game.name='T' world.map_generator(asset.image('g',1,1))") !=
           rules("game.name='T' world.map_generator "
                 "{{kind='image',source=asset.image('g',1,1),palette={g='air'}}}"));
}

static void file_map(World *w) {
    Game game = {0};
    char dir[] = "build/map-XXXXXX", host[64], file[64];
    assert(mkdtemp(dir));
    snprintf(host, sizeof host, "%s/init.lua", dir);
    snprintf(file, sizeof file, "%s/cave.png", dir);
    FILE *out = fopen(host, "w");
    assert(out);
    int wrote =
        fputs("local rock={name='rock',type='solid',color=0} "
              "local wood={name='wood',type='solid',color=0x89df92} "
              "local sand={name='sand',type='powder',color=0x89df91,map_color=0x1000000} "
              "local clay={name='clay',type='powder',color=0x89df90} "
              "local water={name='water',type='liquid',color=0x118af0,map_color=0x89df90} "
              "local stone={name='stone',type='solid',color=wood.color} "
              "local spec={materials={rock,wood,sand,clay,water,stone}} "
              "assert(not pcall(world.define_materials,spec)) "
              "sand.map_color=water.map_color "
              "assert(not pcall(world.define_materials,spec)) "
              "sand.map_color=false "
              "world.define_materials(spec) game.name='PNG' "
              "world.map_generator {"
              "{kind='image',source='cave.png',material='wood'},"
              "{kind='fill',x=61,y=1,width=4,height=1,material='rock',ink='g'},"
              "{kind='image',source='cave.png',y=1,palette={J='sand'},colors={[0x89df90]='air'}},"
              "{kind='image',source=asset.image('J',1,1),x=64,y=2,material='wood'}}",
              out);
    int closed = fclose(out);
    assert(wrote >= 0 && !closed);
    png_image png = {
        .version = PNG_IMAGE_VERSION, .width = 65, .height = 1, .format = PNG_FORMAT_RGBA};
    uint8_t pixels[65 * 4] = {0};
    const uint8_t colors[] = {
        0,    0,   0,    255,  0x89, 0xdf, 0x90, 255,  0x89, 0xdf,
        0x92, 128, 0x89, 0xdf, 0x90, 127,  0x89, 0xdf, 0x91, 255,
    };
    memcpy(pixels + 60 * 4, colors, sizeof colors);
    assert(png_image_write_to_file(&png, file, 0, pixels, 0, NULL));
    assert(game_load(dir, GAME_HOST, &game));
    assert(!unlink(file));
    assert(game_start_world(&game, ROOM_SEED));
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, game.textures));
    const Texel *left = art_read(&w->wall, 0), *right = art_read(&w->wall, 1);
    assert(sim_at(w, 60, 0) == ROCK && !left[60]);
    assert(sim_at(w, 61, 0) == w->mat->liquid && !left[61]);
    assert(sim_at(w, 62, 0) == WOOD && !left[62]);
    assert(sim_at(w, 63, 0) == AIR);
    assert(sim_at(w, 64, 0) == WOOD && right[0] == 'J');
    assert(sim_at(w, 61, 1) == AIR && !left[TILE + 61]);
    assert(sim_at(w, 62, 1) == WOOD && !left[TILE + 62]);
    assert(sim_at(w, 63, 1) == ROCK && left[TILE + 63] == 'g');
    assert(sim_at(w, 64, 1) == GRAIN && !right[TILE]);
    assert(sim_at(w, 64, 2) == WOOD && right[2 * TILE] == 'J');
    sim_close(w);
    finish(&game, dir);
}

// Replacing the plan affects a pending load on its due tick. No new Lua call
// is needed to generate native tiles, or to revisit the first edited tile.
static void layers(void) {
    Game game = {0};
    char dir[DIRECTORY];
    start(&game, dir,
          "game.name='Layers' world.layout={initial={0,0,64,64}}\n"
          "local calls=0\n"
          "local function carve(c,x,y) calls=calls+1; assert(x==0 and y==0 and "
          "c:material(0,0)=='rock'); c:fill('air',0,0,1,1) end\n"
          "local im=asset.image('gggggggJg'..string.char(0),5,2)\n"
          "world.map_generator {{kind='landscape',surface=0,amplitude=0,ink='D'},"
          "{kind='lua',x=1,y=1,width=1,height=1,generate=carve},"
          "{kind='image',source=im,src_x=1,src_y=1,x=62,y=1,palette={g='wood',J='air'}}}\n"
          "im:release(); collectgarbage()\n"
          "function game.on_tick(t) assert(calls==1)\n"
          " if t=='1' then assert(world.chunk_request(128,0))\n"
          " elseif t=='2' then world.map_generator {{kind='fill',material='wood',ink='w'},"
          "{kind='caves',threshold=256,x=129,width=1}}\n"
          " assert(not pcall(world.map_generator,{},{}))\n"
          " assert(not "
          "pcall(world.map_generator,{{kind='lua',generate=carve},{kind='building',scale=47}}))\n"
          " elseif t=='3' then assert(world.chunk_request(0,0));world.map_generator({}) end end");
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures));
    game_play_attach(&game, s);
    World *w = &s->world;
    assert(!sim_at(w, 0, 0) && sim_at(w, 1, 0) == ROCK && art_read(&w->wall, 0)[1] == 'D');
    assert(sim_at(w, 62, 1) == WOOD && !sim_at(w, 63, 1) && !art_read(&w->wall, 0)[TILE + 63]);
    // Exercise the other side of the image seam before changing the plan.
    MapRequest r = {.origin = {64, 0}, .age = LOAD_TICKS};
    MapBatch b;
    assert(map_loader_step(w->map, &r, 1, &b) && b.count == 1);
    assert(b.chunks[0]->cells[TILE] == WOOD && b.chunks[0]->wall[TILE] == 'g');
    assert(b.chunks[0]->wall[TILE + 1] == 'D');
    map_loader_dispose(&b);
    for (int i = 0; i < 4; ++i)
        assert(session_seal(s));
    assert(sim_at(w, 128, 0) == WOOD && !sim_at(w, 129, 0) && !sim_at(w, 0, 0) &&
           sim_at(w, 1, 0) == ROCK);
    assert(art_read(&w->wall, 2)[0] == 'w' && !art_read(&w->wall, 2)[1]);
    session_close(s);
    free(s);
    finish(&game, dir);
}

// Skip a whole block of distant stamps, then combine a native layer,
// a callback and a partial final block on the last tile of the signed world.
static void indexed_layers(void) {
    Game game = {0};
    char dir[DIRECTORY];
    start(&game, dir,
          "game.name='Layers' local layers={}\n"
          "for i=1,32 do layers[i]={kind='lua', x=0, width=1, generate=error} end\n"
          "for i=33,63 do layers[i]={kind='fill',x=-1,width=1, y=0, height=1} end\n"
          "layers[64]={kind='fill',x=2147483647,y=-2147483648,width=1,height=1}\n"
          "layers[65]={kind='lua',generate=function(c,x,y)\n"
          " assert(x==2147483584 and y==-2147483648 and c:material(63,0)=='rock')\n"
          " c:fill('wood',62,0,2,1) end}\n"
          "layers[66]={kind='fill',x=2147483647,width=1,material='air'}\n"
          "layers[67]={kind='lua',station=true,generate=error}\n"
          "world.map_generator(layers) layers[66].material='rock'");
    MapStart init = {.source = map_source(game.textures)};
    MapLoader *loader = map_loader_open(ROOM_SEED, ON_DEMAND, &init);
    MapRequest request = {.origin = {INT32_MAX - TILE + 1, INT32_MIN}, .age = LOAD_TICKS};
    MapBatch batch;
    assert(loader && map_loader_step(loader, &request, 1, &batch) && batch.count == 1);
    assert(batch.chunks[0]->cells[62] == WOOD && batch.chunks[0]->cells[63] == AIR);
    map_loader_dispose(&batch);
    map_loader_close(loader);
    finish(&game, dir);
}

static void invalid(void) {
    Game game = {0};
    char dir[DIRECTORY];
    start(&game, dir,
          "game.name='Invalid' local function bad(layer) assert(not "
          "pcall(world.map_generator,{layer})) end\n"
          "bad{kind='fill',what=1} bad{kind='fill',x=2147483647,width=2} bad{kind='lua'}\n"
          "bad{kind='dungeon',scale=48,passage=17} bad{kind='building',floors=33}\n"
          "bad{kind='caves',fade=-1} bad{kind='caves',fade=65536} bad{kind='fill',fade=1}\n"
          "bad{kind='reservoir',width=15} bad{kind='reservoir',height=23}\n"
          "bad{kind='reservoir',x=2147483640} bad{kind='reservoir',material='rock'}\n"
          "bad{kind='reservoir',sand=33} bad{kind='reservoir',height=65536}\n"
          "bad{kind='scatter'} bad{kind='scatter',prop=asset.prop{width=65,height=1}}\n"
          "local p=asset.prop{width=2,height=2}; bad{kind='scatter',prop=p,chance=101}\n"
          "p:release() bad{kind='scatter',prop=p}\n"
          "bad{kind='caves',threshold=-1} bad{kind='landscape',amplitude=0.5}\n"
          "bad{kind='fill',material='water',ink='g'} bad{kind='fill',material='dirt'}\n"
          "local im=asset.image('g',1,1); bad{kind='image',source=im,width=2}\n"
          "bad{kind='image',source=im,palette={g='bogus'}} im:release()\n"
          "bad{kind='image',source=im} bad{kind='image',source='../init.lua'}\n"
          "assert(not pcall(world.map_generator,'missing.png'))\n"
          "assert(not pcall(world.map_generator,{[2]={kind='fill'}}))");
    assert(!game_map_hash(&game));
    finish(&game, dir);
}

static void check_group(MapChunk **chunks, int x, int y) {
    static const int indices[] = {TILE * TILE - 1, (TILE - 1) * TILE, TILE - 1, 0};
    for (int i = 0; i < 4; ++i) {
        const MapChunk *chunk = chunks[i];
        assert(chunk->origin.x == x + i % 2 * TILE && chunk->origin.y == y + i / 2 * TILE);
        assert(chunk->cells[indices[i]] == WOOD && chunk->wall[indices[i]] == (Texel) "wJCV"[i]);
        if (i != 3)
            assert(!chunk->props);
    }
    const MapProps *props = chunks[3]->props;
    assert(props && props->count == 1);
    PropRect b = props->items[0].bounds;
    assert(b.x == -1 && b.y == 21 && b.width == 4 && b.height == 6);
}

static void grouped(void) {
    Game game = {0};
    assert(game_load("tests/generator/groups", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    MapStart init = {.source = map_source(game.textures)};
    sim_mark(&init.loaded, sim_tile(960, 64));
    MapLoader *loader = map_loader_open(ROOM_SEED, ON_DEMAND, &init);
    assert(loader && init.initial.count == 4);
    check_group(init.initial.chunks, 896, 0);
    map_loader_dispose(&init.initial);

    // The first due request completes every pending member of a group.
    // Ordinary jobs come first and groups follow registration order.
    MapRequest requests[] = {
        {.origin = {-64, 0}, .age = LOAD_TICKS},
        {.origin = {960, 64}, .age = 0},
        {.origin = {896, 0}, .age = LOAD_TICKS},
        {.origin = {0, 0}, .age = LOAD_TICKS},
    };
    MapBatch batch;
    assert(map_loader_step(loader, requests, 4, &batch) && batch.count == 9);
    assert(batch.chunks[0]->origin.x == 0);
    check_group(batch.chunks + 1, 896, 0);
    check_group(batch.chunks + 5, -128, -64);
    map_loader_dispose(&batch);
    MapRequest large = {.origin = {1280, 0}, .age = LOAD_TICKS};
    assert(map_loader_step(loader, &large, 1, &batch) && batch.count == 1025);
    assert(batch.chunks[1024]->cells[(TILE - 1) * TILE] == ROCK);
    map_loader_dispose(&batch);
    for (int i = 0; i < LOAD_TICKS; ++i) {
        assert(map_loader_step(loader, NULL, 0, &batch) && !batch.count);
    }
    map_loader_close(loader);
    game_close(&game);
}

static void step(World *w) {
    bool ok = sim_step(w, &(Frame){.tick = w->tick + 1}, false);
    assert(ok);
}

// The surface is exactly on a tile seam. Let the sand settle, then remove
// only rock beneath the center. Both materials must leave through the break.
static void reservoir(World *w) {
    Game game = {0};
    char dir[DIRECTORY];
    start(&game, dir,
          "game.name='Pool' world.layout={initial={0,0,192,192}}\n"
          "local im=asset.image('gggggg',3,2)\n"
          "local p=asset.prop{image=im,mask=im,anchor='bottom'}\n"
          "world.map_generator {{kind='reservoir',x=32,y=28,height=108,sand=6,ink='D'},"
          "{kind='fill',x=160,y=116,width=20,height=1},"
          "{kind='scatter',prop=p,x=160,y=114,width=3,height=3},"
          "{kind='scatter',prop=p,x=170,y=114,width=3,height=3,chance=0},"
          "{kind='scatter',prop=p,x=175,y=115,width=3,height=3}}\n"
          "assert(not pcall(world.map_generator,{{kind='scatter',prop=p},{kind='bad'}}))\n"
          "p:release() im:release() collectgarbage()");
    assert(!game_map_scripted(&game));
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, game.textures));
    assert(sim_at(w, 96, 63) == AIR && sim_at(w, 96, 64) == WATER);
    Footprint area = {0};
    sim_include(&area.active, sim_rect(0, 0, 191, 191));
    for (int pass = 0; pass < 2; ++pass) {
        if (pass) {
            for (int x = 90; x < 102; ++x)
                for (int y = 64; y < 136; ++y)
                    if (sim_at(w, x, y) == ROCK)
                        sim_write(w, x, y, AIR);
            sim_commit(w, false);
        }
        for (int i = 0; i < HZ; ++i)
            assert(sim_step_room(w, &(Frame){.tick = w->tick + 1}, false, &area));
        assert(rigid_stats(w).bodies == 1 && rigid_at(w, 161, 115) == WOOD);
        int water = 0, sand = 0;
        for (int y = 136; y < 192; ++y)
            for (int x = 0; x < 192; ++x) {
                water += sim_at(w, x, y) == WATER;
                sand += sim_at(w, x, y) == GRAIN;
            }
        assert(pass ? water && sand : !water && !sand);
    }
    sim_close(w);
    finish(&game, dir);
}

static void request(World *w, int x) {
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(x, 0));
    map_request(w, &(TileSet){0}, forecast);
}

static void pending(World *w, const Game *game) {
    request(w, 896);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w);
    assert(w->pending_props[14] && !w->activity.wait[14] && w->activity.wait[15]);
    // A saved edit wins over the loader's pristine terrain on startup.
    sim_write(w, 2, 40, AIR);
    sim_commit(w, false);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *restored = checkpoint_decode(data, size, ROOM_SEED, w->tick, true, game->textures);
    free(data);
    assert(restored && !sim_at(restored, 2, 40));
    request(w, 960);
    request(restored, 960);
    for (int i = 0; i < LOAD_TICKS; ++i) {
        step(w);
        step(restored);
        assert(w->digest == restored->digest);
    }
    assert(!restored->pending_props[14] && rigid_at(restored, 960, 16) == WOOD);
    assert(rigid_stats(restored).bodies == 3);
    assert(art_equal(&w->wall, &restored->wall));
    sim_close(restored);
    free(restored);
}

static void signed_chunks(const Game *game) {
    MapStart init = {.source = map_source(game->textures)};
    MapLoader *loader = map_loader_open(ROOM_SEED, ON_DEMAND, &init);
    assert(loader);
    // A custom map owns the old castle footprint and extreme signed coordinates.
    MapRequest requests[] = {
        {.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS},
        {.origin = {INT32_MIN, INT32_MAX - TILE + 1}, .age = LOAD_TICKS},
    };
    MapBatch batch;
    assert(map_loader_step(loader, requests, 2, &batch) && batch.count == 2);
    assert(batch.chunks[0]->props && batch.chunks[0]->props->count == 257);
    assert(batch.chunks[0]->wall[41 * TILE] == 'C');
    map_loader_close(loader);
    for (int i = 0; i < 2; ++i) {
        assert(batch.chunks[i]->origin.x == requests[i].origin.x);
        assert(batch.chunks[i]->wall[40 * TILE] == 'J');
    }
    map_loader_dispose(&batch);
}

// A failed callback must release all detached pieces and invalidate the saved handle.
static void delayed_error(void) {
    Game game = {0};
    char directory[DIRECTORY];
    start(&game, directory,
          "game.name='T' world.map_generator {{kind='lua',generate=function(c,x,y) "
          "local im=asset.image('gggg',2,2) c:spawn(asset.prop{image=im},2,2) "
          "if x < 0 then saved=c;error('job failed') end end}}");
    MapStart init = {.source = map_source(game.textures)};
    MapLoader *loader = map_loader_open(ROOM_SEED, ON_DEMAND, &init);
    assert(loader);
    MapRequest requests[] = {
        {.origin = {TILE, 0}, .age = LOAD_TICKS},
        {.origin = {-TILE, 0}, .age = LOAD_TICKS},
    };
    MapBatch batch;
    assert(!map_loader_step(loader, requests, 2, &batch) && !batch.count && !batch.chunks);
    assert(!luaL_dostring(game.lua, "assert(not pcall(saved.material,saved,0,0))"));
    map_loader_close(loader);
    finish(&game, directory);
}

static void generated_ink(const World *w) {
    RigidOverlay *overlay = malloc(sizeof *overlay);
    Grid *grid = malloc(sizeof *grid);
    assert(grid && overlay);
    memcpy(*grid, w->cells, sizeof *grid);
    rigid_draw(w, *grid, overlay);
    const Texel *paint = art_read(&overlay->texel, 0);
    assert(paint[20 * TILE + 32] == 'C' && paint[20 * TILE + 8] == 'C');
    free(grid);
    free(overlay);
}

int main(void) {
    World *w = calloc(1, sizeof *w);
    Game game = {0};
    assert(w);
    invalid();
    file_map(w);
    reservoir(w);
    layers();
    indexed_layers();
    config_rules();
    delayed_error();
    grouped();

    assert(game_load("tests/generator/assets", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    assert(game_map_hash(&game));
    bool ok = sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, game.textures);
    assert(ok && w->pending_props[0] && w->pending_props[0]->count == 3);
    assert(sim_at(w, 0, 40) == WOOD && art_read(&w->wall, 0)[40 * TILE] == 'J');
    assert(!sim_at(w, 320, SURFACE_Y + 123));
    step(w);
    assert(!w->pending_props[0] && rigid_stats(w).bodies == 2);
    assert(rigid_at(w, 32, 20) == WOOD && rigid_at(w, 8, 20) == WOOD);
    generated_ink(w);
    assert(game_bind_window(&game, NULL, NULL));
    signed_chunks(&game);
    pending(w, &game);
    sim_close(w);
    free(w);
    game_close(&game);
}
