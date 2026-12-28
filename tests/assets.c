#include "game_play.h"
#include "checkpoint.h"
#include <assert.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static void run(Game *game, const char *code) {
    int status = luaL_dostring(game->lua, code);
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(game->lua, -1));
    assert(!status && !lua_gettop(game->lua));
}

static void bootstrap(Game *game) {
    bool ok = game_load("tests/assets", GAME_HOST, game);
    assert(ok);
    run(game,
        "local a=asset.image('J',1,1,'bark')\n"
        "local b=asset.find_image('bark')\n"
        "assert(b:pixels()=='J' and not asset.find_prop('bark'))\n"
        "assert(not pcall(asset.prop,{name='bark',width=1,height=1}))\n"
        "assert(asset.unpublish('bark') and not asset.unpublish('bark'))\n"
        "local repl=asset.image('C',1,1,'bark')\n"
        "assert(asset.find_image('bark'):pixels()=='C' and b:pixels()=='J')\n"
        "assert(not pcall(asset.image,'?',1,1,'bad') and not asset.find_image('bad'))\n"
        "asset.prop{image=a,width=9,height=3,speed=21}:release()\n"
        "assert(not pcall(asset.prop,{image=a,width=9,height=3,speed=22}))\n"
        "asset.prop{image=a,fuse=1,radius=251,reach=255}:release()\n"
        "assert(not pcall(asset.prop,{image=a,fuse=1,radius=252,reach=255}))\n"
        "assert(not pcall(asset.prop,{image=a,fuse=1,reach=256}))\n"
        "asset.prop{image=a,fuse=1,cut={radius=80,shards=16}}:release()\n"
        "assert(not pcall(asset.prop,{image=a,cut={radius=48}}))\n"
        "for _,cut in ipairs{{},{radius=28},{radius=81},{radius=48,shards=1},"
        " {radius=48,shards=17},{radius=48,fallback='water'},{radius=48,extra=1}} do\n"
        " assert(not pcall(asset.prop,{image=a,fuse=1,cut=cut})) end\n"
        "asset.prop{width=8,height=255}:release()\n"
        "assert(not pcall(asset.prop,{width=1,height=256}))\n"
        "assert(not pcall(asset.prop,{width=129,height=16}))\n"
        "assert(not pcall(asset.prop,{image=a,unknown=2}))\n"
        "local roots={image=a,anchor='bottom',layer='background',collide_while_anchored=false}\n"
        "asset.prop(roots):release()\n"
        "roots.layer='foreground' assert(not pcall(asset.prop,roots))\n"
        "roots.layer='background' roots.anchor='none' assert(not pcall(asset.prop,roots))\n"
        "roots.anchor='bottom' roots.collide_while_anchored=0 assert(not pcall(asset.prop,roots))\n"
        "texture.add('pinned','g',1,1)\n"
        "local pin=asset.prop{image='pinned'}\n"
        "assert(not pcall(texture.remove,'pinned'))\n"
        "pin:release() assert(texture.remove('pinned'))\n"
        "assert(not pcall(asset.prop,{image=a,liquid='oil'}))\n"
        "assert(not pcall(asset.prop,{mask=asset.image('\\0',1,1)}))\n"
        "local prop=asset.prop{image=a,mask=b,width=8,height=6,name='shrub',anchor='bottom'}\n"
        "a:release() b:release() prop:release()\n"
        "local shrub=asset.find_prop('shrub')\n"
        "assert(asset.unpublish('shrub') and not asset.find_prop('shrub'))\n"
        "assert(not pcall(world.spawn,shrub,10,10))\n"
        "assert(game.bind_tool == nil)\n"
        "assert(not pcall(asset.bind_placement,63,shrub))\n"
        "assert(not pcall(asset.bind_placement,255,shrub))\n"
        "assert(not pcall(asset.bind_placement,64,shrub,1))\n"
        "assert(asset.bind_placement(64,shrub)==64)\n"
        "assert(not pcall(asset.bind_placement,64,shrub))\n"
        "local id\n"
        "function game.on_tick(tick)\n"
        " if tick=='1' then\n"
        "   id=world.spawn(shrub,100,30,repl)\n"
        "   asset.unpublish('bark') repl:release() shrub:release()\n"
        " elseif tick=='2' then world.destroy(id) end\n"
        "end");
    ok = game_start_world(game, ROOM_SEED);
    assert(ok);
    run(game, "assert(not pcall(texture.add,'late','C',1,1))\n"
              "assert(not pcall(function() world.layout={initial={0,0,1,1}} end))");
}

