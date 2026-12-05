/* Copyright (C) 2016 ultitech - All Rights Reserved
 * This file is subject to the terms and conditions defined in
 * file 'LICENSE', which is part of this source code package.
 */

/* Vulkan renderer.
 *
 * Keeps the immediate-mode style API of the former OpenGL renderer
 * (drawer.h): the scene code selects a render target, a program and
 * textures, then draws meshes. Internally everything is recorded into one
 * command buffer per frame using dynamic rendering (Vulkan 1.3).
 *
 * Conventions kept from OpenGL so scene and shader code did not change:
 * - a negative viewport height gives OpenGL's y-up clip space and winding,
 * - the projection is remapped from OpenGL's [-1,1] depth to Vulkan's [0,1],
 * - viewports are given with a bottom-left origin.
 */

#include "drawer.h"
#include "mesh.h"
#include "file.h"
#include "window.h"
#include "noise.h"
#include "config.h"
#include "MathLib.h"
#include "shader_compiler.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <stb_image.h>
#include <stb_image_write.h>

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define MAX_FRAMES_IN_FLIGHT 2
#define MAX_SWAPCHAIN_IMAGES 8
#define MAX_TEXTURES 64
#define MAX_RENDERTARGETS 16
#define MAX_PROGRAMS 64
#define MAX_BUFFERS 256
#define MAX_PIPELINES 128
#define MAX_DRAWS_PER_FRAME 2048

#define COLOR_FORMAT VK_FORMAT_R8G8B8A8_UNORM
#define DEPTH_FORMAT VK_FORMAT_D32_SFLOAT

// Texture bindings, must match res/Shader/glmaze.glsl
enum
{
	BINDING_FRAME_CONSTANTS = 0,
	BINDING_DIFFUSE = 1,
	BINDING_REFLECTION = 2,
	BINDING_NOISE = 3,
	BINDING_IMAGE = 4,
	BINDING_COUNT = 5
};

#define VK_CHECK(call) do { VkResult r_ = (call); if(r_ != VK_SUCCESS) { \
	fprintf(stderr, "Vulkan error %d in %s (%s:%d)\n", r_, #call, __FILE__, __LINE__); fatal(); } } while(0)

typedef struct
{
	VkImage image;
	VkDeviceMemory memory;
	VkImageView view;         // for attachments / identity swizzle
	VkImageView sampled_view; // for sampling (alpha forced to 1 for render targets, like GL_RGB)
	VkSampler sampler;
	VkImageLayout layout;
	VkImageAspectFlags aspect;
	uint32_t width, height;
	int used;
} GpuImage;

typedef struct
{
	GpuImage color, depth;
	int used;
} GpuRendertarget;

typedef struct
{
	VkBuffer buffer;
	VkDeviceMemory memory;
	void *mapped;
	int used;
} GpuBuffer;

typedef struct
{
	VkShaderModule vertex, fragment;
	int used;
} GpuProgram;

typedef struct
{
	Program program;
	unsigned int vertex_format;
	unsigned char depth_write;
	VkFormat color_format;
	VkPipeline pipeline;
} PipelineEntry;

// std140 layout of FrameConstants in glmaze.glsl
typedef struct
{
	int32_t screen_size[2];
	float time;
	float pad;
	float gauss_values[11][4];
} FrameConstants;

typedef struct
{
	float mv[16];
	float mvp[16];
} DrawConstants;

typedef struct
{
	VkCommandBuffer cmd;
	VkFence fence;
	VkSemaphore image_available;
	VkDescriptorPool descriptor_pool;
	GpuBuffer frame_constants;
} FrameData;

// Vulkan objects
static VkInstance instance;
static VkDebugUtilsMessengerEXT debug_messenger;
static VkSurfaceKHR surface;
static VkPhysicalDevice physical_device;
static VkPhysicalDeviceProperties device_properties;
static VkPhysicalDeviceMemoryProperties memory_properties;
static VkDevice device;
static uint32_t queue_family;
static VkQueue queue;
static VkCommandPool command_pool;
static VkDescriptorSetLayout descriptor_set_layout;
static VkPipelineLayout pipeline_layout;
static VkSampler sampler_repeat, sampler_clamp;

// Swapchain
static VkSwapchainKHR swapchain;
static VkFormat swapchain_format;
static VkExtent2D swapchain_extent;
static uint32_t swapchain_image_count;
static VkImage swapchain_images[MAX_SWAPCHAIN_IMAGES];
static VkImageView swapchain_views[MAX_SWAPCHAIN_IMAGES];
static VkImageLayout swapchain_layouts[MAX_SWAPCHAIN_IMAGES];
static VkSemaphore render_finished[MAX_SWAPCHAIN_IMAGES];
static int swapchain_supports_readback;
static GpuImage window_depth;
static char vsync;

// Frames
static FrameData frames[MAX_FRAMES_IN_FLIGHT];
static unsigned int frame_index = 0;
static uint32_t image_index;
static char frame_active = 0;
static char screenshot_requested = 0;

// Resources
static GpuImage textures[MAX_TEXTURES];
static GpuRendertarget rendertargets[MAX_RENDERTARGETS];
static GpuBuffer buffers[MAX_BUFFERS];
static GpuProgram programs[MAX_PROGRAMS];
static PipelineEntry pipelines[MAX_PIPELINES];
static unsigned int pipelines_count = 0;
static GpuImage dummy_texture;

// Render state
static float mat_projection[16], mat_modelview[16];
static Program current_program;
static unsigned char depth_write = 1;
static GpuImage *bound_images[BINDING_COUNT];
static float global_time = 0.0;
static int screen_size[2];
static int viewport_position[2], viewport_size[2];
enum Drawer3DMode render_3d_mode = DRAWER_3D_OFF;

// Current render target: NULL means the window (swapchain)
static GpuRendertarget *current_target;
static char current_target_is_window;
static char rendering_active = 0;
static char pending_clear = 0;

struct PostProcessPass
{
	Program program;
	SDL_Keycode key;
	unsigned enabled:1;
};
static struct PostProcessPass pp_passes[16];
static unsigned int pp_passes_count = 0;
static Rendertarget pp_draw_targets[2];
static Program pp_program;
static float gauss_values[11][2];

static Mesh *screen_square_mesh;
static Texture noise_texture;

static void fatal();
static void create_instance();
static void pick_physical_device();
static void create_device();
static void create_swapchain();
static void destroy_swapchain();
static void recreate_swapchain();
static void create_frame_resources();
static void create_descriptor_layouts();
static uint32_t find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags flags);
static int create_buffer(GpuBuffer *buffer, VkDeviceSize size, VkBufferUsageFlags usage);
static void destroy_buffer(GpuBuffer *buffer);
static void create_image(GpuImage *img, uint32_t width, uint32_t height, VkFormat format,
	VkImageUsageFlags usage, VkImageAspectFlags aspect, int force_alpha_one);
static void destroy_image(GpuImage *img);
static void create_rendertarget_images(GpuRendertarget *rt);
static void transition_image(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
	VkImageLayout old_layout, VkImageLayout new_layout);
static VkCommandBuffer begin_one_time_commands();
static void end_one_time_commands(VkCommandBuffer cmd);
static Texture create_texture(int width, int height, const unsigned char *rgba);
static Texture generate_noise_texture();
static void calc_gauss_values();
static VkShaderModule load_shader_module(const char *filename);
static VkPipeline get_pipeline(Program program, unsigned int vertex_format);
static void begin_rendering_if_needed();
static void end_rendering();
static void flush_pending_clear();
static GpuImage *current_color_image();
static GpuImage *current_depth_image();
static void apply_viewport();
static void set_viewport(int posx, int posy, int sizex, int sizey);
static void handle_keypress(SDL_Keycode key);
static void write_screenshot(GpuBuffer *readback, uint32_t width, uint32_t height);

/* ------------------------------------------------------------------------
 * Public API
 * --------------------------------------------------------------------- */

