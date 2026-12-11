#include "RenderingManager.h"
#include "PipelinePrivateData.h"

using namespace Rendering;
using namespace ShaderToggler;
using namespace reshade::api;
using namespace std;

size_t RenderingManager::g_charBufferSize = CHAR_BUFFER_SIZE;
char RenderingManager::g_charBuffer[CHAR_BUFFER_SIZE];

std::string RenderingManager::FormatName(reshade::api::format value) {
    using reshade::api::format;
    switch (value) {
        case format::unknown: return "UNKNOWN";
        case format::r8_typeless: return "R8_TYPELESS";
        case format::r8_uint: return "R8_UINT";
        case format::r8_sint: return "R8_SINT";
        case format::r8_unorm: return "R8_UNORM";
        case format::r8_snorm: return "R8_SNORM";
        case format::r8g8_typeless: return "R8G8_TYPELESS";
        case format::r8g8_uint: return "R8G8_UINT";
        case format::r8g8_sint: return "R8G8_SINT";
        case format::r8g8_unorm: return "R8G8_UNORM";
        case format::r8g8_snorm: return "R8G8_SNORM";
        case format::r8g8b8a8_typeless: return "R8G8B8A8_TYPELESS";
        case format::r8g8b8a8_uint: return "R8G8B8A8_UINT";
        case format::r8g8b8a8_sint: return "R8G8B8A8_SINT";
        case format::r8g8b8a8_unorm: return "R8G8B8A8_UNORM";
        case format::r8g8b8a8_unorm_srgb: return "R8G8B8A8_UNORM_SRGB";
        case format::r8g8b8a8_snorm: return "R8G8B8A8_SNORM";
        case format::b8g8r8a8_typeless: return "B8G8R8A8_TYPELESS";
        case format::b8g8r8a8_unorm: return "B8G8R8A8_UNORM";
        case format::b8g8r8a8_unorm_srgb: return "B8G8R8A8_UNORM_SRGB";
        case format::b8g8r8x8_typeless: return "B8G8R8X8_TYPELESS";
        case format::b8g8r8x8_unorm: return "B8G8R8X8_UNORM";
        case format::b8g8r8x8_unorm_srgb: return "B8G8R8X8_UNORM_SRGB";
        case format::r10g10b10a2_typeless: return "R10G10B10A2_TYPELESS";
        case format::r10g10b10a2_uint: return "R10G10B10A2_UINT";
        case format::r10g10b10a2_unorm: return "R10G10B10A2_UNORM";
        case format::r16_typeless: return "R16_TYPELESS";
        case format::r16_uint: return "R16_UINT";
        case format::r16_sint: return "R16_SINT";
        case format::r16_unorm: return "R16_UNORM";
        case format::r16_snorm: return "R16_SNORM";
        case format::r16_float: return "R16_FLOAT";
        case format::r16g16_typeless: return "R16G16_TYPELESS";
        case format::r16g16_uint: return "R16G16_UINT";
        case format::r16g16_sint: return "R16G16_SINT";
        case format::r16g16_unorm: return "R16G16_UNORM";
        case format::r16g16_snorm: return "R16G16_SNORM";
        case format::r16g16_float: return "R16G16_FLOAT";
        case format::r16g16b16a16_typeless: return "R16G16B16A16_TYPELESS";
        case format::r16g16b16a16_uint: return "R16G16B16A16_UINT";
        case format::r16g16b16a16_sint: return "R16G16B16A16_SINT";
        case format::r16g16b16a16_unorm: return "R16G16B16A16_UNORM";
        case format::r16g16b16a16_snorm: return "R16G16B16A16_SNORM";
        case format::r16g16b16a16_float: return "R16G16B16A16_FLOAT";
        case format::r32_typeless: return "R32_TYPELESS";
        case format::r32_uint: return "R32_UINT";
        case format::r32_sint: return "R32_SINT";
        case format::r32_float: return "R32_FLOAT";
        case format::r32g32_float: return "R32G32_FLOAT";
        case format::r32g32b32_float: return "R32G32B32_FLOAT";
        case format::r32g32b32a32_float: return "R32G32B32A32_FLOAT";
        case format::r11g11b10_float: return "R11G11B10_FLOAT";
        case format::r9g9b9e5: return "R9G9B9E5";
        case format::d16_unorm: return "D16_UNORM";
        case format::d24_unorm_s8_uint: return "D24_UNORM_S8_UINT";
        case format::d32_float: return "D32_FLOAT";
        case format::d32_float_s8_uint: return "D32_FLOAT_S8_UINT";
        default: return std::format("FORMAT_{}", static_cast<uint32_t>(value));
    }
}

