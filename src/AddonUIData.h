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
#pragma once

#include "CDataFile.h"
#include "ConstantHandlerBase.h"
#include "EffectData.h"
#include "ShaderManager.h"
#include "ToggleGroup.h"
#include <filesystem>
#include <reshade.hpp>
#include <shared_mutex>
#include <unordered_map>

constexpr auto FRAMECOUNT_COLLECTION_PHASE_DEFAULT = 10;
constexpr auto HASH_FILE_NAME = "ReshadeEffectShaderToggler.ini";
constexpr int REST_CONFIG_VERSION = 1;

struct HuntingUIState {
    char shaderSearch[64] = {};
    int filterMode = 0;
    uint32_t selectedShaderType = 0;
    int previewChannel = 0;
    float shaderPaneWidth = 540.0f;
};

namespace AddonImGui {
inline constexpr float MIN_GROUP_SETTINGS_OPACITY = 0.90f;

enum Keybind : uint32_t {
    PIXEL_SHADER_DOWN = 0,
    PIXEL_SHADER_UP,
    PIXEL_SHADER_MARK,
    PIXEL_SHADER_MARKED_DOWN,
    PIXEL_SHADER_MARKED_UP,
    PIXEL_SHADER_MARK_PREV,
    PIXEL_SHADER_MARK_NEXT,
    VERTEX_SHADER_DOWN,
    VERTEX_SHADER_UP,
    VERTEX_SHADER_MARK,
    VERTEX_SHADER_MARKED_DOWN,
    VERTEX_SHADER_MARKED_UP,
    VERTEX_SHADER_MARK_PREV,
    VERTEX_SHADER_MARK_NEXT,
    COMPUTE_SHADER_DOWN,
    COMPUTE_SHADER_UP,
    COMPUTE_SHADER_MARK,
    COMPUTE_SHADER_MARKED_DOWN,
    COMPUTE_SHADER_MARKED_UP,
    COMPUTE_SHADER_MARK_PREV,
    COMPUTE_SHADER_MARK_NEXT,
    INVOCATION_DOWN,
    INVOCATION_UP,
    DESCRIPTOR_DOWN,
    DESCRIPTOR_UP,
    TOGGLE_ALL_GROUPS
};

// Stable ini keys (do not reorder/rename existing entries; append only).
static const char* KeybindNames[] = {
    "PIXEL_SHADER_DOWN", "PIXEL_SHADER_UP", "PIXEL_SHADER_MARK", "PIXEL_SHADER_MARKED_DOWN", "PIXEL_SHADER_MARKED_UP",
    "PIXEL_SHADER_MARK_PREV", "PIXEL_SHADER_MARK_NEXT",
    "VERTEX_SHADER_DOWN", "VERTEX_SHADER_UP", "VERTEX_SHADER_MARK", "VERTEX_SHADER_MARKED_DOWN", "VERTEX_SHADER_MARKED_UP",
    "VERTEX_SHADER_MARK_PREV", "VERTEX_SHADER_MARK_NEXT",
    "COMPUTE_SHADER_DOWN", "COMPUTE_SHADER_UP", "COMPUTE_SHADER_MARK", "COMPUTE_SHADER_MARKED_DOWN", "COMPUTE_SHADER_MARKED_UP",
    "COMPUTE_SHADER_MARK_PREV", "COMPUTE_SHADER_MARK_NEXT",
    "INVOCATION_DOWN", "INVOCATION_UP", "DESCRIPTOR_DOWN", "DESCRIPTOR_UP",
    "TOGGLE_ALL_GROUPS"
};

// Human-friendly labels shown in the Keybindings UI (parallel to KeybindNames).
static const char* KeybindDisplayNames[] = {
    "Pixel: previous shader", "Pixel: next shader", "Pixel: mark / unmark", "Pixel: previous marked", "Pixel: next marked",
    "Pixel: mark + previous", "Pixel: mark + next",
    "Vertex: previous shader", "Vertex: next shader", "Vertex: mark / unmark", "Vertex: previous marked", "Vertex: next marked",
    "Vertex: mark + previous", "Vertex: mark + next",
    "Compute: previous shader", "Compute: next shader", "Compute: mark / unmark", "Compute: previous marked", "Compute: next marked",
    "Compute: mark + previous", "Compute: mark + next",
    "Invocation: previous", "Invocation: next", "Descriptor: previous", "Descriptor: next",
    "Toggle ALL groups on/off"
};
static_assert(ARRAYSIZE(KeybindNames) == ARRAYSIZE(KeybindDisplayNames));

enum TabType : uint32_t {
    TAB_NONE = 0,
    TAB_RENDER_TARGET,
    TAB_TEXTURE_BINDING,
    TAB_CONSTANT_BUFFER,
    TAB_TECHNIQUE,
};

class AddonUIData {
  private:
    ShaderToggler::ShaderManager* _pixelShaderManager;
    ShaderToggler::ShaderManager* _vertexShaderManager;
    ShaderToggler::ShaderManager* _computeShaderManager;
    Shim::Constants::ConstantHandlerBase* _constantHandler;
    std::atomic_uint32_t* _activeCollectorFrameCounter;
    std::atomic_uint _invocationLocation = 0;
    std::atomic_uint _descriptorIndex = 0;
    std::atomic_int _toggleGroupIdSettingsOpen = -1;
    std::atomic_int _toggleGroupIdShaderEditing = -1;
    std::atomic_int _toggleGroupIdEffectEditing = -1;
    std::atomic_int _toggleGroupIdConstantEditing = -1;
    std::unordered_map<int, ShaderToggler::ToggleGroup> _toggleGroups;
    std::vector<int> _toggleGroupOrder;
    // Groups removed on the UI thread are moved here (via node handles, so the ToggleGroup objects keep
    // their addresses) instead of being destroyed. Render threads may still hold raw ToggleGroup* in
    // their per-command-list queues / caches, and destroying a group mid-frame is a use-after-free.
    // Retired groups are only actually destroyed at device/runtime teardown, when no render thread can
    // reference them anymore.
    std::unordered_map<int, ShaderToggler::ToggleGroup> _retiredToggleGroups;
    std::unordered_map<uint32_t, std::vector<ShaderToggler::ToggleGroup*>> _pixelShaderHashToToggleGroups;
    std::unordered_map<uint32_t, std::vector<ShaderToggler::ToggleGroup*>> _vertexShaderHashToToggleGroups;
    std::unordered_map<uint32_t, std::vector<ShaderToggler::ToggleGroup*>> _computeShaderHashToToggleGroups;
    // Guards the three hash->groups maps above: they are rebuilt on the UI thread while render threads read them.
    mutable std::shared_mutex _shaderHashToToggleGroupsMutex;
    int _startValueFramecountCollectionPhase = FRAMECOUNT_COLLECTION_PHASE_DEFAULT;
    float _overlayOpacity = 0.95f;
    uint32_t _keyBindings[ARRAYSIZE(KeybindNames)];
    uint32_t _gamepadToggleAll = 0;
    std::string _constHookType = "default";
    std::string _constHookCopyType = "gpu_readback";
    std::string _resourceShim = "none";
    bool _trackDescriptors = true;
    bool _preventRuntimeReload = false;
    bool _diagnosticLogs = false;
    bool _showObservedDraws = true;
    bool _livePreviewDX12 = false;
    std::filesystem::path _basePath;
    TabType _currentTab = TabType::TAB_NONE;
    std::atomic_bool _configDirty{ false };
    HuntingUIState _huntingUIState;

