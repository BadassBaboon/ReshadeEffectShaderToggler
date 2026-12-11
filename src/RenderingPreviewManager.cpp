#include "RenderingPreviewManager.h"
#include "DiagnosticLog.h"
#include "RenderingManager.h"
#include "StateTracking.h"
#include "Util.h"
#include "resource.h"
#include <d3d12.h>
#include <string>

using namespace Rendering;
using namespace ShaderToggler;
using namespace reshade::api;
using namespace std;

RenderingPreviewManager::RenderingPreviewManager(AddonImGui::AddonUIData& data, ResourceManager& rManager, RenderingShaderManager& shManager)
  : uiData(data)
  , resourceManager(rManager)
  , shaderManager(shManager) {}

RenderingPreviewManager::~RenderingPreviewManager() {}

void RenderingPreviewManager::RecordVulkanHuntedTarget(command_list* cmd_list, uint32_t stageIndex, uint32_t shaderHash) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr || cmd_list->get_device()->get_api() != device_api::vulkan)
        return;

    device* device = cmd_list->get_device();
    DeviceDataContainer& deviceData = (*device->get_private_data<DeviceDataContainer>());

    if (deviceData.current_runtime == nullptr || uiData.GetToggleGroupIdShaderEditing() < 0)
        return;

    unique_lock lock(deviceData.binding_mutex);
    HuntPreview& preview = deviceData.huntPreview;
    if (preview.vulkan_capture_pending)
        return;

    auto groupIt = uiData.GetToggleGroups().find(uiData.GetToggleGroupIdShaderEditing());
    if (groupIt == uiData.GetToggleGroups().end())
        return;

    ToggleGroup& group = groupIt->second;
    if (group.isRetired())
        return;

    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    const uint64_t previewAction = MATCH_PREVIEW_PS << stageIndex;

    const ResourceViewData activeTarget =
      RenderingManager::GetCurrentResourceView(cmd_list, deviceData, &group, commandListData, stageIndex, previewAction);

    if (activeTarget.resource == 0) {
        preview.status = "Preview unavailable: no render target resolved for hunted draw";
        preview.target = resource{ 0 };
        preview.matched = false;
        return;
    }

    const resource_desc desc = device->get_resource_desc(activeTarget.resource);

    preview.target = activeTarget.resource;
    preview.target_desc = desc;
    preview.format = desc.texture.format;
    preview.view_format = activeTarget.format != format::unknown ? activeTarget.format : desc.texture.format;
    preview.width = desc.texture.width;
    preview.height = desc.texture.height;
    preview.hunted_shader_hash = shaderHash;
    preview.hunted_stage = stageIndex;
    preview.vulkan_command_list = cmd_list;
    preview.vulkan_capture_pending = true;
    deviceData.vulkanPreviewWorkPending.store(true, std::memory_order_release);
    preview.matched = false;
    preview.status = "Waiting for safe Vulkan preview boundary...";

    if (!resourceManager.IsCompatibleWithPreviewFormat(device, activeTarget.resource, preview.view_format))
        preview.recreate_preview = true;

    // Track explicit resource barriers between the suppressed draw and the next
    // render-pass boundary so the preview copy can restore the best-known usage.
    (*cmd_list->get_private_data<state_tracking>()).start_resource_barrier_tracking(activeTarget.resource, resource_usage::render_target);
}

