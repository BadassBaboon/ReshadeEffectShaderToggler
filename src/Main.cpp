///////////////////////////////////////////////////////////////////////
//
// Part of ShaderToggler, a shader toggler add on for Reshade 5+ which allows you
// to define groups of shaders to toggle them on/off with one key press
//
// (c) Frans 'Otis_Inf' Bouma.
//
// All rights reserved.
// https://github.com/FransBouma/ShaderToggler
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met :
//
//  * Redistributions of source code must retain the above copyright notice, this
//	  list of conditions and the following disclaimer.
//
//  * Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and / or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED.IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
/////////////////////////////////////////////////////////////////////////
#include "AddonUIData.h"
#include "AddonUIDisplay.h"
#include "CDataFile.h"
#include "DiagnosticLog.h"
#include "ConstantManager.h"
#include "KeyMonitor.h"
#include "PipelinePrivateData.h"
#include "RenderingBindingManager.h"
#include "RenderingEffectManager.h"
#include "RenderingManager.h"
#include "RenderingPreviewManager.h"
#include "RenderingQueueManager.h"
#include "RenderingShaderManager.h"
#include "ResourceManager.h"
#include "ShaderManager.h"
#include "StateTracking.h"
#include "TechniqueManager.h"
#include "ToggleGroup.h"
#include "crc32_hash.hpp"
#include <MinHook.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <imgui.h>
#include <reshade.hpp>
#include <set>
#include <tuple>
#include <unordered_map>
#include <vector>

using namespace reshade::api;
using namespace ShaderToggler;
using namespace AddonImGui;
using namespace Shim::Constants;
using namespace std;

extern "C" __declspec(dllexport) const char* NAME = "Reshade Effect Shader Toggler (REST)";
extern "C" __declspec(dllexport) const char* DESCRIPTION = "Allows creating toggle groups to selectively disable shaders or trigger ReShade effects.";

constexpr auto MAX_EFFECT_HANDLES = 128;
constexpr auto REST_VAR_ANNOTATION = "source";

static filesystem::path g_dllPath;
static filesystem::path g_basePath;

static ShaderToggler::ShaderManager g_pixelShaderManager;
static ShaderToggler::ShaderManager g_vertexShaderManager;
static ShaderToggler::ShaderManager g_computeShaderManager;

static ConstantManager constantManager;
static ConstantHandlerBase* constantHandler = nullptr;
static ConstantCopyBase* constantCopy = nullptr;
static bool constantHandlerHooked = false;

static atomic_uint32_t g_activeCollectorFrameCounter = 0;
static AddonUIData g_addonUIData(&g_pixelShaderManager, &g_vertexShaderManager, &g_computeShaderManager, constantHandler, &g_activeCollectorFrameCounter);

static KeyMonitor keyMonitor;
static Rendering::ResourceManager resourceManager;
static Rendering::ToggleGroupResourceManager groupResourceManager;
static Rendering::RenderingShaderManager renderingShaderManager(g_addonUIData, resourceManager);
static Rendering::RenderingEffectManager renderingEffectManager(g_addonUIData, resourceManager, renderingShaderManager, groupResourceManager);
static Rendering::RenderingBindingManager renderingBindingManager(g_addonUIData, resourceManager, groupResourceManager);
static Rendering::RenderingPreviewManager renderingPreviewManager(g_addonUIData, resourceManager, renderingShaderManager);
static Rendering::RenderingQueueManager renderingQueueManager(g_addonUIData, resourceManager);
static ShaderToggler::TechniqueManager techniqueManager(keyMonitor);

// TODO: actually implement ability to turn off srgb-view generation
static vector<effect_runtime*> runtimes;

/// <summary>
/// Calculates a crc32 hash from the passed in shader bytecode. The hash is used to identity the shader in future runs.
/// </summary>
/// <param name="shaderData"></param>
/// <returns></returns>
static uint32_t calculateShaderHash(void* shaderData) {
    if (nullptr == shaderData) {
        return 0;
    }

    const auto shaderDesc = *static_cast<shader_desc*>(shaderData);
    return shaderDesc.code && shaderDesc.code_size ? compute_crc32(static_cast<const uint8_t*>(shaderDesc.code), shaderDesc.code_size) : 0;
}

static void onInitDevice(device* device) {
    device->create_private_data<DeviceDataContainer>();
}

static void onDestroyDevice(device* device) {
    DeviceDataContainer& data = (*device->get_private_data<DeviceDataContainer>());

    groupResourceManager.DisposeGroupBuffers(device, g_addonUIData.GetToggleGroups());
    groupResourceManager.DisposeGroupBuffers(device, g_addonUIData.GetRetiredToggleGroups());
    renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetToggleGroups());
    renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetRetiredToggleGroups());
    resourceManager.OnDestroyDevice(device);
    renderingShaderManager.DestroyShaders(device);

    // The device is gone, so no render thread can hold a pointer into the groups we retired
    // earlier. This is the only safe place to actually destroy them.
    g_addonUIData.ClearRetiredToggleGroups();

    device->destroy_private_data<DeviceDataContainer>();
}

static void onInitCommandList(command_list* commandList) {
    commandList->create_private_data<CommandListDataContainer>();
}

static void onDestroyCommandList(command_list* commandList) {
    commandList->destroy_private_data<CommandListDataContainer>();
}

static void onResetCommandList(command_list* commandList) {
    CommandListDataContainer& commandListData = (*commandList->get_private_data<CommandListDataContainer>());
    commandListData.Reset();
}

static bool onCreateSwapchain(device_api, swapchain_desc& desc, void* hwnd) {
    return resourceManager.OnCreateSwapchain(desc, hwnd);
}

static void onInitSwapchain(reshade::api::swapchain* swapchain, bool) {
    resourceManager.OnInitSwapchain(swapchain);
}

static void onDestroySwapchain(reshade::api::swapchain* swapchain, bool) {
    resourceManager.OnDestroySwapchain(swapchain);
}

static bool onCreateResource(device* device, resource_desc& desc, subresource_data* initial_data, resource_usage initial_state) {
    return resourceManager.OnCreateResource(device, desc, initial_data, initial_state);
}

static void onInitResource(device* device, const resource_desc& desc, const subresource_data* initData, resource_usage usage, reshade::api::resource handle) {
    resourceManager.OnInitResource(device, desc, initData, usage, handle);

    if (constantCopy != nullptr)
        constantCopy->OnInitResource(device, desc, initData, usage, handle);
}