void RenderingManager::EnumerateTechniques(effect_runtime* runtime, function<void(effect_runtime*, effect_technique, string&, string&)> func) {
    runtime->enumerate_techniques(nullptr, [func](effect_runtime* rt, effect_technique technique) {
        char charBuffer[CHAR_BUFFER_SIZE] = {};
        size_t charBufferSize = CHAR_BUFFER_SIZE;
        rt->get_technique_name(technique, charBuffer, &charBufferSize);
        string name(charBuffer);

        charBuffer[0] = '\0';
        charBufferSize = CHAR_BUFFER_SIZE;
        rt->get_technique_effect_name(technique, charBuffer, &charBufferSize);
        string eff_name(charBuffer);

        func(rt, technique, name, eff_name);
    });
}

bool RenderingManager::IsColorBuffer(reshade::api::format value) {
    switch (value) {
        default:
            return false;
        case reshade::api::format::b5g6r5_unorm:
        case reshade::api::format::b5g5r5a1_unorm:
        case reshade::api::format::b5g5r5x1_unorm:
        case reshade::api::format::r8g8b8a8_typeless:
        case reshade::api::format::r8g8b8a8_unorm:
        case reshade::api::format::r8g8b8a8_unorm_srgb:
        case reshade::api::format::r8g8b8x8_unorm:
        case reshade::api::format::r8g8b8x8_unorm_srgb:
        case reshade::api::format::b8g8r8a8_typeless:
        case reshade::api::format::b8g8r8a8_unorm:
        case reshade::api::format::b8g8r8a8_unorm_srgb:
        case reshade::api::format::b8g8r8x8_typeless:
        case reshade::api::format::b8g8r8x8_unorm:
        case reshade::api::format::b8g8r8x8_unorm_srgb:
        case reshade::api::format::r10g10b10a2_typeless:
        case reshade::api::format::r10g10b10a2_unorm:
        case reshade::api::format::r10g10b10a2_xr_bias:
        case reshade::api::format::b10g10r10a2_typeless:
        case reshade::api::format::b10g10r10a2_unorm:
        case reshade::api::format::r11g11b10_float:
        case reshade::api::format::r16g16b16a16_typeless:
        case reshade::api::format::r16g16b16a16_float:
        case reshade::api::format::r16g16b16a16_unorm:
        case reshade::api::format::r32g32b32_typeless:
        case reshade::api::format::r32g32b32_float:
        case reshade::api::format::r32g32b32a32_typeless:
        case reshade::api::format::r32g32b32a32_float:
            return true;
    }
}

// Checks whether the aspect ratio of the two sets of dimensions is similar or not, stolen from ReShade's generic_depth addon
bool RenderingManager::check_aspect_ratio(float width_to_check, float height_to_check, uint32_t width, uint32_t height, uint32_t matchingMode) {
    if (width_to_check == 0.0f || height_to_check == 0.0f)
        return true;

    const float w = static_cast<float>(width);
    float w_ratio = w / width_to_check;
    const float h = static_cast<float>(height);
    float h_ratio = h / height_to_check;
    const float aspect_ratio = (w / h) - (width_to_check / height_to_check);

    // Accept if dimensions are similar in value or almost exact multiples
    return std::fabs(aspect_ratio) <= 0.1f && ((w_ratio <= 1.85f && w_ratio >= 0.5f && h_ratio <= 1.85f && h_ratio >= 0.5f) ||
                                               (matchingMode == ShaderToggler::SWAPCHAIN_MATCH_MODE_EXTENDED_ASPECT_RATIO &&
                                                std::modf(w_ratio, &w_ratio) <= 0.02f && std::modf(h_ratio, &h_ratio) <= 0.02f));
}

