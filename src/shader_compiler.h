/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#ifndef H_SHADER_COMPILER
#define H_SHADER_COMPILER

#include <stddef.h>
#include <stdint.h>

/* Returns SPIR-V for a shader in the Shader resource directory, e.g.
 * "textured.vert" or "pp_nightvision.frag". The stage comes from the file
 * extension (.vert or .frag).
 *
 * A precompiled "<filename>.spv" next to the source is used when present
 * (built-in shaders are compiled at build time). Otherwise the GLSL source
 * is compiled at runtime, which is how post-process shaders added through
 * config.txt work.
 *
 * Returns NULL on error (the reason is printed). Free the result with free().
 */
uint32_t *shader_load_spirv(const char *filename, size_t *size_bytes);

#endif //H_SHADER_COMPILER