void RenderingPreviewManager::CaptureDeferredVulkanPreview(command_list* cmd_list) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr || cmd_list->get_device()->get_api() != device_api::vulkan)
        return;

    device* device = cmd_list->get_device();
    DeviceDataContainer& deviceData = (*device->get_private_data<DeviceDataContainer>());
    unique_lock lock(deviceData.binding_mutex);
    HuntPreview& preview = deviceData.huntPreview;

    if (!preview.vulkan_capture_pending || preview.target == 0 || preview.vulkan_command_list != cmd_list)
        return;

    // Consume the pending capture exactly once. If preview resources still need to
    // be recreated, CheckPreview does that at present and the next frame retries.
    preview.vulkan_capture_pending = false;
    deviceData.vulkanPreviewWorkPending.store(false, std::memory_order_release);

    state_tracking& trackedState = (*cmd_list->get_private_data<state_tracking>());
    resource_usage sourceUsage = trackedState.stop_resource_barrier_tracking(preview.target);
    if (sourceUsage == resource_usage::undefined)
        return; // The owning command list was reset or replaced.

    const resource_desc desc = device->get_resource_desc(preview.target);

    if (desc.texture.samples != 1) {
        preview.status = "Preview unavailable: multisampled target";
        return;
    }

    if (static_cast<uint32_t>(desc.usage & resource_usage::copy_source) == 0) {
        preview.status = "Preview unavailable: target lacks transfer-source usage";
        return;
    }

    if (!device->check_format_support(desc.texture.format, resource_usage::copy_source)) {
        preview.status = "Preview unavailable: format cannot be copied";
        return;
    }

    if (!resourceManager.IsCompatibleWithPreviewFormat(device, preview.target, preview.view_format)) {
        preview.recreate_preview = true;
        preview.status = "Preparing Vulkan preview resource...";
        return;
    }

    resource previewPong = resource{ 0 };
    resource_view previewSrv = resource_view{ 0 };
    resourceManager.SetPongPreviewHandles(device, &previewPong, nullptr, &previewSrv);

    if (previewPong == 0 || previewSrv == 0) {
        preview.recreate_preview = true;
        preview.status = "Preparing Vulkan preview resource...";
        return;
    }

    if (sourceUsage != resource_usage::copy_source)
        cmd_list->barrier(preview.target, sourceUsage, resource_usage::copy_source);

    cmd_list->barrier(previewPong, resource_usage::shader_resource, resource_usage::copy_dest);
    cmd_list->copy_texture_region(preview.target, 0, nullptr, previewPong, 0, nullptr);
    cmd_list->barrier(previewPong, resource_usage::copy_dest, resource_usage::shader_resource);

    if (sourceUsage != resource_usage::copy_source)
        cmd_list->barrier(preview.target, resource_usage::copy_source, sourceUsage);

    preview.matched = true;
    preview.status = "Captured at safe Vulkan render-pass boundary";
}