void RenderingManager::CycleDescriptors(ShaderToggler::ToggleGroup* group,
                                        state_tracking& state,
                                        descriptor_tracking::descriptor_data& buf,
                                        uint32_t stageIndex,
                                        int32_t slot,
                                        int32_t& desc,
                                        int32_t& desc_size,
                                        std::function<void(uint32_t)> descSetter) {
    DescriptorCycle cycle = group->consumeSRVCycle();
    if (cycle != CYCLE_NONE) {
        if (cycle == CYCLE_UP) {
            desc = std::min(++desc, desc_size - 1);
            buf = state.get_descriptor_at(stageIndex, slot, desc);

            while ((buf.view == 0) && desc < desc_size - 1) {
                buf = state.get_descriptor_at(stageIndex, slot, ++desc);
            }
        } else {
            desc = desc > 0 ? --desc : 0;
            buf = state.get_descriptor_at(stageIndex, slot, desc);

            while ((buf.view == 0) && desc > 0) {
                buf = state.get_descriptor_at(stageIndex, slot, --desc);
            }
        }

        if (buf.view != 0) {
            descSetter(desc);
        }
    }
}

bool RenderingManager::ValidFormat(effect_runtime* runtime, const resource_desc& desc, uint32_t swapChainMatchType, bool checkColorFormat) {
    if (checkColorFormat && !IsColorBuffer(desc.texture.format)) {
        return false;
    }

    // Make sure our target matches swap buffer dimensions when applying effects or it's explicitly requested
    if (swapChainMatchType < ShaderToggler::SWAPCHAIN_MATCH_MODE_NONE) {
        uint32_t width, height;
        runtime->get_screenshot_width_and_height(&width, &height);

        if ((swapChainMatchType >= ShaderToggler::SWAPCHAIN_MATCH_MODE_ASPECT_RATIO &&
             !check_aspect_ratio(static_cast<float>(desc.texture.width), static_cast<float>(desc.texture.height), width, height, swapChainMatchType)) ||
            (swapChainMatchType == ShaderToggler::SWAPCHAIN_MATCH_MODE_RESOLUTION && (width != desc.texture.width || height != desc.texture.height))) {
            return false;
        }
    }

    return true;
}

