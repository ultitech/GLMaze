/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#version 450
#include "glmaze.glsl"

layout(location = GLMAZE_LOCATION_POSITION) in vec3 in_position;
layout(location = GLMAZE_LOCATION_TEXCOORD) in vec2 in_texcoord;

layout(location = 0) out vec3 position;
layout(location = 1) out vec2 texcoord;

void main()
{
	texcoord = in_texcoord;
	gl_Position = MVPMatrix * vec4(in_position, 1.0);
	position = vec3(MVMatrix * vec4(in_position, 1.0));
}
