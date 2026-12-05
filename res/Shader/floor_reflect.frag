/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#version 450
#include "glmaze.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 texcoord;

layout(location = 0) out vec4 FragColor;

void main()
{
	vec3 tex_color = texture(Diffuse, texcoord).rgb;
	float x = length(position);
	float intensity = 1.0/(1.1+3.0*x*x) + 0.1;
	vec4 diffuse_color = vec4(tex_color*intensity, 1.0);

	vec2 t = gl_FragCoord.xy;
	t.x += texture(Noise, texcoord).a*10.0-5.0;
	t.y += texture(Noise, texcoord+0.5).a*10.0-5.0;
	vec4 reflect_color = ReflectionAt(t);

	float mix_fac = pow(texture(Noise, texcoord/5.0).g, 4.0);
	FragColor = mix(diffuse_color, reflect_color, mix_fac);
}
