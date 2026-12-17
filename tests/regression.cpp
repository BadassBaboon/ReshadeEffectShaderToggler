#include "ConstantHandlerBase.h"
#include "PipelinePrivateData.h"
#include "ShaderManager.h"
#include "StateTracking.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <set>
#include <string_view>
#include <unordered_map>
#ifdef NDEBUG
#error These regression checks require assertions.
#endif

using namespace ShaderToggler;

static_assert(RESHADE_API_VERSION == 21);
static_assert(IMGUI_VERSION_NUM == 19310);

static void testGroupSettings() {
    CDataFile config;
    assert(config.LoadFromString("[Group0]\nName=HUD:=\nConstantPushMode=True\nInvocationLocation=2\n"
                                 "BindingInvocationLocation=9\nAllowAllTechniques=False\nTechniques=Fog [Fog.fx]\n"
                                 "[Group0_ComputeShaders]\nAmountHashes=1\nShaderHash0=123\n"));
    ToggleGroup group;
    group.loadState(config, 0);
    assert(!group.isEmpty() && group.getComputeShaderHashes().contains(123));
    assert(group.getName() == "HUD:=" && group.getCBIsPushMode());
    assert(group.getInvocationLocation() == 2 && group.getBindingInvocationLocation() == 2);
    assert(group.acceptsTechnique("Fog [Fog.fx]") && !group.acceptsTechnique("Bloom [Bloom.fx]"));
    group.setAllowAllTechniques(true);
    group.setHasTechniqueExceptions(true);
    assert(!group.acceptsTechnique("Fog [Fog.fx]") && group.acceptsTechnique("Bloom [Bloom.fx]"));

    CDataFile saved, imported;
    group.saveState(saved, 0);
    assert(imported.LoadFromString(saved.Serialize()));
    ToggleGroup copy;
    copy.loadState(imported, 0);
    assert(copy.configurationSignature() == group.configurationSignature());
    assert(!imported.LoadFromString("[Group0]\nName=Replacement\n[unfinished"));
    assert(imported.GetString("Name", "Group0") == "HUD:=");
    std::ofstream("broken.ini") << "[unfinished";
    assert(!imported.Load("broken.ini"));
    assert(imported.GetString("Name", "Group0") == "HUD:=");
}

static void testTransientPipelines() {
    ShaderManager shaders;
    shaders.startHuntingMode({20});
    shaders.addHashHandlePair(10, 1);
    shaders.addHashHandlePair(20, 2);
    shaders.addHashHandlePair(20, 3);
    for (uint64_t handle : {1, 2, 3})
        shaders.addActivePipelineHandle(handle);
    shaders.removeHandle(2);
    shaders.huntNextShader(true);
    assert(shaders.getActiveHuntedShaderHash() == 20);
    assert(shaders.getShaderHash(2) == 0 && shaders.getShaderHash(3) == 20);
    shaders.removeHandle(3);
    assert((shaders.getCollectedShaderHashesOrdered() == std::vector<uint32_t>{10, 20}));
    shaders.setHideHuntedShader(true);
    assert(shaders.isBlockedShader(20) && !shaders.isBlockedShader(10));
    shaders.stopHuntingMode();
    assert(!shaders.isBlockedShader(20));
}

static void testConstantsAndReload() {
    state_tracking state{};
    constexpr uint32_t stage = 2, slot = 0, bufferIndex = 17;
    state.constant_buffer[stage].resize(bufferIndex + 1);
    const std::vector<uint32_t> words{0x12345678, 0x87654321, 0xffffffff};
    state.constant_buffer[stage][bufferIndex] = words;
    state.root_tables[stage].second.emplace_back(StateTracking::root_entry_type::push_constants, bufferIndex, reshade::api::descriptor_table{});
    assert(state.get_root_table_entry_size_at(stage, slot) == words.size());
    ToggleGroup group;
    Shim::Constants::ConstantHandlerBase constants;
    constants.SetConstants(&group, *state.get_constants_at(stage, slot));
    assert(constants.GetConstantBufferSize(&group) == words.size() * sizeof(uint32_t));
    assert(std::memcmp(constants.GetConstantBuffer(&group), words.data(), words.size() * sizeof(uint32_t)) == 0);

    CommandListDataContainer list;
    EffectData effect;
    list.ps.techniquesToRender[&effect] = {};
    list.cs.bindingsToUpdate[&group] = {};
    list.SyncEffectGeneration(0);
    assert(list.ps.techniquesToRender.size() == 1);
    list.SyncEffectGeneration(1);
    assert(list.ps.techniquesToRender.empty() && list.cs.bindingsToUpdate.size() == 1);
    list.Reset();
    assert(!list.ps.activeShaderHash && list.cs.bindingsToUpdate.empty());
}

// A minimal host for checking the compiled DLL's actual registration and teardown.
static bool registered;
static std::set<std::pair<reshade::addon_event, void *>> callbacks;
static std::set<std::string> overlays;
static std::unordered_map<std::string, std::string> overlayConfig;
static std::string configLines(std::initializer_list<std::string_view> lines) {
    std::string result;
    for (const auto line : lines) {
        result += line;
        result += '\0';
    }
    return result;
}

