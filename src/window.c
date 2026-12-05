/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#include "window.h"
#include "config.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

static SDL_Window *window;

static int screen_size[2];
static KeypressHandler keypress_handlers[16];
static unsigned int keypress_handlers_count = 0;
#if defined SCREENSAVER
static int skip_first_mouse_motion = 1;
static float total_mouse_delta[2] = {0, 0};
#endif

void window_init()
{
	screen_size[0] = config_get_value_integer("res_width", 640);
	screen_size[1] = config_get_value_integer("res_height", 480);
	char fullscreen = config_get_value_integer("fullscreen", 0);

	SDL_Init(SDL_INIT_VIDEO);

	SDL_WindowFlags flags = SDL_WINDOW_VULKAN;

#if defined SCREENSAVER
	flags |= SDL_WINDOW_FULLSCREEN; // SDL3: borderless fullscreen at desktop resolution
#else
	if(fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
#endif

	window = SDL_CreateWindow("GLMaze", screen_size[0], screen_size[1], flags);

#if !defined SCREENSAVER
	if(fullscreen)
	{
		// Keep the old behaviour: exclusive fullscreen at the configured resolution
		SDL_DisplayMode mode;
		if(SDL_GetClosestFullscreenDisplayMode(SDL_GetPrimaryDisplay(),
			screen_size[0], screen_size[1], 0.0f, false, &mode))
		{
			SDL_SetWindowFullscreenMode(window, &mode);
		}
	}
#endif
	if(!window)
	{
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "GLMaze", SDL_GetError(), NULL);
		exit(1);
	}

#if defined SCREENSAVER
	SDL_GetWindowSize(window, &screen_size[0], &screen_size[1]);

	SDL_HideCursor();
#endif
}

void window_quit()
{
	SDL_Quit();
}

void window_add_keypress_handler(KeypressHandler handler)
{
	keypress_handlers[keypress_handlers_count++] = handler;
}

int window_do_events()
{
	SDL_Event ev;
	while(SDL_PollEvent(&ev))
	{
		if(ev.type == SDL_EVENT_QUIT) return 0;
		if(ev.type == SDL_EVENT_KEY_DOWN)
		{
			SDL_Keycode key = ev.key.key;
			if(key == SDLK_ESCAPE) return 0;

			unsigned int i;
			for(i=0; i<keypress_handlers_count; i++) keypress_handlers[i](key);
		}
#if defined SCREENSAVER
		if(ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) return 0;
		if(ev.type == SDL_EVENT_MOUSE_MOTION)
		{
			if(skip_first_mouse_motion)
			{
				skip_first_mouse_motion = 0;
				continue;
			}

			total_mouse_delta[0] += ev.motion.xrel;
			total_mouse_delta[1] += ev.motion.yrel;
			if(sqrt(total_mouse_delta[0]*total_mouse_delta[0] + total_mouse_delta[1]*total_mouse_delta[1]) >= 20)
			{
				return 0;
			}
		}
#endif
	}
	return 1;
}

SDL_Window *window_get_sdl_window()
{
	return window;
}

void window_get_size(int size[2])
{
	size[0] = screen_size[0];
	size[1] = screen_size[1];
}
