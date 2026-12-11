#include "ToggleGroupResourceManager.h"
#include "DiagnosticLog.h"
#include "RenderingManager.h"

using namespace Rendering;
using namespace reshade::api;
using namespace std;
using namespace ShaderToggler;

static bool isValidRenderTarget(reshade::api::format format) {
    switch (format) {
        case reshade::api::format::r1_unorm:
        case reshade::api::format::l8_unorm:
        case reshade::api::format::a8_unorm:
        case reshade::api::format::r8_typeless:
        case reshade::api::format::r8_uint:
        case reshade::api::format::r8_sint:
        case reshade::api::format::r8_unorm:
        case reshade::api::format::r8_snorm:
        case reshade::api::format::l8a8_unorm:
        case reshade::api::format::r8g8_typeless:
        case reshade::api::format::r8g8_uint:
        case reshade::api::format::r8g8_sint:
        case reshade::api::format::r8g8_unorm:
        case reshade::api::format::r8g8_snorm:
        case reshade::api::format::r8g8b8a8_typeless:
        case reshade::api::format::r8g8b8a8_uint:
        case reshade::api::format::r8g8b8a8_sint:
        case reshade::api::format::r8g8b8a8_unorm:
        case reshade::api::format::r8g8b8a8_unorm_srgb:
        case reshade::api::format::r8g8b8a8_snorm:
        case reshade::api::format::r8g8b8x8_unorm:
        case reshade::api::format::r8g8b8x8_unorm_srgb:
        case reshade::api::format::b8g8r8a8_typeless:
        case reshade::api::format::b8g8r8a8_unorm:
        case reshade::api::format::b8g8r8a8_unorm_srgb:
        case reshade::api::format::b8g8r8x8_typeless:
        case reshade::api::format::b8g8r8x8_unorm:
        case reshade::api::format::b8g8r8x8_unorm_srgb:
        case reshade::api::format::r10g10b10a2_typeless:
        case reshade::api::format::r10g10b10a2_uint:
        case reshade::api::format::r10g10b10a2_unorm:
        case reshade::api::format::r10g10b10a2_xr_bias:
        case reshade::api::format::b10g10r10a2_typeless:
        case reshade::api::format::b10g10r10a2_uint:
        case reshade::api::format::b10g10r10a2_unorm:
        case reshade::api::format::l16_unorm:
        case reshade::api::format::r16_typeless:
        case reshade::api::format::r16_uint:
        case reshade::api::format::r16_sint:
        case reshade::api::format::r16_unorm:
        case reshade::api::format::r16_snorm:
        case reshade::api::format::r16_float:
        case reshade::api::format::l16a16_unorm:
        case reshade::api::format::r16g16_typeless:
        case reshade::api::format::r16g16_uint:
        case reshade::api::format::r16g16_sint:
        case reshade::api::format::r16g16_unorm:
        case reshade::api::format::r16g16_snorm:
        case reshade::api::format::r16g16_float:
        case reshade::api::format::r16g16b16a16_typeless:
        case reshade::api::format::r16g16b16a16_uint:
        case reshade::api::format::r16g16b16a16_sint:
        case reshade::api::format::r16g16b16a16_unorm:
        case reshade::api::format::r16g16b16a16_snorm:
        case reshade::api::format::r16g16b16a16_float:
        case reshade::api::format::r32_typeless:
        case reshade::api::format::r32_uint:
        case reshade::api::format::r32_sint:
        case reshade::api::format::r32_float:
        case reshade::api::format::r32g32_typeless:
        case reshade::api::format::r32g32_uint:
        case reshade::api::format::r32g32_sint:
        case reshade::api::format::r32g32_float:
        case reshade::api::format::r32g32b32_typeless:
        case reshade::api::format::r32g32b32_uint:
        case reshade::api::format::r32g32b32_sint:
        case reshade::api::format::r32g32b32_float:
        case reshade::api::format::r32g32b32a32_typeless:
        case reshade::api::format::r32g32b32a32_uint:
        case reshade::api::format::r32g32b32a32_sint:
        case reshade::api::format::r32g32b32a32_float:
        case reshade::api::format::r9g9b9e5:
        case reshade::api::format::r11g11b10_float:
        case reshade::api::format::b5g6r5_unorm:
        case reshade::api::format::b5g5r5a1_unorm:
        case reshade::api::format::b5g5r5x1_unorm:
        case reshade::api::format::b4g4r4a4_unorm:
        case reshade::api::format::a4b4g4r4_unorm:
            return true;
        default:
            return false;
    }

    return false;
}

void ToggleGroupResourceManager::ToggleGroupRemoved(reshade::api::effect_runtime* runtime, ShaderToggler::ToggleGroup* group) {
    runtime->get_command_queue()->wait_idle();

    for (uint32_t i = 0; i < GroupResourceTypeCount; i++) {
        GroupResource& resources = group->GetGroupResource(static_cast<GroupResourceType>(i));

        if (resources.owning) {
            DisposeGroupResources(runtime->get_device(), resources.res, resources.rtv, resources.rtv_srgb, resources.srv);
        }
    }
}