static void texture_bindings(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    run(&game, "local a=asset.image('J',1,1)\n"
               "local b=texture.binding\n"
               "assert(not pcall(function() b.robe=a end))\n"
               "assert(not pcall(function() b.sky={} end))\n"
               "assert(not pcall(function() return b.missing end))\n"
               "assert(not pcall(function() b.sky[0]=nil end))\n"
               "assert(not pcall(function() return b.sky[19] end))\n"
               "assert(not pcall(function() b.flash[16]=nil end))\n"
               "local sky=asset.image(('J'):rep(240*240),240,240,'tile',true)\n"
               "b.sky[18]=sky sky:release()\n"
               "local id=texture.add('frame',('J'):rep(97*97),97,97)\n"
               "b.flash[15]='frame'\n"
               "assert(not pcall(function() b.sky[18]=id end))\n"
               "assert(b.sky[18]==texture.find('tile') and b.flash[15]==id)\n"
               "assert(b.sky[1]==nil and b.flash[1]==nil)");
    assert(game_start_world(&game, ROOM_SEED));
    run(&game, "assert(texture.binding.sky[18]==texture.find('tile'))\n"
               "assert(not pcall(function() texture.binding.robe=nil end))\n"
               "assert(not pcall(function() texture.binding.sky[1]=nil end))");
    game_close(&game);
}

static void placement_bindings(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    run(&game, "dofile('tests/assets/bindings.lua')");
    assert(game_start_world(&game, ROOM_SEED));
    const PropDef *def = prop_placement(game.textures, PLACEMENT_LAST);
    assert(def && def->allow_background && def->width == 2 && def->height == 1);
    assert(def->mask && def->mask->id == texture_find(game.textures, "preview-254"));
    assert(def->image && def->image->width == 2 && def->image->height == 1);
    assert(!memcmp(def->image->pixels, "C\0", 2));
    run(&game, "local p=asset.prop{width=1,height=1}\n"
               "assert(not pcall(asset.bind_placement,64,p))\n"
               "assert(not pcall(texture.remove,'preview-254'))\n"
               "assert(not pcall(asset.image,'J',1,1,'late',true))\n"
               "assert(not asset.find_image('late'))");
    game_close(&game);
}

static void large_mask(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    // The scaled mask samples a row beyond the shared offset range.
    // The tiled skin uses the original top left even after handle release.
    run(&game, "local pixels = 'C' .. ('\\0'):rep(257*481-2) .. 'J' .. ('g'):rep(257*32)\n"
               "assert(not pcall(asset.image,pixels,257,513,'large',true))\n"
               "assert(not pcall(asset.image,pixels,257,512,'large'))\n"
               "local a=asset.image(pixels,257,513,'large')\n"
               "assert(a:pixels()==pixels)\n"
               "local p=asset.prop{width=255,height=8,image=a,mask=a,sample='tile'}\n"
               "asset.bind_placement(65,p)\n"
               "assert(asset.unpublish('large')) a:release() p:release()");
    const PropDef *def = prop_placement(game.textures, 65);
    assert(def && def->mask->id && def->mask->width == 255 && def->mask->height == 8);
    assert(!def->image->id && def->image->pixels[0] == 'C');
    assert(def->mask->pixels[255 * 8 - 1] == 'J' && !def->mask->pixels[0]);
    game_close(&game);
}