void drawer_init()
{
	window_add_keypress_handler(handle_keypress);

	vsync = config_get_value_integer("vsync", 1);

	create_instance();
	if(!SDL_Vulkan_CreateSurface(window_get_sdl_window(), instance, NULL, &surface))
	{
		fprintf(stderr, "SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
		fatal();
	}
	pick_physical_device();
	create_device();
	create_descriptor_layouts();
	create_frame_resources();

	window_get_size(screen_size);
	create_swapchain();
	// Render at the size the window really has (may differ on high-DPI screens)
	screen_size[0] = swapchain_extent.width;
	screen_size[1] = swapchain_extent.height;

	drawer_print_glinfo();

	mesh_generate_vbos(1);

	create_perspective_m4(mat_projection, 90.0, (float)screen_size[0]/(float)screen_size[1], 0.1, 100.0);
	set_viewport(0, 0, screen_size[0], screen_size[1]);
	calc_gauss_values();

	{
		unsigned char white[4] = {255, 255, 255, 255};
		Texture t = create_texture(1, 1, white);
		dummy_texture = textures[t-1];
		textures[t-1].used = 0;
	}

	pp_draw_targets[0] = drawer_create_rendertarget();
	pp_draw_targets[1] = drawer_create_rendertarget();

	noise_texture = generate_noise_texture();

	pp_program = drawer_create_program("pp.vert", "pp.frag");

	screen_square_mesh = mesh_create_screen_square();
}

void drawer_quit()
{
	if(!device) return;
	vkDeviceWaitIdle(device);

	unsigned int i;
	for(i=0; i<pipelines_count; i++) vkDestroyPipeline(device, pipelines[i].pipeline, NULL);
	for(i=0; i<MAX_PROGRAMS; i++) if(programs[i].used)
	{
		vkDestroyShaderModule(device, programs[i].vertex, NULL);
		vkDestroyShaderModule(device, programs[i].fragment, NULL);
	}
	for(i=0; i<MAX_BUFFERS; i++) if(buffers[i].used) destroy_buffer(&buffers[i]);
	for(i=0; i<MAX_TEXTURES; i++) if(textures[i].used) destroy_image(&textures[i]);
	for(i=0; i<MAX_RENDERTARGETS; i++) if(rendertargets[i].used)
	{
		destroy_image(&rendertargets[i].color);
		destroy_image(&rendertargets[i].depth);
	}
	destroy_image(&dummy_texture);
	for(i=0; i<MAX_FRAMES_IN_FLIGHT; i++)
	{
		vkDestroyFence(device, frames[i].fence, NULL);
		vkDestroySemaphore(device, frames[i].image_available, NULL);
		vkDestroyDescriptorPool(device, frames[i].descriptor_pool, NULL);
		destroy_buffer(&frames[i].frame_constants);
	}
	destroy_swapchain();
	vkDestroySampler(device, sampler_repeat, NULL);
	vkDestroySampler(device, sampler_clamp, NULL);
	vkDestroyPipelineLayout(device, pipeline_layout, NULL);
	vkDestroyDescriptorSetLayout(device, descriptor_set_layout, NULL);
	vkDestroyCommandPool(device, command_pool, NULL);
	vkDestroyDevice(device, NULL);
	vkDestroySurfaceKHR(instance, surface, NULL);
	if(debug_messenger)
	{
		PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)
			vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
		if(destroy_messenger) destroy_messenger(instance, debug_messenger, NULL);
	}
	vkDestroyInstance(instance, NULL);
	device = VK_NULL_HANDLE;
}

void drawer_modelview_set(float matrix[16])
{
	copy_m4_m4(mat_modelview, matrix);
}

void drawer_modelview_get(float matrix[16])
{
	copy_m4_m4(matrix, mat_modelview);
}

Program drawer_create_program(char *vertex_filename, char *fragment_filename)
{
	unsigned int i;
	for(i=0; i<MAX_PROGRAMS; i++) if(!programs[i].used) break;
	if(i == MAX_PROGRAMS)
	{
		printf("Too many shader programs\n");
		return 0;
	}

	VkShaderModule vertex = load_shader_module(vertex_filename);
	VkShaderModule fragment = load_shader_module(fragment_filename);
	if(!vertex || !fragment)
	{
		if(vertex) vkDestroyShaderModule(device, vertex, NULL);
		if(fragment) vkDestroyShaderModule(device, fragment, NULL);
		return 0;
	}

	programs[i].vertex = vertex;
	programs[i].fragment = fragment;
	programs[i].used = 1;
	return i+1;
}

void drawer_use_program(Program program)
{
	current_program = program;
}

Texture drawer_load_texture(char *filename)
{
	int width, height, channels;
	unsigned char *pixels = stbi_load(file_resource(filename, RESOURCE_TEXTURE),
		&width, &height, &channels, 4);
	if(!pixels)
	{
		printf("Could not load texture %s: %s\n", filename, stbi_failure_reason());
		return 0;
	}

	// Textures are uploaded bottom row first, as OpenGL (and FreeImage) did,
	// so existing texture coordinates keep working
	unsigned char *flipped = malloc(width * height * 4);
	int y;
	for(y=0; y<height; y++) memcpy(&flipped[y*width*4], &pixels[(height-1-y)*width*4], width*4);
	stbi_image_free(pixels);

	Texture texture = create_texture(width, height, flipped);
	free(flipped);
	return texture;
}

static int binding_from_name(const char *name)
{
	if(strcmp(name, "Diffuse") == 0) return BINDING_DIFFUSE;
	if(strcmp(name, "Reflection") == 0) return BINDING_REFLECTION;
	if(strcmp(name, "Noise") == 0) return BINDING_NOISE;
	if(strcmp(name, "Image") == 0) return BINDING_IMAGE;
	printf("Unknown texture name %s\n", name);
	return -1;
}

void drawer_use_texture(Texture texture, unsigned int texture_unit, char *uniform_name)
{
	(void)texture_unit; // Vulkan binds by name, see glmaze.glsl
	int binding = binding_from_name(uniform_name);
	if(binding < 0) return;
	bound_images[binding] = (texture && textures[texture-1].used) ? &textures[texture-1] : &dummy_texture;
}

Rendertarget drawer_create_rendertarget()
{
	unsigned int i;
	for(i=0; i<MAX_RENDERTARGETS; i++) if(!rendertargets[i].used) break;
	if(i == MAX_RENDERTARGETS)
	{
		printf("Too many render targets\n");
		fatal();
	}
	create_rendertarget_images(&rendertargets[i]);
	rendertargets[i].used = 1;
	return i+1;
}

void drawer_use_rendertarget(Rendertarget target, char clear)
{
	if(target == DRAWER_PP_RENDERTARGET) target = pp_draw_targets[0];

	end_rendering();
	flush_pending_clear();

	if(target == DRAWER_WINDOW_RENDERTARGET)
	{
		current_target = NULL;
		current_target_is_window = 1;
	}
	else
	{
		current_target = &rendertargets[target-1];
		current_target_is_window = 0;
	}
	pending_clear = clear;
}

void drawer_use_rendertarget_texture(Rendertarget target, unsigned int texture_unit, char *uniform_name)
{
	(void)texture_unit;
	if(target == DRAWER_PP_RENDERTARGET) target = pp_draw_targets[0];
	int binding = binding_from_name(uniform_name);
	if(binding < 0) return;
	if(target == DRAWER_WINDOW_RENDERTARGET) bound_images[binding] = &dummy_texture;
	else bound_images[binding] = &rendertargets[target-1].color;
}

void drawer_depth_mask(unsigned char mask)
{
	depth_write = mask ? 1 : 0;
}

