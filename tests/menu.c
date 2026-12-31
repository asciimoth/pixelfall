#include "game_menu.h"
#include <assert.h>
#include <lauxlib.h>
#include <stdio.h>
#include <string.h>

static void run(Game *game, const char *source) {
    int error = luaL_dostring(game->lua, source);
    if (error)
        fprintf(stderr, "%s\n", lua_tostring(game->lua, -1));
    assert(!error);
}

static void open_game(Game *game, Lobby *l, const char *path, bool menu) {
    *game = (Game){.lobby = l, .interactive = true, .in_menu = menu};
    assert(game_load(path, GAME_HOST, game));
    if (menu)
        assert(game->frozen && !game_start_world(game, 1));
    else
        assert(game_start_world(game, l->seed));
}

static void wire(void) {
    Lobby host = {.seed = UINT64_MAX,
                  .slot = 0,
                  .playing = true,
                  .round = 2,
                  .roles = {PLAYER, WAITING, WAITING},
                  .mode = "duel",
                  .options = {{17}, 1},
                  .shared = {{31}, 1}};
    strcpy(host.modes[1], "duel,story");
    strcpy(host.modes[2], "story");
    assert(lobby_valid_modes("a.b,2-v_1"));
    assert(!lobby_valid_modes("a,") && !lobby_valid_modes(",a"));
    assert(!lobby_valid_modes("two words"));
    assert(!lobby_supports("story,duel", "due"));
    assert(!lobby_assign(&host, 2, PLAYER));
    assert(!lobby_assign(&host, 0, WAITING));
    assert(!lobby_assign(&host, -1, SPECTATOR));
    assert(lobby_assign(&host, 1, SPECTATOR));
    uint8_t data[LOBBY_PACKET];
    size_t n = lobby_write(&host, 1, 2, data);
    Lobby client = {.slot = -1};
    strcpy(client.modes[0], "story");
    assert(!lobby_read(&client, 1, data, n));
    strcpy(client.modes[0], "duel");
    for (size_t i = 0; i < n; ++i)
        assert(!lobby_read(&client, 1, data, i));
    assert(!lobby_read(&client, 2, data, n));
    assert(client.slot == -1);
    assert(lobby_read(&client, 1, data, n));
    assert(client.seed == UINT64_MAX && client.slot == 1 && client.round == 2);
    assert(client.options.size == 1 && client.shared.bytes[0] == 31 && lobby_active(&client));
    assert(!lobby_assign(&client, 1, PLAYER));
    // A roster cannot give a waiting peer private launch or gameplay data.
    data[31 + 1] = WAITING;
    assert(!lobby_read(&client, 1, data, n) && lobby_active(&client));
    data[31 + 1] = SPECTATOR;
    data[n - 1] = 0xff;
    assert(!lobby_read(&client, 1, data, n) && client.shared.bytes[0] == 31);
    n = lobby_write(&host, 2, 0, data);
    assert(lobby_read(&client, 2, data, n));
    assert(!lobby_active(&client) && !client.options.size && !client.shared.size);
    lobby_end(&host);
    assert(!host.playing && !host.options.size && host.roles[1] == WAITING);
}

static void lifecycle(void) {
    Lobby lobby = {.name = "Open Sky", .port = 24680};
    Lobby *l = &lobby;
    strcpy(l->modes[0], "default");
    lobby_reset(l, NULL);
    Game g;
    open_game(&g, l, "demos/menu", true);
    run(&g, "assert(not pcall(menu.host,1234) and not pcall(menu.join,'127.0.0.1',1234))\n"
            "assert(not pcall(menu.seed,'18446744073709551616'))\n"
            "assert(not pcall(menu.start,'other'))\n"
            "assert(not pcall(menu.start,'default',string.rep('x',4097)))\n"
            "menu.seed('18446744073709551615'); menu.save({name='A'})\n"
            "menu.start('default',{difficulty=3}); transient=true");
    assert(lobby_active(l) && l->seed == UINT64_MAX);
    game_close(&g);
    open_game(&g, l, "demos/menu", false);
    run(&g, "assert(transient==nil and menu.info().options.difficulty==3)\n"
            "assert(menu.info().saved.name=='A' and not pcall(menu.seed,2))\n"
            "menu.finish({score=17})");
    assert(l->returning);
    game_close(&g);
    lobby_end(l);
    open_game(&g, l, "demos/menu", true);
    run(&g, "assert(menu.info().saved.score==17 and not menu.info().options)\n"
            "menu.seed(0); menu.start()");
    assert(l->seed == 0);
    game_close(&g);
}