static void onDestroyResource(device* device, resource res) {
    resourceManager.OnDestroyResource(device, res);

    if (constantCopy != nullptr)
        constantCopy->OnDestroyResource(device, res);
}

static bool onCreateResourceView(device* device, resource resource, resource_usage usage_type, resource_view_desc& desc) {
    return resourceManager.OnCreateResourceView(device, resource, usage_type, desc);
}

static void onInitResourceView(device* device, resource resource, resource_usage usage_type, const resource_view_desc& desc, resource_view view) {
    resourceManager.OnInitResourceView(device, resource, usage_type, desc, view);
}

static void onDestroyResourceView(device* device, resource_view view) {
    resourceManager.OnDestroyResourceView(device, view);
}

static void onReshadeReloadedEffects(effect_runtime* runtime) {
    RestDiag::Count(RestDiag::g_counters.effectReloads);
    RestDiag::Log("ReShade reloaded effects");
    RestDiag::RequestDetail();

    auto& deviceData = *runtime->get_device()->get_private_data<DeviceDataContainer>();
    unique_lock lock(deviceData.render_mutex);
    deviceData.InvalidateEffectQueues();
    techniqueManager.OnReshadeReloadedEffects(runtime);
}

static bool onReshadeSetTechniqueState(effect_runtime* runtime, effect_technique technique, bool enabled) {
    RuntimeDataContainer& data = (*runtime->get_private_data<RuntimeDataContainer>());

    bool ret = techniqueManager.OnReshadeSetTechniqueState(runtime, technique, enabled);

    return ret;
}

static bool onReshadeReorderTechniques(effect_runtime* runtime, size_t count, effect_technique* techniques) {
    return techniqueManager.OnReshadeReorderTechniques(runtime, count, techniques);
}

static void onInitEffectRuntime(effect_runtime* runtime) {
    runtime->create_private_data<RuntimeDataContainer>();
    DeviceDataContainer& data = (*runtime->get_device()->get_private_data<DeviceDataContainer>());

    keyMonitor.Init(runtime);
    renderingShaderManager.InitShaders(runtime->get_device());

    // Push new runtime on top
    runtimes.push_back(runtime);
    {
        unique_lock lock(data.render_mutex);
        data.InvalidateEffectQueues();
        data.current_runtime = runtime;
    }

    renderingBindingManager.InitTextureBingings(runtime);

    if (constantHandler != nullptr) {
        constantHandler->ReloadConstantVariables(runtime);
    }
}

static void onDestroyEffectRuntime(effect_runtime* runtime) {
    device* const device = runtime->get_device();
    DeviceDataContainer& data = (*device->get_private_data<DeviceDataContainer>());

    const bool hasOtherRuntimeOnDevice = std::any_of(runtimes.begin(), runtimes.end(), [runtime, device](effect_runtime* candidate) {
        return candidate != runtime && candidate->get_device() == device;
    });

    // A D3D9 Reset keeps the device object alive, but requires every default-pool
    // resource and back-buffer view to be released before the native Reset call.
    // ReShade invokes this callback before destroy_swapchain and destroy_device,
    // so release REST's device-owned objects here while the runtime is still valid.
    if (device->get_api() == device_api::d3d9 && !hasOtherRuntimeOnDevice) {
        groupResourceManager.DisposeGroupBuffers(device, g_addonUIData.GetToggleGroups());
        // Retired groups are included: they can still hold a non-owning reference to a swapchain
        // resource, which has to be released before the native Reset.
        groupResourceManager.DisposeGroupBuffers(device, g_addonUIData.GetRetiredToggleGroups());
        renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetToggleGroups());
        renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetRetiredToggleGroups());
        resourceManager.OnDestroyDevice(device, true);
        renderingShaderManager.DestroyShaders(device);
        reshade::log::message(reshade::log::level::info, "Released REST D3D9 resources before runtime reset");
    } else {
        renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetToggleGroups());
        renderingBindingManager.DisposeTextureBindings(device, g_addonUIData.GetRetiredToggleGroups());
    }

    // Remove runtime from stack
    for (auto it = runtimes.begin(); it != runtimes.end();) {
        if (runtime == *it) {
            it = runtimes.erase(it);
        } else {
            ++it;
        }
    }

    // Pick the runtime on top of our stack if there are any
    unique_lock runtimeLock(data.render_mutex);
    if (runtime == data.current_runtime) {
        data.InvalidateEffectQueues();
        const auto nextRuntime = std::find_if(runtimes.rbegin(), runtimes.rend(), [device](effect_runtime* candidate) {
            return candidate->get_device() == device;
        });

        if (nextRuntime != runtimes.rend()) {
            data.current_runtime = *nextRuntime;

            if (constantHandler != nullptr) {
                constantHandler->ReloadConstantVariables(data.current_runtime);
            }
        } else {
            data.current_runtime = nullptr;

            if (constantHandler != nullptr) {
                constantHandler->ClearConstantVariables();
            }
        }
    }

    runtime->destroy_private_data<RuntimeDataContainer>();
}

static void onInitPipeline(device* device, pipeline_layout, uint32_t subobjectCount, const pipeline_subobject* subobjects, pipeline pipelineHandle) {
    // shader has been created, we will now create a hash and store it with the handle we got.
    for (uint32_t i = 0; i < subobjectCount; ++i) {
        if (subobjects[i].count == 0)
            continue;
        switch (subobjects[i].type) {
            case pipeline_subobject_type::vertex_shader: {
                g_vertexShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
            } break;
            case pipeline_subobject_type::pixel_shader: {
                g_pixelShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
            } break;
            case pipeline_subobject_type::compute_shader: {
                g_computeShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
            } break;
        }
    }
}

static void onDestroyPipeline(device* device, pipeline pipelineHandle) {
    g_pixelShaderManager.removeHandle(pipelineHandle.handle);
    g_vertexShaderManager.removeHandle(pipelineHandle.handle);
    g_computeShaderManager.removeHandle(pipelineHandle.handle);
}