void ToggleGroupResourceManager::DisposeGroupResources(device* device, resource& res, resource_view& rtv, resource_view& rtv_srgb, resource_view& srv) {
    if (srv != 0) {
        device->destroy_resource_view(srv);
    }

    if (rtv != 0) {
        device->destroy_resource_view(rtv);
    }

    if (rtv_srgb != 0) {
        device->destroy_resource_view(rtv_srgb);
    }

    if (res != 0) {
        device->destroy_resource(res);
    }

    res = resource{ 0 };
    srv = resource_view{ 0 };
    rtv = resource_view{ 0 };
    rtv_srgb = resource_view{ 0 };
}

void ToggleGroupResourceManager::DisposeGroupBuffers(reshade::api::device* device, std::unordered_map<int, ShaderToggler::ToggleGroup>& groups) {
    if (device == nullptr)
        return;

    for (auto& groupEntry : groups) {
        ShaderToggler::ToggleGroup& group = groupEntry.second;

        for (uint32_t i = 0; i < GroupResourceTypeCount; i++) {
            GroupResource& resources = group.GetGroupResource(static_cast<GroupResourceType>(i));

            resources.g_res.reset();

            if (resources.owning) {
                DisposeGroupResources(device, resources.res, resources.rtv, resources.rtv_srgb, resources.srv);
            }

            resources.state = GroupResourceState::RESOURCE_INVALID;
        }
    }
}

void ToggleGroupResourceManager::CheckGroupBuffers(reshade::api::effect_runtime* runtime, std::unordered_map<int, ShaderToggler::ToggleGroup>& groups) {
    if (runtime == nullptr || runtime->get_device() == nullptr)
        return;

    DeviceDataContainer& deviceData = (*runtime->get_device()->get_private_data<DeviceDataContainer>());
    unique_lock<shared_mutex> bLock(deviceData.binding_mutex);
    unique_lock<shared_mutex> rLock(deviceData.render_mutex);
    bool waitedIdle = false;
    auto waitIdleOnce = [&]() {
        if (!waitedIdle) {
            runtime->get_command_queue()->wait_idle();
            waitedIdle = true;
        }
    };

    for (auto& groupEntry : groups) {
        ShaderToggler::ToggleGroup& group = groupEntry.second;

        for (uint32_t i = 0; i < GroupResourceTypeCount; i++) {
            GroupResource& resources = group.GetGroupResource(static_cast<GroupResourceType>(i));

            if (!resources.owning)
                continue;

            // Dispose of buffers with the alpha preservation option disabled
            if (!resources.enabled()) {
                if (resources.res != 0 || resources.srv != 0 || resources.rtv != 0 || resources.rtv_srgb != 0) {
                    waitIdleOnce();
                    DisposeGroupResources(runtime->get_device(), resources.res, resources.rtv, resources.rtv_srgb, resources.srv);
                }
                continue;
            }

            // Skip buffers not marked for recreation
            if (resources.state != GroupResourceState::RESOURCE_INVALID)
                continue;

            if (resources.res != 0 || resources.srv != 0 || resources.rtv != 0 || resources.rtv_srgb != 0) {
                waitIdleOnce();
                DisposeGroupResources(runtime->get_device(), resources.res, resources.rtv, resources.rtv_srgb, resources.srv);
            }

            if (static_cast<GroupResourceType>(i) == GroupResourceType::RESOURCE_ALPHA ||
                static_cast<GroupResourceType>(i) == GroupResourceType::RESOURCE_BINDING ||
                static_cast<GroupResourceType>(i) == GroupResourceType::RESOURCE_NATIVE_STAGING) {
                resource_desc desc = resources.target_description;
                if (desc.texture.width == 0 || desc.texture.height == 0 || desc.texture.format == format::unknown) {
                    continue;
                }

                reshade::api::resource_usage res_usage = resource_usage::copy_dest | resource_usage::copy_source | resource_usage::shader_resource;

                bool validRT = isValidRenderTarget(resources.target_description.texture.format);
                if (validRT) {
                    res_usage |= resource_usage::render_target;
                }

                const bool vulkan = runtime->get_device()->get_api() == device_api::vulkan;
                const reshade::api::format groupFormat =
                  vulkan
                    ? (resources.view_format != format::unknown ? resources.view_format : format_to_default_typed(desc.texture.format, 0))
                    : format_to_typeless(desc.texture.format);
                resource_desc group_desc =
                  resource_desc(desc.texture.width, desc.texture.height, 1, 1, groupFormat, 1, memory_heap::default_, res_usage);

                const resource_usage initial_state =
                  static_cast<GroupResourceType>(i) == GroupResourceType::RESOURCE_NATIVE_STAGING ? resource_usage::render_target : resource_usage::copy_dest;

                if (!runtime->get_device()->create_resource(group_desc, nullptr, initial_state, &resources.res)) {
                    reshade::log::message(
                      reshade::log::level::error,
                      std::format("Failed to create group render target (group '{}', resource type {}, {}x{}, format {}).",
                                  group.getName(),
                                  i,
                                  desc.texture.width,
                                  desc.texture.height,
                                  static_cast<uint32_t>(groupFormat))
                        .c_str());
                }

                const reshade::api::format linearViewFormat =
                  vulkan
                    ? (resources.view_format != format::unknown ? resources.view_format : groupFormat)
                    : format_to_default_typed(resources.view_format, 0);

                if (validRT && resources.res != 0 &&
                    !runtime->get_device()->create_resource_view(
                      resources.res, resource_usage::shader_resource, resource_view_desc(linearViewFormat), &resources.srv)) {
                    reshade::log::message(reshade::log::level::error, "Failed to create group shader resource view!");
                }

                if (validRT && resources.res != 0 &&
                    !runtime->get_device()->create_resource_view(
                      resources.res, resource_usage::render_target, resource_view_desc(linearViewFormat), &resources.rtv)) {
                    reshade::log::message(reshade::log::level::error, "Failed to create group render target view!");
                }

                if (vulkan) {
                    // Vulkan images have a concrete format rather than D3D-style typeless
                    // storage. Reuse the compatible render-target view instead of asking
                    // for an alternate sRGB reinterpretation that may be illegal.
                    // Consumers fall back to rtv when the optional sRGB view is absent.
                    resources.rtv_srgb = {};
                } else if (validRT && resources.res != 0 &&
                           !runtime->get_device()->create_resource_view(resources.res,
                                                                        resource_usage::render_target,
                                                                        resource_view_desc(format_to_default_typed(resources.view_format, 1)),
                                                                        &resources.rtv_srgb)) {
                    reshade::log::message(reshade::log::level::error, "Failed to create group SRGB render target view!");
                }
            } else if (static_cast<GroupResourceType>(i) == GroupResourceType::RESOURCE_CONSTANTS_COPY) {
                if (!resources.target_description.buffer.size)
                    continue;
                if (!runtime->get_device()->create_resource(
                      resource_desc(resources.target_description.buffer.size, memory_heap::readback, resource_usage::copy_dest | resource_usage::copy_source),
                      nullptr,
                      resource_usage::copy_dest,
                      &resources.res)) {
                    reshade::log::message(reshade::log::level::error, "Failed to create group constant copy buffer!");
                }
            }

            RestDiag::Count(RestDiag::g_counters.groupBufferRecreations);
            RestDiag::Log("group '{}' buffer type {} (re)created: {}x{} {} res={}",
                          group.getName(), i,
                          resources.target_description.texture.width, resources.target_description.texture.height,
                          Rendering::RenderingManager::FormatName(resources.target_description.texture.format),
                          resources.res.handle);
            resources.state = GroupResourceState::RESOURCE_RECREATED;
        }
    }
}

