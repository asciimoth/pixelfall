#include "view.h"
#include "hourglass.h"

#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>

static bool draw(SDL_Renderer *renderer, SDL_Texture *texture, const Hourglass *glass) {
    static const uint32_t palette[PIXEL_COUNT] = {
        [SKY] = 0xff101729,   [GLASS] = 0xff23405c, [RIM] = 0xff82e0e2,
        [FRAME] = 0xffe47650, [SAND] = 0xfff6b84e,  [GOLD] = 0xffffe59a,
    };
    uint32_t pixels[HEIGHT][WIDTH];
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x)
            pixels[y][x] = palette[glass->pixels[y][x]];

    return SDL_UpdateTexture(texture, NULL, pixels, sizeof pixels[0]) &&
           SDL_RenderClear(renderer) && SDL_RenderTexture(renderer, texture, NULL, NULL) &&
           SDL_RenderPresent(renderer);
}

static bool run(SDL_Renderer *renderer, SDL_Texture *texture) {
    VkPhysicalDevice device =
        SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
                               SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    if (!device)
        return SDL_SetError("Missing Vulkan physical device");
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device, &properties);
    SDL_Log("Vulkan device: %s", properties.deviceName);

    Hourglass glass;
    hourglass_init(&glass);
    uint64_t start = SDL_GetTicks();
    uint64_t tick = 0;
    for (;;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE))
                return true;
        }

        uint64_t target = (SDL_GetTicks() - start) * 60 / 1000;
        while (tick < target) {
            if (!hourglass_step(&glass))
                hourglass_init(&glass);
            ++tick;
        }
        if (!draw(renderer, texture, &glass))
            return false;
        SDL_Delay(16);
    }
}

int view_hourglass(void) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return EXIT_FAILURE;
    }
    SDL_Window *window = SDL_CreateWindow("Pixelfall", WIDTH * 6, HEIGHT * 6,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    SDL_Renderer *renderer = window ? SDL_CreateRenderer(window, "vulkan") : NULL;
    SDL_Texture *texture = renderer ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                                        SDL_TEXTUREACCESS_STREAMING, WIDTH, HEIGHT)
                                    : NULL;
    bool ok = texture && SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST) &&
              SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT,
                                               SDL_LOGICAL_PRESENTATION_LETTERBOX) &&
              run(renderer, texture);
    if (!ok)
        fprintf(stderr, "Pixelfall: %s\n", SDL_GetError());
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