static void layout(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    run(&game, "local area={2900,0,300,256}\n"
               "local function layout(v) world.layout=v end\n"
               "assert(world.layout==nil)\n"
               "assert(not pcall(layout,{initial=setmetatable({0,0,1,1},{})}))\n"
               "assert(not pcall(layout,{initial={0,0,[4]=1}}))\n"
               "assert(not pcall(layout,{initial={3199,1151,1,2}}))\n"
               "assert(not pcall(layout,{initial=area,delayed={3199,1151,2,1}}))\n"
               "assert(not pcall(layout,{initial={0,0,100,[10]=20}}))\n"
               "assert(not pcall(layout,{initial={3000,100,2}}))\n"
               "assert(not pcall(layout,{initial=area,delayed={2900,0,300,256,0}}))\n"
               "assert(not pcall(layout,{initial=area,extra=true}))\n"
               "assert(not pcall(layout,{delayed=area}))\n"
               "world.layout={initial=area}\n"
               "area[1]=10 world.layout.initial[1]=20\n"
               "assert(world.layout.initial[1]==2900 and world.layout.delayed[1]==2900)\n"
               "assert(not pcall(layout,{initial=area}))\n"
               "function game.on_start() world.place_player(0,2997,95) end");
    assert(game_start_world(&game, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, game.textures));
    assert(!s->world.activity.wait[sim_tile(3000, 100)]);
    assert(s->world.activity.wait[sim_tile(320, 100)] == COLD);
    game_play_attach(&game, s);
    assert(session_seal(s));
    const Snapshot *view = session_view(s, UINT64_MAX);
    assert(!view->frame.slots[0].radius && session_focus(view, -1) == 0);
    assert(session_map_players(view, (Camera){0}).slots == 1);
    TileSet active = sim_active_tiles(&s->world);
    assert(sim_marked(&active, sim_tile(3000, 100)));
    assert(!sim_marked(&active, sim_tile(320, 100)));
    session_close(s);
    game_close(&game);
    free(s);
}

static void churn(Game *game) {
    size_t before = texture_count(game->textures);
    run(game, "local old=asset.image('J',1,1) old:release()\n"
              "for i=1,1000000 do\n"
              " local a=asset.image('C',1,1)\n"
              " if i%1000==0 then\n"
              "    local p=asset.prop{image=a} p:release()\n"
              "    old:release() assert(not pcall(old.pixels,old))\n"
              " end\n"
              " a:release()\n"
              "end\n"
              "collectgarbage('stop')\n"
              "for i=1,10000 do asset.image('C',1,1) end\n"
              "collectgarbage('restart') collectgarbage()");
    assert(texture_count(game->textures) == before);
}

// Verify that event commands run before the tick callback and that a failed
// callback cannot leave a partially applied placement queue behind.
static void callbacks(void) {
    Game game = {0};
    bool ok = game_load("tests/assets", GAME_HOST, &game);
    assert(ok);
    run(&game,
        "local batch = {}\n"
        "local name = ('asset'):rep(100)\n"
        "assert(not pcall(asset.image,'J',1,1,name,true))\n"
        "local skin=asset.image('J',1,1,name)\n"
        "for i=1,8192 do batch[i]=asset.image('C',1,1) end\n"
        "assert(asset.find_image(name):pixels()=='J' and asset.unpublish(name))\n"
        "asset.publish(name,batch[1])\n"
        "for i=1,#batch do batch[i]:release() end\n"
        "assert(asset.find_image(name):pixels()=='C' and asset.unpublish(name))\n"
        "local charge=asset.prop{image=skin,width=4,height=3,fuse=2}\n"
        "local plant=asset.prop{image=skin,width=4,height=3,anchor='bottom'}\n"
        "local fuse, tree\n"
        "function world.on_prop(id,event,n)\n"
        " assert(id==fuse and event=='exploded' and n==0)\n"
        " tree=world.spawn(plant,200,40)\n"
        "end\n"
        "function game.on_tick(tick)\n"
        " if tick=='1' then world.place_player(0,317,571); fuse=world.spawn(charge,100,400)\n"
        " elseif tick=='3' then assert(tree) world.destroy(tree)\n"
        " elseif tick=='4' then\n"
        "   assert(game.state=='' and game.state=='')\n"
        "   world.spawn(plant,300,40)\n"
        "   for i=1,256 do world.destroy(tree) end\n"
        " end\n"
        "end");
    ok = game_start_world(&game, ROOM_SEED);
    assert(ok);
    Session *s = calloc(1, sizeof *s);
    assert(s);
    ok = session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, game.textures);
    assert(ok);
    // Replacing the global after startup cannot redirect the frozen callbacks.
    run(&game, "local api=game; game=setmetatable({on_tick=function() error('late') end},"
               "{__index=api})");
    game_play_attach(&game, s);
    ok = session_input(s, 0, (Input){.radius = 1});
    assert(ok);
    for (int i = 0; i < 3; ++i) {
        ok = session_seal(s);
        assert(ok);
        // The scripted charge adds 12 cells, then detonates. The event
        // spawns and destroys a second 12-cell prop on the same tick.
        assert(s->world.transfers.added == (i == 1 ? 0 : 12));
        assert(s->world.transfers.removed == (i == 0 ? 0 : 12));
    }
    assert(!rigid_stats(&s->world).bodies);
    ok = session_seal(s);
    assert(!ok && s->world.tick == 3 && !rigid_stats(&s->world).bodies);
    run(&game, "assert(not pcall(function() return game.state end))");
    session_close(s);
    game_close(&game);
    free(s);
}