const ResourceViewData RenderingManager::GetCurrentResourceView(command_list* cmd_list,
                                                                DeviceDataContainer& deviceData,
                                                                ToggleGroup* group,
                                                                CommandListDataContainer& commandListData,
                                                                uint32_t descIndex,
                                                                uint64_t action) {
    ResourceViewData active_data;

    if (deviceData.current_runtime == nullptr) {
        return active_data;
    }

    device* device = deviceData.current_runtime->get_device();

    state_tracking& state = (*cmd_list->get_private_data<state_tracking>());
    const vector<resource_view>& rtvs = state.render_targets;

    size_t index = group->getRenderTargetIndex();
    size_t bindingRTindex = group->getBindingRenderTargetIndex();
    if (!rtvs.empty()) {
        index = std::min(index, rtvs.size() - 1);
        bindingRTindex = std::min(bindingRTindex, rtvs.size() - 1);
    } else {
        index = 0;
        bindingRTindex = 0;
    }

    const device_api deviceApi = device->get_api();
    const bool autoSceneColour = group->isAutoSceneColourActive(deviceApi);

    if (autoSceneColour) {
        const uint32_t currentShaderHash =
          descIndex == 0 ? commandListData.ps.activeShaderHash :
          descIndex == 1 ? commandListData.vs.activeShaderHash :
                           commandListData.cs.activeShaderHash;
        group->setDebugCurrentShaderHash(currentShaderHash);
        // Clear the previous target before resolving this draw so a no-target
        // diagnostic cannot be grouped under stale dimensions/handles.
        group->recordDebugAutoTarget(0, 0, 0, {});
    }

    // Automatic scene colour targets the primary live render target bound at the
    // matched draw. This keeps the effect on the scene that subsequent game passes
    // actually consume instead of relying on descriptor/SRV discovery.
    if (action & (MATCH_EFFECT | MATCH_PREVIEW) && autoSceneColour) {
        if (rtvs.empty()) {
            if (deviceApi == device_api::vulkan)
                group->setDebugAutoStatus("No colour target tracked at marked draw");
        } else if (rtvs[0] == 0) {
            if (deviceApi == device_api::vulkan)
                group->setDebugAutoStatus("Primary colour view is null");
        } else {
            // Automatic mode always targets the primary live colour RTV. Do not inherit
            // a stale manual render-target index from the group configuration.
            resource rs = device->get_resource_from_view(rtvs[0]);
            if (rs == 0) {
                if (deviceApi == device_api::vulkan)
                    group->setDebugAutoStatus("Primary colour view has no resource");
            } else {
                resource_desc desc = device->get_resource_desc(rs);
                resource_view_desc v_desc = device->get_resource_view_desc(rtvs[0]);
                const std::string formatName = FormatName(desc.texture.format);

                group->recordDebugAutoTarget(rs.handle, desc.texture.width, desc.texture.height, formatName);

                if (!IsColorBuffer(desc.texture.format)) {
                    if (deviceApi == device_api::vulkan)
                        group->setDebugAutoStatus(std::format("Rejected target: unsupported colour format {}", formatName));
                } else {
                    uint32_t screenshotWidth = 0, screenshotHeight = 0;
                    deviceData.current_runtime->get_screenshot_width_and_height(&screenshotWidth, &screenshotHeight);

                    if (!check_aspect_ratio(static_cast<float>(desc.texture.width),
                                            static_cast<float>(desc.texture.height),
                                            screenshotWidth,
                                            screenshotHeight,
                                            ShaderToggler::SWAPCHAIN_MATCH_MODE_ASPECT_RATIO)) {
                        if (deviceApi == device_api::vulkan) {
                            const float targetAspect = desc.texture.height != 0 ?
                              static_cast<float>(desc.texture.width) / static_cast<float>(desc.texture.height) : 0.0f;
                            const float outputAspect = screenshotHeight != 0 ?
                              static_cast<float>(screenshotWidth) / static_cast<float>(screenshotHeight) : 0.0f;
                            const float aspectDelta = std::fabs(outputAspect - targetAspect);

                            if (aspectDelta > 0.1f) {
                                group->setDebugAutoStatus(
                                  std::format("Rejected target: {}x{} aspect mismatch vs {}x{} output",
                                              desc.texture.width,
                                              desc.texture.height,
                                              screenshotWidth,
                                              screenshotHeight));
                            } else {
                                const float widthScale = desc.texture.width != 0 ?
                                  static_cast<float>(screenshotWidth) / static_cast<float>(desc.texture.width) : 0.0f;
                                const float heightScale = desc.texture.height != 0 ?
                                  static_cast<float>(screenshotHeight) / static_cast<float>(desc.texture.height) : 0.0f;
                                group->setDebugAutoStatus(
                                  std::format("Rejected target: {}x{} scale {:.2f}x/{:.2f}x outside automatic range",
                                              desc.texture.width,
                                              desc.texture.height,
                                              widthScale,
                                              heightScale));
                            }
                        }
                    } else {
                        active_data.resource = rs;
                        active_data.format = v_desc.format;

                        if (deviceApi == device_api::vulkan)
                            group->setDebugAutoStatus("Matched target: waiting for safe render-pass continuation");

                        return active_data;
                    }
                }
            }
        }
    }

    // Only return SRVs in case of bindings
    if (action & MATCH_BINDING && group->getExtractResourceViews()) {
        uint32_t stageIndex = std::min(static_cast<uint32_t>(2), group->getSRVShaderStage());

        int32_t slot_size = static_cast<int32_t>(state.get_root_table_size_at(stageIndex));
        int32_t slot = std::min(static_cast<int32_t>(group->getBindingSRVSlotIndex()), slot_size - 1);

        if (slot_size <= 0)
            return active_data;

        int32_t desc_size = static_cast<uint32_t>(state.get_root_table_entry_size_at(stageIndex, slot));
        int32_t desc = std::min(static_cast<int32_t>(group->getBindingSRVDescriptorIndex()), desc_size - 1);

        if (desc_size <= 0)
            return active_data;

        auto buf = state.get_descriptor_at(stageIndex, slot, desc);

        CycleDescriptors(group, state, buf, stageIndex, slot, desc, desc_size, [group](uint32_t idx) { group->setBindingSRVDescriptorIndex(idx); });

        if (buf.view != 0) {
            active_data.resource = device->get_resource_from_view(buf.view);
            active_data.format = device->get_resource_view_desc(buf.view).format;
        }
    } else if (action & MATCH_BINDING && !group->getExtractResourceViews() && rtvs.size() > 0 && rtvs[bindingRTindex] != 0) {
        resource rs = device->get_resource_from_view(rtvs[bindingRTindex]);

        if (rs == 0) {
            // Render targets may not have a resource bound in D3D12, in which case writes to them are discarded
            return active_data;
        }

        resource_desc desc = device->get_resource_desc(rs);
        resource_view_desc v_desc = device->get_resource_view_desc(rtvs[bindingRTindex]);

        if (!ValidFormat(deviceData.current_runtime, desc, group->getBindingMatchSwapchainResolution())) {
            return active_data;
        }

        active_data.resource = rs;
        active_data.format = v_desc.format;
    } else if (action & (MATCH_EFFECT | MATCH_PREVIEW) && !autoSceneColour && !group->getRenderToResourceViews() && rtvs.size() > 0 && rtvs[index] != 0) {
        resource rs = device->get_resource_from_view(rtvs[index]);

        if (rs == 0) {
            // Render targets may not have a resource bound in D3D12, in which case writes to them are discarded
            return active_data;
        }

        // Don't apply effects to non-RGB buffers
        resource_desc desc = device->get_resource_desc(rs);
        resource_view_desc v_desc = device->get_resource_view_desc(rtvs[index]);

        if (!ValidFormat(deviceData.current_runtime, desc, group->getMatchSwapchainResolution())) {
            return active_data;
        }

        active_data.resource = rs;
        active_data.format = v_desc.format;
    } else if (action & (MATCH_EFFECT | MATCH_PREVIEW) && !autoSceneColour && group->getRenderToResourceViews()) {
        uint32_t stageIndex = std::min(static_cast<uint32_t>(2), group->getRenderSRVShaderStage());

        int32_t slot_size = static_cast<int32_t>(state.get_root_table_size_at(stageIndex));
        int32_t slot = std::min(static_cast<int32_t>(group->getRenderSRVSlotIndex()), slot_size - 1);

        if (slot_size <= 0)
            return active_data;

        int32_t desc_size = static_cast<uint32_t>(state.get_root_table_entry_size_at(stageIndex, slot));
        int32_t desc = std::min(static_cast<int32_t>(group->getRenderSRVDescriptorIndex()), desc_size - 1);

        if (desc_size <= 0)
            return active_data;

        auto buf = state.get_descriptor_at(stageIndex, slot, desc);

        CycleDescriptors(group, state, buf, stageIndex, slot, desc, desc_size, [group](uint32_t idx) { group->setRenderSRVDescriptorIndex(idx); });

        if (buf.view != 0) {
            resource rs = device->get_resource_from_view(buf.view);

            if (rs == 0) {
                // Render targets may not have a resource bound in D3D12, in which case writes to them are discarded
                return active_data;
            }

            // Don't apply effects to non-RGB buffers
            resource_desc desc = device->get_resource_desc(rs);
            resource_view_desc v_desc = device->get_resource_view_desc(buf.view);

            if (!ValidFormat(deviceData.current_runtime, desc, group->getMatchSwapchainResolution())) {
                return active_data;
            }

            active_data.resource = rs;
            active_data.format = v_desc.format;
        }
    }

    return active_data;
}

