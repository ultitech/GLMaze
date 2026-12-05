/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

/* Shared interface between the Vulkan renderer (drawer.c) and all shaders.
 * Every shader, including your own post-process shaders listed in config.txt,
 * starts with:
 *
 *     #version 450
 *     #include "glmaze.glsl"
 *
 * Post-process fragment shaders read the previous image with ImageAt(pixel),
 * where pixel is in window coordinates like gl_FragCoord.xy, and write their
 * result to FragColor. They may also use Noise, ScreenSize, Time and
 * GaussValues.
 */

#ifndef GLMAZE_GLSL
#define GLMAZE_GLSL

// Per-draw values (Vulkan push constants)
layout(push_constant) uniform DrawConstants
{
	mat4 MVMatrix;
	mat4 MVPMatrix;
} draw;
#define MVMatrix draw.MVMatrix
#define MVPMatrix draw.MVPMatrix

// Per-frame values
layout(set = 0, binding = 0, std140) uniform FrameConstants
{
	ivec2 ScreenSize;
	float Time;
	vec4 GaussValues[11]; // .x = offset, .y = weight
};

// Textures, bound by name in drawer.c
layout(set = 0, binding = 1) uniform sampler2D Diffuse;
layout(set = 0, binding = 2) uniform sampler2D Reflection;
layout(set = 0, binding = 3) uniform sampler2D Noise;
layout(set = 0, binding = 4) uniform sampler2D Image;

// Vertex attributes
#define GLMAZE_LOCATION_POSITION 0
#define GLMAZE_LOCATION_NORMAL   1
#define GLMAZE_LOCATION_TEXCOORD 2

// Read a screen-sized render target at a window coordinate, the way
// texture2DRect(Image, gl_FragCoord.xy) did in the OpenGL renderer
vec4 ImageAt(vec2 pixel)      { return texture(Image, pixel / vec2(ScreenSize)); }
vec4 ReflectionAt(vec2 pixel) { return texture(Reflection, pixel / vec2(ScreenSize)); }

#endif