static void onBindPipeline(command_list* commandList, pipeline_stage stages, pipeline pipelineHandle) {
    if (nullptr == commandList ||
        !((uint32_t)(stages & pipeline_stage::pixel_shader) || (uint32_t)(stages & pipeline_stage::vertex_shader) ||
          (uint32_t)(stages & pipeline_stage::compute_shader))) {
        return;
    }

    const uint32_t handleHasPixelShaderAttached =
      (uint32_t)(stages & pipeline_stage::pixel_shader) ? g_pixelShaderManager.safeGetShaderHash(pipelineHandle.handle) : 0;
    const uint32_t handleHasVertexShaderAttached =
      (uint32_t)(stages & pipeline_stage::vertex_shader) ? g_vertexShaderManager.safeGetShaderHash(pipelineHandle.handle) : 0;
    const uint32_t handleHasComputeShaderAttached =
      (uint32_t)(stages & pipeline_stage::compute_shader) ? g_computeShaderManager.safeGetShaderHash(pipelineHandle.handle) : 0;

    CommandListDataContainer& commandListData = (*commandList->get_private_data<CommandListDataContainer>());
    DeviceDataContainer& deviceData = (*commandList->get_device()->get_private_data<DeviceDataContainer>());

    if (deviceData.current_runtime == nullptr || !deviceData.current_runtime->get_effects_state()) {
        if (commandListData.commandQueue || commandListData.ps.activeShaderHash || commandListData.vs.activeShaderHash || commandListData.cs.activeShaderHash) {
            commandListData.commandQueue = 0;
            commandListData.ps.Reset();
            commandListData.vs.Reset();
            commandListData.cs.Reset();
        }
        return;
    }

    uint32_t pipelineChanged = 0;

    if ((uint32_t)(stages & pipeline_stage::pixel_shader)) {
        if (handleHasPixelShaderAttached && g_activeCollectorFrameCounter > 0) {
            // in collection mode
            g_pixelShaderManager.addActivePipelineHandle(pipelineHandle.handle);
        }
        if (commandListData.ps.activeShaderHash != handleHasPixelShaderAttached) {
            pipelineChanged |= Rendering::MATCH_EFFECT_PS | Rendering::MATCH_BINDING_PS | Rendering::MATCH_PREVIEW_PS | Rendering::MATCH_CONST_PS;
            commandListData.ps.constantBuffersToUpdate.clear();
        }

        if (handleHasPixelShaderAttached)
            commandListData.ps.blockedShaderGroups = g_addonUIData.GetToggleGroupsForPixelShaderHash(handleHasPixelShaderAttached);
        else
            commandListData.ps.blockedShaderGroups.clear();
        commandListData.ps.activeShaderHash = handleHasPixelShaderAttached;
    }

    if ((uint32_t)(stages & pipeline_stage::vertex_shader)) {
        if (handleHasVertexShaderAttached && g_activeCollectorFrameCounter > 0) {
            // in collection mode
            g_vertexShaderManager.addActivePipelineHandle(pipelineHandle.handle);
        }
        if (commandListData.vs.activeShaderHash != handleHasVertexShaderAttached) {
            pipelineChanged |= Rendering::MATCH_EFFECT_VS | Rendering::MATCH_BINDING_VS | Rendering::MATCH_PREVIEW_VS | Rendering::MATCH_CONST_VS;
            commandListData.vs.constantBuffersToUpdate.clear();
        }

        if (handleHasVertexShaderAttached)
            commandListData.vs.blockedShaderGroups = g_addonUIData.GetToggleGroupsForVertexShaderHash(handleHasVertexShaderAttached);
        else
            commandListData.vs.blockedShaderGroups.clear();
        commandListData.vs.activeShaderHash = handleHasVertexShaderAttached;
    }

    if ((uint32_t)(stages & pipeline_stage::compute_shader)) {
        if (handleHasComputeShaderAttached && g_activeCollectorFrameCounter > 0) {
            // in collection mode
            g_computeShaderManager.addActivePipelineHandle(pipelineHandle.handle);
        }
        if (commandListData.cs.activeShaderHash != handleHasComputeShaderAttached) {
            pipelineChanged |= Rendering::MATCH_EFFECT_CS | Rendering::MATCH_BINDING_CS | Rendering::MATCH_PREVIEW_CS | Rendering::MATCH_CONST_CS;
            commandListData.cs.constantBuffersToUpdate.clear();
        }

        if (handleHasComputeShaderAttached)
            commandListData.cs.blockedShaderGroups = g_addonUIData.GetToggleGroupsForComputeShaderHash(handleHasComputeShaderAttached);
        else
            commandListData.cs.blockedShaderGroups.clear();
        commandListData.cs.activeShaderHash = handleHasComputeShaderAttached;
    }

    if (pipelineChanged > 0) {
        // Each stage can have a different pending draw when a combined pipeline changes.
        const uint64_t ready = pipelineChanged & ~commandListData.commandQueue &
            (commandListData.commandQueue >> (Rendering::CALL_BIND_PIPELINE * Rendering::MATCH_DELIMITER));
        if (ready & Rendering::MATCH_PREVIEW)
            renderingPreviewManager.UpdatePreview(commandList, Rendering::CALL_BIND_PIPELINE, ready & Rendering::MATCH_PREVIEW);
        if (ready & Rendering::MATCH_BINDING)
            renderingBindingManager.UpdateTextureBindings(commandList, Rendering::CALL_BIND_PIPELINE, ready & Rendering::MATCH_BINDING);
        if (ready & Rendering::MATCH_EFFECT)
            renderingEffectManager.RenderEffects(commandList, Rendering::CALL_BIND_PIPELINE, ready & Rendering::MATCH_EFFECT);

        renderingQueueManager.ClearQueue(commandListData, pipelineChanged);
        renderingQueueManager.CheckCallForCommandList(commandList);
    }
}

static void onBindRenderTargetsAndDepthStencil(command_list* cmd_list, uint32_t count, const resource_view* rtvs, resource_view dsv) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr) {
        return;
    }

    device* device = cmd_list->get_device();
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    DeviceDataContainer& deviceData = (*device->get_private_data<DeviceDataContainer>());

    // if (count > 0)
    //{
    if (commandListData.commandQueue & Rendering::CHECK_MATCH_BIND_RENDERTARGET_PREVIEW &&
        !(commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_PREVIEW)) {
        renderingPreviewManager.UpdatePreview(cmd_list, Rendering::CALL_BIND_RENDER_TARGET, Rendering::MATCH_PREVIEW);
    }

    if (commandListData.commandQueue & Rendering::CHECK_MATCH_BIND_RENDERTARGET_BINDING &&
        !(commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_BINDING)) {
        renderingBindingManager.UpdateTextureBindings(cmd_list, Rendering::CALL_BIND_RENDER_TARGET, Rendering::MATCH_BINDING);
    }

    if (commandListData.commandQueue & Rendering::CHECK_MATCH_BIND_RENDERTARGET_EFFECT &&
        !(commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_EFFECT)) {
        renderingEffectManager.RenderEffects(cmd_list, Rendering::CALL_BIND_RENDER_TARGET, Rendering::MATCH_EFFECT);
    }

    renderingQueueManager.RescheduleGroups(commandListData, deviceData);
    //}
}