static void configure(Game *game, Session *s, bool reordered, bool changed) {
    assert(game_load("tests/assets", GAME_HOST, game));
    if (reordered)
        run(game, "asset.image('L',1,1,'extra',true)");
    run(game, changed ? "ink='C'" : "ink='J'");
    run(game,
        "assert(not pcall(function() game.rules_version = '' end))\n"
        "assert(not pcall(function() game.rules_version = 'a\\0b' end))\n"
        "game.rules_version = ('v'):rep(1024)\n"
        "assert(game.rules_version == ('v'):rep(1024))\n"
        "assert(asset.presentation.flash_hold == 2)\n"
        "assert(not pcall(function() asset.presentation.flash_hold = 3 end))\n"
        "local options = {flash_hold = 3, spray_width = 15}\n"
        "asset.presentation = options\n"
        "options.flash_hold = 4\n"
        "asset.presentation = {parallax_x = 6}\n"
        "assert(not pcall(function() asset.presentation = {spray_width = 2} end))\n"
        "assert(asset.presentation.flash_hold == 3 and asset.presentation.spray_width == 15)\n"
        "assert(asset.presentation.parallax_x == 6 and asset.presentation.parallax_y == 2)\n"
        "world.layout = {initial={0,0,640,384}}\n"
        "local shared=asset.image(ink,1,1,'skin',true)\n"
        "local post=asset.prop{image=shared,width=6,height=7,anchor='bottom'}\n"
        "local tall=asset.prop{image=shared,width=6,height=10,anchor='bottom'}\n"
        "asset.publish('post',post)\n"
        "assert(not pcall(asset.publish,'alias',post))\n"
        "assert(asset.bind_placement(64,tall,true)==64)\n"
        "local fuse=asset.prop{width=3,height=3,fuse=2}\n"
        "local suffix=('\\0state'):rep(20000)\n"
        "assert(not pcall(function() return game.state end))\n"
        "function world.on_prop(id,event,count)\n"
        " assert(event=='exploded' and count==0 and game.state==id..suffix)\n"
        " game.state = 'handled'\n"
        "end\n"
        "function game.on_tick(tick)\n"
        " if tick=='1' then\n"
        "  assert(game.state=='') game.state = suffix assert(game.state==suffix)\n"
        "  assert(not pcall(function() game.state=nil end) and game.state==suffix)\n"
        "  assert(not pcall(function() game.state=42 end) and game.state==suffix)\n"
        "  game.state = '' assert(game.state=='')\n"
        "  world.place_player(0,97,95); game.state = world.spawn(fuse,300,40)..suffix\n"
        " elseif tick=='3' then\n"
        "  assert(game.state=='handled')\n"
        "  world.spawn(asset.find_prop('post'),250,60)\n"
        " end\n"
        "end");
    assert(game_start_world(game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, game->textures));
    game_play_attach(game, s);
    run(game, "assert(not pcall(function() game.rules_version = 'late' end))\n"
              "assert(not pcall(function() asset.presentation = {} end))");
}