void RenderingPreviewManager::UpdatePreview(command_list* cmd_list, uint64_t callLocation, uint64_t invocation) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr) {
        return;
    }

    device* device = cmd_list->get_device();
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    DeviceDataContainer& deviceData = (*device->get_private_data<DeviceDataContainer>());

    unique_lock lock(deviceData.binding_mutex);
    // Remove call location from queue
    commandListData.commandQueue &= ~(invocation << (callLocation * MATCH_DELIMITER));

    if (deviceData.current_runtime == nullptr || uiData.GetToggleGroupIdShaderEditing() < 0) {
        return;
    }

    RuntimeDataContainer& runtimeData = (*deviceData.current_runtime->get_private_data<RuntimeDataContainer>());

    auto& groups = uiData.GetToggleGroups();
    auto groupIt = groups.find(uiData.GetToggleGroupIdShaderEditing());
    if (groupIt == groups.end()) {
        return;
    }

    ToggleGroup& group = groupIt->second;

    if (group.isRetired()) {
        return;
    }

    // Set views during draw call since we can be sure the correct ones are bound at that point
    if (!callLocation && deviceData.huntPreview.target == 0) {
        ResourceViewData active_target;

        if (invocation & MATCH_PREVIEW_PS) {
            active_target = RenderingManager::GetCurrentResourceView(cmd_list, deviceData, &group, commandListData, 0, invocation & MATCH_PREVIEW_PS);
        } else if (invocation & MATCH_PREVIEW_VS) {
            active_target = RenderingManager::GetCurrentResourceView(cmd_list, deviceData, &group, commandListData, 1, invocation & MATCH_PREVIEW_VS);
        } else if (invocation & MATCH_PREVIEW_CS) {
            active_target = RenderingManager::GetCurrentResourceView(cmd_list, deviceData, &group, commandListData, 2, invocation & MATCH_PREVIEW_CS);
        }

        if (active_target.resource != 0) {
            resource_desc desc = device->get_resource_desc(active_target.resource);

            // Bail BEFORE engaging the preview system for targets we can't safely copy (HDR/float
            // back/scene buffers, MSAA, non-2D). Skipping only the copy wasn't enough - capturing
            // the target and recreating preview buffers for it also hangs the GPU. Don't even set
            // huntPreview.target, so nothing downstream touches the resource. The shader can still
            // be cycled to and marked; only the thumbnail is unavailable.
            // The HDR/FP16 live-buffer TDR hang is a DX12/Vulkan problem; DX9/10/11 copy those fine.
            // So only restrict the FORMAT on explicit-barrier APIs; the samples/non-2D restriction is
            // universal (an MSAA / non-2D copy is invalid everywhere). This keeps HDR previews working
            // on GTA5 Legacy (DX11) while preventing the hang on RDR1 / GTA5 Enhanced (DX12).
            const bool strict_copy = (device->get_api() == device_api::d3d12 || device->get_api() == device_api::vulkan);
            const reshade::api::format cap_typeless = format_to_typeless(desc.texture.format);
            const bool cap_copyable = !strict_copy ||
                                      cap_typeless == reshade::api::format::r8g8b8a8_typeless ||
                                      cap_typeless == reshade::api::format::b8g8r8a8_typeless;
            if (desc.texture.samples > 1 || desc.type != resource_type::texture_2d || !cap_copyable) {
                // This capture attempt runs every frame while hunting; throttle the log to once per
                // distinct format so an HDR shader you're parked on doesn't flood ReShade.log.
                static reshade::api::format s_last_skip_format = reshade::api::format::unknown;
                if (RestDiag::Enabled() && desc.texture.format != s_last_skip_format) {
                    s_last_skip_format = desc.texture.format;
                    reshade::log::message(reshade::log::level::warning,
                        ("[REST] Preview not engaged (unsafe target): samples=" + std::to_string(desc.texture.samples) +
                         " type=" + std::to_string(static_cast<uint32_t>(desc.type)) +
                         " format=" + std::to_string(static_cast<uint32_t>(desc.texture.format)) +
                         " - shader can still be marked.").c_str());
                }
                return;
            }
            // Seed barrier tracking with the resource's state at this draw call (it's bound as a
            // render target here). on_barrier() then follows any transitions the game makes before
            // we copy it, so we know its REAL state at copy time (e.g. HDR buffers get moved to
            // shader_resource for post-processing - assuming render_target there hangs the device).
            (*cmd_list->get_private_data<state_tracking>()).start_resource_barrier_tracking(active_target.resource, resource_usage::render_target);

            deviceData.huntPreview.target = active_target.resource;
            deviceData.huntPreview.target_desc = desc;
            deviceData.huntPreview.format = desc.texture.format;
            deviceData.huntPreview.view_format = active_target.format;
            deviceData.huntPreview.width = desc.texture.width;
            deviceData.huntPreview.height = desc.texture.height;

            // Log each distinct captured target once (this runs every frame while hunting).
            static uint32_t s_last_width = 0;
            static uint32_t s_last_height = 0;
            static reshade::api::format s_last_format = reshade::api::format::unknown;
            if (desc.texture.width != s_last_width || desc.texture.height != s_last_height || desc.texture.format != s_last_format) {
                s_last_width = desc.texture.width;
                s_last_height = desc.texture.height;
                s_last_format = desc.texture.format;
                if (RestDiag::Enabled())
                reshade::log::message(reshade::log::level::debug,
                    ("[REST] Preview target captured: " + std::to_string(desc.texture.width) + "x" + std::to_string(desc.texture.height) +
                     " samples=" + std::to_string(desc.texture.samples) +
                     " type=" + std::to_string(static_cast<uint32_t>(desc.type)) +
                     " format=" + std::to_string(static_cast<uint32_t>(desc.texture.format))).c_str());
            }
        } else {
            return;
        }
    }

    if (deviceData.huntPreview.target == 0 ||
        !(!callLocation && !deviceData.huntPreview.target_invocation_location || callLocation & deviceData.huntPreview.target_invocation_location)) {
        return;
    }

    if (group.getId() == uiData.GetToggleGroupIdShaderEditing() && !deviceData.huntPreview.matched) {
        resource rs = deviceData.huntPreview.target;
        // Real current state of the source on this command list. If unknown (capture happened on a
        // different command list, or no barrier was tracked), we can't safely transition+copy it,
        // so skip the preview rather than guess a state and hang the device.
        const resource_usage rs_usage = (*cmd_list->get_private_data<state_tracking>()).stop_resource_barrier_tracking(rs);
        if (rs_usage == resource_usage::undefined) {
            RestDiag::Log("preview skipped: source state unknown on this command list (can't safely copy)");
            deviceData.huntPreview.matched = true;
            return;
        }

        if (!resourceManager.IsCompatibleWithPreviewFormat(device, rs, deviceData.huntPreview.view_format)) {
            deviceData.huntPreview.recreate_preview = true;
        } else {
            bool supportsAlphaClear = device->get_api() == device_api::d3d9 || device->get_api() == device_api::d3d10 ||
                                      device->get_api() == device_api::d3d11 || device->get_api() == device_api::d3d12;

            // Whether this API needs explicit resource barriers around the copy (DX12 / Vulkan).
            // DX9/10/11 do implicit transitions, so we copy without barriers there (matches upstream).
            const bool strict_copy = (device->get_api() == device_api::d3d12 || device->get_api() == device_api::vulkan);

            resource previewResPing = resource{ 0 };
            resource previewResPong = resource{ 0 };
            resource_view preview_pong_rtv = resource_view{ 0 };
            resource_view preview_ping_srv = resource_view{ 0 };

            resourceManager.SetPingPreviewHandles(device, &previewResPing, nullptr, &preview_ping_srv);
            resourceManager.SetPongPreviewHandles(device, &previewResPong, &preview_pong_rtv, nullptr);

            // The source is transitioned from its REAL current state (rs_usage, from barrier
            // tracking) to copy_source and back; the preview resources are in shader_resource state.
            const resource_usage RT = resource_usage::render_target;
            const resource_usage SR = resource_usage::shader_resource;
            const resource_usage CS = resource_usage::copy_source;
            const resource_usage CD = resource_usage::copy_dest;

            // Both paths: copy source -> ping (matched source format), then render ping -> pong
            // (always R8G8B8A8) through the fixed-format copy shader. This keeps the bound RTV's
            // format equal to the pipeline's declared format for ANY source format (incl. HDR),
            // which is what stops the format=10 device removal. ImGui displays pong.
            if (previewResPing != 0 && previewResPong != 0 && preview_ping_srv != 0 && preview_pong_rtv != 0) {
                // source -> ping. On DX12/Vulkan, barrier from the source's real state (rs_usage) to
                // copy_source and back; on DX9/10/11 the runtime does these implicitly, so we omit them.
                std::vector<reshade::api::resource_view> bound_rtvs;
                reshade::api::resource_view bound_dsv = {0};

                if (strict_copy) {
                    bound_rtvs = (*cmd_list->get_private_data<state_tracking>()).render_targets;
                    bound_dsv = (*cmd_list->get_private_data<state_tracking>()).depth_stencil;
                    // Unbind render targets so we can safely transition them without DX12 validation errors
                    cmd_list->bind_render_targets_and_depth_stencil(0, nullptr, { 0 });
                    if (rs_usage != CS) {
                        const resource res2[2] = { rs, previewResPing };
                        const resource_usage before[2] = { rs_usage, SR };
                        const resource_usage during[2] = { CS, CD };
                        cmd_list->barrier(2, res2, before, during);
                    } else {
                        cmd_list->barrier(previewResPing, SR, CD);
                    }
                }
                
                cmd_list->copy_resource(rs, previewResPing);
                
                if (strict_copy) {
                    if (rs_usage != CS) {
                        const resource res2[2] = { rs, previewResPing };
                        const resource_usage during[2] = { CS, CD };
                        const resource_usage before[2] = { rs_usage, SR };
                        cmd_list->barrier(2, res2, during, before); // src back to rs_usage, ping back to SR
                    } else {
                        cmd_list->barrier(previewResPing, CD, SR);
                    }
                    // Rebind
                    cmd_list->bind_render_targets_and_depth_stencil(static_cast<uint32_t>(bound_rtvs.size()), bound_rtvs.data(), bound_dsv);
                }

                // pong: shader_resource -> render_target for the copy-shader output and any post-copy
                // preview techniques (flip/tonemap), then transition back to shader_resource for ImGui.
                resource_usage pong_from = SR, pong_to = RT;
                if (strict_copy) cmd_list->barrier(1, &previewResPong, &pong_from, &pong_to);
                if (group.getClearPreviewAlpha() && supportsAlphaClear) {
                    shaderManager.CopyResourceMaskAlpha(cmd_list, preview_ping_srv, preview_pong_rtv, deviceData.huntPreview.width, deviceData.huntPreview.height);
                } else {
                    shaderManager.CopyResource(cmd_list, preview_ping_srv, preview_pong_rtv, deviceData.huntPreview.width, deviceData.huntPreview.height);
                }

                bool renderedPreviewEffect = false;
                {
                    shared_lock techLock(runtimeData.technique_mutex);
                    if (group.getFlipBuffer() && runtimeData.specialEffects[REST_FLIP].technique != 0) {
                        deviceData.current_runtime->render_technique(runtimeData.specialEffects[REST_FLIP].technique, cmd_list, preview_pong_rtv, preview_pong_rtv);
                        renderedPreviewEffect = true;
                    }

                    if (group.getToneMap() && runtimeData.specialEffects[REST_TONEMAP_TO_SDR].technique != 0) {
                        deviceData.current_runtime->render_technique(
                          runtimeData.specialEffects[REST_TONEMAP_TO_SDR].technique, cmd_list, preview_pong_rtv, preview_pong_rtv);
                        renderedPreviewEffect = true;
                    }
                }

                if (strict_copy) cmd_list->barrier(1, &previewResPong, &pong_to, &pong_from);
                if (renderedPreviewEffect) {
                    (*cmd_list->get_private_data<state_tracking>()).apply(cmd_list);
                }
            }
        }

        deviceData.huntPreview.matched = true;
    }
}