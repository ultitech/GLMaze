/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#version 450
#include "glmaze.glsl"

layout(location = GLMAZE_LOCATION_POSITION) in vec3 in_position;

void main()
{
	gl_Position = MVPMatrix * vec4(in_position, 1.0);
}
