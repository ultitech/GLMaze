/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#version 450
#include "glmaze.glsl"

layout(location = 0) out vec4 FragColor;

void main()
{
	vec2 circle_pos = (gl_FragCoord.xy / vec2(ScreenSize)) * 2.0 - 1.0;
	float len = length(circle_pos);

	vec4 color = vec4(0.0);
	for(int i=0; i<11; i++)
	{
		color += ImageAt(gl_FragCoord.xy + circle_pos * len * 5.0 * GaussValues[i].x) * GaussValues[i].y;
	}

	FragColor = color;
}