static void onBarrier(command_list* cmd_list,
                      uint32_t count,
                      const resource* resources,
                      const resource_usage* oldStates,
                      const resource_usage* newStates) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr ||
        cmd_list->get_device()->get_api() != device_api::vulkan) {
        return;
    }

    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());

    // An end_render_pass callback may describe either a real render-pass end or the
    // first half of vkCmdNextSubpass. Seeing a subsequent barrier proves the actual
    // render pass has ended, because there is no command-recording opportunity between
    // ReShade's paired end/begin callbacks for a subpass transition.
    if (commandListData.vulkanRenderPassEndPending) {
        commandListData.vulkanInsideRenderPass = false;
        commandListData.vulkanRenderPassEndPending = false;
    }

    if (commandListData.vulkanAutoInjectionActive || commandListData.vulkanInsideRenderPass ||
        !(*cmd_list->get_device()->get_private_data<DeviceDataContainer>()).vulkanAutoWorkPending.load(std::memory_order_acquire))
        return;

    renderingEffectManager.RenderDeferredVulkanAutoEffectsAfterBarrier(cmd_list, count, resources, oldStates, newStates);
}

static bool onBeginRenderPass(command_list* cmd_list, uint32_t count, const render_pass_render_target_desc* rts, const render_pass_depth_stencil_desc* ds, render_pass_flags flags) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr) {
        return false;
    }
    // A resumed (Vulkan dynamic rendering) pass continues the previous one: not a safe boundary.
    const bool resumesPass = (flags & render_pass_flags::resume) != render_pass_flags::none;
    const bool suspendsPass = (flags & render_pass_flags::suspend) != render_pass_flags::none;

    device* device = cmd_list->get_device();
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    DeviceDataContainer& deviceData = (*device->get_private_data<DeviceDataContainer>());
    const bool vulkan = device->get_api() == device_api::vulkan;

    if (deviceData.current_runtime == nullptr || !deviceData.current_runtime->get_effects_state()) {
        if (vulkan) {
            commandListData.vulkanInsideRenderPass = true;
            commandListData.vulkanRenderPassEndPending = false;
            commandListData.vulkanRenderPassSuspends = suspendsPass;
        }
        return false;
    }

    commandListData.hasDrawGeometry = false; // The upcoming draw counts are unknown at pass begin.

    if (vulkan) {
        const bool safeVulkanBoundary = !commandListData.vulkanInsideRenderPass && !resumesPass;
        if (safeVulkanBoundary &&
            deviceData.vulkanPreviewWorkPending.load(std::memory_order_acquire))
            renderingPreviewManager.CaptureDeferredVulkanPreview(cmd_list);

        // Vulkan does not emit bind_render_targets_and_depth_stencil events for render
        // pass attachments. Mirror the begin_render_pass descriptors into REST's state
        // tracker so a marked draw can resolve the live primary colour target.
        state_tracking& trackedState = (*cmd_list->get_private_data<state_tracking>());
        trackedState.render_targets.clear();
        trackedState.render_targets.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
            trackedState.render_targets.push_back(rts[i].view);
        trackedState.depth_stencil = ds != nullptr ? ds->view : resource_view{ 0 };

        // For a true new render pass this callback occurs before vkCmdBeginRenderPass
        // or vkCmdBeginRendering and is safe. Subpass transitions are intentionally
        // skipped and remain pending for a proven post-pass boundary.
        if (safeVulkanBoundary &&
            deviceData.vulkanAutoWorkPending.load(std::memory_order_acquire))
            renderingEffectManager.RenderDeferredVulkanAutoEffects(cmd_list, count, rts);

        commandListData.vulkanInsideRenderPass = true;
        commandListData.vulkanRenderPassEndPending = false;
        commandListData.vulkanRenderPassSuspends = suspendsPass;
        if (commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_BINDING) {
            renderingBindingManager.UpdateTextureBindings(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_BINDING_PS | Rendering::MATCH_BINDING_VS);
        }

        if (commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_EFFECT) {
            renderingEffectManager.RenderEffects(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_EFFECT_PS | Rendering::MATCH_EFFECT_VS);
        }
        return false;
    }

    // D3D12 (and other APIs with render passes): flush work queued for the upcoming draw here,
    // before the game's render pass opens. If it waits until the draw, ReShade's own passes,
    // barriers and copies end up nested inside the game's open render pass, which on RDR1 (D3D12)
    // cost ~50 ms of GPU time per frame. This is the pre-port behaviour, restored.
    if (commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_BINDING) {
        renderingBindingManager.UpdateTextureBindings(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_BINDING_PS | Rendering::MATCH_BINDING_VS);
    }

    if (commandListData.commandQueue & Rendering::CHECK_MATCH_DRAW_EFFECT) {
        renderingEffectManager.RenderEffects(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_EFFECT_PS | Rendering::MATCH_EFFECT_VS);
    }

    return false;
}

static bool onEndRenderPass(command_list* cmd_list) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr ||
        cmd_list->get_device()->get_api() != device_api::vulkan) {
        return false;
    }

    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());

    if (commandListData.vulkanRenderPassSuspends) {
        commandListData.vulkanInsideRenderPass = true;
        commandListData.vulkanRenderPassEndPending = false;
        commandListData.vulkanRenderPassSuspends = false;
        return false;
    }

    commandListData.vulkanInsideRenderPass = true;
    commandListData.vulkanRenderPassEndPending = true;
    return false;
}

static void onReshadeOverlay(effect_runtime* runtime) {
    DisplayOverlay(g_addonUIData, resourceManager, runtime);
}

static void onPresent(command_queue* queue,
                      swapchain* swapchain,
                      const rect* source_rect,
                      const rect* dest_rect,
                      uint32_t dirty_rect_count,
                      const rect* dirty_rects) {
    device* dev = queue->get_device();
    DeviceDataContainer& deviceData = (*dev->get_private_data<DeviceDataContainer>());

    if (deviceData.current_runtime == nullptr) {
        return;
    }

    effect_runtime* runtime = deviceData.current_runtime;

    if (queue == runtime->get_command_queue()) {
        if (runtime->get_effects_state()) {
            renderingEffectManager.RenderRemainingEffects(runtime);
        }

        if (dev->get_api() != device_api::d3d12 && dev->get_api() != device_api::vulkan)
            onResetCommandList(runtime->get_command_queue()->get_immediate_command_list());
    }
}

