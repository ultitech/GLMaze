/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#version 450
#include "glmaze.glsl"

layout(location = 0) out vec4 FragColor;

void main()
{
	if(!gl_FrontFacing) discard;
	FragColor = vec4(vec3(1.0), 0.7);
}