static void checkpoint(void) {
    Game first = {0}, again = {0};
    Session *s = calloc(1, sizeof *s), *peer = calloc(1, sizeof *peer);
    assert(s && peer);
    configure(&first, s, false, false);
    assert(session_input(s, 0, (Input){180, 60, PLACEMENT_FIRST, 2, 1, BACKGROUND_PROP}));
    assert(session_seal(s) && session_seal(s));
    assert(s->script_state->events.count == 1 && s->script_state->size > 65536);
    size_t size;
    uint8_t *bytes = session_checkpoint(s, &size);
    assert(bytes && size);
    configure(&again, peer, true, true);
    assert(!session_join(peer, bytes, size));
    assert(!peer->world.tick && !peer->script_state->events.count);
    session_close(peer);
    game_close(&again);
    configure(&again, peer, true, false);
    bytes[14] ^= 1;
    assert(!session_join(peer, bytes, size));
    assert(!peer->world.tick && !peer->script_state->size);
    bytes[14] ^= 1;
    // A valid checksum cannot make a truncated script payload fit.
    frame_put(bytes + 8, UINT32_MAX, 4);
    frame_put(bytes, checkpoint_checksum(bytes + 8, size - 8), 8);
    assert(!session_join(peer, bytes, size));
    assert(!peer->world.tick && !peer->script_state->bytes);
    frame_put(bytes + 8, s->script_state->size, 4);
    frame_put(bytes, checkpoint_checksum(bytes + 8, size - 8), 8);
    assert(session_join(peer, bytes, size));
    assert(peer->script_state->events.count == 1);
    free(bytes);
    TextureId a = texture_find(first.textures, "skin"), b = texture_find(again.textures, "skin");
    assert(a != b);
    Texel left = session_texel(session_view(s, UINT64_MAX), 180, 56);
    Texel right = session_texel(session_view(peer, UINT64_MAX), 180, 56);
    assert(texture_id(left) == a && texture_id(right) == b);
    assert(texture_resolve(again.textures, right) == 'J');
    memcpy(peer->controls, s->controls, sizeof peer->controls);
    assert(session_seal(s) && session_seal(peer));
    assert(s->world.digest == peer->world.digest);
    assert(peer->script_state->size == 7 && !memcmp(peer->script_state->bytes, "handled", 7));
    assert(!peer->script_state->events.count);
    session_close(peer);
    session_close(s);
    game_close(&again);
    game_close(&first);
    free(peer);
    free(s);
}

int main(void) {
    texture_bindings();
    placement_bindings();
    large_mask();
    layout();
    checkpoint();
    callbacks();
    Game host = {0}, peer = {0};
    bootstrap(&host);
    churn(&host);
    Session *s = calloc(1, sizeof *s);
    FILE *f = tmpfile();
    assert(s && f);
    bool ok = session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, host.textures);
    assert(ok);
    game_play_attach(&host, s);
    assert(session_header(s, f, true));
    Input in = {200, 30, PLACEMENT_LAST, 1, 1, 0};
    assert(!session_input(s, 0, in));
    in.op = PLACEMENT_FIRST;
    assert(session_input(s, 0, in));
    assert(session_record(s, f));
    PieceInfo info;
    assert(rigid_piece(&s->world, 0, &info) && info.instance && info.anchored);
    const Snapshot *view = session_view(s, UINT64_MAX);
    assert(session_texel(view, 100, 30) == 'C');
    assert(texture_resolve(host.textures, session_texel(view, 200, 30)) == 'J');
    assert(session_record(s, f) && session_finish(f));
    assert(!rigid_piece(&s->world, 1, &info));
    assert(session_texel(view, 100, 30) == 'C');
    uint64_t digest = s->world.digest;
    rewind(f);
    session_close(s);
    game_close(&host);
    bootstrap(&peer);
    s->world.textures = peer.textures;
    assert(session_header(s, f, false));
    game_play_attach(&peer, s);
    bool done = false;
    while (!done)
        assert(session_load(s, f, &done));
    assert(s->world.digest == digest);
    session_close(s);
    game_close(&peer);
    fclose(f);
    free(s);
}