static void onReshadePresent(effect_runtime* runtime) {
    std::optional<RestDiag::ScopedCpuTimer> presentTimer;
    if (RestDiag::Enabled())
        presentTimer.emplace(RestDiag::g_counters.presentCpuMicros);
    device* dev = runtime->get_device();
    DeviceDataContainer& deviceData = (*dev->get_private_data<DeviceDataContainer>());
    command_queue* queue = runtime->get_command_queue();

    {
        unique_lock<shared_mutex> renderLock(deviceData.render_mutex);
        deviceData.vulkanAutoPendingEffects.clear();
        deviceData.vulkanAutoWorkPending.store(false, std::memory_order_release);
    }

    deviceData.rendered_effects = false;

    keyMonitor.PollKeyStates(runtime);

    if (g_addonUIData.GetPreventRuntimeReload()) {
        renderingEffectManager.PreventRuntimeReload(runtime, queue->get_immediate_command_list());
    }

    if (runtime->get_effects_state()) {
        resourceManager.CheckPreview(queue->get_immediate_command_list(), dev);
        groupResourceManager.CheckGroupBuffers(runtime, g_addonUIData.GetToggleGroups());
        renderingBindingManager.ClearUnmatchedTextureBindings(runtime->get_command_queue()->get_immediate_command_list());
        resourceManager.CheckResourceViews(runtime);
    }

    techniqueManager.OnReshadePresent(runtime);

    {
        unique_lock lock(deviceData.binding_mutex);
        deviceData.bindingsUpdated.clear();
        deviceData.constantsUpdated.clear();
        deviceData.vulkanPreviewWorkPending.store(false, std::memory_order_release);
        deviceData.huntPreview.Reset();
    }

    CheckHotkeys(g_addonUIData, runtime);

    if (RestDiag::Enabled()) {
        // Log group activation changes (from hotkeys, gamepad or the UI) and capture the next few
        // frames in detail, since that is when frame-time problems usually start.
        static std::string s_lastActive;
        std::string active;
        for (const auto& [_, group] : g_addonUIData.GetToggleGroups()) {
            if (group.isActive())
                active += std::format("'{}'(id {}) ", group.getName(), group.getId());
        }
        if (active != s_lastActive) {
            RestDiag::Log("active groups changed: {}", active.empty() ? "none" : active);
            s_lastActive = active;
            RestDiag::RequestDetail();
        }
    }
    presentTimer.reset();
    RestDiag::OnPresent();
}

static void onMapBufferRegion(device* device, resource resource, uint64_t offset, uint64_t size, map_access access, void** data) {
    if (constantCopy != nullptr)
        constantCopy->OnMapBufferRegion(device, resource, offset, size, access, data);
}

static void onUnmapBufferRegion(device* device, resource resource) {
    if (constantCopy != nullptr)
        constantCopy->OnUnmapBufferRegion(device, resource);
}

static bool onUpdateBufferRegion(device* device, const void* data, resource resource, uint64_t offset, uint64_t size) {
    if (constantCopy != nullptr)
        constantCopy->OnUpdateBufferRegion(device, data, resource, offset, size);

    return false;
}

static void ensure_reshade_docking() {
    constexpr char section[] = "OVERLAY";
    constexpr char migrationKey[] = "RESTDefaultDockApplied";
    size_t size = 0;
    if (!reshade::get_config_value(nullptr, section, "Window", nullptr, &size) || size <= 1)
        return; // ReShade docks registered windows when it builds a fresh layout.

    std::string layout(size, '\0');
    if (!reshade::get_config_value(nullptr, section, "Window", layout.data(), &size))
        return;

    // ReShade exposes the INI list as one NUL-terminated string per ImGui settings line.
    std::vector<std::string> lines;
    for (size_t offset = 0; offset < size;) {
        const auto end = layout.find('\0', offset);
        if (end == std::string::npos || end > size)
            return;
        lines.emplace_back(layout.substr(offset, end - offset));
        offset = end + 1;
    }

    const auto dockLine = [&](auto window) {
        const auto end = std::find_if(window + 1, lines.end(), [](const auto& line) { return line.starts_with('['); });
        const auto dock = std::find_if(window + 1, end, [](const auto& line) { return line.starts_with("DockId="); });
        return dock == end ? lines.end() : dock;
    };

    std::string targetDock;
    for (const auto name : { "[Window][home]", "[Window][###home]", "[Window][addons]", "[Window][###addons]" }) {
        const auto window = std::find(lines.begin(), lines.end(), name);
        if (window == lines.end())
            continue;
        const auto dock = dockLine(window);
        if (dock == lines.end() || !dock->starts_with("DockId=0x"))
            continue;
        const std::string candidate = dock->substr(0, dock->find(','));
        uint32_t id = 0;
        const char* end = candidate.data() + candidate.size();
        const auto parsed = std::from_chars(candidate.data() + 9, end, id, 16);
        if (parsed.ec == std::errc{} && parsed.ptr == end && id != 0) {
            targetDock = candidate;
            break;
        }
    }
    if (targetDock.empty())
        return;

    const auto rest = std::find(lines.begin(), lines.end(), "[Window][REST]");
    bool applied = false;
    // Migrate old layouts once and let users move or undock REST afterwards.
    if (rest != lines.end() && reshade::get_config_value(nullptr, section, migrationKey, applied) && applied)
        return;

    if (rest == lines.end()) {
        lines.emplace_back("[Window][REST]");
        lines.push_back(targetDock);
    } else if (const auto dock = dockLine(rest); dock == lines.end()) {
        lines.insert(rest + 1, targetDock);
    } else if (dock->substr(0, dock->find(',')) == targetDock) {
        reshade::set_config_value(nullptr, section, migrationKey, true);
        return;
    } else {
        *dock = targetDock;
    }

    layout.clear();
    for (const auto& line : lines) {
        layout += line;
        layout += '\0';
    }
    reshade::set_config_value(nullptr, section, "Window", layout.data(), layout.size());
    reshade::set_config_value(nullptr, section, migrationKey, true);
}

static void displayRestTab(effect_runtime* runtime) {
    DisplayRestTab(g_addonUIData, runtime);
}

static void displayAddonsTab(effect_runtime* runtime) {
    DisplayAddonsTab(g_addonUIData, runtime);
}

