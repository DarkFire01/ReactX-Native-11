/*
 * The SPIR-V, GLSL and MSL back ends are not built into ReactX. d3dcompiler only targets
 * DXBC and SM1 to SM3 bytecode, and spirv.c needs the Vulkan SPIR-V headers.
 */

#include "vkd3d_shader_private.h"

int glsl_compile(struct vsir_program *program, uint64_t config_flags,
        const struct vkd3d_shader_scan_combined_resource_sampler_info *combined_sampler_info,
        const struct vkd3d_shader_compile_info *compile_info,
        struct vkd3d_shader_code *out, struct vkd3d_shader_message_context *message_context)
{
    return VKD3D_ERROR_NOT_IMPLEMENTED;
}

int spirv_compile(struct vsir_program *program, uint64_t config_flags,
        const struct vkd3d_shader_compile_info *compile_info,
        struct vkd3d_shader_code *out, struct vkd3d_shader_message_context *message_context)
{
    return VKD3D_ERROR_NOT_IMPLEMENTED;
}

int msl_compile(struct vsir_program *program, uint64_t config_flags,
        const struct vkd3d_shader_compile_info *compile_info, struct vkd3d_shader_code *out,
        struct vkd3d_shader_message_context *message_context)
{
    return VKD3D_ERROR_NOT_IMPLEMENTED;
}