void drawer_draw_mesh(Mesh *mesh)
{
	if(!frame_active || !current_program) return;
	if(!mesh->vbo) drawer_create_mesh_vbo(mesh);

	FrameData *frame = &frames[frame_index];
	VkCommandBuffer cmd = frame->cmd;
	GpuImage *target_color = current_color_image();

	// Make sure every texture is readable. Layout changes can not happen
	// inside a render pass, so pause rendering if one is needed.
	VkDescriptorImageInfo image_infos[BINDING_COUNT];
	int b;
	for(b=BINDING_DIFFUSE; b<BINDING_COUNT; b++)
	{
		GpuImage *img = bound_images[b] ? bound_images[b] : &dummy_texture;
		if(img == target_color) img = &dummy_texture; // can't sample the image being drawn to
		if(img->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			end_rendering();
			transition_image(cmd, img->image, img->aspect, img->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}
		image_infos[b].sampler = img->sampler;
		image_infos[b].imageView = img->sampled_view;
		image_infos[b].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}

	begin_rendering_if_needed();

	VkPipeline pipeline = get_pipeline(current_program, mesh->vertex_format);
	if(!pipeline) return;
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

	VkDescriptorSetAllocateInfo alloc_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	alloc_info.descriptorPool = frame->descriptor_pool;
	alloc_info.descriptorSetCount = 1;
	alloc_info.pSetLayouts = &descriptor_set_layout;
	VkDescriptorSet set;
	if(vkAllocateDescriptorSets(device, &alloc_info, &set) != VK_SUCCESS) return; // too many draws this frame

	VkDescriptorBufferInfo buffer_info = {frame->frame_constants.buffer, 0, sizeof(FrameConstants)};
	VkWriteDescriptorSet writes[BINDING_COUNT];
	memset(writes, 0, sizeof(writes));
	for(b=0; b<BINDING_COUNT; b++)
	{
		writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[b].dstSet = set;
		writes[b].dstBinding = b;
		writes[b].descriptorCount = 1;
		if(b == BINDING_FRAME_CONSTANTS)
		{
			writes[b].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			writes[b].pBufferInfo = &buffer_info;
		}
		else
		{
			writes[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[b].pImageInfo = &image_infos[b];
		}
	}
	vkUpdateDescriptorSets(device, BINDING_COUNT, writes, 0, NULL);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, &set, 0, NULL);

	// OpenGL clip space (z in [-1,1]) to Vulkan (z in [0,1])
	DrawConstants constants;
	float clip_fix[16] = {1.0, 0.0, 0.0, 0.0,
	                      0.0, 1.0, 0.0, 0.0,
	                      0.0, 0.0, 0.5, 0.5,
	                      0.0, 0.0, 0.0, 1.0};
	transpose_m4(clip_fix);
	copy_m4_m4(constants.mv, mat_modelview);
	copy_m4_m4(constants.mvp, clip_fix);
	mul_m4_m4(constants.mvp, mat_projection);
	mul_m4_m4(constants.mvp, mat_modelview);
	vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof(constants), &constants);

	VkDeviceSize offset = 0;
	vkCmdBindVertexBuffers(cmd, 0, 1, &buffers[mesh->vbo->vertex_buffer-1].buffer, &offset);
	vkCmdBindIndexBuffer(cmd, buffers[mesh->vbo->index_buffer-1].buffer, 0, VK_INDEX_TYPE_UINT32);
	vkCmdDrawIndexed(cmd, mesh->indices_count, 1, 0, 0, 0);
}

void drawer_postprocess_pass_add(char *filename, SDL_Keycode toggle_key)
{
	if(pp_passes_count >= sizeof(pp_passes)/sizeof(pp_passes[0])) return;
	Program program = drawer_create_program("pp.vert", filename);
	if(!program) return;

	struct PostProcessPass *pass = &pp_passes[pp_passes_count++];
	pass->key = toggle_key;
	pass->enabled = 0;
	pass->program = program;
}

void drawer_do_postprocess()
{
	Rendertarget read = pp_draw_targets[0], draw = pp_draw_targets[1], window = DRAWER_WINDOW_RENDERTARGET;

	Program enabled_passes[16];
	unsigned int enabled_passes_count = 0;
	unsigned int pass;

	for(pass=0; pass<pp_passes_count; pass++)
	{
		struct PostProcessPass *p = &pp_passes[pass];
		if(p->enabled) enabled_passes[enabled_passes_count++] = p->program;
	}

	if(enabled_passes_count == 0)
	{
		enabled_passes[0] = pp_program;
		enabled_passes_count = 1;
	}

	unsigned char old_depth_write = depth_write;
	for(pass=0; pass<enabled_passes_count; pass++)
	{
		if(pass != 0) //do not swap on first pass
		{
			Rendertarget temp;
			temp = draw;
			draw = read;
			read = temp;
		}
		if(pass == enabled_passes_count-1) draw = window;

		drawer_use_program(enabled_passes[pass]);

		drawer_use_rendertarget(draw, 1);
		drawer_use_rendertarget_texture(read, 0, "Image");
		drawer_draw_mesh(screen_square_mesh);
	}
	depth_write = old_depth_write;
}

void drawer_begin_scene(float time_passed)
{
	global_time += time_passed;

	FrameData *frame = &frames[frame_index];
	VK_CHECK(vkWaitForFences(device, 1, &frame->fence, VK_TRUE, UINT64_MAX));

	VkResult result;
	while(1)
	{
		result = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, frame->image_available, VK_NULL_HANDLE, &image_index);
		if(result == VK_ERROR_OUT_OF_DATE_KHR) recreate_swapchain();
		else break;
	}
	if(result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
	{
		fprintf(stderr, "vkAcquireNextImageKHR failed: %d\n", result);
		fatal();
	}

	VK_CHECK(vkResetFences(device, 1, &frame->fence));
	VK_CHECK(vkResetDescriptorPool(device, frame->descriptor_pool, 0));
	VK_CHECK(vkResetCommandBuffer(frame->cmd, 0));

	FrameConstants *fc = frame->frame_constants.mapped;
	memset(fc, 0, sizeof(*fc));
	fc->screen_size[0] = screen_size[0];
	fc->screen_size[1] = screen_size[1];
	fc->time = global_time;
	int i;
	for(i=0; i<11; i++)
	{
		fc->gauss_values[i][0] = gauss_values[i][0];
		fc->gauss_values[i][1] = gauss_values[i][1];
	}

	VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VK_CHECK(vkBeginCommandBuffer(frame->cmd, &begin_info));

	// The swapchain image content is undefined after acquire
	swapchain_layouts[image_index] = VK_IMAGE_LAYOUT_UNDEFINED;

	bound_images[BINDING_NOISE] = &textures[noise_texture-1];
	current_target = NULL;
	current_target_is_window = 1;
	pending_clear = 0;
	rendering_active = 0;
	frame_active = 1;
}