static void Init() {
    resourceManager.SetResourceShim(g_addonUIData.GetResourceShim());
    resourceManager.Init();
    constantManager.Init(g_addonUIData, groupResourceManager, &constantCopy, &constantHandler);

    g_addonUIData.AddToggleGroupRemovalCallback(
      std::bind(&Rendering::ToggleGroupResourceManager::ToggleGroupRemoved, &groupResourceManager, std::placeholders::_1, std::placeholders::_2));
    if (constantHandler != nullptr) {
        techniqueManager.AddEffectsReloadingCallback(std::bind(&Shim::Constants::ConstantHandlerBase::OnEffectsReloading, constantHandler, std::placeholders::_1));
        techniqueManager.AddEffectsReloadedCallback(std::bind(&Shim::Constants::ConstantHandlerBase::OnEffectsReloaded, constantHandler, std::placeholders::_1));
    }
    techniqueManager.AddEffectsReloadingCallback(std::bind(&Rendering::ResourceManager::OnEffectsReloading, &resourceManager, std::placeholders::_1));
    techniqueManager.AddEffectsReloadedCallback(std::bind(&Rendering::ResourceManager::OnEffectsReloaded, &resourceManager, std::placeholders::_1));
}

static void UnInit() {
    constantManager.UnInit();
}

static void CheckDrawCall(command_list* cmd_list, const uint64_t match_modifier = Rendering::MATCH_ALL) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());

    if (commandListData.commandQueue & Rendering::MATCH_ALL & match_modifier) {
        if (constantHandler != nullptr && (commandListData.commandQueue & Rendering::MATCH_CONST & match_modifier)) {
            constantHandler->UpdateConstants(cmd_list, match_modifier);
            commandListData.commandQueue &= ~(Rendering::MATCH_CONST & match_modifier);
        }

        if (commandListData.commandQueue & Rendering::MATCH_PREVIEW & match_modifier) {
            renderingPreviewManager.UpdatePreview(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_PREVIEW & match_modifier);
        }

        if (commandListData.commandQueue & Rendering::MATCH_BINDING & match_modifier) {
            renderingBindingManager.UpdateTextureBindings(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_BINDING & match_modifier);
        }

        if (commandListData.commandQueue & Rendering::MATCH_EFFECT & match_modifier) {
            renderingEffectManager.RenderEffects(cmd_list, Rendering::CALL_DRAW, Rendering::MATCH_EFFECT & match_modifier);
        }
    }
}

static void ClearSuppressedCallState(CommandListDataContainer& commandListData, uint64_t matchModifier) {
    auto clearStage = [](ShaderData& stage) {
        stage.bindingsToUpdate.clear();
        stage.constantBuffersToUpdate.clear();
        stage.techniquesToRender.clear();
        stage.srvToUpdate.clear();
        stage.blockedShaderGroups.clear();
    };

    uint64_t clearMask = 0;
    if ((matchModifier & Rendering::MATCH_PS) != 0) {
        clearStage(commandListData.ps);
        clearMask |= Rendering::MATCH_PS;
    }
    if ((matchModifier & Rendering::MATCH_VS) != 0) {
        clearStage(commandListData.vs);
        clearMask |= Rendering::MATCH_VS;
    }
    if ((matchModifier & Rendering::MATCH_CS) != 0) {
        clearStage(commandListData.cs);
        clearMask |= Rendering::MATCH_CS;
    }

    commandListData.commandQueue &= ~(clearMask |
                                      (clearMask << Rendering::MATCH_DELIMITER) |
                                      (clearMask << (2 * Rendering::MATCH_DELIMITER)));
}

static bool ShouldSuppressVulkanHuntedCall(command_list* cmd_list, uint64_t matchModifier) {
    if (cmd_list == nullptr || cmd_list->get_device() == nullptr || cmd_list->get_device()->get_api() != device_api::vulkan)
        return false;

    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());

    const bool huntingPS = g_pixelShaderManager.isInHuntingMode();
    const bool huntingVS = g_vertexShaderManager.isInHuntingMode();
    const bool huntingCS = g_computeShaderManager.isInHuntingMode();
    const uint32_t huntedPS = g_pixelShaderManager.getActiveHuntedShaderHash();
    const uint32_t huntedVS = g_vertexShaderManager.getActiveHuntedShaderHash();
    const uint32_t huntedCS = g_computeShaderManager.getActiveHuntedShaderHash();

    const bool suppressPS =
      (matchModifier & Rendering::MATCH_PS) != 0 &&
      huntingPS && huntedPS != 0 &&
      commandListData.ps.activeShaderHash == huntedPS;

    const bool suppressVS =
      (matchModifier & Rendering::MATCH_VS) != 0 &&
      huntingVS && huntedVS != 0 &&
      commandListData.vs.activeShaderHash == huntedVS;

    const bool suppressCS =
      (matchModifier & Rendering::MATCH_CS) != 0 &&
      huntingCS && huntedCS != 0 &&
      commandListData.cs.activeShaderHash == huntedCS;

    if (!suppressPS && !suppressVS && !suppressCS)
        return false;

    if (suppressPS)
        renderingPreviewManager.RecordVulkanHuntedTarget(cmd_list, 0, commandListData.ps.activeShaderHash);
    else if (suppressVS)
        renderingPreviewManager.RecordVulkanHuntedTarget(cmd_list, 1, commandListData.vs.activeShaderHash);
    else if (suppressCS)
        renderingPreviewManager.RecordVulkanHuntedTarget(cmd_list, 2, commandListData.cs.activeShaderHash);

    ClearSuppressedCallState(commandListData, matchModifier);
    return true;
}

static bool isDrawCallSuppressed(const std::vector<ShaderToggler::ToggleGroup*>& groups, const CommandListDataContainer& cmdData) {
    for (const auto* group : groups) {
        if (group != nullptr && !group->isRetired() && group->isActive() && (group->getSuppressDrawCall() || group->getHideMarkedShaders())) {
            if (!cmdData.hasDrawGeometry) {
                if (!group->hasGeometryFilter()) {
                    return true;
                }
            } else if (group->matchesDrawGeometry(cmdData.isIndexedDraw, cmdData.currentDrawCount, cmdData.currentInstanceCount)) {
                return true;
            }
        }
    }
    return false;
}