void ToggleGroupResourceManager::SetGroupBufferHandles(ShaderToggler::ToggleGroup* group,
                                                       const GroupResourceType type,
                                                       reshade::api::resource* res,
                                                       reshade::api::resource_view* rtv,
                                                       reshade::api::resource_view* rtv_srgb,
                                                       reshade::api::resource_view* srv) {
    const GroupResource& resources = group->GetGroupResource(type);

    if (res != nullptr)
        *res = resources.res;
    if (rtv != nullptr)
        *rtv = resources.rtv;
    if (rtv_srgb != nullptr)
        *rtv_srgb = resources.rtv_srgb != 0 ? resources.rtv_srgb : resources.rtv;
    if (srv != nullptr)
        *srv = resources.srv;
}

bool ToggleGroupResourceManager::IsCompatibleWithGroupFormat(reshade::api::device* device,
                                                             const GroupResourceType type,
                                                             reshade::api::resource res,
                                                             ShaderToggler::ToggleGroup* group) {
    const GroupResource& resources = group->GetGroupResource(type);

    if (res == 0 || resources.res == 0)
        return false;

    resource_desc tdesc = device->get_resource_desc(res);
    resource_desc preview_desc = device->get_resource_desc(resources.res);

    if (type == GroupResourceType::RESOURCE_ALPHA || type == GroupResourceType::RESOURCE_BINDING || type == GroupResourceType::RESOURCE_NATIVE_STAGING) {
        if (format_to_typeless(tdesc.texture.format) == format_to_typeless(preview_desc.texture.format) && tdesc.texture.width == preview_desc.texture.width &&
            tdesc.texture.height == preview_desc.texture.height && tdesc.texture.levels == preview_desc.texture.levels) {
            return true;
        }
    } else if (type == GroupResourceType::RESOURCE_CONSTANTS_COPY) {
        if (tdesc.buffer.size == preview_desc.buffer.size) {
            return true;
        }
    }

    return false;
}