static void fields(void) {
    Lobby l = {.name = "Open Sky", .coop = true, .address = "127.0.0.1", .port = 24680};
    lobby_reset(&l, NULL);
    Game g;
    open_game(&g, &l, "demos/menu", true);
    run(&g, "assert(not pcall(menu.join,'localhost',24680))\n"
            "assert(not pcall(menu.join,'256.1.2.3',24680))\n"
            "assert(not pcall(menu.join,'127.0.0.1',65536))\n"
            "assert(not pcall(menu.host,0))\n"
            "assert(not pcall(menu.default,{modes={'bad,mode'}}))\n"
            "assert(not pcall(menu.default,{option={label='Lives',values={}}}))\n"
            "menu.join('192.0.2.1',65535)\n"
            "assert(not pcall(menu.start) and not pcall(menu.host,1))");
    assert(l.command == CONNECT && !strcmp(l.address, "192.0.2.1") && l.port == 65535);
    game_close(&g);
}

static void lan(void) {
    Lobby l = {.name = "Open Sky", .coop = true, .port = 24680};
    lobby_reset(&l, NULL);
    l.discovery =
        (Discovery){.name = "Local",
                    .advertise = true,
                    .count = 2,
                    .servers = {{.name = "Room A", .address = "192.0.2.1", .port = 1234},
                                {.name = "Room B", .address = "192.0.2.2", .port = 4321}}};
    Game g;
    open_game(&g, &l, "demos/menu", true);
    run(&g, "local s = menu.info()\n"
            "assert(s.lobby_name=='Local' and s.advertise and #s.servers==2)\n"
            "assert(not pcall(menu.advertise, 1))\n"
            "menu.advertise(false); assert(not menu.info().advertise)\n"
            "local fields, cycle, join, busy = menu.fields()\n"
            "local function add(x,y,w,h,label,action)\n"
            " if x==0 then join=action else cycle=action end end\n"
            "local function draw() return fields.lan(s.servers,0,0,328,add,function() busy=true "
            "end) end\n"
            "assert(draw()); cycle(); assert(draw()); join(); assert(busy)");
    assert(l.command == CONNECT && !strcmp(l.address, "192.0.2.2") && l.port == 4321);
    l.slot = -1;
    run(&g, "assert(not pcall(menu.advertise,true))");
    game_close(&g);
}

static void waiting_hint(void) {
    Lobby l = {.name = "Open Sky",
               .link = HOSTING,
               .playing = true,
               .mode = "default",
               .roles = {PLAYER, WAITING, SPECTATOR},
               .changed = true};
    Game g;
    open_game(&g, &l, "demos/menu", false);
    run(&g, "function draw_hint()\n"
            " local label\n"
            " window.on_draw({}, {rect=function() end, text=function(x,y,s) label=s end})\n"
            " return label\n"
            "end");
    assert(game_menu_notify(&g));
    run(&g, "assert(draw_hint() == 'F2 1 waiting   Esc Menu')");
    strcpy(l.modes[1], "default");
    assert(lobby_assign(&l, 1, PLAYER) && game_menu_notify(&g));
    run(&g, "assert(draw_hint() == 'F2 Roster   Esc Menu')");
    game_close(&g);
}