// The group work queued for this call (effects, bindings, constants, preview capture) always runs
// before the block decision, so a hidden or suppressed draw still triggers it. That is what
// "Suppress draw calls" promises, and it keeps the hunted shader's live effect and render target
// preview working. Vulkan hunting is the exception and is handled by ShouldSuppressVulkanHuntedCall.
static bool IsGraphicsCallBlocked(const CommandListDataContainer& commandListData) {
    return g_pixelShaderManager.isBlockedShader(commandListData.ps.activeShaderHash) ||
           g_vertexShaderManager.isBlockedShader(commandListData.vs.activeShaderHash) ||
           isDrawCallSuppressed(commandListData.ps.blockedShaderGroups, commandListData) ||
           isDrawCallSuppressed(commandListData.vs.blockedShaderGroups, commandListData);
}

static bool IsComputeCallBlocked(const CommandListDataContainer& commandListData) {
    return g_computeShaderManager.isBlockedShader(commandListData.cs.activeShaderHash) ||
           isDrawCallSuppressed(commandListData.cs.blockedShaderGroups, commandListData);
}

static bool onDraw(command_list* cmd_list, uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    commandListData.hasDrawGeometry = true;
    commandListData.isIndexedDraw = false;
    commandListData.currentDrawCount = vertex_count;
    commandListData.currentInstanceCount = instance_count;

    if (g_pixelShaderManager.isInHuntingMode()) {
        g_pixelShaderManager.recordDrawGeometry(commandListData.ps.activeShaderHash, false, vertex_count, instance_count);
    }
    if (g_vertexShaderManager.isInHuntingMode()) {
        g_vertexShaderManager.recordDrawGeometry(commandListData.vs.activeShaderHash, false, vertex_count, instance_count);
    }

    if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS))
        return true;

    CheckDrawCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS);

    return IsGraphicsCallBlocked(commandListData);
}

static bool onDispatch(command_list* cmd_list, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    commandListData.hasDrawGeometry = false;
    commandListData.isIndexedDraw = false;
    commandListData.currentDrawCount = 0;
    commandListData.currentInstanceCount = 1;

    if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_CS))
        return true;

    CheckDrawCall(cmd_list, Rendering::MATCH_CS);

    return IsComputeCallBlocked(commandListData);
}

static bool onDrawIndexed(command_list* cmd_list,
                          uint32_t index_count,
                          uint32_t instance_count,
                          uint32_t first_index,
                          int32_t vertex_offset,
                          uint32_t first_instance) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    commandListData.hasDrawGeometry = true;
    commandListData.isIndexedDraw = true;
    commandListData.currentDrawCount = index_count;
    commandListData.currentInstanceCount = instance_count;

    if (g_pixelShaderManager.isInHuntingMode()) {
        g_pixelShaderManager.recordDrawGeometry(commandListData.ps.activeShaderHash, true, index_count, instance_count);
    }
    if (g_vertexShaderManager.isInHuntingMode()) {
        g_vertexShaderManager.recordDrawGeometry(commandListData.vs.activeShaderHash, true, index_count, instance_count);
    }

    if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS))
        return true;

    CheckDrawCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS);

    return IsGraphicsCallBlocked(commandListData);
}

static bool CheckMeshDispatch(command_list* cmd_list, CommandListDataContainer& commandListData) {
    if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_PS))
        return true;

    CheckDrawCall(cmd_list, Rendering::MATCH_PS);

    return g_pixelShaderManager.isBlockedShader(commandListData.ps.activeShaderHash) ||
           isDrawCallSuppressed(commandListData.ps.blockedShaderGroups, commandListData);
}

static bool onDispatchMesh(command_list* cmd_list, uint32_t, uint32_t, uint32_t) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    commandListData.hasDrawGeometry = false;
    commandListData.isIndexedDraw = false;
    commandListData.currentDrawCount = 0;
    commandListData.currentInstanceCount = 1;
    return CheckMeshDispatch(cmd_list, commandListData);
}

static bool onDrawOrDispatchIndirect(command_list* cmd_list, indirect_command type, resource buffer, uint64_t offset, uint32_t draw_count, uint32_t stride) {
    CommandListDataContainer& commandListData = (*cmd_list->get_private_data<CommandListDataContainer>());
    commandListData.hasDrawGeometry = false;
    commandListData.isIndexedDraw = false;
    commandListData.currentDrawCount = 0;
    commandListData.currentInstanceCount = 1;

    switch (type) {
        case indirect_command::unknown:
            CheckDrawCall(cmd_list);
            break;
        case indirect_command::draw:
        case indirect_command::draw_indexed:
            if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS))
                return true;
            CheckDrawCall(cmd_list, Rendering::MATCH_PS | Rendering::MATCH_VS);
            return IsGraphicsCallBlocked(commandListData);
        case indirect_command::dispatch:
            if (ShouldSuppressVulkanHuntedCall(cmd_list, Rendering::MATCH_CS))
                return true;
            CheckDrawCall(cmd_list, Rendering::MATCH_CS);
            return IsComputeCallBlocked(commandListData);
        case indirect_command::dispatch_mesh:
            return CheckMeshDispatch(cmd_list, commandListData);
    }

    return false;
}

