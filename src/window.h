/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#ifndef H_WINDOW
#define H_WINDOW

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_video.h>

typedef void(*KeypressHandler)(SDL_Keycode);

void window_init();
void window_quit();
void window_add_keypress_handler(KeypressHandler handler);
int window_do_events();
SDL_Window *window_get_sdl_window();
void window_get_size(int size[2]);

#endif