    std::vector<std::function<void(reshade::api::effect_runtime*, ShaderToggler::ToggleGroup*)>> _removalCallbacks;

  public:
    AddonUIData(ShaderToggler::ShaderManager* pixelShaderManager,
                ShaderToggler::ShaderManager* vertexShaderManager,
                ShaderToggler::ShaderManager* computeShaderManager,
                Shim::Constants::ConstantHandlerBase* constants,
                std::atomic_uint32_t* activeCollectorFrameCounter);
    std::unordered_map<int, ShaderToggler::ToggleGroup>& GetToggleGroups();
    std::unordered_map<int, ShaderToggler::ToggleGroup>& GetRetiredToggleGroups();
    /// <summary>
    /// Removes the group with the passed in id from the live groups and keeps it alive as a retired
    /// group, so render threads still holding its pointer can't hit freed memory. No-op if the id is unknown.
    /// </summary>
    void RetireToggleGroup(int id);
    /// <summary>
    /// Retires all live groups. Use instead of GetToggleGroups().clear().
    /// </summary>
    void RetireAllToggleGroups();
    /// <summary>
    /// Destroys all retired groups. Only call once the device is gone (no render thread can reference them).
    /// </summary>
    void ClearRetiredToggleGroups();
    std::vector<ShaderToggler::ToggleGroup*> GetToggleGroupsForPixelShaderHash(uint32_t hash);
    std::vector<ShaderToggler::ToggleGroup*> GetToggleGroupsForVertexShaderHash(uint32_t hash);
    std::vector<ShaderToggler::ToggleGroup*> GetToggleGroupsForComputeShaderHash(uint32_t hash);
    void UpdateToggleGroupsForShaderHashes();
    void AddDefaultGroup();
    ShaderToggler::ToggleGroup* CloneToggleGroup(int sourceGroupId);
    const std::vector<int>& GetToggleGroupOrder() const { return _toggleGroupOrder; }
    void MoveGroupUp(int id);
    void MoveGroupDown(int id);
    bool IsConfigDirty() const { return _configDirty.load(std::memory_order_acquire); }
    void MarkConfigDirty() { _configDirty.store(true, std::memory_order_release); }
    void MarkConfigClean() { _configDirty.store(false, std::memory_order_release); }
    HuntingUIState& GetHuntingUIState() { return _huntingUIState; }
    std::string ExportToggleGroup(const ShaderToggler::ToggleGroup& group) const;
    ShaderToggler::ToggleGroup* ImportToggleGroup(const std::string& serialized);
    const std::atomic_int& GetToggleGroupIdSettingsOpen() const { return _toggleGroupIdSettingsOpen; }
    std::atomic_int& GetToggleGroupIdSettingsOpen() { return _toggleGroupIdSettingsOpen; }
    void OpenGroupSettings(ShaderToggler::ToggleGroup& group);
    void CloseGroupSettings(bool acceptCollectedShaderHashes, ShaderToggler::ToggleGroup& group);
    const std::atomic_int& GetToggleGroupIdShaderEditing() const;
    void EndShaderEditing(bool acceptCollectedShaderHashes, ShaderToggler::ToggleGroup& groupEditing);
    void StartShaderEditing(ShaderToggler::ToggleGroup& groupEditing);
    void StartEffectEditing(ShaderToggler::ToggleGroup& groupEditing);
    void EndEffectEditing();
    void StartConstantEditing(ShaderToggler::ToggleGroup& groupEditing);
    void EndConstantEditing();
    void StopHuntingMode();
    void SetBasePath(const std::filesystem::path& basePath) { _basePath = basePath; };
    std::filesystem::path GetBasePath() { return _basePath; };
    void SaveShaderTogglerIniFile(const std::string& fileName = HASH_FILE_NAME);
    void LoadShaderTogglerIniFile(reshade::api::effect_runtime* runtime = nullptr, const std::string& fileName = HASH_FILE_NAME);
    std::atomic_int& GetToggleGroupIdShaderEditing() { return _toggleGroupIdShaderEditing; }
    std::atomic_int& GetToggleGroupIdEffectEditing() { return _toggleGroupIdEffectEditing; }
    std::atomic_int& GetToggleGroupIdConstantEditing() { return _toggleGroupIdConstantEditing; }
    std::atomic_uint& GetInvocationLocation() { return _invocationLocation; }
    std::atomic_uint& GetDescriptorIndex() { return _descriptorIndex; }
    void SetCurrentTabType(TabType type) { _currentTab = type; }
    TabType GetCurrentTabType() const { return _currentTab; }
    int* StartValueFramecountCollectionPhase() { return &_startValueFramecountCollectionPhase; }
    float* OverlayOpacity() { return &_overlayOpacity; }
    std::atomic_uint32_t* ActiveCollectorFrameCounter() { return _activeCollectorFrameCounter; }
    ShaderToggler::ShaderManager* GetPixelShaderManager() { return _pixelShaderManager; }
    ShaderToggler::ShaderManager* GetVertexShaderManager() { return _vertexShaderManager; }
    ShaderToggler::ShaderManager* GetComputeShaderManager() { return _computeShaderManager; }
    void SetConstantHandler(Shim::Constants::ConstantHandlerBase* handler) { _constantHandler = handler; }
    Shim::Constants::ConstantHandlerBase* GetConstantHandler() { return _constantHandler; }
    uint32_t GetKeybinding(Keybind keybind) const;
    const std::string& GetConstHookType() { return _constHookType; }
    const std::string& GetConstHookCopyType() { return _constHookCopyType; }
    const std::string& GetResourceShim() { return _resourceShim; }
    void SetConstHookCopyType(std::string& copyType) { if (_constHookCopyType != copyType) { _constHookCopyType = copyType; MarkConfigDirty(); } }
    void SetResourceShim(std::string& shim) { if (_resourceShim != shim) { _resourceShim = shim; MarkConfigDirty(); } }
    void SetKeybinding(Keybind keybind, uint32_t keys);
    uint32_t GetGamepadToggleAll() const { return _gamepadToggleAll; }
    void SetGamepadToggleAll(uint32_t val) { if (_gamepadToggleAll != val) { _gamepadToggleAll = val; MarkConfigDirty(); } }
    const std::unordered_map<std::string, std::tuple<Shim::Constants::constant_type, std::vector<reshade::api::effect_uniform_variable>>>* GetRESTVariables() {
        return _constantHandler != nullptr ? _constantHandler->GetRESTVariables() : nullptr;
    };
    bool GetTrackDescriptors() const { return _trackDescriptors; }
    void SetTrackDescriptors(bool track) { if (_trackDescriptors != track) { _trackDescriptors = track; MarkConfigDirty(); } }
    void AddToggleGroupRemovalCallback(std::function<void(reshade::api::effect_runtime*, ShaderToggler::ToggleGroup*)> callback);
    void SignalToggleGroupRemoved(reshade::api::effect_runtime*, ShaderToggler::ToggleGroup*);
    bool GetDiagnosticLogs() const { return _diagnosticLogs; }
    void SetDiagnosticLogs(bool enabled);
    bool GetPreventRuntimeReload() const { return _preventRuntimeReload; }
    void SetPreventRuntimeReload(bool reload) { if (_preventRuntimeReload != reload) { _preventRuntimeReload = reload; MarkConfigDirty(); } }
    bool GetShowObservedDraws() const { return _showObservedDraws; }
    // The render target preview copies a live game target mid-frame. On D3D12 that has hung the GPU
    // in some games (RDR1, also with v1.4.2), so it is opt-in there.
    bool GetLivePreviewDX12() const { return _livePreviewDX12; }
    void SetLivePreviewDX12(bool enabled) { if (_livePreviewDX12 != enabled) { _livePreviewDX12 = enabled; MarkConfigDirty(); } }
    bool IsLivePreviewAllowed(reshade::api::device_api api) const { return api != reshade::api::device_api::d3d12 || _livePreviewDX12; }
    void SetShowObservedDraws(bool show) { if (_showObservedDraws != show) { _showObservedDraws = show; MarkConfigDirty(); } }

};
}