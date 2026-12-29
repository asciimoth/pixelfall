#ifndef PIXELFALL_SCENARIOS_H
#define PIXELFALL_SCENARIOS_H

#include "demo.h"

typedef enum { SELF, OTHER, CEILING, TROLLEY, STORM, SCENARIOS } Scenario;
enum { EVENT = 30, DURATION = 150, FLOOR_Y = 280, MID = 400 };

// Use an empty resident room and the demo's actual prop definitions. Slot one
// is the joining player. Slot zero operates the remote grab tool.
static inline bool scene_open(Session *s, Scenario scene, const TextureCatalog *textures) {
    World *w = &s->world;
    if (!sim_resume_assets(w, ROOM_SEED, 0, (Activity){0}, textures) || !rigid_open(w))
        return false;
    for (int x = 0; x < 1024; ++x) {
        int top = scene == TROLLEY ? (x < 310 ? 132 : 315) : FLOOR_Y;
        for (int y = top; y < top + 16; ++y)
            sim_write(w, x, y, ROCK);
    }
    if (scene == TROLLEY) {
        if (!rigid_spawn(w, (Input){120, 117, SPAWN_TROLLEY, 1, 1, 0}))
            return false;
        sim_place_player(w, 1, (Player){0}, (Origin){122, 104});
    } else if (scene == CEILING) {
        for (int x = MID - 80; x < MID + 80; ++x)
            for (int y = 83; y < 106; ++y)
                sim_write(w, x, y, ROCK);
        sim_place_player(w, 1, (Player){.flying = true}, (Origin){MID - 3, 206});
    } else {
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5 - row; ++col) {
                int x = MID - 34 + row * 8 + col * 17;
                if (!rigid_spawn(w, (Input){x, FLOOR_Y - 9 - 17 * row, SPAWN_BOX(16), 1, 1, 0}))
                    return false;
            }
        sim_place_player(w, 1, (Player){0}, (Origin){MID - 3, FLOOR_Y - 98});
        if (scene != SELF)
            sim_place_player(w, 0, (Player){.flying = true}, (Origin){MID - 122, 218});
        if (scene == STORM)
            for (int j = 0; j < 6; ++j)
                for (int x = 0; x < 76; ++x)
                    for (int y = 0; y < 25; ++y)
                        sim_write(w, 110 + j * 98 + x, 52 + y, WOOD);
    }
    s->members = 1;
    for (int i = 0; i <= DELAY; ++i)
        art_reset(&s->views[i].overlay.texel);
    session_start(s);
    return true;
}

static inline Input scene_grab(unsigned tick, bool accepted) {
    if (tick < EVENT)
        return (Input){.radius = 1};
    if (!accepted)
        return (Input){MID, FLOOR_Y - 8, GRAB, 1, 1, 0};
    int d = tick - EVENT;
    if (d < 35)
        return (Input){MID + 5 * d, FLOOR_Y - 8 - 4 * d, DRAG, 1, 0, 0};
    return (Input){.radius = 1};
}

static inline bool scene_step(Session *s, Scenario scene, unsigned tick) {
    World *w = &s->world;
    if (scene == TROLLEY && tick > 20 && tick <= 50) {
        PieceInfo p;
        if (!rigid_piece(w, 0, &p))
            return false;
        rigid_force(w, 0, p.id, 95, 0);
    }
    if (scene == CEILING && tick == EVENT &&
        !rigid_cut_into_prop(w, &(PropCut){.area = {MID - 80, 83, 160, 23}, .shards = 16}))
        return false;
    if (scene == STORM && tick == EVENT &&
        !rigid_cut_into_prop(w, &(PropCut){.area = {110, 52, 566, 25}, .shards = 16}))
        return false;
    if ((scene == OTHER || scene == STORM) &&
        !session_input(s, 0, scene_grab(tick, s->controls[0].accepted)))
        return false;
    return session_seal(s);
}
#endif
