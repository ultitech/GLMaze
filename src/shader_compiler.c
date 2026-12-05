/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

#include "shader_compiler.h"
#include "file.h"

#include <shaderc/shaderc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *copy_string(const char *s)
{
	char *r = malloc(strlen(s)+1);
	strcpy(r, s);
	return r;
}

static void *read_binary(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if(!f) return NULL;
	fseek(f, 0, SEEK_END);
	long length = ftell(f);
	rewind(f);
	if(length <= 0 || length % 4 != 0)
	{
		fclose(f);
		return NULL;
	}
	void *data = malloc(length);
	if(fread(data, 1, length, f) != (size_t)length)
	{
		free(data);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*size = length;
	return data;
}

struct IncludeResult
{
	shaderc_include_result result;
	char *name;
	char *content;
};

// Resolves #include "x" relative to the Shader resource directory
static shaderc_include_result *resolve_include(void *user_data, const char *requested_source,
	int type, const char *requesting_source, size_t include_depth)
{
	(void)user_data; (void)type; (void)requesting_source; (void)include_depth;

	struct IncludeResult *r = calloc(1, sizeof(struct IncludeResult));
	char *path = copy_string(file_resource((char*)requested_source, RESOURCE_SHADER));
	r->content = file_text(path);
	if(r->content)
	{
		r->name = path;
		r->result.source_name = r->name;
		r->result.source_name_length = strlen(r->name);
		r->result.content = r->content;
		r->result.content_length = strlen(r->content);
	}
	else
	{
		free(path);
		r->name = copy_string("");
		r->content = copy_string("include file not found");
		r->result.source_name = r->name;
		r->result.source_name_length = 0; // empty name signals failure to shaderc
		r->result.content = r->content;
		r->result.content_length = strlen(r->content);
	}
	r->result.user_data = r;
	return &r->result;
}

static void release_include(void *user_data, shaderc_include_result *include_result)
{
	(void)user_data;
	struct IncludeResult *r = include_result->user_data;
	free(r->name);
	free(r->content);
	free(r);
}

static int get_stage(const char *filename, shaderc_shader_kind *kind)
{
	const char *ext = strrchr(filename, '.');
	if(!ext) return 0;
	if(strcmp(ext, ".vert") == 0) *kind = shaderc_glsl_vertex_shader;
	else if(strcmp(ext, ".frag") == 0) *kind = shaderc_glsl_fragment_shader;
	else return 0;
	return 1;
}

uint32_t *shader_load_spirv(const char *filename, size_t *size_bytes)
{
	shaderc_shader_kind kind;
	if(!get_stage(filename, &kind))
	{
		printf("Shader %s: unknown stage, use the .vert or .frag extension\n", filename);
		return NULL;
	}

	char *source_path = copy_string(file_resource((char*)filename, RESOURCE_SHADER));

	// Prefer SPIR-V that was compiled at build time
	size_t spv_path_len = strlen(source_path) + 5;
	char *spv_path = malloc(spv_path_len);
	snprintf(spv_path, spv_path_len, "%s.spv", source_path);
	uint32_t *spirv = read_binary(spv_path, size_bytes);
	free(spv_path);
	if(spirv)
	{
		free(source_path);
		return spirv;
	}

	char *source = file_text(source_path);
	if(!source)
	{
		printf("Shader %s: could not read %s\n", filename, source_path);
		free(source_path);
		return NULL;
	}

	shaderc_compiler_t compiler = shaderc_compiler_initialize();
	shaderc_compile_options_t options = shaderc_compile_options_initialize();
	shaderc_compile_options_set_target_env(options, shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);
	shaderc_compile_options_set_optimization_level(options, shaderc_optimization_level_performance);
	shaderc_compile_options_set_include_callbacks(options, resolve_include, release_include, NULL);

	shaderc_compilation_result_t result = shaderc_compile_into_spv(compiler,
		source, strlen(source), kind, source_path, "main", options);

	spirv = NULL;
	if(shaderc_result_get_compilation_status(result) == shaderc_compilation_status_success)
	{
		*size_bytes = shaderc_result_get_length(result);
		spirv = malloc(*size_bytes);
		memcpy(spirv, shaderc_result_get_bytes(result), *size_bytes);
	}
	else
	{
		printf("Shader %s failed to compile:\n%s\n", filename, shaderc_result_get_error_message(result));
	}

	shaderc_result_release(result);
	shaderc_compile_options_release(options);
	shaderc_compiler_release(compiler);
	free(source);
	free(source_path);

	return spirv;
}