extern "C" __declspec(dllexport) bool ReShadeGetConfigValue(void*, reshade::api::effect_runtime* runtime,
                                                         const char* section, const char* key, char* buffer, size_t* size) {
    assert(runtime == nullptr && std::string_view(section) == "OVERLAY");
    const auto entry = overlayConfig.find(key);
    if (entry == overlayConfig.end()) {
        *size = 0;
        return false;
    }
    if (buffer == nullptr) {
        *size = entry->second.size() + 1;
    } else {
        *size = entry->second.copy(buffer, *size - 1);
        buffer[*size] = '\0';
    }
    return true;
}
extern "C" __declspec(dllexport) void ReShadeSetConfigArray(void*, reshade::api::effect_runtime* runtime,
                                                          const char* section, const char* key, const char* buffer, size_t size) {
    assert(runtime == nullptr && std::string_view(section) == "OVERLAY");
    overlayConfig[key] = std::string(buffer, size);
}
extern "C" __declspec(dllexport) void ReShadeSetConfigValue(void* module, reshade::api::effect_runtime* runtime,
                                                          const char* section, const char* key, const char* buffer) {
    ReShadeSetConfigArray(module, runtime, section, key, buffer, std::strlen(buffer) + 1);
}
extern "C" __declspec(dllexport) bool ReShadeRegisterAddon(void*, uint32_t version) {
    return registered = version == RESHADE_API_VERSION;
}
extern "C" __declspec(dllexport) void ReShadeUnregisterAddon(void*) { registered = false; }
extern "C" __declspec(dllexport) void ReShadeRegisterEvent(reshade::addon_event event, void* callback) {
    assert(callbacks.emplace(event, callback).second);
}
extern "C" __declspec(dllexport) void ReShadeUnregisterEvent(reshade::addon_event event, void* callback) {
    assert(callbacks.erase({event, callback}) == 1);
}
extern "C" __declspec(dllexport) void ReShadeRegisterOverlay(const char* title, void*) { overlays.emplace(title ? title : ""); }
extern "C" __declspec(dllexport) void ReShadeUnregisterOverlay(const char* title, void*) { assert(overlays.erase(title ? title : "") == 1); }
extern "C" __declspec(dllexport) void ReShadeLogMessage(void*, int, const char*) {}
extern "C" __declspec(dllexport) const imgui_function_table* ReShadeGetImGuiFunctionTable(uint32_t version) {
    static const imgui_function_table table{};
    return version == IMGUI_VERSION_NUM ? &table : nullptr;
}

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2);
    testGroupSettings();
    testTransientPipelines();
    testConstantsAndReload();
    const std::string diskConfig = "[OVERLAY]\nTutorialProgress=5\n";
    std::ofstream("ReShade.ini", std::ios::binary) << diskConfig;
    const auto noRest = configLines({"[Window][home]", "DockId=0x00000007,0", "[Window][Other]", "DockId=0x00000003,1"});
    const auto oldWrongDock = configLines({"[Window][home]", "DockId=0x00000007,0", "[Window][REST]", "DockId=0x00000001,7", "Pos=8,12"});
    const auto oldFloating = configLines({"[Window][###addons]", "DockId=0x00000007,1", "[Window][REST]", "Pos=8,12"});
    const std::pair<std::string, std::string> layouts[] = {
        { {}, {} },
        { noRest, noRest + configLines({"[Window][REST]", "DockId=0x00000007"}) },
        { oldWrongDock, configLines({"[Window][home]", "DockId=0x00000007,0", "[Window][REST]", "DockId=0x00000007", "Pos=8,12"}) },
        { oldFloating, configLines({"[Window][###addons]", "DockId=0x00000007,1", "[Window][REST]", "DockId=0x00000007", "Pos=8,12"}) },
        { oldFloating, oldFloating }
    };
    for (size_t pass = 0; pass < std::size(layouts); ++pass) {
        const auto& [before, after] = layouts[pass];
        const bool trackDescriptors = pass == 0;
        overlayConfig.clear();
        if (!before.empty())
            overlayConfig["Window"] = before;
        if (pass == 4)
            overlayConfig["RESTDefaultDockApplied"] = configLines({"1"});
        std::ofstream("ReshadeEffectShaderToggler.ini") << "[General]\nAmountGroups=0\nTrackDescriptors=" << (trackDescriptors ? "True" : "False") << '\n';
        HMODULE addon = LoadLibraryW(argv[1]);
        assert(addon && registered && overlays.contains("REST"));
        if (after.empty())
            assert(overlayConfig.empty());
        else
            assert(overlayConfig.at("Window") == after && overlayConfig.at("RESTDefaultDockApplied") == configLines({"1"}));
        for (auto event : {reshade::addon_event::update_descriptor_tables, reshade::addon_event::copy_descriptor_tables}) {
            assert(std::any_of(callbacks.begin(), callbacks.end(), [event](const auto& entry) { return entry.first == event; }) == trackDescriptors);
        }
        for (auto event : {reshade::addon_event::bind_pipeline, reshade::addon_event::draw, reshade::addon_event::draw_indexed,
                           reshade::addon_event::dispatch, reshade::addon_event::dispatch_mesh, reshade::addon_event::reshade_reloaded_effects}) {
            assert(std::any_of(callbacks.begin(), callbacks.end(), [event](const auto& entry) { return entry.first == event; }));
        }
        assert(FreeLibrary(addon));
        assert(!registered && callbacks.empty() && overlays.empty());
    }
    std::ifstream ini("ReShade.ini", std::ios::binary);
    assert(std::string(std::istreambuf_iterator<char>(ini), {}) == diskConfig);
    std::cout << "Group settings, shader hunting, push constants, queue invalidation, default docking and add-on lifecycle passed.\n";
}