static void default_late_join(void) {
    Lobby l = {.link = HOSTING,
               .playing = true,
               .mode = "default",
               .roles = {PLAYER, WAITING, WAITING, WAITING, SPECTATOR},
               .modes = {"default", "default", "other,default", "other", "default"},
               .changed = true};
    Game g;
    open_game(&g, &l, "demos/default", false);
    assert(game_menu_notify(&g));
    assert(l.roles[1] == PLAYER && l.roles[2] == PLAYER);
    assert(l.roles[3] == WAITING && l.roles[4] == SPECTATOR);
    run(&g, "assert(require('lobby').waiting == 1)");
    game_close(&g);
}

static void arena(void) {
    Lobby lobby = {.name = "Solar Relay", .coop = true};
    Lobby *l = &lobby;
    lobby_reset(l, NULL);
    l->link = HOSTING;
    for (int i = 1; i < 4; ++i) {
        l->roles[i] = WAITING;
        strcpy(l->modes[i], i == 3 ? "teams" : "duel,story,teams");
    }
    Game g;
    for (int mode = 0; mode < 3; ++mode) {
        open_game(&g, l, "demos/arena", true);
        if (mode)
            run(&g, "window.on_event{kind='key_down',key='Right'}");
        run(&g, "window.on_event{kind='key_down',key='Return'}");
        game_close(&g);
        open_game(&g, l, "demos/arena", false);
        assert(game_menu_notify(&g));
        run(&g, "function answer(i,key) local b=menu.info().shared\n"
                " menu.on_request(i,{key=key,turn=b.turn,round=b.round}) end\n"
                "function signal() local s=menu.info()\n"
                " return ({'Left','Up','Down','Right'})[1+rng.random_int(s.seed,s.shared.turn,4)]\n"
                "end");
        if (mode == 0) {
            assert(l->roles[1] == WAITING && l->roles[2] == WAITING);
            run(&g, "for i=1,9 do answer(0,signal()) end\n"
                    "assert(menu.info().saved.result=='Relay restored!')");
            assert(l->returning);
        } else if (mode == 1) {
            assert(l->roles[1] == PLAYER && l->roles[2] == SPECTATOR && l->roles[3] == WAITING);
            run(&g, "local key=signal(); answer(0,key)\n"
                    "menu.on_request(1,{key=key,round=1,turn=0})\n"
                    "menu.on_request(1,'Left'); answer(2,signal())\n"
                    "local b=menu.info().shared; assert(b.turn==1 and b.pilots.p0.charge==1)\n"
                    "assert(b.pilots.p1.alive and b.pilots.p1.charge==0)");
            l->roles[1] = ABSENT;
            lobby_changed(l);
            assert(game_menu_notify(&g));
            assert(l->roles[2] == PLAYER);
            l->roles[1] = WAITING;
        } else {
            run(&g, "local p=menu.info().shared.pilots\n"
                    "assert(p.p0.team==1 and p.p1.team==2 and p.p2.team==1 and p.p3.team==2)");
            l->roles[4] = WAITING;
            strcpy(l->modes[4], "teams");
            lobby_changed(l);
            assert(game_menu_notify(&g));
            assert(l->roles[4] == SPECTATOR);
            run(&g, "local function miss(i) answer(i,signal()=='Left' and 'Up' or 'Left') end\n"
                    "miss(1); answer(1,'T'); assert(menu.info().shared.pilots.p1.team==2)\n"
                    "miss(3); assert(menu.info().shared.winner==1); answer(1,'T')\n"
                    "assert(menu.info().shared.pilots.p1.team==1)");
            assert(l->roles[1] == SPECTATOR && l->roles[3] == SPECTATOR);
            run(&g, "answer(0,'Return'); assert(menu.info().shared.round==2)\n"
                    "menu.on_request(1,{key=signal(),round=1,turn=2})\n"
                    "assert(menu.info().shared.turn==2)");
            for (int i = 0; i < PLAYERS; ++i)
                assert(l->roles[i] == PLAYER);
        }
        game_close(&g);
        lobby_end(l);
    }
}

int main(void) {
    wire();
    lifecycle();
    fields();
    lan();
    waiting_hint();
    default_late_join();
    arena();
    return 0;
}
