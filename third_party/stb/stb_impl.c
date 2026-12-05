/* Single translation unit that holds the stb_image / stb_image_write
 * implementations (vendored from https://github.com/nothings/stb). */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