/// <summary>
/// copied from Reshade
/// Returns the path to the module file identified by the specified <paramref name="module"/> handle.
/// </summary>
filesystem::path getModulePath(HMODULE module) {
    WCHAR buf[4096];
    return GetModuleFileNameW(module, buf, ARRAYSIZE(buf)) ? buf : filesystem::path();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID) {
    switch (fdwReason) {
        case DLL_PROCESS_ATTACH:
            if (!reshade::register_addon(hModule)) {
                return FALSE;
            }

            g_dllPath = getModulePath(hModule);
            g_basePath = g_dllPath.parent_path();
            g_addonUIData.SetBasePath(g_basePath);
            ensure_reshade_docking();
            g_addonUIData.LoadShaderTogglerIniFile();

            state_tracking::register_events(g_addonUIData.GetTrackDescriptors());
            Init();

            reshade::register_event<reshade::addon_event::create_swapchain>(onCreateSwapchain);
            reshade::register_event<reshade::addon_event::init_swapchain>(onInitSwapchain);
            reshade::register_event<reshade::addon_event::destroy_swapchain>(onDestroySwapchain);
            reshade::register_event<reshade::addon_event::init_resource>(onInitResource);
            reshade::register_event<reshade::addon_event::create_resource>(onCreateResource);
            reshade::register_event<reshade::addon_event::map_buffer_region>(onMapBufferRegion);
            reshade::register_event<reshade::addon_event::update_buffer_region>(onUpdateBufferRegion);
            reshade::register_event<reshade::addon_event::unmap_buffer_region>(onUnmapBufferRegion);
            reshade::register_event<reshade::addon_event::destroy_resource>(onDestroyResource);
            reshade::register_event<reshade::addon_event::create_resource_view>(onCreateResourceView);
            reshade::register_event<reshade::addon_event::destroy_resource_view>(onDestroyResourceView);
            reshade::register_event<reshade::addon_event::init_resource_view>(onInitResourceView);
            reshade::register_event<reshade::addon_event::init_pipeline>(onInitPipeline);
            reshade::register_event<reshade::addon_event::init_command_list>(onInitCommandList);
            reshade::register_event<reshade::addon_event::destroy_command_list>(onDestroyCommandList);
            reshade::register_event<reshade::addon_event::reset_command_list>(onResetCommandList);
            reshade::register_event<reshade::addon_event::destroy_pipeline>(onDestroyPipeline);
            reshade::register_event<reshade::addon_event::reshade_overlay>(onReshadeOverlay);
            reshade::register_event<reshade::addon_event::reshade_present>(onReshadePresent);
            reshade::register_event<reshade::addon_event::reshade_reloaded_effects>(onReshadeReloadedEffects);
            reshade::register_event<reshade::addon_event::reshade_set_technique_state>(onReshadeSetTechniqueState);
            reshade::register_event<reshade::addon_event::reshade_reorder_techniques>(onReshadeReorderTechniques);
            reshade::register_event<reshade::addon_event::bind_pipeline>(onBindPipeline);
            reshade::register_event<reshade::addon_event::init_device>(onInitDevice);
            reshade::register_event<reshade::addon_event::destroy_device>(onDestroyDevice);
            reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(onBindRenderTargetsAndDepthStencil);
            reshade::register_event<reshade::addon_event::barrier>(onBarrier);
            reshade::register_event<reshade::addon_event::begin_render_pass>(onBeginRenderPass);
            reshade::register_event<reshade::addon_event::end_render_pass>(onEndRenderPass);
            reshade::register_event<reshade::addon_event::init_effect_runtime>(onInitEffectRuntime);
            reshade::register_event<reshade::addon_event::destroy_effect_runtime>(onDestroyEffectRuntime);
            reshade::register_event<reshade::addon_event::present>(onPresent);

            reshade::register_event<reshade::addon_event::draw>(onDraw);
            reshade::register_event<reshade::addon_event::dispatch>(onDispatch);
            reshade::register_event<reshade::addon_event::dispatch_mesh>(onDispatchMesh);
            reshade::register_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
            reshade::register_event<reshade::addon_event::draw_or_dispatch_indirect>(onDrawOrDispatchIndirect);

            reshade::register_overlay("REST", &displayRestTab);
            reshade::register_overlay(nullptr, &displayAddonsTab);
            break;
        case DLL_PROCESS_DETACH:
            UnInit();
            reshade::unregister_event<reshade::addon_event::create_swapchain>(onCreateSwapchain);
            reshade::unregister_event<reshade::addon_event::init_swapchain>(onInitSwapchain);
            reshade::unregister_event<reshade::addon_event::destroy_swapchain>(onDestroySwapchain);
            reshade::unregister_event<reshade::addon_event::reshade_present>(onReshadePresent);
            reshade::unregister_event<reshade::addon_event::map_buffer_region>(onMapBufferRegion);
            reshade::unregister_event<reshade::addon_event::update_buffer_region>(onUpdateBufferRegion);
            reshade::unregister_event<reshade::addon_event::unmap_buffer_region>(onUnmapBufferRegion);
            reshade::unregister_event<reshade::addon_event::destroy_pipeline>(onDestroyPipeline);
            reshade::unregister_event<reshade::addon_event::init_pipeline>(onInitPipeline);
            reshade::unregister_event<reshade::addon_event::reshade_overlay>(onReshadeOverlay);
            reshade::unregister_event<reshade::addon_event::reshade_reloaded_effects>(onReshadeReloadedEffects);
            reshade::unregister_event<reshade::addon_event::reshade_set_technique_state>(onReshadeSetTechniqueState);
            reshade::unregister_event<reshade::addon_event::reshade_reorder_techniques>(onReshadeReorderTechniques);
            reshade::unregister_event<reshade::addon_event::bind_pipeline>(onBindPipeline);
            reshade::unregister_event<reshade::addon_event::init_command_list>(onInitCommandList);
            reshade::unregister_event<reshade::addon_event::destroy_command_list>(onDestroyCommandList);
            reshade::unregister_event<reshade::addon_event::reset_command_list>(onResetCommandList);
            reshade::unregister_event<reshade::addon_event::init_device>(onInitDevice);
            reshade::unregister_event<reshade::addon_event::destroy_device>(onDestroyDevice);
            reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(onBindRenderTargetsAndDepthStencil);
            reshade::unregister_event<reshade::addon_event::barrier>(onBarrier);
            reshade::unregister_event<reshade::addon_event::begin_render_pass>(onBeginRenderPass);
            reshade::unregister_event<reshade::addon_event::end_render_pass>(onEndRenderPass);
            reshade::unregister_event<reshade::addon_event::init_effect_runtime>(onInitEffectRuntime);
            reshade::unregister_event<reshade::addon_event::destroy_effect_runtime>(onDestroyEffectRuntime);
            reshade::unregister_event<reshade::addon_event::create_resource>(onCreateResource);
            reshade::unregister_event<reshade::addon_event::init_resource>(onInitResource);
            reshade::unregister_event<reshade::addon_event::destroy_resource>(onDestroyResource);
            reshade::unregister_event<reshade::addon_event::create_resource_view>(onCreateResourceView);
            reshade::unregister_event<reshade::addon_event::init_resource_view>(onInitResourceView);
            reshade::unregister_event<reshade::addon_event::destroy_resource_view>(onDestroyResourceView);
            reshade::unregister_event<reshade::addon_event::present>(onPresent);

            reshade::unregister_event<reshade::addon_event::draw>(onDraw);
            reshade::unregister_event<reshade::addon_event::dispatch>(onDispatch);
            reshade::unregister_event<reshade::addon_event::dispatch_mesh>(onDispatchMesh);
            reshade::unregister_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
            reshade::unregister_event<reshade::addon_event::draw_or_dispatch_indirect>(onDrawOrDispatchIndirect);

            reshade::unregister_overlay("REST", &displayRestTab);
            reshade::unregister_overlay(nullptr, &displayAddonsTab);

            state_tracking::unregister_events();

            reshade::unregister_addon(hModule);

            break;
    }

    return TRUE;
}