void drawer_end_scene()
{
	if(!frame_active) return;
	FrameData *frame = &frames[frame_index];
	VkCommandBuffer cmd = frame->cmd;

	end_rendering();
	flush_pending_clear();

	VkImage image = swapchain_images[image_index];
	GpuBuffer readback = {0};
	int do_screenshot = screenshot_requested && swapchain_supports_readback;
	if(screenshot_requested && !swapchain_supports_readback) printf("Screenshots are not supported on this device\n");
	screenshot_requested = 0;

	if(do_screenshot && create_buffer(&readback, (VkDeviceSize)swapchain_extent.width * swapchain_extent.height * 4,
		VK_BUFFER_USAGE_TRANSFER_DST_BIT))
	{
		transition_image(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, swapchain_layouts[image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		swapchain_layouts[image_index] = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		VkBufferImageCopy region = {0};
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1;
		region.imageExtent.width = swapchain_extent.width;
		region.imageExtent.height = swapchain_extent.height;
		region.imageExtent.depth = 1;
		vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
	}
	else do_screenshot = 0;

	transition_image(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, swapchain_layouts[image_index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	swapchain_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

	VK_CHECK(vkEndCommandBuffer(cmd));

	VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.waitSemaphoreCount = 1;
	submit.pWaitSemaphores = &frame->image_available;
	submit.pWaitDstStageMask = &wait_stage;
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &cmd;
	submit.signalSemaphoreCount = 1;
	submit.pSignalSemaphores = &render_finished[image_index];
	VK_CHECK(vkQueueSubmit(queue, 1, &submit, frame->fence));

	VkPresentInfoKHR present = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &render_finished[image_index];
	present.swapchainCount = 1;
	present.pSwapchains = &swapchain;
	present.pImageIndices = &image_index;
	VkResult result = vkQueuePresentKHR(queue, &present);
	frame_active = 0;

	if(do_screenshot)
	{
		VK_CHECK(vkWaitForFences(device, 1, &frame->fence, VK_TRUE, UINT64_MAX));
		write_screenshot(&readback, swapchain_extent.width, swapchain_extent.height);
		destroy_buffer(&readback);
	}

	if(result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) recreate_swapchain();
	else if(result != VK_SUCCESS)
	{
		fprintf(stderr, "vkQueuePresentKHR failed: %d\n", result);
		fatal();
	}

	frame_index = (frame_index + 1) % MAX_FRAMES_IN_FLIGHT;
}

void drawer_3d_reset()
{
	if(render_3d_mode == DRAWER_3D_SIDEBYSIDE) set_viewport(0, 0, screen_size[0], screen_size[1]);
}

void drawer_3d_left()
{
	if(render_3d_mode == DRAWER_3D_SIDEBYSIDE) set_viewport(0, 0, screen_size[0]/2, screen_size[1]);
}

void drawer_3d_right()
{
	if(render_3d_mode == DRAWER_3D_SIDEBYSIDE) set_viewport(screen_size[0]/2, 0, screen_size[0]/2, screen_size[1]);
}

void drawer_set_3d_mode(enum Drawer3DMode mode)
{
	render_3d_mode = mode;
}

enum Drawer3DMode drawer_get_3d_mode()
{
	return render_3d_mode;
}

static unsigned int upload_buffer(const void *data, VkDeviceSize size, VkBufferUsageFlags usage)
{
	unsigned int i;
	for(i=0; i<MAX_BUFFERS; i++) if(!buffers[i].used) break;
	if(i == MAX_BUFFERS)
	{
		printf("Too many buffers\n");
		fatal();
	}
	if(!create_buffer(&buffers[i], size, usage)) fatal();
	memcpy(buffers[i].mapped, data, size);
	buffers[i].used = 1;
	return i+1;
}

void drawer_create_mesh_vbo(Mesh *mesh)
{
	MeshVBO *vbo = malloc(sizeof(MeshVBO));

	// MeshVBO keeps its OpenGL-era layout; the ids index the drawer's buffer table
	vbo->vertex_buffer = upload_buffer(mesh->data->vertices,
		sizeof(float) * mesh_get_vertex_size(mesh->vertex_format) * mesh->vertices_count,
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
	vbo->index_buffer = upload_buffer(mesh->data->indices,
		sizeof(unsigned int) * mesh->indices_count,
		VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

	mesh->vbo = vbo;
}

void drawer_free_mesh_vbo(MeshVBO *vbo)
{
	if(!vbo) return;
	// Meshes are freed between frames (new maze), so waiting here is cheap
	// and guarantees no frame in flight still uses the buffers.
	vkDeviceWaitIdle(device);
	destroy_buffer(&buffers[vbo->vertex_buffer-1]);
	destroy_buffer(&buffers[vbo->index_buffer-1]);
	free(vbo);
}

void drawer_screenshot()
{
	// Captured at the end of the next frame
	screenshot_requested = 1;
}

static const char *device_type_name(VkPhysicalDeviceType type)
{
	switch(type)
	{
		case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated GPU";
		case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete GPU";
		case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual GPU";
		case VK_PHYSICAL_DEVICE_TYPE_CPU: return "CPU";
		default: return "other";
	}
}

void drawer_print_glinfo()
{
	uint32_t v = device_properties.apiVersion;
	printf("Vulkan Version: %u.%u.%u\n", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
	printf("Device: %s (%s)\n", device_properties.deviceName, device_type_name(device_properties.deviceType));
}

void drawer_write_glinfo()
{
	FILE *file = fopen(file_output("glinfo.txt"), "w");
	if(!file) return;
	uint32_t v = device_properties.apiVersion;
	fprintf(file, "Vulkan Info\n");
	fprintf(file, "Version: %u.%u.%u\n", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
	fprintf(file, "Device: %s\n", device_properties.deviceName);
	fprintf(file, "Type: %s\n", device_type_name(device_properties.deviceType));
	fprintf(file, "Vendor ID: 0x%04x, Device ID: 0x%04x\n", device_properties.vendorID, device_properties.deviceID);
	fprintf(file, "Driver Version: 0x%08x\n", device_properties.driverVersion);

	uint32_t count = 0;
	vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, NULL);
	VkExtensionProperties *extensions = malloc(sizeof(VkExtensionProperties) * (count ? count : 1));
	vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, extensions);
	fprintf(file, "Extensions:");
	uint32_t i;
	for(i=0; i<count; i++) fprintf(file, " %s", extensions[i].extensionName);
	fprintf(file, "\n");
	free(extensions);
	fclose(file);
}

/* ------------------------------------------------------------------------
 * Setup
 * --------------------------------------------------------------------- */

static void fatal()
{
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "GLMaze",
		"GLMaze could not start Vulkan rendering. Make sure your graphics driver supports Vulkan 1.3.", NULL);
	exit(1);
}

static int has_extension(VkExtensionProperties *list, uint32_t count, const char *name)
{
	uint32_t i;
	for(i=0; i<count; i++) if(strcmp(list[i].extensionName, name) == 0) return 1;
	return 0;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
	VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user)
{
	(void)type; (void)user;
	if(severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) fprintf(stderr, "[Vulkan] %s\n", data->pMessage);
	return VK_FALSE;
}

static void create_instance()
{
	Uint32 sdl_count = 0;
	const char * const *sdl_extensions = SDL_Vulkan_GetInstanceExtensions(&sdl_count);
	if(!sdl_extensions)
	{
		fprintf(stderr, "SDL_Vulkan_GetInstanceExtensions failed: %s\n", SDL_GetError());
		fatal();
	}

	uint32_t available_count = 0;
	vkEnumerateInstanceExtensionProperties(NULL, &available_count, NULL);
	VkExtensionProperties *available = malloc(sizeof(VkExtensionProperties) * (available_count ? available_count : 1));
	vkEnumerateInstanceExtensionProperties(NULL, &available_count, available);

	const char *extensions[32];
	uint32_t extension_count = 0;
	Uint32 i;
	for(i=0; i<sdl_count && extension_count < 28; i++) extensions[extension_count++] = sdl_extensions[i];

	VkInstanceCreateFlags flags = 0;
	// Needed to see non-conformant drivers such as MoltenVK on Intel Macs
	if(has_extension(available, available_count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME))
	{
		extensions[extension_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
		flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
	}
	if(has_extension(available, available_count, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
		extensions[extension_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;

	// Set GLMAZE_VULKAN_VALIDATION=1 to enable the Khronos validation layer
	const char *layers[1];
	uint32_t layer_count = 0;
	const char *validation_env = SDL_getenv("GLMAZE_VULKAN_VALIDATION");
	int want_validation = validation_env && validation_env[0] == '1';
	if(want_validation)
	{
		uint32_t count = 0;
		vkEnumerateInstanceLayerProperties(&count, NULL);
		VkLayerProperties *props = malloc(sizeof(VkLayerProperties) * (count ? count : 1));
		vkEnumerateInstanceLayerProperties(&count, props);
		uint32_t j;
		for(j=0; j<count; j++) if(strcmp(props[j].layerName, "VK_LAYER_KHRONOS_validation") == 0)
			layers[layer_count++] = "VK_LAYER_KHRONOS_validation";
		free(props);
		if(!layer_count) printf("Validation layer requested but not installed\n");
		else if(has_extension(available, available_count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
			extensions[extension_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
		else want_validation = 0;
	}
	free(available);

	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "GLMaze";
	app.applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
	app.pEngineName = "GLMaze";
	app.engineVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
	app.apiVersion = VK_API_VERSION_1_3;

	VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	info.flags = flags;
	info.pApplicationInfo = &app;
	info.enabledExtensionCount = extension_count;
	info.ppEnabledExtensionNames = extensions;
	info.enabledLayerCount = layer_count;
	info.ppEnabledLayerNames = layers;
	VK_CHECK(vkCreateInstance(&info, NULL, &instance));

	if(want_validation && layer_count)
	{
		PFN_vkCreateDebugUtilsMessengerEXT create_messenger = (PFN_vkCreateDebugUtilsMessengerEXT)
			vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
		if(create_messenger)
		{
			VkDebugUtilsMessengerCreateInfoEXT dbg = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
			dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
			dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
				VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
			dbg.pfnUserCallback = debug_callback;
			create_messenger(instance, &dbg, NULL, &debug_messenger);
		}
	}
}

static int find_queue_family(VkPhysicalDevice pd, uint32_t *family)
{
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &count, NULL);
	VkQueueFamilyProperties *props = malloc(sizeof(VkQueueFamilyProperties) * (count ? count : 1));
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &count, props);
	uint32_t i;
	int found = 0;
	for(i=0; i<count; i++)
	{
		VkBool32 present = VK_FALSE;
		vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &present);
		if((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present)
		{
			*family = i;
			found = 1;
			break;
		}
	}
	free(props);
	return found;
}

static int device_has_extension(VkPhysicalDevice pd, const char *name)
{
	uint32_t count = 0;
	vkEnumerateDeviceExtensionProperties(pd, NULL, &count, NULL);
	VkExtensionProperties *ext = malloc(sizeof(VkExtensionProperties) * (count ? count : 1));
	vkEnumerateDeviceExtensionProperties(pd, NULL, &count, ext);
	int found = has_extension(ext, count, name);
	free(ext);
	return found;
}

static int device_is_suitable(VkPhysicalDevice pd)
{
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(pd, &props);
	if(props.apiVersion < VK_API_VERSION_1_3) return 0;

	VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	f2.pNext = &f13;
	vkGetPhysicalDeviceFeatures2(pd, &f2);
	if(!f13.dynamicRendering) return 0;

	uint32_t family;
	if(!find_queue_family(pd, &family)) return 0;

	return device_has_extension(pd, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
}

static void pick_physical_device()
{
	uint32_t count = 0;
	vkEnumeratePhysicalDevices(instance, &count, NULL);
	if(count == 0)
	{
		fprintf(stderr, "No Vulkan device found\n");
		fatal();
	}
	VkPhysicalDevice *devices = malloc(sizeof(VkPhysicalDevice) * count);
	vkEnumeratePhysicalDevices(instance, &count, devices);

	// Prefer a discrete GPU, then integrated, then anything else that works.
	// For the same GPU prefer a conformant driver (KosmicKrisp on Apple
	// Silicon with macOS 26+) over a portability one (MoltenVK).
	int best_score = -1;
	uint32_t i;
	for(i=0; i<count; i++)
	{
		if(!device_is_suitable(devices[i])) continue;
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(devices[i], &props);
		int score = 2;
		if(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 6;
		else if(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 4;
		if(!device_has_extension(devices[i], "VK_KHR_portability_subset")) score += 1;
		if(score > best_score)
		{
			best_score = score;
			physical_device = devices[i];
		}
	}
	free(devices);

	if(best_score < 0)
	{
		fprintf(stderr, "No Vulkan 1.3 device with dynamic rendering and presentation support found\n");
		fatal();
	}

	vkGetPhysicalDeviceProperties(physical_device, &device_properties);
	vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
	find_queue_family(physical_device, &queue_family);
}

static void create_device()
{
	float priority = 1.0f;
	VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	queue_info.queueFamilyIndex = queue_family;
	queue_info.queueCount = 1;
	queue_info.pQueuePriorities = &priority;

	uint32_t count = 0;
	vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, NULL);
	VkExtensionProperties *ext = malloc(sizeof(VkExtensionProperties) * (count ? count : 1));
	vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, ext);

	const char *extensions[2];
	uint32_t extension_count = 0;
	extensions[extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
	// Must be enabled when present (MoltenVK)
	if(has_extension(ext, count, "VK_KHR_portability_subset")) extensions[extension_count++] = "VK_KHR_portability_subset";
	free(ext);

	VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	f13.dynamicRendering = VK_TRUE;

	VkDeviceCreateInfo info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	info.pNext = &f13;
	info.queueCreateInfoCount = 1;
	info.pQueueCreateInfos = &queue_info;
	info.enabledExtensionCount = extension_count;
	info.ppEnabledExtensionNames = extensions;
	VK_CHECK(vkCreateDevice(physical_device, &info, NULL, &device));
	vkGetDeviceQueue(device, queue_family, 0, &queue);

	VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pool_info.queueFamilyIndex = queue_family;
	VK_CHECK(vkCreateCommandPool(device, &pool_info, NULL, &command_pool));

	VkSamplerCreateInfo sampler_info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sampler_info.magFilter = VK_FILTER_LINEAR;
	sampler_info.minFilter = VK_FILTER_LINEAR;
	sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sampler_info.maxLod = 0.0f;
	VK_CHECK(vkCreateSampler(device, &sampler_info, NULL, &sampler_repeat));
	sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VK_CHECK(vkCreateSampler(device, &sampler_info, NULL, &sampler_clamp));
}

static void create_descriptor_layouts()
{
	VkDescriptorSetLayoutBinding bindings[BINDING_COUNT];
	memset(bindings, 0, sizeof(bindings));
	int b;
	for(b=0; b<BINDING_COUNT; b++)
	{
		bindings[b].binding = b;
		bindings[b].descriptorCount = 1;
		bindings[b].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[b].descriptorType = b == BINDING_FRAME_CONSTANTS ?
			VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	}
	VkDescriptorSetLayoutCreateInfo layout_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layout_info.bindingCount = BINDING_COUNT;
	layout_info.pBindings = bindings;
	VK_CHECK(vkCreateDescriptorSetLayout(device, &layout_info, NULL, &descriptor_set_layout));

	VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawConstants)};
	VkPipelineLayoutCreateInfo pl_info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl_info.setLayoutCount = 1;
	pl_info.pSetLayouts = &descriptor_set_layout;
	pl_info.pushConstantRangeCount = 1;
	pl_info.pPushConstantRanges = &push;
	VK_CHECK(vkCreatePipelineLayout(device, &pl_info, NULL, &pipeline_layout));
}

static void create_frame_resources()
{
	unsigned int i;
	for(i=0; i<MAX_FRAMES_IN_FLIGHT; i++)
	{
		FrameData *f = &frames[i];
		VkCommandBufferAllocateInfo alloc = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		alloc.commandPool = command_pool;
		alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		alloc.commandBufferCount = 1;
		VK_CHECK(vkAllocateCommandBuffers(device, &alloc, &f->cmd));

		VkFenceCreateInfo fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
		VK_CHECK(vkCreateFence(device, &fence_info, NULL, &f->fence));

		VkSemaphoreCreateInfo sem_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		VK_CHECK(vkCreateSemaphore(device, &sem_info, NULL, &f->image_available));

		VkDescriptorPoolSize sizes[2] = {
			{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MAX_DRAWS_PER_FRAME},
			{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_DRAWS_PER_FRAME * (BINDING_COUNT-1)}
		};
		VkDescriptorPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		pool_info.maxSets = MAX_DRAWS_PER_FRAME;
		pool_info.poolSizeCount = 2;
		pool_info.pPoolSizes = sizes;
		VK_CHECK(vkCreateDescriptorPool(device, &pool_info, NULL, &f->descriptor_pool));

		if(!create_buffer(&f->frame_constants, sizeof(FrameConstants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) fatal();
	}
}

static void create_swapchain()
{
	VkSurfaceCapabilitiesKHR caps;
	VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface, &caps));

	uint32_t format_count = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, NULL);
	VkSurfaceFormatKHR *formats = malloc(sizeof(VkSurfaceFormatKHR) * (format_count ? format_count : 1));
	vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &format_count, formats);
	// OpenGL rendered without sRGB conversion, so prefer a UNORM format
	VkSurfaceFormatKHR chosen = formats[0];
	uint32_t i;
	for(i=0; i<format_count; i++)
	{
		if((formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
			formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
		{
			chosen = formats[i];
			break;
		}
	}
	free(formats);
	swapchain_format = chosen.format;

	uint32_t mode_count = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &mode_count, NULL);
	VkPresentModeKHR *modes = malloc(sizeof(VkPresentModeKHR) * (mode_count ? mode_count : 1));
	vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &mode_count, modes);
	VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR; // always available, vsync
	if(!vsync)
	{
		for(i=0; i<mode_count; i++) if(modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) present_mode = modes[i];
		for(i=0; i<mode_count; i++) if(modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) present_mode = modes[i];
	}
	free(modes);

	if(caps.currentExtent.width != 0xFFFFFFFF) swapchain_extent = caps.currentExtent;
	else
	{
		int w, h;
		SDL_GetWindowSizeInPixels(window_get_sdl_window(), &w, &h);
		swapchain_extent.width = w;
		swapchain_extent.height = h;
	}
	if(swapchain_extent.width < caps.minImageExtent.width) swapchain_extent.width = caps.minImageExtent.width;
	if(swapchain_extent.height < caps.minImageExtent.height) swapchain_extent.height = caps.minImageExtent.height;
	if(swapchain_extent.width > caps.maxImageExtent.width) swapchain_extent.width = caps.maxImageExtent.width;
	if(swapchain_extent.height > caps.maxImageExtent.height) swapchain_extent.height = caps.maxImageExtent.height;

	uint32_t image_count = caps.minImageCount + 1;
	if(caps.maxImageCount && image_count > caps.maxImageCount) image_count = caps.maxImageCount;
	if(image_count > MAX_SWAPCHAIN_IMAGES) image_count = MAX_SWAPCHAIN_IMAGES;

	VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	swapchain_supports_readback = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
	if(swapchain_supports_readback) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

	VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	if(!(caps.supportedCompositeAlpha & composite))
	{
		VkCompositeAlphaFlagBitsKHR options[] = {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
			VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
		for(i=0; i<3; i++) if(caps.supportedCompositeAlpha & options[i]) { composite = options[i]; break; }
	}

	VkSwapchainKHR old = swapchain;
	VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	info.surface = surface;
	info.minImageCount = image_count;
	info.imageFormat = chosen.format;
	info.imageColorSpace = chosen.colorSpace;
	info.imageExtent = swapchain_extent;
	info.imageArrayLayers = 1;
	info.imageUsage = usage;
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.preTransform = caps.currentTransform;
	info.compositeAlpha = composite;
	info.presentMode = present_mode;
	info.clipped = VK_TRUE;
	info.oldSwapchain = old;
	VK_CHECK(vkCreateSwapchainKHR(device, &info, NULL, &swapchain));
	if(old) vkDestroySwapchainKHR(device, old, NULL);

	swapchain_image_count = MAX_SWAPCHAIN_IMAGES;
	vkGetSwapchainImagesKHR(device, swapchain, &swapchain_image_count, NULL);
	if(swapchain_image_count > MAX_SWAPCHAIN_IMAGES) swapchain_image_count = MAX_SWAPCHAIN_IMAGES;
	VkResult r = vkGetSwapchainImagesKHR(device, swapchain, &swapchain_image_count, swapchain_images);
	if(r != VK_SUCCESS && r != VK_INCOMPLETE) fatal();

	for(i=0; i<swapchain_image_count; i++)
	{
		VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		view_info.image = swapchain_images[i];
		view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
		view_info.format = swapchain_format;
		view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		view_info.subresourceRange.levelCount = 1;
		view_info.subresourceRange.layerCount = 1;
		VK_CHECK(vkCreateImageView(device, &view_info, NULL, &swapchain_views[i]));
		swapchain_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;

		VkSemaphoreCreateInfo sem_info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
		VK_CHECK(vkCreateSemaphore(device, &sem_info, NULL, &render_finished[i]));
	}

	create_image(&window_depth, swapchain_extent.width, swapchain_extent.height, DEPTH_FORMAT,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 0);
}

static void destroy_swapchain()
{
	uint32_t i;
	for(i=0; i<swapchain_image_count; i++)
	{
		vkDestroyImageView(device, swapchain_views[i], NULL);
		vkDestroySemaphore(device, render_finished[i], NULL);
	}
	swapchain_image_count = 0;
	destroy_image(&window_depth);
	if(swapchain) vkDestroySwapchainKHR(device, swapchain, NULL);
	swapchain = VK_NULL_HANDLE;
}

static void recreate_swapchain()
{
	vkDeviceWaitIdle(device);

	uint32_t i;
	for(i=0; i<swapchain_image_count; i++)
	{
		vkDestroyImageView(device, swapchain_views[i], NULL);
		vkDestroySemaphore(device, render_finished[i], NULL);
	}
	destroy_image(&window_depth);
	create_swapchain(); // reuses the old swapchain handle, then destroys it

	if((int)swapchain_extent.width != screen_size[0] || (int)swapchain_extent.height != screen_size[1])
	{
		// Window changed size (e.g. moved to a screen with another scale):
		// resize all render targets and the projection
		screen_size[0] = swapchain_extent.width;
		screen_size[1] = swapchain_extent.height;
		for(i=0; i<MAX_RENDERTARGETS; i++) if(rendertargets[i].used)
		{
			destroy_image(&rendertargets[i].color);
			destroy_image(&rendertargets[i].depth);
			create_rendertarget_images(&rendertargets[i]);
		}
		create_perspective_m4(mat_projection, 90.0, (float)screen_size[0]/(float)screen_size[1], 0.1, 100.0);
		set_viewport(0, 0, screen_size[0], screen_size[1]);
	}
}

/* ------------------------------------------------------------------------
 * Resources
 * --------------------------------------------------------------------- */

static uint32_t find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags flags)
{
	uint32_t i;
	for(i=0; i<memory_properties.memoryTypeCount; i++)
	{
		if((type_bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
	}
	fprintf(stderr, "No suitable Vulkan memory type\n");
	fatal();
	return 0;
}

// Host-visible, persistently mapped buffer. All buffers in GLMaze are tiny.
static int create_buffer(GpuBuffer *buffer, VkDeviceSize size, VkBufferUsageFlags usage)
{
	memset(buffer, 0, sizeof(*buffer));
	VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size = size ? size : 4;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if(vkCreateBuffer(device, &info, NULL, &buffer->buffer) != VK_SUCCESS) return 0;

	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(device, buffer->buffer, &req);
	VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = find_memory_type(req.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if(vkAllocateMemory(device, &alloc, NULL, &buffer->memory) != VK_SUCCESS)
	{
		vkDestroyBuffer(device, buffer->buffer, NULL);
		return 0;
	}
	vkBindBufferMemory(device, buffer->buffer, buffer->memory, 0);
	vkMapMemory(device, buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->mapped);
	return 1;
}

static void destroy_buffer(GpuBuffer *buffer)
{
	if(buffer->buffer) vkDestroyBuffer(device, buffer->buffer, NULL);
	if(buffer->memory) vkFreeMemory(device, buffer->memory, NULL);
	memset(buffer, 0, sizeof(*buffer));
}

static void create_image(GpuImage *img, uint32_t width, uint32_t height, VkFormat format,
	VkImageUsageFlags usage, VkImageAspectFlags aspect, int force_alpha_one)
{
	memset(img, 0, sizeof(*img));
	img->width = width;
	img->height = height;
	img->aspect = aspect;
	img->layout = VK_IMAGE_LAYOUT_UNDEFINED;
	img->sampler = sampler_repeat;

	VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	info.imageType = VK_IMAGE_TYPE_2D;
	info.format = format;
	info.extent.width = width;
	info.extent.height = height;
	info.extent.depth = 1;
	info.mipLevels = 1;
	info.arrayLayers = 1;
	info.samples = VK_SAMPLE_COUNT_1_BIT;
	info.tiling = VK_IMAGE_TILING_OPTIMAL;
	info.usage = usage;
	info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VK_CHECK(vkCreateImage(device, &info, NULL, &img->image));

	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(device, img->image, &req);
	VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VK_CHECK(vkAllocateMemory(device, &alloc, NULL, &img->memory));
	VK_CHECK(vkBindImageMemory(device, img->image, img->memory, 0));

	VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	view_info.image = img->image;
	view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
	view_info.format = format;
	view_info.subresourceRange.aspectMask = aspect;
	view_info.subresourceRange.levelCount = 1;
	view_info.subresourceRange.layerCount = 1;
	VK_CHECK(vkCreateImageView(device, &view_info, NULL, &img->view));

	if(usage & VK_IMAGE_USAGE_SAMPLED_BIT)
	{
		if(force_alpha_one)
		{
			view_info.components.a = VK_COMPONENT_SWIZZLE_ONE;
			VK_CHECK(vkCreateImageView(device, &view_info, NULL, &img->sampled_view));
		}
		else img->sampled_view = img->view;
	}
}

static void destroy_image(GpuImage *img)
{
	if(img->sampled_view && img->sampled_view != img->view) vkDestroyImageView(device, img->sampled_view, NULL);
	if(img->view) vkDestroyImageView(device, img->view, NULL);
	if(img->image) vkDestroyImage(device, img->image, NULL);
	if(img->memory) vkFreeMemory(device, img->memory, NULL);
	memset(img, 0, sizeof(*img));
}

static void create_rendertarget_images(GpuRendertarget *rt)
{
	// Render targets replace OpenGL GL_RGB rectangle textures: alpha reads
	// as 1 and lookups clamp at the edges.
	create_image(&rt->color, screen_size[0], screen_size[1], COLOR_FORMAT,
		VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 1);
	rt->color.sampler = sampler_clamp;
	create_image(&rt->depth, screen_size[0], screen_size[1], DEPTH_FORMAT,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 0);
}

static void transition_image(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
	VkImageLayout old_layout, VkImageLayout new_layout)
{
	// Coarse but simple synchronisation: GLMaze issues only a handful of
	// barriers per frame.
	VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.oldLayout = old_layout;
	barrier.newLayout = new_layout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = aspect;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		0, 0, NULL, 0, NULL, 1, &barrier);
}

static VkCommandBuffer begin_one_time_commands()
{
	VkCommandBufferAllocateInfo alloc = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	alloc.commandPool = command_pool;
	alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc.commandBufferCount = 1;
	VkCommandBuffer cmd;
	VK_CHECK(vkAllocateCommandBuffers(device, &alloc, &cmd));
	VkCommandBufferBeginInfo begin_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VK_CHECK(vkBeginCommandBuffer(cmd, &begin_info));
	return cmd;
}

static void end_one_time_commands(VkCommandBuffer cmd)
{
	VK_CHECK(vkEndCommandBuffer(cmd));
	VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &cmd;
	VK_CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
	VK_CHECK(vkQueueWaitIdle(queue));
	vkFreeCommandBuffers(device, command_pool, 1, &cmd);
}

static Texture create_texture(int width, int height, const unsigned char *rgba)
{
	unsigned int i;
	for(i=0; i<MAX_TEXTURES; i++) if(!textures[i].used) break;
	if(i == MAX_TEXTURES)
	{
		printf("Too many textures\n");
		fatal();
	}
	GpuImage *img = &textures[i];
	create_image(img, width, height, VK_FORMAT_R8G8B8A8_UNORM,
		VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 0);

	GpuBuffer staging;
	VkDeviceSize size = (VkDeviceSize)width * height * 4;
	if(!create_buffer(&staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) fatal();
	memcpy(staging.mapped, rgba, size);

	VkCommandBuffer cmd = begin_one_time_commands();
	transition_image(cmd, img->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy region = {0};
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent.width = width;
	region.imageExtent.height = height;
	region.imageExtent.depth = 1;
	vkCmdCopyBufferToImage(cmd, staging.buffer, img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
	transition_image(cmd, img->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	end_one_time_commands(cmd);
	destroy_buffer(&staging);

	img->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	img->used = 1;
	return i+1;
}

static unsigned char to_byte(float v)
{
	if(v <= 0.0f) return 0;
	if(v >= 1.0f) return 255;
	return (unsigned char)(v*255.0f + 0.5f);
}

static Texture generate_noise_texture()
{
	const int size = 256;
	float *texture_data = malloc(sizeof(float) * size * size * 4);
	noise_generate_texture2d_channel(4, size, size, 4, texture_data);
	noise_generate_texture2d_channel(8, size, size, 4, texture_data+1);
	noise_generate_texture2d_channel(16, size, size, 4, texture_data+2);
	noise_generate_texture2d_channel(32, size, size, 4, texture_data+3);

	unsigned char *bytes = malloc(size * size * 4);
	int i;
	for(i=0; i<size*size*4; i++) bytes[i] = to_byte(texture_data[i]);
	Texture texture = create_texture(size, size, bytes);

	free(bytes);
	free(texture_data);
	return texture;
}

static void calc_gauss_values()
{
	const float sigma = 4.0;
	int i;
	for(i=0; i<11; i++)
	{
		float x = i-5.0;
		gauss_values[i][0] = x;
		gauss_values[i][1] = (1.0/sqrtf(2.0*M_PI*sigma*sigma))*powf(M_E,-((x*x)/(2.0*sigma*sigma)));
	}
}

/* Shader file names from the OpenGL version (.glslv/.glslf), e.g. in
 * config.txt, are mapped to the Vulkan GLSL files (.vert/.frag). */
static VkShaderModule load_shader_module(const char *filename)
{
	char name[512];
	snprintf(name, sizeof(name), "%s", filename);
	size_t len = strlen(name);
	if(len > 6 && strcmp(name+len-6, ".glslv") == 0) strcpy(name+len-6, ".vert");
	else if(len > 6 && strcmp(name+len-6, ".glslf") == 0) strcpy(name+len-6, ".frag");

	size_t size = 0;
	uint32_t *spirv = shader_load_spirv(name, &size);
	if(!spirv) return VK_NULL_HANDLE;

	VkShaderModuleCreateInfo info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	info.codeSize = size;
	info.pCode = spirv;
	VkShaderModule module = VK_NULL_HANDLE;
	if(vkCreateShaderModule(device, &info, NULL, &module) != VK_SUCCESS) printf("Could not create shader module for %s\n", name);
	free(spirv);
	return module;
}

static VkPipeline get_pipeline(Program program, unsigned int vertex_format)
{
	VkFormat color_format = current_target_is_window ? swapchain_format : COLOR_FORMAT;
	unsigned int i;
	for(i=0; i<pipelines_count; i++)
	{
		PipelineEntry *e = &pipelines[i];
		if(e->program == program && e->vertex_format == vertex_format &&
			e->depth_write == depth_write && e->color_format == color_format) return e->pipeline;
	}
	if(pipelines_count == MAX_PIPELINES)
	{
		printf("Too many pipelines\n");
		return VK_NULL_HANDLE;
	}
	if(!program || !programs[program-1].used) return VK_NULL_HANDLE;

	VkPipelineShaderStageCreateInfo stages[2] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = programs[program-1].vertex;
	stages[0].pName = "main";
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = programs[program-1].fragment;
	stages[1].pName = "main";

	// Interleaved vertex layout from mesh.c: position, normal, texcoord
	VkVertexInputAttributeDescription attributes[3];
	uint32_t attribute_count = 0, offset = 0;
	if(vertex_format & VERTEX_POSITION)
	{
		VkVertexInputAttributeDescription a = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offset};
		attributes[attribute_count++] = a;
		offset += 3*sizeof(float);
	}
	if(vertex_format & VERTEX_NORMAL)
	{
		VkVertexInputAttributeDescription a = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offset};
		attributes[attribute_count++] = a;
		offset += 3*sizeof(float);
	}
	if(vertex_format & VERTEX_TEXCOORD)
	{
		VkVertexInputAttributeDescription a = {2, 0, VK_FORMAT_R32G32_SFLOAT, offset};
		attributes[attribute_count++] = a;
		offset += 2*sizeof(float);
	}
	VkVertexInputBindingDescription binding = {0, offset, VK_VERTEX_INPUT_RATE_VERTEX};

	VkPipelineVertexInputStateCreateInfo vertex_input = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vertex_input.vertexBindingDescriptionCount = 1;
	vertex_input.pVertexBindingDescriptions = &binding;
	vertex_input.vertexAttributeDescriptionCount = attribute_count;
	vertex_input.pVertexAttributeDescriptions = attributes;

	VkPipelineInputAssemblyStateCreateInfo input_assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;

	// Same defaults as the OpenGL renderer: no culling, CCW front faces
	VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_NONE;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo multisample = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = VK_TRUE;
	depth.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
	depth.depthCompareOp = VK_COMPARE_OP_LESS;

	VkPipelineColorBlendAttachmentState blend_attachment = {0};
	blend_attachment.blendEnable = VK_TRUE;
	blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
	blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
		VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	blend.attachmentCount = 1;
	blend.pAttachments = &blend_attachment;

	VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dynamic.dynamicStateCount = 2;
	dynamic.pDynamicStates = dynamic_states;

	VkPipelineRenderingCreateInfo rendering = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachmentFormats = &color_format;
	rendering.depthAttachmentFormat = DEPTH_FORMAT;

	VkGraphicsPipelineCreateInfo info = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	info.pNext = &rendering;
	info.stageCount = 2;
	info.pStages = stages;
	info.pVertexInputState = &vertex_input;
	info.pInputAssemblyState = &input_assembly;
	info.pViewportState = &viewport;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &multisample;
	info.pDepthStencilState = &depth;
	info.pColorBlendState = &blend;
	info.pDynamicState = &dynamic;
	info.layout = pipeline_layout;

	VkPipeline pipeline;
	if(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, NULL, &pipeline) != VK_SUCCESS)
	{
		printf("Could not create pipeline\n");
		return VK_NULL_HANDLE;
	}

	PipelineEntry *e = &pipelines[pipelines_count++];
	e->program = program;
	e->vertex_format = vertex_format;
	e->depth_write = depth_write;
	e->color_format = color_format;
	e->pipeline = pipeline;
	return pipeline;
}

/* ------------------------------------------------------------------------
 * Render passes
 * --------------------------------------------------------------------- */

static GpuImage *current_color_image()
{
	return current_target_is_window ? NULL : &current_target->color;
}

static GpuImage *current_depth_image()
{
	return current_target_is_window ? &window_depth : &current_target->depth;
}

static void begin_rendering_if_needed()
{
	if(rendering_active || !frame_active) return;
	VkCommandBuffer cmd = frames[frame_index].cmd;

	VkImageView color_view;
	uint32_t width, height;
	if(current_target_is_window)
	{
		if(swapchain_layouts[image_index] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			transition_image(cmd, swapchain_images[image_index], VK_IMAGE_ASPECT_COLOR_BIT,
				swapchain_layouts[image_index], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			swapchain_layouts[image_index] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}
		color_view = swapchain_views[image_index];
		width = swapchain_extent.width;
		height = swapchain_extent.height;
	}
	else
	{
		GpuImage *color = &current_target->color;
		if(color->layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			transition_image(cmd, color->image, VK_IMAGE_ASPECT_COLOR_BIT, color->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			color->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}
		color_view = color->view;
		width = color->width;
		height = color->height;
	}

	GpuImage *depth = current_depth_image();
	if(depth->layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL)
	{
		transition_image(cmd, depth->image, VK_IMAGE_ASPECT_DEPTH_BIT, depth->layout, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
		depth->layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
	}

	VkRenderingAttachmentInfo color_attachment = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	color_attachment.imageView = color_view;
	color_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color_attachment.loadOp = pending_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	// clear color: (0,0,0,0) as in the OpenGL renderer

	VkRenderingAttachmentInfo depth_attachment = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	depth_attachment.imageView = depth->view;
	depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
	depth_attachment.loadOp = pending_clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depth_attachment.clearValue.depthStencil.depth = 1.0f;

	VkRenderingInfo info = {VK_STRUCTURE_TYPE_RENDERING_INFO};
	info.renderArea.extent.width = width;
	info.renderArea.extent.height = height;
	info.layerCount = 1;
	info.colorAttachmentCount = 1;
	info.pColorAttachments = &color_attachment;
	info.pDepthAttachment = &depth_attachment;
	vkCmdBeginRendering(cmd, &info);

	pending_clear = 0;
	rendering_active = 1;
	apply_viewport();
}

static void end_rendering()
{
	if(!rendering_active) return;
	vkCmdEndRendering(frames[frame_index].cmd);
	rendering_active = 0;
}

// OpenGL clears immediately; here a clear waits for the first draw. If the
// target changes before anything is drawn, do the clear now.
static void flush_pending_clear()
{
	if(!pending_clear || !frame_active) return;
	begin_rendering_if_needed();
	end_rendering();
}

static void apply_viewport()
{
	if(!rendering_active) return;
	VkCommandBuffer cmd = frames[frame_index].cmd;
	uint32_t target_height = current_target_is_window ? swapchain_extent.height : current_target->color.height;
	uint32_t target_width = current_target_is_window ? swapchain_extent.width : current_target->color.width;

	// Bottom-left origin and negative height: same orientation as OpenGL
	VkViewport vp;
	vp.x = (float)viewport_position[0];
	vp.y = (float)((int)target_height - viewport_position[1]);
	vp.width = (float)viewport_size[0];
	vp.height = -(float)viewport_size[1];
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;
	vkCmdSetViewport(cmd, 0, 1, &vp);

	VkRect2D scissor = {{0, 0}, {target_width, target_height}};
	vkCmdSetScissor(cmd, 0, 1, &scissor);
}

static void set_viewport(int posx, int posy, int sizex, int sizey)
{
	viewport_position[0] = posx;
	viewport_position[1] = posy;
	viewport_size[0] = sizex;
	viewport_size[1] = sizey;
	apply_viewport();
}

static void write_screenshot(GpuBuffer *readback, uint32_t width, uint32_t height)
{
	char filename[1024];
	int index;
	for(index=0;;index++)
	{
		sprintf(filename, "Screenshot%d.jpg", index);
		char *filename_dir = file_output(filename);
		strcpy(filename, filename_dir);
		FILE *f;
		if((f = fopen(filename, "r")) == NULL) break;
		else fclose(f);
	}

	int bgra = swapchain_format == VK_FORMAT_B8G8R8A8_UNORM || swapchain_format == VK_FORMAT_B8G8R8A8_SRGB;
	unsigned char *src = readback->mapped;
	unsigned char *rgb = malloc(width * height * 3);
	uint32_t i;
	for(i=0; i<width*height; i++)
	{
		rgb[i*3+0] = src[i*4 + (bgra ? 2 : 0)];
		rgb[i*3+1] = src[i*4 + 1];
		rgb[i*3+2] = src[i*4 + (bgra ? 0 : 2)];
	}
	stbi_write_jpg(filename, width, height, 3, rgb, 90);
	free(rgb);
	printf("Saved %s\n", filename);
}

static void handle_keypress(SDL_Keycode key)
{
	if(key == SDLK_F5) drawer_write_glinfo();
	else if(key == SDLK_F12) drawer_screenshot();
	unsigned int i;
	for(i=0; i<pp_passes_count; i++)
	{
		struct PostProcessPass *p = &pp_passes[i];
		if(p->key == key) p->enabled ^= 1;
	}
}
