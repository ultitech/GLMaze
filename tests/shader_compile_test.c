/* Compiles every .vert/.frag shader in the given directory at runtime
 * (no prebuilt .spv there), and fails if any of them does not compile. */
#include "shader_compiler.h"
#include "file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *shaders[] = {
	"textured.vert", "textured.frag", "floor_reflect.frag",
	"twister.vert", "twister.frag",
	"pp.vert", "pp.frag", "pp_nightvision.frag", "pp_radialblur.frag",
	"smiley.frag",
};

int main(int argc, char *argv[])
{
	if(argc != 2)
	{
		printf("usage: %s <res/Shader directory>\n", argv[0]);
		return 2;
	}

	// file_resource() prepends "Shader/" to the resource directory
	char dir[4096];
	snprintf(dir, sizeof(dir), "%s/../", argv[1]);
	file_set_resource_dir(dir);

	int failed = 0;
	unsigned i;
	for(i=0; i<sizeof(shaders)/sizeof(shaders[0]); i++)
	{
		size_t size = 0;
		uint32_t *spirv = shader_load_spirv(shaders[i], &size);
		if(!spirv || size < 20 || spirv[0] != 0x07230203)
		{
			printf("FAIL %s\n", shaders[i]);
			failed++;
		}
		else printf("ok   %s (%zu bytes)\n", shaders[i], size);
		free(spirv);
	}

	// A shader with an error must be reported, not crash
	size_t size;
	if(shader_load_spirv("does_not_exist.frag", &size) != NULL)
	{
		printf("FAIL missing shader returned data\n");
		failed++;
	}

	return failed ? 1 : 0;
}