void RenderingManager::QueueOrDequeue(command_list* cmd_list,
                                      DeviceDataContainer& deviceData,
                                      CommandListDataContainer& commandListData,
                                      effect_queue& queue,
                                      unordered_set<EffectData*>& immediateQueue,
                                      uint64_t callLocation,
                                      uint32_t layoutIndex,
                                      uint64_t action) {
    for (auto it = queue.begin(); it != queue.end();) {
        auto& [name, data] = *it;

        // A group can be retired (removed in the UI) while its entry is still queued here. Its GPU
        // resources have already been disposed by the removal callback, so drop the entry instead of
        // querying resources for it. (The object itself stays alive so this erase is safe.)
        if (data.group->isRetired() || !data.group->isActive()) {
            it = queue.erase(it);
            continue;
        }

        // Set views during draw call since we can be sure the correct ones are bound at that point
        if (!callLocation && data.resource == 0) {
            if (data.group->hasGeometryFilter() &&
                (!commandListData.hasDrawGeometry || !data.group->matchesDrawGeometry(commandListData.isIndexedDraw, commandListData.currentDrawCount,
                                                                                       commandListData.currentInstanceCount))) {
                commandListData.commandQueue |= action;
                ++it;
                continue;
            }
            ResourceViewData active_data = GetCurrentResourceView(cmd_list, deviceData, data.group, commandListData, layoutIndex, action);

            if (active_data.resource != 0) {
                data.resource = active_data.resource;
                data.format = active_data.format;
            } else if (data.group->getRequeueAfterRTMatchingFailure()) {
                // Leave loaded up in the effect/bind list and re-issue command on RT change
                it++;
                continue;
            } else {
                it = queue.erase(it);
                continue;
            }
        }

        // Queue updates depending on the place their supposed to be called at
        if (data.resource != 0 && callLocation == data.invocationLocation) {
            immediateQueue.insert(name);
        }

        it++;
    }
}